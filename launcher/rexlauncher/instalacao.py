"""Estado consolidado para a interface: ISO conferida + instalação na pasta escolhida -> pronto para jogar?"""
from __future__ import annotations

import json
from pathlib import Path

from . import ambiente, idioma, instalador, iso, preferencias


def ler_runner(build_dir: Path) -> list[str] | None:
    """O runner.json do build_maximo.py grava caminhos absolutos. Os que apontam para a build de origem são reancorados na
    pasta build atual: a instalação pode ser movida ou copiada (outra pasta ou unidade) sem recompilar."""
    try:
        cmd = json.loads((build_dir / "runner.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if not isinstance(cmd, list) or not cmd:
        return None
    origem = str(Path(cmd[0]).parent.parent)  # <build>\native\ps2run.exe
    atual = str(build_dir)
    if origem.lower() != atual.lower():
        cmd = [atual + c[len(origem):] if isinstance(c, str) and c.lower().startswith(origem.lower() + "\\") else c for c in cmd]
    return cmd


def estado() -> dict:
    pref = preferencias.carregar()
    caminho_iso = pref.get("iso") or ""
    st_iso = iso.status(caminho_iso)
    inst = instalador.estado()

    pendencias = []
    if inst.get("portatil") and not inst.get("gravavel", True):
        pendencias.append(idioma.t("inst.sem_gravacao"))
    if not inst["disponivel"]:
        pendencias.append(idioma.t("inst.pend_abra", exe=ambiente.EXECUTAVEL))
    if st_iso.get("estado") != "verificada":
        pendencias.append(idioma.t("inst.pend_iso"))
    if inst["situacao"] == "em_andamento":
        pendencias.append(idioma.t("inst.aguarde"))
    elif inst["situacao"] != "instalada":
        pendencias.append(idioma.t("inst.pend_instale" if inst["situacao"] == "nao_instalado" else "inst.pend_conclua"))
    elif inst.get("desatualizada"):
        pendencias.append(idioma.t("inst.pend_atualize", base=inst.get("base") or "?"))
    return {"iso": {"caminho": caminho_iso, **st_iso}, "instalacao": inst, "pronto": not pendencias,
            "pendencias": pendencias}
