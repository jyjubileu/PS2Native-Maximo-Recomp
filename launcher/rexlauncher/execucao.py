"""Execução do jogo instalado: o comando do runner.json (mesmo do fenix\\run.ps1) com o --disc da ISO conferida,
o Memory Card da pasta saves\\ e --window. O compilador para o código que a build não tem é o clang da distribuição
(PS2_VU_CXX). Saída do jogo em <instalação>\\logs\\jogo-*.log.
"""
from __future__ import annotations

import ctypes
import os
import subprocess
import time
from pathlib import Path

from . import ambiente, idioma, instalacao, preferencias

_proc: subprocess.Popen | None = None
_log: Path | None = None


def jogo_aberto() -> bool:
    if _proc is not None and _proc.poll() is None:
        return True
    destino = preferencias.destino()
    if not destino:
        return False
    nosso = os.path.normcase(os.path.realpath(destino / "build" / "native" / "ps2run.exe"))
    try:  # o jogo também pode ter sido aberto fora do launcher; o ps2run.exe de outra pasta é outro jogo do PS2Native
        # bytes: a saída do tasklist vem na página de código do console (cp850 em pt-BR), não em UTF-8
        saida = subprocess.run(["tasklist", "/FI", "IMAGENAME eq ps2run.exe", "/NH", "/FO", "CSV"],
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=5,
                               creationflags=subprocess.CREATE_NO_WINDOW).stdout or b""
    except (OSError, subprocess.SubprocessError):
        return False
    pids = [int(c[1].strip(b'"')) for c in (linha.split(b",") for linha in saida.splitlines()) if c[0] == b'"ps2run.exe"']
    return any(_programa(pid) in ("", nosso) for pid in pids)  # "": o Windows não deixou ver qual é, então conta como o nosso


def _programa(pid: int) -> str:
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.OpenProcess.restype = ctypes.c_void_p
    h = k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return ""
    try:
        nome, tam = ctypes.create_unicode_buffer(32768), ctypes.c_ulong(32768)
        ok = k.QueryFullProcessImageNameW(ctypes.c_void_p(h), 0, nome, ctypes.byref(tam))
        return os.path.normcase(os.path.realpath(nome.value)) if ok else ""
    finally:
        k.CloseHandle(ctypes.c_void_p(h))


def montar_comando() -> tuple[list[str], dict, Path]:
    est = instalacao.estado()
    if not est["pronto"]:
        raise RuntimeError(" ".join(est["pendencias"]))
    destino = preferencias.destino()
    cmd = instalacao.ler_runner(destino / "build")
    if not cmd:
        raise RuntimeError(idioma.t("exec.sem_runner"))
    cmd = list(cmd)
    if "--disc" in cmd:
        cmd[cmd.index("--disc") + 1] = est["iso"]["caminho"]
    else:
        cmd += ["--disc", est["iso"]["caminho"]]
    saves = destino / "saves"
    cmd += ["--memcard", str(saves / "maximo.ps2"), "--window"]
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FENIX")}
    rec = ambiente.recursos()
    if rec:
        env["PS2_VU_CXX"] = str(rec["clang"])
    from . import traducao  # import tardio: a tradução importa este módulo
    return traducao.comando(cmd, env), env, destino


def iniciar(simular: bool = False, tela_cheia: bool = False) -> dict:
    global _proc, _log
    from . import instalador
    if instalador.em_andamento():
        raise RuntimeError(idioma.t("inst.aguarde"))
    if jogo_aberto():
        raise RuntimeError(idioma.t("msg.jogo_aberto"))
    cmd, env, destino = montar_comando()
    if tela_cheia:
        cmd.append("--fullscreen")
    if simular:
        return {"simulado": True, "comando": cmd}
    (destino / "saves").mkdir(parents=True, exist_ok=True)
    (destino / "logs").mkdir(parents=True, exist_ok=True)
    (destino / "texturas").mkdir(parents=True, exist_ok=True)
    idioma.sincronizar()  # o menu do jogo abre no idioma do launcher
    _log = destino / "logs" / time.strftime("jogo-%Y%m%d-%H%M%S.log")
    with _log.open("w", encoding="utf-8") as f:
        f.write("# comando: " + subprocess.list2cmdline(cmd) + "\n")
    saida = _log.open("a", encoding="utf-8")
    _proc = subprocess.Popen(cmd, env=env, cwd=str(Path(cmd[0]).parent), stdin=subprocess.DEVNULL, stdout=saida,
                             stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
    return {"iniciado": True, "pid": _proc.pid, "log": str(_log)}


def esperar() -> int:
    """Espera o jogo aberto por iniciar() fechar e devolve o código de saída dele (--play do RecompLauncher)."""
    return _proc.wait() if _proc is not None else 1


def estado() -> dict:
    rodando = _proc is not None and _proc.poll() is None
    return {"rodando": rodando, "pid": _proc.pid if rodando else None,
            "codigo_saida": _proc.returncode if _proc is not None and not rodando else None,
            "log": str(_log) if _log else ""}
