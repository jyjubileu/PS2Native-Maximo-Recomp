"""Leitura e escrita do rex-settings.ini do jogo, restrita às chaves e valores que o runtime aceita
(host/settings.cpp da Base 3). Só altera a linha da chave pedida; preserva o resto do arquivo.
"""
from __future__ import annotations

import re
import shutil
import threading
from pathlib import Path

from . import execucao, preferencias

# chave: (tipo, valores aceitos pelo runtime, editável pelo launcher)
ESQUEMA = {
    "aspect":          ("opcao", ["16:9", "4:3"], True),
    "fullscreen":      ("flag", ["on", "off"], True),
    "sync":            ("opcao", ["auto", "fifo", "immediate"], True),
    "language":        ("opcao", ["english", "french", "spanish", "german", "italian"], True),
    "renderer":        ("opcao", ["auto", "dx12", "vulkan", "cpu"], True),
    "anti_aliasing":   ("opcao", ["off", "fxaa", "smaa"], True),
    "cas":             ("flag", ["on", "off"], True),
    "sharp_reduction": ("flag", ["on", "off"], True),
    "fps":             ("flag", ["on", "off"], True),
    # visíveis, mas ajustados só pelo F1 do jogo nesta versão do launcher
    "scale":           ("numero", [], False),
    "cas_strength":    ("numero", [], False),
    "look":            ("numero", [], False),
    "sharp_2d":        ("numero", [], False),
    "area_reduction":  ("flag", ["on", "off"], False),
}

_TRAVA = threading.Lock()  # o IPC atende cada pedido numa thread: duas gravações nunca leem/escrevem ao mesmo tempo
_LINHA = re.compile(r"^\s*([A-Za-z0-9_.]+)\s*=\s*(.*?)\s*$")


def arquivo() -> Path:
    pasta = preferencias.pasta_saves()
    if pasta is None:
        raise RuntimeError("Escolha a pasta de instalação primeiro.")
    return pasta / "rex-settings.ini"


def ler() -> dict:
    pasta = preferencias.pasta_saves()
    p = pasta / "rex-settings.ini" if pasta else None
    valores, pad = {}, {}
    if p and p.is_file():
        for linha in p.read_text(encoding="utf-8", errors="replace").splitlines():
            m = _LINHA.match(linha)
            if not m:
                continue
            k, v = m.groups()
            (pad if k.startswith("pad.") else valores)[k.removeprefix("pad.") if k.startswith("pad.") else k] = v
    return {
        "arquivo": str(p) if p else "", "existe": bool(p and p.is_file()),
        "valores": valores, "controle": pad,
        "esquema": {k: {"tipo": t, "valores": vs, "editavel": e} for k, (t, vs, e) in ESQUEMA.items()},
    }


def gravar(chave: str, valor: str) -> dict:
    with _TRAVA:
        return _gravar(chave, valor)


def _gravar(chave: str, valor: str) -> dict:
    if chave not in ESQUEMA or not ESQUEMA[chave][2]:
        raise ValueError(f"A chave '{chave}' não é editável pelo launcher.")
    if valor not in ESQUEMA[chave][1]:
        raise ValueError(f"Valor '{valor}' não aceito para '{chave}'.")
    if execucao.jogo_aberto():
        raise RuntimeError("Feche o jogo antes de mudar as configurações (ele regrava o arquivo ao sair).")
    p = arquivo()
    if not p.parent.is_dir():  # saves\ é criada pela instalação
        raise RuntimeError(f"Pasta dos saves não encontrada: {p.parent}")
    linhas = p.read_text(encoding="utf-8", errors="replace").splitlines() if p.is_file() else ["# Maximo Rex Settings"]
    backup = p.with_name("rex-settings.ini.launcher-bak")
    if p.is_file() and not backup.exists():
        shutil.copy2(p, backup)  # cópia única do arquivo original, antes da primeira mudança
    nova = f"{chave} = {valor}"
    for i, linha in enumerate(linhas):
        m = _LINHA.match(linha)
        if m and m.group(1) == chave:
            linhas[i] = nova
            break
    else:
        # antes do bloco do controle, se houver; senão no fim
        pos = next((i for i, l in enumerate(linhas) if l.startswith("# Gamepad")), len(linhas))
        while pos > 0 and not linhas[pos - 1].strip():
            pos -= 1
        linhas.insert(pos, nova)
    tmp = p.with_suffix(".launcher-tmp")
    tmp.write_text("\n".join(linhas) + "\n", encoding="utf-8")
    tmp.replace(p)
    return ler()
