"""Preferências do launcher (arquivo próprio, separado do rex-settings.ini do jogo)."""
from __future__ import annotations

import json
import threading
from pathlib import Path

from . import ambiente

_lock = threading.Lock()

PADRAO = {
    "versao_arquivo": 2,
    "iso": "",
    "iso_verificacao": None,   # {caminho, tamanho, mtime, estado, sha256, serial, volume}
    "destino": "",             # pasta de instalação escolhida
}


def arquivo() -> Path:
    return ambiente.DATA_DIR / "launcher-settings.json"


def carregar() -> dict:
    with _lock:
        dados = dict(PADRAO)
        if arquivo().is_file():
            try:
                dados.update(json.loads(arquivo().read_text(encoding="utf-8")))
            except (OSError, ValueError):
                pass  # arquivo corrompido: volta ao padrão sem apagar o original
        return dados


def salvar(dados: dict) -> None:
    with _lock:
        ambiente.DATA_DIR.mkdir(parents=True, exist_ok=True)
        tmp = arquivo().with_suffix(".tmp")
        tmp.write_text(json.dumps(dados, ensure_ascii=False, indent=2), encoding="utf-8")
        tmp.replace(arquivo())


def atualizar(**campos) -> dict:
    dados = carregar()
    dados.update(campos)
    salvar(dados)
    return dados


def destino() -> Path | None:
    d = carregar().get("destino")
    return Path(d) if d else None


def pasta_saves() -> Path | None:
    d = destino()
    return d / "saves" if d else None
