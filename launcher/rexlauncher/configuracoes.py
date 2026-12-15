"""Leitura e escrita do rex-settings.ini do jogo, restrita às chaves e valores que o runtime aceita
(host/settings.cpp da Base 3). Só altera a linha da chave pedida; preserva o resto do arquivo.
"""
from __future__ import annotations

import re
import shutil
import threading
from pathlib import Path

from . import execucao, idioma, preferencias

# chave: (tipo, valores aceitos pelo runtime, editável pelo launcher)
ESQUEMA = {
    "aspect":          ("opcao", ["16:9", "4:3"], True),
    "fmv_aspect":      ("opcao", ["stretch", "pillarbox", "zoom"], True),
    "ui_language":     ("opcao", ["pt-BR", "en", "es", "fr", "de", "it"], True),  # idioma do F1 = o do launcher (F1IDIOMA-01)
    "menu_aspect":     ("opcao", ["stretch", "pillarbox", "art"], True),
    "camera_mode":     ("opcao", ["classic", "modern"], True),
    "fullscreen":      ("flag", ["on", "off"], True),
    "texture_pack":    ("flag", ["on", "off"], True),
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
        raise RuntimeError(idioma.t("cfg.sem_pasta"))
    return pasta / "rex-settings.ini"


def _ler_bytes(p: Path) -> bytes | None:
    """O conteúdo do arquivo, ou None se ele não existe. Um arquivo que existe mas não pode ser lido (ACL que nega a leitura,
    bloqueio) levanta OSError: nunca é tratado como ausente, para que nada o recrie por cima (REX-NATIVE-05)."""
    try:
        with open(p, "rb") as f:
            return f.read()
    except FileNotFoundError:
        return None


def _texto(dados: bytes) -> str:
    # surrogateescape: bytes que não são UTF-8 voltam idênticos na gravação
    return dados.decode("utf-8", errors="surrogateescape")


def ler() -> dict:
    pasta = preferencias.pasta_saves()
    p = pasta / "rex-settings.ini" if pasta else None
    valores, pad = {}, {}
    existe, legivel, aviso = False, True, ""
    if p:
        try:
            dados = _ler_bytes(p)
        except OSError as e:
            # o estado continua respondendo, sem as configurações (antes o /api/estado inteiro falhava)
            existe, legivel, dados = True, False, None
            # sem ponto final: a interface continua com ". Com o jogo aberto…"; mensagem própria em vez da do sistema (em inglês)
            motivo = idioma.t("cfg.acesso_negado") if isinstance(e, PermissionError) else (e.strerror or str(e))
            aviso = idioma.t("cfg.aviso_leitura", arquivo=p.name, motivo=motivo)
        if dados is not None:
            existe = True
            for linha in dados.decode("utf-8", errors="replace").splitlines():  # só exibição; a gravação usa _texto
                m = _LINHA.match(linha)
                if not m:
                    continue
                k, v = m.groups()
                (pad if k.startswith("pad.") else valores)[k.removeprefix("pad.") if k.startswith("pad.") else k] = v
    return {
        "arquivo": str(p) if p else "", "existe": existe, "legivel": legivel, "aviso": aviso,
        "valores": valores, "controle": pad,
        "esquema": {k: {"tipo": t, "valores": vs, "editavel": e} for k, (t, vs, e) in ESQUEMA.items()},
    }


def gravar(chave: str, valor: str) -> dict:
    with _TRAVA:
        return _gravar(chave, valor)


def _gravar(chave: str, valor: str) -> dict:
    if chave not in ESQUEMA or not ESQUEMA[chave][2]:
        raise ValueError(idioma.t("cfg.nao_editavel", chave=chave))
    if valor not in ESQUEMA[chave][1]:
        raise ValueError(idioma.t("cfg.valor_invalido", valor=valor, chave=chave))
    if execucao.jogo_aberto():
        raise RuntimeError(idioma.t("cfg.feche_jogo"))
    p = arquivo()
    if not p.parent.is_dir():  # saves\ é criada pela instalação
        raise RuntimeError(idioma.t("cfg.pasta_nao_encontrada", pasta=p.parent))
    try:
        dados = _ler_bytes(p)
    except OSError as e:
        raise RuntimeError(idioma.t("cfg.sem_permissao", arquivo=p, motivo=e.strerror or e)) from e
    # linhas com o próprio fim de linha (LF do jogo ou CRLF de um arquivo editado à mão): só a linha da chave muda; as demais,
    # inclusive ao_* e chaves desconhecidas, voltam byte a byte
    linhas = _texto(dados).splitlines(keepends=True) if dados is not None else ["# Maximo Rex Settings\n"]
    fim = next((l[len(l.rstrip("\r\n")):] for l in linhas if l.endswith("\n")), "\n")
    if linhas and not linhas[-1].endswith("\n"):
        linhas[-1] += fim
    backup = p.with_name("rex-settings.ini.launcher-bak")
    if dados is not None and not backup.exists():
        shutil.copy2(p, backup)  # cópia única do arquivo original, antes da primeira mudança
    nova = f"{chave} = {valor}{fim}"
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
    tmp.write_bytes("".join(linhas).encode("utf-8", errors="surrogateescape"))
    tmp.replace(p)
    return ler()
