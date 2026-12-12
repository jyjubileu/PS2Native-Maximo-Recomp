#!/usr/bin/env python3
"""Regression: a toggle on a switch of the host ("ADDRESS WORD host N" in eerecomp --toggles).

The translation of that instruction must choose between the two words with ps2::host_switch(N) (and not with a game variable), keep both
immediates, and compile against the runtime headers. A toggle on a game variable (the old form) must still give ld16(). No game data is used.
"""
from pathlib import Path
import argparse
import shutil
import struct
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--recompiler', type=Path, default=root / 'build/tools/eerecomp')
args = parser.parse_args()
compiler = shutil.which('clang++')
if not compiler:
    raise SystemExit('clang++ required (the runtime headers use clang builtins; GCC cannot compile them)')


def translate(work, toggles):
    (work / 'toggles.txt').write_text(toggles)
    shutil.rmtree(work / 'generated', ignore_errors=True)
    subprocess.run([str(args.recompiler.resolve()), str(work / 'input.elf'), '--entries', str(work / 'entries.txt'),
                    '--toggles', str(work / 'toggles.txt'), '--out', str(work / 'generated')], check=True, capture_output=True, text=True)
    subprocess.run([compiler, '-std=c++20', '-fsyntax-only', '-I' + str(root / 'runtime/include'),
                    '-I' + str(work / 'generated'), *map(str, (work / 'generated').glob('*.cpp'))], check=True)
    return ''.join(f.read_text() for f in sorted((work / 'generated').glob('*.cpp')))


with tempfile.TemporaryDirectory(prefix='ps2-codegen-test-') as temp:
    work = Path(temp)
    data = bytearray(0x114)
    data[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', data, 16, 2, 8, 1, 0x100000, 52, 0, 0, 52, 32, 1, 40, 0, 0)
    struct.pack_into('<8I', data, 52, 1, 0x100, 0x100000, 0, 20, 20, 5, 4)
    # lui v0,0x3FB3 (the 4:3 constant); addiu v1,zero,1; break
    struct.pack_into('<3I', data, 0x100, 0x3C023FB3, 0x24030001, 0x0D)
    (work / 'input.elf').write_bytes(data)
    (work / 'entries.txt').write_text('100000\n')

    code = translate(work, '# the camera constant\n00100000 3C023FEF host 0\n')
    assert 'ps2::host_switch(0u)' in code, code
    assert 'ld16(' not in code.split('host_switch', 1)[1].split('}')[0], code
    assert code.count('ps2::host_switch(') == 1, code
    # both versions of the instruction are there: the 4:3 one (0x3FB3) and the 16:9 one (0x3FEF), in the order alternative first
    wide, narrow = code.find('0x3FEF'), code.find('0x3FB3')
    assert 0 <= wide < narrow, (wide, narrow)

    code = translate(work, '00100000 3C023FEF host 0x3\n')
    assert 'ps2::host_switch(3u)' in code, code

    code = translate(work, '00100000 3C023FEF 00345450 1\n')
    assert 'ps2::host_switch' not in code and 'ld16(0x345450' in code.replace('ld16(0x00345450', 'ld16(0x345450'), code
    bad = subprocess.run([str(args.recompiler.resolve()), str(work / 'input.elf'), '--entries', str(work / 'entries.txt'),
                          '--toggles', str(work / 'toggles.txt'), '--out', str(work / 'generated')], capture_output=True)
    assert bad.returncode == 0
    (work / 'toggles.txt').write_text('00100000 3C023FEF host 9\n')
    bad = subprocess.run([str(args.recompiler.resolve()), str(work / 'input.elf'), '--entries', str(work / 'entries.txt'),
                          '--toggles', str(work / 'toggles.txt'), '--out', str(work / 'generated')], capture_output=True)
    assert bad.returncode != 0, 'a host switch index of 8 or more must be refused'
print('Host switch toggle regression passed')
