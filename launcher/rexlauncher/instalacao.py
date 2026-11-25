"""Estado da instalação: build nativa presente? ISO conferida? Pronto para jogar?

A instalação a partir da ISO (gerar a build) ainda NÃO existe no launcher: hoje a build é gerada pelo
fenix\\build.ps1 da base Fênix. Este módulo só detecta e relata o que existe.
"""
from __future__ import annotations

import json
from pathlib import Path

from . import ambiente, iso, preferencias


def ler_runner(build_dir: str) -> list[str] | None:
    p = Path(build_dir) / "runner.json"
    try:
        cmd = json.loads(p.read_text(encoding="utf-8"))
        return cmd if isinstance(cmd, list) and cmd else None
    except (OSError, ValueError):
        return None


def disco_do_runner(cmd: list[str] | None) -> str | None:
    if not cmd:
        return None
    for i, a in enumerate(cmd[:-1]):
        if a == "--disc":
            return cmd[i + 1]
    return None


def estado() -> dict:
    pref = preferencias.carregar()
    build_dir = pref["build_dir"]
    nome = Path(build_dir).name if build_dir else ""
    cmd = ler_runner(build_dir) if build_dir else None
    exe_ok = bool(cmd) and Path(cmd[0]).is_file()

    caminho_iso = pref.get("iso") or ""
    sugerida = "" if caminho_iso else iso.sugestao(disco_do_runner(cmd))
    st_iso = iso.status(caminho_iso)

    pendencias = []
    if not exe_ok:
        pendencias.append("Build nativa não encontrada em " + (build_dir or "(caminho não configurado)") + ".")
    if st_iso.get("estado") != "verificada":
        pendencias.append("Selecione e verifique a ISO PAL SLES_517.59.")

    return {
        "build": {"dir": build_dir, "nome": nome, "presente": exe_ok,
                  **ambiente.BUILDS_CONHECIDAS.get(nome, {})},
        "iso": {"caminho": caminho_iso, "sugerida": sugerida, **st_iso},
        "pronto": not pendencias,
        "pendencias": pendencias,
        "instalador_disponivel": False,  # gerar build a partir da ISO: não implementado
    }
