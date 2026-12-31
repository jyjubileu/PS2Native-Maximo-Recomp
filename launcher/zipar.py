"""Arquivo da Release: <distribuição> inteira numa pasta só no topo do .zip, com o recomplauncher.json dentro dela.

    python -X utf8 -I launcher\\zipar.py "<dist>\\MaximoRex 0.8.1" [pasta extra ...]

Grava MaximoRex-0.8.1-Windows-x64.zip ao lado da distribuição (o RecompLauncher escolhe o arquivo pelo sistema e processador no nome,
aceita .zip ou .7z e só desfaz UMA pasta no topo). As pastas extras, como o molde das artes, entram dentro dela.
"""
import json
import sys
import zipfile
from pathlib import Path

dist, extras = Path(sys.argv[1]).resolve(), [Path(p).resolve() for p in sys.argv[2:]]
versao = json.loads((dist / "runtime" / "manifesto.json").read_text(encoding="utf-8"))["launcher"]
versao += ".0" * (2 - versao.count("."))  # o arquivo leva sempre três números, como nas outras Releases: o RecompLauncher o acha pelo nome
saida = dist.parent / f"MaximoRex-{versao}-Windows-x64.zip"
gerado = [n for n in ("jogo", "dados", "recompdata", "Musica") if (dist / n).exists()]
if saida.exists() or not (dist / "recomplauncher.json").is_file() or gerado or not all(p.is_dir() for p in extras):
    sys.exit(f"Nada foi gravado: {saida.name} já existe, falta o recomplauncher.json ou uma pasta extra, ou a distribuição já foi usada {gerado}")
with zipfile.ZipFile(saida, "x", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for raiz, base in [(dist, dist.name), *((p, f"{dist.name}/{p.name}") for p in extras)]:
        for p in sorted(raiz.rglob("*")):
            if p.is_file():
                z.write(p, f"{base}/{p.relative_to(raiz).as_posix()}")
print(f"{saida} ({saida.stat().st_size / 2**20:.1f} MB)")
