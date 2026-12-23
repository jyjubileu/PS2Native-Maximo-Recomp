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
    "musica": True,            # músicas da pasta Musica, tocadas pela janela
}


def arquivo() -> Path:
    return ambiente.DATA_DIR / "launcher-settings.json"


# Instalação portátil: a ISO dentro da pasta do programa fica gravada relativa a ela (a pasta pode ser movida).
def _absoluto(c: str) -> str:
    if c and ambiente.PORTATIL and not Path(c).is_absolute():
        return str(ambiente.DIST_DIR / c)
    return c


def _relativo(c: str) -> str:
    if c and ambiente.PORTATIL:
        try:
            return str(Path(c).resolve().relative_to(ambiente.DIST_DIR.resolve()))
        except (ValueError, OSError):
            pass
    return c


def carregar() -> dict:
    with _lock:
        dados = dict(PADRAO)
        if arquivo().is_file():
            try:
                dados.update(json.loads(arquivo().read_text(encoding="utf-8")))
            except (OSError, ValueError):
                pass  # arquivo corrompido: volta ao padrão sem apagar o original
        dados["iso"] = _absoluto(dados.get("iso") or "")
        if isinstance(dados.get("iso_verificacao"), dict):
            dados["iso_verificacao"] = {**dados["iso_verificacao"], "caminho": _absoluto(dados["iso_verificacao"].get("caminho", ""))}
        return dados


def salvar(dados: dict) -> None:
    with _lock:
        ambiente.DATA_DIR.mkdir(parents=True, exist_ok=True)
        tmp = arquivo().with_suffix(".tmp")
        dados = {**dados, "iso": _relativo(dados.get("iso") or "")}
        if isinstance(dados.get("iso_verificacao"), dict):
            dados["iso_verificacao"] = {**dados["iso_verificacao"], "caminho": _relativo(dados["iso_verificacao"].get("caminho", ""))}
        tmp.write_text(json.dumps(dados, ensure_ascii=False, indent=2), encoding="utf-8")
        tmp.replace(arquivo())


def atualizar(**campos) -> dict:
    dados = carregar()
    dados.update(campos)
    salvar(dados)
    return dados


def destino() -> Path | None:
    if ambiente.PORTATIL:  # instalação portátil: sempre a pasta jogo\ ao lado do exe (sem escolha)
        return ambiente.INSTALACAO_DIR
    d = carregar().get("destino")
    return Path(d) if d else None


def pasta_saves() -> Path | None:
    d = destino()
    return d / "saves" if d else None
