"""Estado consolidado para a interface: ISO conferida + instalação na pasta escolhida -> pronto para jogar?"""
from __future__ import annotations

import json
from pathlib import Path

from . import ambiente, instalador, iso, preferencias


def ler_runner(build_dir: Path) -> list[str] | None:
    try:
        cmd = json.loads((build_dir / "runner.json").read_text(encoding="utf-8"))
        return cmd if isinstance(cmd, list) and cmd else None
    except (OSError, ValueError):
        return None


def estado() -> dict:
    pref = preferencias.carregar()
    caminho_iso = pref.get("iso") or ""
    st_iso = iso.status(caminho_iso)
    inst = instalador.estado()

    pendencias = []
    if not inst["disponivel"]:
        pendencias.append(f"Abra o launcher pela distribuição ({ambiente.EXECUTAVEL} da pasta do programa).")
    if st_iso.get("estado") != "verificada":
        pendencias.append("Selecione e verifique a ISO PAL SLES_517.59.")
    if inst["situacao"] == "em_andamento":
        pendencias.append("Aguarde o fim da instalação.")
    elif inst["situacao"] != "instalada":
        pendencias.append("Instale o jogo (página Jogar)." if inst["situacao"] == "nao_instalado"
                          else "Conclua a instalação: retome ou repare na página Jogar.")
    return {"iso": {"caminho": caminho_iso, **st_iso}, "instalacao": inst, "pronto": not pendencias,
            "pendencias": pendencias}
