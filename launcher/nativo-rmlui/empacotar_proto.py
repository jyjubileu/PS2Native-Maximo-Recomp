"""Monta a pasta do protótipo ReX Native (REX-NATIVE-01): exe + SDL3.dll + ui-rml + assets usados + licenças.
uso: python empacotar_proto.py <exe compilado> <pasta nova> <toolchain\\native-ui>
"""
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

LAUNCHER = Path(__file__).resolve().parents[1]


def main():
    exe, destino, deps = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    destino.mkdir(parents=True, exist_ok=False)
    shutil.copy2(exe, destino / "MaximoReX-Native.exe")
    shutil.copy2(deps / "sdl3/SDL3-3.4.20/x86_64-w64-mingw32/bin/SDL3.dll", destino)
    shutil.copytree(LAUNCHER / "ui-rml", destino / "ui-rml", ignore=shutil.ignore_patterns("ferramentas"))
    # só os assets que o RML/RCSS citam
    texto = "".join(p.read_text(encoding="utf-8") for p in (destino / "ui-rml").glob("*.r*"))
    usados = sorted(set(re.findall(r"\.\./ui/assets/([\w.-]+\.png)", texto)))
    (destino / "ui" / "assets").mkdir(parents=True)
    for nome in usados:
        shutil.copy2(LAUNCHER / "ui" / "assets" / nome, destino / "ui" / "assets" / nome)
    lic = destino / "licencas"
    lic.mkdir()
    shutil.copy2(deps / "sdl3/SDL3-3.4.20/LICENSE.txt", lic / "SDL3-LICENSE.txt")
    shutil.copy2(deps / "rmlui-src/RmlUi-6.3/LICENSE.txt", lic / "RmlUi-LICENSE.txt")
    ft = deps / "freetype-src/freetype-2.15.0"
    shutil.copy2(ft / "LICENSE.TXT", lic / "FreeType-LICENSE.txt")
    shutil.copy2(ft / "docs/FTL.TXT", lic / "FreeType-FTL.txt")
    (lic / "LEIA-ME.txt").write_text(
        "Este protótipo usa SDL3 3.4.20 (zlib), RmlUi 6.3 (MIT) e FreeType 2.15.0 (FreeType License, FTL).\n"
        "Portions of this software are copyright (c) 2026 The FreeType Project (www.freetype.org). All rights reserved.\n"
        "As fontes Segoe UI e Georgia são lidas da pasta de fontes do Windows e não acompanham o protótipo.\n",
        encoding="utf-8")
    arquivos = sorted(p for p in destino.rglob("*") if p.is_file())
    manifesto = {str(p.relative_to(destino)).replace("\\", "/"): hashlib.sha256(p.read_bytes()).hexdigest() for p in arquivos}
    (destino / "manifesto.json").write_text(json.dumps(manifesto, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    total = sum(p.stat().st_size for p in arquivos)
    print(f"pronto: {destino} ({len(arquivos)} arquivos, {total / 2**20:.1f} MB; {len(usados)} assets)")


if __name__ == "__main__":
    main()
