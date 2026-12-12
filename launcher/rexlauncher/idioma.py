"""Idioma do launcher (REX-NATIVE-13), separado do idioma do jogo (o `language` do rex-settings.ini).

Os catálogos são os mesmos da interface: ui-rml/idiomas/<código>.json (objeto plano chave -> texto, variáveis {nome}). O pt-BR é a fonte
e o fallback (chave ausente -> pt-BR -> a própria chave). O idioma ativo é a escolha gravada em launcher-settings.json ("idioma") ou,
sem ela, o idioma do Windows quando for um dos seis (qualquer outro: inglês). As linhas do log técnico não passam por aqui.
"""
from __future__ import annotations

import json
from functools import lru_cache

from . import ambiente, preferencias

IDIOMAS = ("pt-BR", "en", "es", "fr", "de", "it")
_LANGID = {0x16: "pt-BR", 0x09: "en", 0x0A: "es", 0x0C: "fr", 0x07: "de", 0x10: "it"}  # idioma primário do LANGID do Windows
_cache = {"chave": None, "valor": "en"}  # a preferência só é relida quando o arquivo muda (o estado é pedido a cada 1,5 s)


@lru_cache(maxsize=None)
def catalogo(codigo: str) -> dict:
    try:
        dados = json.loads((ambiente.LAUNCHER_DIR / "ui-rml" / "idiomas" / f"{codigo}.json").read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return {}
    return dados if isinstance(dados, dict) else {}


def do_windows() -> str:
    try:
        import ctypes
        return _LANGID.get(ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF, "en")
    except (AttributeError, OSError):  # fora do Windows
        return "en"


def atual() -> str:
    arq = preferencias.arquivo()
    try:
        chave = (str(arq), arq.stat().st_mtime_ns)
    except OSError:
        chave = None
    if chave is None or chave != _cache["chave"]:
        escolhido = preferencias.carregar().get("idioma")
        _cache.update(chave=chave, valor=escolhido if escolhido in IDIOMAS else do_windows())
    return _cache["valor"]


def definir(codigo: str) -> str:
    if codigo not in IDIOMAS:
        raise ValueError(t("idioma.invalido"))
    preferencias.atualizar(idioma=codigo)
    _cache["chave"] = None
    return codigo


def t(chave: str, **vars) -> str:
    texto = catalogo(atual()).get(chave) or catalogo("pt-BR").get(chave) or chave
    return texto.format(**vars) if vars else texto
