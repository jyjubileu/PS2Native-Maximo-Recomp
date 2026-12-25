"""Caminhos do launcher. Na distribuição (pasta gerada pelo empacotar.py), tudo vem de dentro dela:
ferramentas portáteis, fonte do runtime (a base do manifesto), third_party, PNACH e entries.txt. Nada aponta para a bancada Fênix.
"""
from __future__ import annotations

import json
import os
from functools import lru_cache
from pathlib import Path

LAUNCHER_DIR = Path(__file__).resolve().parent.parent  # .../launcher
UI_DIR = LAUNCHER_DIR / "ui"

LAUNCHER_VERSAO = "0.9.0-plus-teste"
LAUNCHER_CANAL = "experimental"
EXECUTAVEL = "MaximoReX-Launcher.exe"  # janela que chama o backend; o --ipc troca para o MaximoReX-Native.exe

# ISO PAL SLES_517.59 (CRC 86E533E0), registrada em reference\expected.json da bancada.
ISO_SERIAL = "SLES_517.59"
ISO_SHA256 = "b1d242448aca6ff7306f14f9fc9de3ca867b5de94fd7120a06fed7070777dfd6"

_raiz = LAUNCHER_DIR.parent
DIST_DIR: Path | None = _raiz if (_raiz / "runtime" / "manifesto.json").is_file() else None

# Instalação portátil (REX-NATIVE-04, Etapa C): na distribuição do ReX Native, tudo o que a instalação e o launcher geram
# fica dentro da pasta do programa, separado dos arquivos da distribuição:
#     <pasta do exe>\jogo\    instalação do jogo (build\, saves\, logs\, descartadas\, instalacao.json)
#     <pasta do exe>\dados\   preferências, logs e cache de integridade do launcher
# A pasta vem da localização real deste arquivo (launcher\ ao lado do exe), não do diretório de trabalho.
# REX_PORTATIL=0 volta ao modo com pasta escolhida (testes do núcleo do instalador e a distribuição WebView2).
PORTATIL = (DIST_DIR is not None and (DIST_DIR / "MaximoReX-Native.exe").is_file()
            and os.environ.get("REX_PORTATIL", "1") != "0")
INSTALACAO_DIR: Path | None = DIST_DIR / "jogo" if PORTATIL else None
# Preferências e logs do launcher: na distribuição WebView2, fora da pasta do programa (que podia ser só leitura).
if PORTATIL:
    DATA_DIR = DIST_DIR / "dados"
elif DIST_DIR is not None and os.environ.get("LOCALAPPDATA"):
    DATA_DIR = Path(os.environ["LOCALAPPDATA"]) / "MaximoReX" / "Launcher"
else:
    DATA_DIR = LAUNCHER_DIR / "data"
DATA_DIR = Path(os.environ.get("REX_LAUNCHER_DATA", DATA_DIR))  # testes automatizados usam uma pasta própria
LOG_DIR = DATA_DIR / "logs"


@lru_cache(maxsize=1)
def manifesto() -> dict:
    if DIST_DIR is None:
        return {}
    return json.loads((DIST_DIR / "runtime" / "manifesto.json").read_text(encoding="utf-8"))


def recursos() -> dict | None:
    """Ferramentas e dados da distribuição; None fora dela (pasta de desenvolvimento)."""
    if DIST_DIR is None:
        return None
    f, r = DIST_DIR / "ferramentas", DIST_DIR / "runtime"
    return {
        "python": f / "python" / "python.exe",
        "clang": f / "llvm-mingw" / "bin" / "clang++.exe",
        "cmake": f / "cmake" / "bin" / "cmake.exe",
        "ninja": f / "ninja" / "ninja.exe",
        "path": [f / "llvm-mingw" / "bin", f / "cmake" / "bin", f / "ninja"],
        "fonte": r / "fonte",
        "build_maximo": r / "fonte" / "scripts" / "build_maximo.py",
        "seeds": [r / "seeds" / "maximo-pal-4x3", r / "seeds" / "maximo-pal-16x9"],
        "pnach": r / "patches" / "SLES-51759_86E533E0.pnach",
    }


def gravavel(pasta: Path) -> bool:
    """Grava e apaga um arquivo de verdade (os.access não enxerga as ACLs do Windows)."""
    try:
        pasta.mkdir(parents=True, exist_ok=True)
        teste = pasta / f".rex-escrita-{os.getpid()}.tmp"
        teste.write_bytes(b"ok")
        teste.unlink()
        return True
    except OSError:
        return False


def destino_padrao() -> str:
    if PORTATIL:
        return str(INSTALACAO_DIR)
    base = os.environ.get("USERPROFILE") or str(Path.home())
    return str(Path(base) / "Jogos" / "Maximo ReX")
