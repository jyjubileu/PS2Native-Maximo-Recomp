"""Localização da raiz Fênix e caminhos padrão. Nada aqui altera arquivos do runtime."""
from __future__ import annotations

import os
from pathlib import Path

LAUNCHER_DIR = Path(__file__).resolve().parent.parent  # .../launcher
UI_DIR = LAUNCHER_DIR / "ui"
DATA_DIR = LAUNCHER_DIR / "data"          # fora do Git: preferências, logs, perfil do Edge
LOG_DIR = DATA_DIR / "logs"

LAUNCHER_VERSAO = "0.1.0"
LAUNCHER_CANAL = "protótipo"

# Build oficial atual (Base 3). Mudar aqui quando a base oficial mudar.
BUILD_PADRAO = "rex-i3"
BUILDS_CONHECIDAS = {
    "rex-i3": {"base": "maximo-rex-base-3", "commit": "0ce1d87", "data": "25/11/2026"},
    "rex-h6": {"base": "maximo-rex-base-2", "commit": "ab461ca", "data": ""},
}

# ISO PAL SLES_517.59 (CRC 86E533E0), registrada em reference\expected.json.
ISO_SERIAL = "SLES_517.59"
ISO_SHA256 = "b1d242448aca6ff7306f14f9fc9de3ca867b5de94fd7120a06fed7070777dfd6"


def raiz_fenix() -> Path | None:
    env = os.environ.get("FENIX_ROOT")
    if env and (Path(env) / "fenix" / "env.ps1").is_file():
        return Path(env)
    for p in LAUNCHER_DIR.parents:
        if (p / "fenix" / "env.ps1").is_file():
            return p
    return None


def padroes() -> dict:
    """Caminhos padrão derivados da raiz Fênix (podem ser trocados nas preferências)."""
    raiz = raiz_fenix()
    if raiz is None:
        return {"raiz": "", "build_dir": "", "saves_dir": "", "iso": "", "clang": ""}
    return {
        "raiz": str(raiz),
        "build_dir": str(raiz / "worktrees" / "rex-integrado" / "build" / BUILD_PADRAO),
        "saves_dir": str(raiz / "saves" / "unificado"),
        "iso": "",  # o usuário escolhe; a sugestão vem do runner.json (ver instalacao.py)
        "clang": str(raiz / "toolchain" / "llvm-mingw" / "bin" / "clang++.exe"),
    }
