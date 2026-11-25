"""Saves: só informa o Memory Card em uso e abre a pasta. Backup/restauração: não implementados."""
from __future__ import annotations

import os
import time
from pathlib import Path

from . import preferencias


def estado() -> dict:
    pasta = Path(preferencias.carregar()["saves_dir"])
    cartao = pasta / "maximo.ps2"
    info = {"pasta": str(pasta), "pasta_existe": pasta.is_dir(), "cartao": str(cartao),
            "cartao_existe": cartao.is_file(), "backup_disponivel": False}
    if cartao.is_file():
        st = cartao.stat()
        info["tamanho"] = st.st_size
        info["modificado"] = time.strftime("%d/%m/%Y %H:%M", time.localtime(st.st_mtime))
    return info


def abrir_pasta() -> None:
    pasta = Path(preferencias.carregar()["saves_dir"])
    if not pasta.is_dir():
        raise RuntimeError(f"Pasta não encontrada: {pasta}")
    os.startfile(pasta)  # noqa: S606 - abre no Explorer
