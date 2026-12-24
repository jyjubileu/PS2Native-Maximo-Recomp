"""Tradução do jogo em .xdelta (o jogador baixa do site dos tradutores): aplica numa cópia da ISO, em <instalação>\\traducao.
A ISO do jogador e a build não mudam: só os textos e as telas vêm da cópia. Uma tradução que troque o código do jogo é recusada,
porque o código da build foi compilado do disco original.
O português é um idioma a mais: a tradução ocupa a vaga de outra língua no disco dela, e essa língua continua no disco do jogador.
"""
from __future__ import annotations

import json
import logging
import shutil
import struct
import threading
from pathlib import Path

from . import ambiente, configuracoes, execucao, idioma, iso, preferencias, xdelta

log = logging.getLogger("rex.traducao")
FIM_DO_CODIGO = 0x239800  # SLES_517.59: a última função acaba em 0x239780 e as tabelas de texto começam em 0x23BDB0
_TEXTOS = {"english": 0x23BDB0, "french": 0x2400C0, "german": 0x244410, "spanish": 0x248740, "italian": 0x24CA40}
_LINHAS = 1389
_trava = threading.Lock()


def _pasta() -> Path | None:
    d = preferencias.destino()
    return d / "traducao" if d else None


def estado() -> dict:
    p = _pasta()
    try:
        info = json.loads((p / "traducao.json").read_text(encoding="utf-8"))
        pronta = (p / "disco.iso").stat().st_size == info["tamanho"] and (p / ambiente.ISO_SERIAL).is_file()
        return {"nome": info["nome"], "lingua": info["lingua"], "vaga": info["vaga"]} if pronta else {"nome": ""}
    except (OSError, ValueError, KeyError, TypeError):
        return {"nome": ""}


def comando(cmd: list[str], env: dict) -> list[str]:
    """O comando do jogo com o disco e o executável traduzidos, quando o idioma escolhido é o da tradução instalada."""
    e, escolhido = estado(), configuracoes.ler()["valores"].get("language", "english")
    usa = e["nome"] and e["lingua"] in ("", escolhido)  # "": só telas ou sons, vale para todos os idiomas
    if escolhido == "portuguese":
        env["PS2_MAXIMO_LANGUAGE"] = e["vaga"] if usa and e["vaga"] else "english"  # sem a tradução, inglês
    if not usa:
        return cmd
    p, cmd = _pasta(), list(cmd)
    cmd[1] = str(p / ambiente.ISO_SERIAL)
    cmd[cmd.index("--disc") + 1] = str(p / "disco.iso")
    return cmd


def _executavel(disco: Path) -> bytes:
    with open(disco, "rb") as f:
        f.seek(16 * iso.SETOR + 156)
        raiz = f.read(34)
        f.seek(struct.unpack_from("<I", raiz, 2)[0] * iso.SETOR)
        for r in iso._registros(f.read(min(struct.unpack_from("<I", raiz, 10)[0], 64 * iso.SETOR))):
            if r[33:33 + r[32]].split(b";")[0] == ambiente.ISO_SERIAL.encode():
                f.seek(struct.unpack_from("<I", r, 2)[0] * iso.SETOR)
                return f.read(min(struct.unpack_from("<I", r, 10)[0], 16 * 2**20))
    raise xdelta.PatchInvalido("o disco traduzido não tem o executável do jogo")


def _posicao(endereco: int) -> int:
    return endereco - 0x100000 + 0x180  # o executável tem um segmento só com conteúdo


def _lingua(a: bytes, b: bytes) -> str:
    """A língua do disco cujos textos a tradução trocou ("" se nenhuma)."""
    def texto(e: bytes, tabela: int, linha: int) -> bytes:
        i = _posicao(tabela) + linha * 12
        o = _posicao(int.from_bytes(e[i:i + 4], "little"))
        return e[o:e.find(b"\0", o)] if 0 < o < len(e) else b""
    trocas = {k: sum(texto(a, t, n) != texto(b, t, n) for n in range(_LINHAS)) for k, t in _TEXTOS.items()}
    melhor = max(trocas, key=trocas.get)
    return melhor if trocas[melhor] > 50 else ""


def instalar(patch: Path) -> dict:
    d, pref = preferencias.destino(), preferencias.carregar()
    if not d or not (d / "build" / "runner.json").is_file():
        raise RuntimeError(idioma.t("inst.pend_instale"))
    if iso.status(pref.get("iso") or "").get("estado") != "verificada":
        raise RuntimeError(idioma.t("inst.pend_iso"))
    if execucao.jogo_aberto():
        raise RuntimeError(idioma.t("inst.feche_jogo"))
    if not _trava.acquire(blocking=False):
        raise RuntimeError(idioma.t("trad.instalando"))
    novo = d / "traducao.nova"
    try:
        shutil.rmtree(novo, ignore_errors=True)
        original, livre = Path(pref["iso"]), shutil.disk_usage(d).free
        precisa = original.stat().st_size * 11 // 10
        if livre < precisa:
            raise RuntimeError(idioma.t("inst.espaco_insuficiente", livre=f"{livre / 2**20:.0f}", precisa=f"{precisa / 2**20:.0f}"))
        novo.mkdir()
        tamanho = xdelta.aplicar(original, patch, novo / "disco.iso")
        antes, depois = _executavel(original), _executavel(novo / "disco.iso")
        fim = _posicao(FIM_DO_CODIGO)
        if len(antes) != len(depois) or antes[:fim] != depois[:fim]:
            raise ValueError(idioma.t("trad.erro_codigo"))
        vaga = _lingua(antes, depois)
        lingua = "portuguese" if vaga and depois.lower().count("você".encode("latin-1")) > 20 else vaga
        (novo / ambiente.ISO_SERIAL).write_bytes(depois)
        (novo / "traducao.json").write_text(json.dumps({"nome": Path(patch).stem, "lingua": lingua, "vaga": vaga, "tamanho": tamanho}, ensure_ascii=False),
                                            encoding="utf-8")
        shutil.rmtree(d / "traducao", ignore_errors=True)
        novo.rename(d / "traducao")  # só troca no fim: uma falha mantém a tradução anterior
        if lingua:
            configuracoes.gravar("language", lingua)
        log.info("tradução instalada: %s (%s, %d bytes)", Path(patch).name, lingua or "língua não reconhecida", tamanho)
        return estado()
    except xdelta.PatchInvalido as e:
        log.warning("tradução recusada: %s: %s", patch, e)
        raise ValueError(idioma.t("trad.erro_arquivo")) from e
    finally:
        shutil.rmtree(novo, ignore_errors=True)
        _trava.release()


def remover() -> dict:
    if execucao.jogo_aberto():
        raise RuntimeError(idioma.t("inst.feche_jogo"))
    p = _pasta()
    if p and p.is_dir():
        shutil.rmtree(p)
    if configuracoes.ler()["valores"].get("language") == "portuguese":
        configuracoes.gravar("language", "english")
    return estado()


def escolher() -> dict:
    from . import servidor  # import tardio: o servidor importa este módulo
    caminho = servidor._dialogo(servidor._DIALOGO_ISO, idioma.t("trad.dialogo"), idioma.t("trad.filtro"))
    return {"caminho": caminho}
