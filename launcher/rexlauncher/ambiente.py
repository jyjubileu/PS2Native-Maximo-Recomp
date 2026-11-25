"""Caminhos do launcher. Na distribuição (pasta gerada pelo empacotar.py), tudo vem de dentro dela:
ferramentas portáteis, fonte da Base 3, third_party, PNACH e entries.txt. Nada aponta para a bancada Fênix.
"""
from __future__ import annotations

import json
import os
from functools import lru_cache
from pathlib import Path

LAUNCHER_DIR = Path(__file__).resolve().parent.parent  # .../launcher
UI_DIR = LAUNCHER_DIR / "ui"

LAUNCHER_VERSAO = "0.3.2"
LAUNCHER_CANAL = "experimental"
EXECUTAVEL = "MaximoReX-Launcher.exe"  # janela que chama o backend; o --ipc troca para o MaximoReX-Native.exe

# ISO PAL SLES_517.59 (CRC 86E533E0), registrada em reference\expected.json da bancada.
ISO_SERIAL = "SLES_517.59"
ISO_SHA256 = "b1d242448aca6ff7306f14f9fc9de3ca867b5de94fd7120a06fed7070777dfd6"

_raiz = LAUNCHER_DIR.parent
DIST_DIR: Path | None = _raiz if (_raiz / "runtime" / "manifesto.json").is_file() else None

# Preferências e logs do launcher: fora da pasta do programa na distribuição (que pode ser só leitura).
if DIST_DIR is not None and os.environ.get("LOCALAPPDATA"):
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


def destino_padrao() -> str:
    base = os.environ.get("USERPROFILE") or str(Path.home())
    return str(Path(base) / "Jogos" / "Maximo ReX")
