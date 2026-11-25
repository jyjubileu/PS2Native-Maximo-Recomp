"""Preferências do launcher (arquivo próprio, separado do rex-settings.ini do jogo)."""
from __future__ import annotations

import json
import threading

from . import ambiente

ARQUIVO = ambiente.DATA_DIR / "launcher-settings.json"
_lock = threading.Lock()

PADRAO = {
    "versao_arquivo": 1,
    "idioma_launcher": "pt-BR",
    "iso": "",
    "iso_verificacao": None,   # {caminho, tamanho, mtime, estado, sha256, serial, volume}
    "build_dir": "",
    "saves_dir": "",
}


def carregar() -> dict:
    with _lock:
        dados = dict(PADRAO)
        if ARQUIVO.is_file():
            try:
                dados.update(json.loads(ARQUIVO.read_text(encoding="utf-8")))
            except (OSError, ValueError):
                pass  # arquivo corrompido: volta ao padrão sem apagar o original
        pad = ambiente.padroes()
        for chave in ("build_dir", "saves_dir"):
            if not dados.get(chave):
                dados[chave] = pad[chave]
        return dados


def salvar(dados: dict) -> None:
    with _lock:
        ambiente.DATA_DIR.mkdir(parents=True, exist_ok=True)
        tmp = ARQUIVO.with_suffix(".tmp")
        tmp.write_text(json.dumps(dados, ensure_ascii=False, indent=2), encoding="utf-8")
        tmp.replace(ARQUIVO)


def atualizar(**campos) -> dict:
    dados = carregar()
    dados.update(campos)
    salvar(dados)
    return dados
