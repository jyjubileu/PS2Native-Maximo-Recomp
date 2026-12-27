"""Leitura e escrita do rex-settings.ini do jogo, restrita às chaves e valores que o runtime aceita
(host/settings.cpp). Só altera a linha da chave pedida; preserva o resto do arquivo.
"""
from __future__ import annotations

import re
import shutil
import threading
from pathlib import Path

from . import execucao, idioma, preferencias

_LIGA = ["on", "off"]
# chave: (tipo, valores aceitos pelo runtime, padrão do runtime quando a linha falta)
ESQUEMA = {
    "aspect":          ("opcao", ["16:9", "4:3"], "16:9"),
    "fmv_aspect":      ("opcao", ["stretch", "pillarbox", "zoom"], "pillarbox"),
    "ui_language":     ("opcao", ["pt-BR", "en", "es", "fr", "de", "it"], "pt-BR"),  # idioma do menu do jogo = o do launcher (F1IDIOMA-01)
    "menu_aspect":     ("opcao", ["stretch", "pillarbox", "art"], "stretch"),
    "hud_size":        ("opcao", [str(n) for n in range(50, 151, 5)], "100"),
    "camera_mode":     ("opcao", ["classic", "modern"], "classic"),
    "fullscreen":      ("flag", _LIGA, "off"),
    "texture_pack":    ("flag", _LIGA, "off"),
    "sync":            ("opcao", ["auto", "fifo", "immediate"], "auto"),
    "language":        ("opcao", ["english", "french", "spanish", "german", "italian", "portuguese"], "english"),
    "renderer":        ("opcao", ["auto", "dx12", "vulkan", "cpu"], "auto"),
    "scale":           ("opcao", ["1", "2", "3", "4"], "2"),
    "anisotropic":     ("opcao", ["1", "2", "4", "8", "16"], "1"),
    "anti_aliasing":   ("opcao", ["off", "fxaa", "smaa"], "off"),
    "cas":             ("flag", _LIGA, "off"),
    "cas_strength":    ("opcao", [str(n) for n in range(0, 101, 5)], "30"),
    "fps":             ("flag", _LIGA, "off"),
    "dyn_light":       ("flag", _LIGA, "off"),
    "bloom_strength":  ("opcao", [str(n) for n in range(0, 101, 5)], "60"),
    "color_grade_strength": ("opcao", [str(n) for n in range(0, 101, 5)], "60"),
    "fog":             ("opcao", [str(n) for n in range(0, 101, 5)], "50"),
    "particles":       ("opcao", [str(n) for n in range(0, 101, 5)], "50"),
    "effect_light":    ("opcao", [str(n) for n in range(0, 101, 5)], "100"),
    "depth_of_field":  ("opcao", [str(n) for n in range(0, 101, 5)], "0"),
    "bounce_light":    ("opcao", [str(n) for n in range(0, 101, 5)], "50"),
    "water_reflection": ("opcao", [str(n) for n in range(0, 101, 5)], "50"),
    "ao_mode":         ("opcao", ["off", "ssao", "gtao"], "off"),
    "ao_quality":      ("opcao", ["low", "medium", "high"], "medium"),
    "ao_intensity":    ("opcao", [str(n) for n in range(0, 101, 10)], "65"),
    "ao_radius":       ("opcao", [str(n) for n in range(25, 401, 25)], "100"),
    "ao_temporal":     ("flag", _LIGA, "off"),
    "ao_debug":        ("opcao", ["off", "depth", "ao"], "off"),
    "mouse_sensitivity": ("opcao", [str(n) for n in range(20, 301, 10)], "100"),
    "mouse_invert_x":  ("flag", _LIGA, "off"),
    "mouse_invert_y":  ("flag", _LIGA, "off"),
    "mouse_invert_first_x": ("flag", _LIGA, "off"),
    "mouse_invert_first_y": ("flag", _LIGA, "off"),
    "pad.deadzone":    ("opcao", [str(n) for n in range(0, 41, 5)], "0"),
    "pad.sensitivity": ("opcao", [str(n) for n in range(50, 151, 10)], "100"),
    "pad.weapon_switch": ("opcao", ["original", "radial", "dpad"], "original"),
    "pad.weapon_wheel": ("opcao", ["-1", "15", "16", "17", "18", "19", "20"], "-1"),  # só os botões que o mapa padrão deixa livres
    "pad.icons":       ("opcao", ["auto", "xbox", "playstation"], "auto"),
    "pad.rumble":      ("flag", _LIGA, "on"),
    "pad.invert_lx":   ("flag", _LIGA, "off"),
    "pad.invert_ly":   ("flag", _LIGA, "off"),
    "pad.invert_rx":   ("flag", _LIGA, "off"),
    "pad.invert_ry":   ("flag", _LIGA, "off"),
    "pad.invert_first_x": ("flag", _LIGA, "off"),
    "pad.invert_first_y": ("flag", _LIGA, "off"),
}
# botões físicos com o nome que o SDL2 dá a cada um, na ordem dos números dele (o 5, guide, abre o menu do jogo)
_SDL = ["a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder", "dpup", "dpdown",
        "dpleft", "dpright", "misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad", "lefttrigger", "righttrigger"]
BOTOES = {"cross": "a", "circle": "b", "square": "x", "triangle": "y", "l1": "leftshoulder", "r1": "rightshoulder", "l2": "lefttrigger",
          "r2": "righttrigger", "l3": "leftstick", "r3": "rightstick", "start": "start", "select": "back", "up": "dpup",
          "down": "dpdown", "left": "dpleft", "right": "dpright"}
ESQUEMA |= {f"pad.{k}": ("opcao", [b for b in _SDL if b != "guide"], v) for k, v in BOTOES.items()}
# teclas de fábrica (host/keymap.cpp, defaults()): scancodes do SDL; 1000-1004 botões do mouse, 1010 e 1011 a roda
# shortcut: um keys.ini editado à mão não aparece aqui, ler o arquivo se alguém usar os dois
TECLAS = {
    "dpad_up": [82], "dpad_down": [81], "dpad_left": [80], "dpad_right": [79], "left_up": [26], "left_down": [22], "left_left": [4],
    "left_right": [7], "right_up": [12], "right_down": [14], "right_left": [13], "right_right": [15], "cross": [44],
    "circle": [1001, 10], "square": [1000], "triangle": [1002], "l1": [21], "r1": [9], "l2": [20], "r2": [225, 1004], "l3": [27],
    "r3": [6], "start": [41], "select": [43]}
_NOVAS = {  # ações que não são um botão do PS2: cedem a tecla que o jogador já deu a um botão (keymap.cpp, yield_taken_keys())
    "walk": [224], "weapon_1": [30], "weapon_2": [31], "weapon_3": [32], "weapon_4": [33], "weapon_next": [1011], "weapon_previous": [1010],
    "interact": [8], "confirm": [8, 40, 88], "back": [41, 42], "skip": [41]}
TECLAS |= _NOVAS
# quando cada ação vale (keymap.cpp, where()): a mesma tecla serve a duas ações que nunca valem juntas (Esc: pausa, volta e pula cena)
_JOGANDO, _MENUS, _CENAS = 1, 2, 4
_MOMENTO = dict.fromkeys(TECLAS, _JOGANDO | _MENUS | _CENAS) | dict.fromkeys(_NOVAS, _JOGANDO) | {
    "cross": _JOGANDO, "circle": _JOGANDO, "square": _JOGANDO, "triangle": _JOGANDO, "start": _JOGANDO, "select": _JOGANDO | _MENUS,
    "confirm": _MENUS, "back": _MENUS, "skip": _CENAS}
_RESERVADAS = {58, 62, 65, 66, 68}  # as teclas F que o jogo não aceita remapear (keymap.cpp, is_reserved())
_ILUMINACAO = ("dyn_light", "bloom", "color_grade", "fog", "particles", "effect_light", "depth_of_field", "bounce_light", "water_reflection", "ao_")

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
    if valores.get("scale") == "0":
        del valores["scale"]  # "automático" do runtime = o padrão
    return {
        "arquivo": str(p) if p else "", "existe": existe, "legivel": legivel, "aviso": aviso,
        "sem_jogo": not (pasta and pasta.is_dir()),  # a instalação cria a pasta dos saves no começo
        "valores": valores, "controle": pad, "teclas": _teclas(valores),
        "esquema": {k: {"tipo": t, "valores": vs, "padrao": d} for k, (t, vs, d) in ESQUEMA.items()},
    }


def _teclas(valores: dict) -> dict:
    """As teclas em uso: a linha key.<ação> do arquivo ou, sem ela, as de fábrica."""
    teclas = {a: [int(n) for n in re.findall(r"\d+", valores[f"key.{a}"].split("#")[0])] if f"key.{a}" in valores else fabrica
              for a, fabrica in TECLAS.items()}
    for a in _NOVAS:
        teclas[a] = [n for n in teclas[a] if not any(n in ts and _MOMENTO[a] & _MOMENTO[b] for b, ts in teclas.items() if b not in _NOVAS)]
    return teclas


def gravar(chave: str, valor: str) -> dict:
    with _TRAVA:
        return _gravar(chave, valor)


def _gravar(chave: str, valor: str) -> dict:
    if chave == "restaurar":
        valido = valor in ("tudo", "controle", "teclado", "iluminacao")
    elif chave.startswith("key."):
        n = int(valor) if valor.isdecimal() else 0
        if n in _RESERVADAS:
            raise ValueError(idioma.t("cfg.tecla_reservada"))
        valido = chave[4:] in TECLAS and (0 < n < 232 or 1000 <= n <= 1004 or n in (1010, 1011))
    elif chave not in ESQUEMA:
        raise ValueError(idioma.t("cfg.nao_editavel", chave=chave))
    else:
        valido = valor in ESQUEMA[chave][1]
    if not valido:
        raise ValueError(idioma.t("cfg.valor_invalido", valor=valor, chave=chave))
    if (chave, valor) == ("language", "portuguese"):
        from . import traducao  # import tardio: a tradução importa este módulo
        if traducao.estado().get("lingua") != "portuguese":
            raise ValueError(idioma.t("trad.sem_portugues"))
    if execucao.jogo_aberto():
        raise RuntimeError(idioma.t("cfg.feche_jogo"))
    p = arquivo()
    if not p.parent.is_dir():  # saves\ é criada pela instalação
        raise RuntimeError(idioma.t("cfg.instale_primeiro"))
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
    for k, v in _mudancas(chave, valor, ler()).items():
        onde = [i for i, linha in enumerate(linhas) if (m := _LINHA.match(linha)) and m.group(1) == k]
        if v is None:
            for i in reversed(onde):
                del linhas[i]
        elif onde:
            linhas[onde[-1]] = f"{k} = {v}{fim}"  # numa chave repetida vale a última linha, para o jogo e para ler()
        else:
            # antes do bloco do controle, se houver; as do controle no fim
            pos = len(linhas) if k.startswith("pad.") else next((i for i, l in enumerate(linhas) if l.startswith("# Gamepad")), len(linhas))
            while pos > 0 and not linhas[pos - 1].strip():
                pos -= 1
            linhas.insert(pos, f"{k} = {v}{fim}")
    tmp = p.with_suffix(".launcher-tmp")
    tmp.write_bytes("".join(linhas).encode("utf-8", errors="surrogateescape"))
    tmp.replace(p)
    return ler()


def _mudancas(chave: str, valor: str, atual: dict) -> dict:
    """As linhas que a escolha muda (None apaga a linha: volta o padrão do runtime), com as mesmas trocas do menu do jogo."""
    if chave == "restaurar":
        presentes = [*atual["valores"], *(f"pad.{k}" for k in atual["controle"])]
        teclado = [k for k in presentes if k.startswith(("key.", "mouse_"))]
        controle = [k for k in presentes if k.startswith("pad.")]
        luz = [k for k in presentes if k.startswith(_ILUMINACAO)]
        if valor == "controle":
            return dict.fromkeys(controle)
        if valor == "iluminacao":
            return dict.fromkeys(luz)
        if valor == "teclado":
            return dict.fromkeys(teclado) | {"default_keys": "on"}
        opcoes = [k for k in presentes if k in ESQUEMA and k not in ("ui_language", "language")]
        return dict.fromkeys([*opcoes, *teclado, *controle, *luz]) | {"default_keys": "on"}
    if chave.startswith("key."):
        acao, n, teclas = chave[4:], int(valor), atual["teclas"]
        mudou = {chave: valor}
        saem = [t for t in teclas[acao] if t != n]
        for outra, ts in teclas.items():
            if outra != acao and n in ts and _MOMENTO[outra] & _MOMENTO[acao]:  # quem tinha a tecla fica com as que esta ação usava
                resto = [t for t in ts if t != n]
                mudou[f"key.{outra}"] = ", ".join(str(t) for t in [*resto, *(t for t in saem if t not in resto)])
        return mudou
    botao = chave.removeprefix("pad.")
    if botao in BOTOES or botao == "weapon_wheel":
        mapa = {k: atual["controle"].get(k, v) for k, v in BOTOES.items()}
        roda = valor if botao == "weapon_wheel" else atual["controle"].get("weapon_wheel", "-1")
        mudou = {}
        if len(set(mapa.values())) < len(mapa):  # o jogo também volta ao mapa padrão quando há botões repetidos
            mapa = dict(BOTOES)
            mudou = {f"pad.{k}": v for k, v in mapa.items()}
        mudou[chave] = valor
        if botao in BOTOES:
            for outro, b in mapa.items():
                if outro != botao and b == valor:
                    mudou[f"pad.{outro}"] = mapa[outro] = mapa[botao]
            mapa[botao] = valor
        if roda.isdecimal() and int(roda) < len(_SDL) and _SDL[int(roda)] in mapa.values():
            raise ValueError(idioma.t("cfg.botao_roda"))
        return mudou
    return {chave: valor}
