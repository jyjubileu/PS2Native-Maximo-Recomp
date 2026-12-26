#!/usr/bin/env python3
"""Build the PAL Maximo runner with only local disc/patch data and current sources."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SERIAL = "SLES_517.59"
CRC = "86E533E0"
SCRIPTS = ROOT / "scripts"
EXE = ".exe" if os.name == "nt" else ""


def run(args, *, capture=False):
    command = [str(x) for x in args]
    print(subprocess.list2cmdline(command) if os.name == "nt" else shlex.join(command), flush=True)
    return subprocess.run(command, cwd=ROOT, check=True, text=True, encoding="utf-8",
                          errors="replace", capture_output=capture)


def python_script(name, *args, capture=False):
    return run([sys.executable, "-X", "utf8", "-I", SCRIPTS / name, *args], capture=capture)


def load_pnach():
    """scripts/pnach.py as a module (the build runs in isolated mode, where the scripts folder is not on sys.path)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("pnach", SCRIPTS / "pnach.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def code_segments(elf):
    """(physical start, file size, memory size, file offset) of the executable load segments of an ELF."""
    import struct
    phoff, = struct.unpack_from("<I", elf, 28)
    phentsize, phnum = struct.unpack_from("<HH", elf, 42)
    for i in range(phnum):
        kind, offset, vaddr, _, filesz, memsz, flags, _ = struct.unpack_from("<8I", elf, phoff + i * phentsize)
        if kind == 1 and flags & 1:
            yield vaddr & 0x1FFFFFFF, filesz, memsz, offset


def unified_patches(elf_bytes, pnach_files, sections, patches_out, toggles_out, fixups):
    """The runtime patch list and the host toggles of the unified build (the original ELF, the shape chosen while the game runs).
    Every write of the selected PNACH sections becomes a place-2 line (applied each frame while the picture is 16:9, the original is
    kept and put back for 4:3). A write of one whole word inside the executable code of the ELF also becomes a toggle of the translation
    ("ADDRESS WORD host 0": the word the PNACH wants runs while switch 0, widescreen, is on; the ELF's word otherwise)."""
    import struct
    pnach = load_pnach()
    wanted = set(sections)
    code = list(code_segments(elf_bytes))
    writes, toggles, notes = [], [], []
    for path in pnach_files:
        always = pnach.parse(str(path), set(), {}, [])
        if always:
            raise RuntimeError(f"{path}: lines outside any section apply always; the unified build only takes patches of the chosen sections")
        skipped, found = [], {}
        writes += pnach.parse(str(path), wanted, found, skipped)
        for name in sorted(wanted - set(found)):
            raise RuntimeError(f"{path}: no section named [{name}]")
        notes += [f"skipped {x}" for x in skipped]
    seen = set()
    for _place, address, size, value in writes:
        patches_out.append(f"2 {address:08X} {size} {value:X}")
        for start, filesz, memsz, offset in code:
            if not start <= address < start + memsz:
                continue
            if address + size > start + filesz:
                notes.append(f"{address:08X}: executable but not in the file (bss), only the runtime patch applies")
            elif size != 4 or address % 4:
                notes.append(f"{address:08X}: {size} byte(s) in code, not a whole word: runtime patch only")
            else:
                original, = struct.unpack_from("<I", elf_bytes, offset + address - start)
                if original != value and address not in seen:
                    seen.add(address)
                    toggles.append((address, value))
            break
    for address, word in toggles:
        toggles_out.append(f"{address:08X} {word:08X} host 0")
    patches_out.extend(fixups)
    return len(writes), len(toggles), notes


def merge_seeds(folders, target):
    """One seeds folder from several (the first one wins where a name is in both): entries.txt is the union of the lines in the order of
    first appearance; overlays/, vu0/ and vu1/ are the union of the files. A VU recording's name is the key of the program (the hash
    of the code it can reach, ps2::vu::program_key) and its entry: two files of one name hold the same program, vurecomp checks the
    key against the code and keeps the first one it reads, so which one is copied does not change what is translated."""
    target.mkdir(parents=True)
    lines, seen = [], set()
    for folder in folders:
        entries = folder / "entries.txt"
        if entries.is_file():
            for line in entries.read_text(encoding="utf-8").splitlines():
                token = line.strip()
                if token and token not in seen:
                    seen.add(token)
                    lines.append(token)
    (target / "entries.txt").write_text("".join(line + "\n" for line in lines), encoding="utf-8", newline="\n")
    differing = []
    for sub in ("overlays", "vu0", "vu1"):
        for folder in folders:
            source = folder / sub
            if not source.is_dir():
                continue
            (target / sub).mkdir(exist_ok=True)
            for item in sorted(source.iterdir()):
                if not item.is_file():
                    continue
                copy = target / sub / item.name
                if not copy.exists():
                    shutil.copy2(item, copy)  # copy2: vurecomp orders the programs by the files' times
                elif copy.read_bytes() != item.read_bytes():
                    differing.append(f"{sub}/{item.name}")
    print(f"seeds merged: {len(lines)} entries; {len(differing)} files with the same name and other bytes keep the first folder's"
          + (": " + ", ".join(differing) if differing else ""))


def vector_programs(elf, listing, target):
    """Cuts the vector programs out of the executable, as recordings for vurecomp: vu0/ and vu1/ in target. A line of the listing is the
    unit, the file offset of the first MPG code of a block of microcode, and the addresses the block is entered at (all but the unit
    in hex). A block is a run of MPG codes, each one loading its instructions right after the ones before."""
    total = 0
    for number, line in enumerate(line for line in listing.read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")):
        unit, offset, *entries = line.split()
        at = int(offset, 16)
        start = 8 * int.from_bytes(elf[at:at + 2], "little")  # where the block is loaded
        code = bytes(start)
        size = 16384 if unit == "1" else 4096
        while len(code) < size:
            word = int.from_bytes(elf[at:at + 4], "little")
            count = 8 * (word >> 16 & 255 or 256)
            if word == 0 and len(code) > start:  # VIF NOP between two of them
                at += 4
            elif word >> 24 & 127 == 0x4A and 8 * (word & 0xFFFF) == len(code):
                code += elf[at + 4:at + 4 + count]
                at += 4 + count
            else:
                break
        if not start < len(code) <= size:
            raise RuntimeError(f"{listing.name}: no block of vector code at 0x{offset}")
        folder = target / ("vu" + unit)
        folder.mkdir(parents=True, exist_ok=True)
        for entry in entries:
            (folder / f"{number:X}_{entry}.bin").write_bytes(code.ljust(size, b"\0"))
        total += len(entries)
    print(f"{total} vector programs cut from the executable")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--disc", required=True, type=Path, help="Local PAL ISO from your own disc")
    p.add_argument("--profile", required=True, choices=("4x3", "16x9", "unified"),
                   help="unified: the original executable, 4:3 or 16:9 chosen while the game runs (needs --pnach)")
    p.add_argument("--pnach", type=Path, action="append", default=[], help="Local patch file (repeatable)")
    p.add_argument("--section", action="append", default=[], help="Optional named PNACH section (repeatable)")
    p.add_argument("--seeds", type=Path, action="append", default=[],
                   help="Optional local entries.txt, overlays/, vu0/ and vu1/ (repeatable with --profile unified: merged, first wins)")
    p.add_argument("--work", type=Path, help="New directory (default: build/maximo-pal-<profile>)")
    p.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    p.add_argument("--cmake", default="cmake")
    p.add_argument("--ninja", default="ninja")
    p.add_argument("--wgpu", type=Path, default=ROOT / "third_party" / "wgpu-native")
    p.add_argument("--sdl2", type=Path)
    p.add_argument("--jobs", type=int, default=6)
    args = p.parse_args()
    if args.profile == "16x9" and not args.pnach:
        p.error("The audited PAL widescreen profile requires a local PNACH")
    if args.section and not args.pnach:
        p.error("--section selects a section of --pnach")
    iso = args.disc.resolve(strict=True)
    if not iso.is_file():
        p.error("--disc must be a local ISO file")
    patches = [x.resolve(strict=True) for x in args.pnach]
    unified = args.profile == "unified"
    if unified and not args.pnach:
        p.error("The unified profile requires a local PNACH (its 16:9 section is switched on and off while the game runs)")
    if len(args.seeds) > 1 and not unified:
        p.error("Only the unified profile takes more than one --seeds folder")
    seed_folders = [x.resolve(strict=True) for x in args.seeds]
    work =(args.work or ROOT / "build" / ("maximo-pal-" + args.profile)).resolve()
    work.mkdir(parents=True, exist_ok=False)
    generated = work / "generated"
    tools = work / "tools"
    native = work / "native"
    game = work / "game"
    disc = game / "disc"
    disc.mkdir(parents=True)
    python_script("disc.py", "extract", iso, disc, "SYSTEM.CNF", SERIAL)
    config = (disc / "SYSTEM.CNF").read_bytes()
    boot_line = rb"(?mi)^[ \t]*BOOT2[ \t]*=[ \t]*cdrom0:[\\/]+" + re.escape(SERIAL.encode()) + rb"(?:;1)?[ \t\r]*$"
    if not re.search(boot_line, config):
        raise RuntimeError(f"SYSTEM.CNF must boot the PAL {SERIAL} executable")
    elf = disc / SERIAL
    detected_crc = python_script("pnach.py", "crc", elf, capture=True).stdout.strip()
    if detected_crc.upper() != CRC:
        raise RuntimeError(f"Unexpected ELF CRC {detected_crc}; the audited PAL CRC is {CRC}")
    # The code of the levels is in overlay files of the disc, the vector programs in the executable: translated in the build, the game never stops to translate it while it is played.
    disc_code = work / "disc-code"
    python_script("disc.py", "overlays", iso, disc_code)
    vector_programs(elf.read_bytes(), SCRIPTS / "maximo_vu_entries.txt", disc_code)

    run_options = []
    toggles = game / "toggles.txt"
    if unified:
        # The original executable: what 16:9 changes is decided while the game runs (docs/aspect-runtime.md is not needed to follow it:
        # runtime/src/system.cpp, "The screen shape ... can change").
        selected = args.section or ["Widescreen 16:9"]
        fixups = [line.strip() for line in (SCRIPTS / "maximo_aspect_fixups.txt").read_text(encoding="utf-8").splitlines()
                  if line.strip() and not line.lstrip().startswith("#")]
        patch_lines, toggle_lines = [], []
        count, switched, notes = unified_patches(elf.read_bytes(), patches, selected, patch_lines, toggle_lines, fixups)
        runtime_patches = game / "patches.txt"
        runtime_patches.write_text("".join(line + "\n" for line in patch_lines), encoding="utf-8", newline="\n")
        toggles.write_text("".join(line + "\n" for line in toggle_lines), encoding="utf-8", newline="\n")
        print(f"unified: {count} writes of {', '.join(selected)}, {switched} switched in the translation, {len(fixups)} fix-ups")
        for note in notes:
            print(note)
        run_options.extend(("--patches", str(runtime_patches)))
    elif patches:
        output = game / "patched"
        output.mkdir()
        selected = args.section or (["Widescreen 16:9"] if args.profile == "16x9" else [])
        section_flags = [item for name in selected for item in ("--section", name)]
        patched_elf = output / SERIAL
        runtime_patches = game / "patches.txt"
        python_script("pnach.py", "apply", elf, patched_elf, runtime_patches, "--crc", CRC, *section_flags, *patches)
        elf = patched_elf
        run_options.extend(("--patches", str(runtime_patches)))
    if args.profile == "16x9":
        run_options.append("--widescreen")
    # toggles.txt is for eerecomp only: ps2run takes no --toggles.

    cxx = Path(shutil.which(args.cxx) or args.cxx).resolve(strict=True)
    ninja = Path(shutil.which(args.ninja) or args.ninja).resolve(strict=True)
    config = [
        args.cmake, "-S", ROOT, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_CXX_COMPILER={cxx.as_posix()}",
        f"-DCMAKE_MAKE_PROGRAM={ninja.as_posix()}",
        f"-DPS2_WGPU_DIR={args.wgpu.resolve().as_posix()}",
        "-DPS2_RUNTIME_LIB=", "-DPS2_REQUIRE_SDL2=ON", "-DPS2_GS_PCSX2=ON",
    ]
    if args.sdl2:
        config.append(f"-DSDL2_DIR={args.sdl2.resolve(strict=True).as_posix()}")
    run([*config, "-B", tools, "-DPS2_GENERATED="])
    run([args.cmake, "--build", tools, "--parallel", args.jobs, "--target", "eerecomp", "vurecomp"])

    seeds = work / "seeds"
    merge_seeds([*seed_folders, disc_code], seeds)
    entries = game / "entries.txt"
    shutil.copyfile(seeds / "entries.txt", entries)
    # The runner keeps here the code windows it had to translate while playing (ee_live.cpp remember), so a next build can seed them.
    (game / "overlays").mkdir(exist_ok=True)
    translate_options = ["--entries", entries]
    translate_options.extend(("--overlays", seeds / "overlays"))
    if toggles.is_file():
        translate_options.extend(("--toggles", toggles))
    if any(signature in elf.read_bytes() for signature in (b"SNR2", b"xff2")):
        modules = game / "modules"
        python_script("disc.py", "modules", iso, modules)
        translate_options.extend(("--modules", modules))
    generated.mkdir()
    run([tools / ("eerecomp" + EXE), elf, *translate_options, "--out", generated])
    if unified:
        wanted_switches = len(toggle_lines)
        found_switches = sum(f.read_text(encoding="utf-8", errors="replace").count("ps2::host_switch(") for f in generated.glob("*.cpp"))
        if found_switches != wanted_switches:
            raise RuntimeError(f"{wanted_switches} host toggles were asked for, {found_switches} are in the translation (an address that is not code?)")
        print(f"host toggles in the translation: {found_switches}")

    vu1, vu0 = seeds / "vu1", seeds / "vu0"
    if any(vu1.glob("*.bin")) or any(vu0.glob("*.bin")):
        empty = game / "empty-vu-recordings"
        empty.mkdir()
        run([tools / ("vurecomp" + EXE), vu1 if vu1.is_dir() else empty, generated,
             "--vu0-dir", vu0 if vu0.is_dir() else empty, "--elf", elf])

    # The boot without the language and 50/60 Hz screens, the HUD at the screen's edges, the camera and the OPTIONS in F1 are always in.
    run([*config, "-B", native, f"-DPS2_GENERATED={generated.as_posix()}"])
    run([args.cmake, "--build", native, "--parallel", args.jobs, "--target", "ps2run"])
    command = [str(native / ("ps2run" + EXE)), str(elf), "--disc", str(iso),
               "--game-dir", str(game), *run_options]
    (work / "runner.json").write_text(json.dumps(command, indent=2) + "\n", encoding="utf-8")
    print("Play:", subprocess.list2cmdline([*command, "--window"]) if os.name == "nt"
          else shlex.join([*command, "--window"]))


if __name__ == "__main__":
    main()
