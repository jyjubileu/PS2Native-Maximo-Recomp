"""Verificação da ISO do usuário: ISO 9660, SYSTEM.CNF com SLES_517.59 e SHA-256 conhecido.

Só lê o arquivo. Nunca copia, extrai ou distribui o conteúdo do disco.
"""
from __future__ import annotations

import hashlib
import os
import struct
import threading
from pathlib import Path

from . import ambiente, preferencias

SETOR = 2048
_estado = {"ativo": False, "caminho": "", "lidos": 0, "total": 0}
_lock = threading.Lock()


def _registros(dados: bytes):
    i = 0
    while i < len(dados):
        n = dados[i]
        if n == 0:  # fim dos registros deste setor
            i = (i // SETOR + 1) * SETOR
            continue
        yield dados[i:i + n]
        i += n


def inspecionar(caminho: str) -> dict:
    """Checagens rápidas (sem hash). Devolve {estado, motivo, ...}."""
    p = Path(caminho)
    if not caminho:
        return {"estado": "ausente", "motivo": "Nenhuma ISO selecionada."}
    if not p.is_file():
        return {"estado": "invalida", "motivo": "Arquivo não encontrado."}
    tamanho = p.stat().st_size
    try:
        with p.open("rb") as f:
            f.seek(16 * SETOR)
            pvd = f.read(SETOR)
            if len(pvd) < SETOR or pvd[1:6] != b"CD001" or pvd[0] != 1:
                return {"estado": "invalida", "motivo": "Não é uma imagem ISO 9660 de PS2."}
            volume = pvd[40:72].decode("ascii", "replace").strip()
            raiz = pvd[156:190]
            lba, tam = struct.unpack_from("<I", raiz, 2)[0], struct.unpack_from("<I", raiz, 10)[0]
            f.seek(lba * SETOR)
            diretorio = f.read(min(tam, 64 * SETOR))
            cnf = None
            for r in _registros(diretorio):
                nome = r[33:33 + r[32]].decode("ascii", "replace").upper()
                if nome.split(";")[0] == "SYSTEM.CNF":
                    cnf = (struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0])
                    break
            if cnf is None:
                return {"estado": "invalida", "motivo": "SYSTEM.CNF não encontrado: não parece um disco de PS2."}
            f.seek(cnf[0] * SETOR)
            texto = f.read(min(cnf[1], 4096)).decode("ascii", "replace")
    except OSError as e:
        return {"estado": "invalida", "motivo": f"Erro de leitura: {e.strerror or e}"}
    if ambiente.ISO_SERIAL not in texto:
        return {"estado": "invalida", "volume": volume,
                "motivo": f"Disco diferente: esperado {ambiente.ISO_SERIAL} (Maximo vs. Army of Zin PAL)."}
    return {"estado": "serial_ok", "volume": volume, "serial": ambiente.ISO_SERIAL, "tamanho": tamanho}


def _assinatura(p: Path) -> dict:
    st = p.stat()
    return {"caminho": str(p), "tamanho": st.st_size, "mtime": int(st.st_mtime)}


def resultado_guardado(caminho: str) -> dict | None:
    pref = preferencias.carregar().get("iso_verificacao")
    if not pref or not caminho or not Path(caminho).is_file():
        return None
    if {k: pref.get(k) for k in ("caminho", "tamanho", "mtime")} != _assinatura(Path(caminho)):
        return None  # arquivo mudou desde a verificação
    return pref


def status(caminho: str) -> dict:
    with _lock:
        if _estado["ativo"] and _estado["caminho"] == caminho:
            total = _estado["total"] or 1
            return {"estado": "verificando", "progresso": round(_estado["lidos"] / total, 3)}
    guardado = resultado_guardado(caminho)
    if guardado:
        return guardado
    rapido = inspecionar(caminho)
    if rapido["estado"] == "serial_ok":
        rapido["estado"] = "nao_verificada"
        rapido["motivo"] = "Disco reconhecido. Falta conferir o SHA-256."
    return rapido


def iniciar_verificacao(caminho: str) -> dict:
    rapido = inspecionar(caminho)
    if rapido["estado"] != "serial_ok":
        preferencias.atualizar(iso=caminho, iso_verificacao=None)
        return rapido
    with _lock:
        if _estado["ativo"]:
            return {"estado": "verificando", "motivo": "Já há uma verificação em andamento."}
        _estado.update(ativo=True, caminho=caminho, lidos=0, total=rapido["tamanho"])
    preferencias.atualizar(iso=caminho, iso_verificacao=None)
    threading.Thread(target=_hash, args=(caminho, rapido), daemon=True).start()
    return {"estado": "verificando", "progresso": 0}


def _hash(caminho: str, rapido: dict) -> None:
    p = Path(caminho)
    h = hashlib.sha256()
    resultado: dict
    try:
        with p.open("rb") as f:
            while bloco := f.read(4 * 1024 * 1024):
                h.update(bloco)
                with _lock:
                    _estado["lidos"] += len(bloco)
        digest = h.hexdigest()
        ok = digest == ambiente.ISO_SHA256
        resultado = {**_assinatura(p), "sha256": digest, "serial": rapido.get("serial"),
                     "volume": rapido.get("volume"),
                     "estado": "verificada" if ok else "versao_diferente",
                     "motivo": "ISO PAL SLES_517.59 conferida (SHA-256 conhecido)." if ok else
                               "SLES_517.59, mas o SHA-256 não confere com o dump de referência. "
                               "Use um dump limpo (sem patches)."}
    except OSError as e:
        resultado = {"estado": "invalida", "motivo": f"Erro de leitura: {e.strerror or e}"}
    preferencias.atualizar(iso_verificacao=resultado if resultado["estado"] != "invalida" else None)
    with _lock:
        _estado["ativo"] = False


def sugestao(runner_disc: str | None) -> str:
    """ISO já usada pela build de desenvolvimento, sugerida quando o usuário ainda não escolheu nenhuma."""
    if runner_disc and os.path.isfile(runner_disc):
        return runner_disc
    return ""
