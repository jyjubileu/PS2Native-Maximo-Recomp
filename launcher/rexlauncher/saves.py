"""Saves: Memory Card e rex-settings.ini ficam em <instalação>\\saves (o instalador nunca apaga essa pasta).
Backup/restauração: não implementados."""
from __future__ import annotations

import os
import time

from . import preferencias


def estado() -> dict:
    pasta = preferencias.pasta_saves()
    if pasta is None:
        return {"pasta": "", "pasta_existe": False, "cartao": "", "cartao_existe": False, "backup_disponivel": False}
    cartao = pasta / "maximo.ps2"
    info = {"pasta": str(pasta), "pasta_existe": pasta.is_dir(), "cartao": str(cartao),
            "cartao_existe": cartao.is_file(), "backup_disponivel": False}
    if cartao.is_file():
        st = cartao.stat()
        info["tamanho"] = st.st_size
        info["modificado"] = time.strftime("%d/%m/%Y %H:%M", time.localtime(st.st_mtime))
    return info


def abrir_pasta() -> None:
    pasta = preferencias.pasta_saves()
    if pasta is None or not pasta.is_dir():
        raise RuntimeError("A pasta dos saves ainda não existe: instale o jogo primeiro.")
    os.startfile(pasta)  # noqa: S606 - abre no Explorer
