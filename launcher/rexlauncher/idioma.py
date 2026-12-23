"""Idioma do launcher (REX-NATIVE-13), separado do idioma do jogo (o `language` do rex-settings.ini).

Os catálogos são os mesmos da interface: ui-rml/idiomas/<código>.json (objeto plano chave -> texto, variáveis {nome}). O pt-BR é a fonte
e o fallback (chave ausente -> pt-BR -> a própria chave). O idioma ativo é a escolha gravada em launcher-settings.json ("idioma") ou,
sem ela, o idioma do Windows quando for um dos seis (qualquer outro: inglês). As linhas do log técnico não passam por aqui.
F1IDIOMA-01: o menu F1 do jogo usa o mesmo idioma, pela chave ui_language do rex-settings.ini. Ela vale para os dois: a última
escolha, no launcher ou no F1, fica no ini, e o launcher a adota.
"""
from __future__ import annotations

import json
from functools import lru_cache

from . import ambiente, preferencias

IDIOMAS = ("pt-BR", "en", "es", "fr", "de", "it")
_LANGID = {0x16: "pt-BR", 0x09: "en", 0x0A: "es", 0x0C: "fr", 0x07: "de", 0x10: "it"}  # idioma primário do LANGID do Windows
_cache = {"chave": None, "valor": "en"}
_ini = {"chave": None, "valor": None}  # ui_language do rex-settings.ini, relido só quando o arquivo muda  # a preferência só é relida quando o arquivo muda (o estado é pedido a cada 1,5 s)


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


def do_ini() -> str | None:
    """O ui_language do rex-settings.ini da instalação (escolhido no F1 ou gravado pelo launcher), ou None."""
    pasta = preferencias.pasta_saves()
    p = pasta / "rex-settings.ini" if pasta else None
    try:
        chave = (str(p), p.stat().st_mtime_ns) if p else None
    except OSError:
        chave = None
    if chave != _ini["chave"]:
        valor = None
        if chave:
            try:
                for linha in p.read_text(encoding="utf-8", errors="replace").splitlines():
                    k, _, v = linha.partition("=")
                    if k.strip() == "ui_language":
                        valor = v.strip()
            except OSError:
                pass
        _ini.update(chave=chave, valor=valor if valor in IDIOMAS else None)
    return _ini["valor"]


def atual() -> str:
    if (ini := do_ini()) is not None:
        return ini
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
    sincronizar(codigo)
    return codigo


def sincronizar(codigo: str | None = None) -> None:
    """Grava o idioma no ui_language do rex-settings.ini, para o F1 do jogo. Sem instalação ou com o jogo aberto, não faz nada."""
    codigo = codigo or atual()
    if do_ini() == codigo:
        return
    from . import configuracoes  # configuracoes importa este módulo
    try:
        configuracoes.gravar("ui_language", codigo)
    except (OSError, RuntimeError, ValueError):
        pass
    _ini["chave"] = None


def t(chave: str, /, **vars) -> str:
    texto = catalogo(atual()).get(chave) or catalogo("pt-BR").get(chave) or chave
    return texto.format(**vars) if vars else texto
