"""Execução do jogo: o mesmo comando do fenix\\run.ps1 (runner.json + --memcard + --window),
trocando apenas o --disc pela ISO verificada no launcher. Saída do jogo vai para data\\logs.
"""
from __future__ import annotations

import os
import subprocess
import time
from pathlib import Path

from . import ambiente, instalacao, preferencias

_proc: subprocess.Popen | None = None
_log: Path | None = None


def jogo_aberto() -> bool:
    if _proc is not None and _proc.poll() is None:
        return True
    try:  # o jogo também pode ter sido aberto fora do launcher
        saida = subprocess.run(["tasklist", "/FI", "IMAGENAME eq ps2run.exe", "/NH"],
                               capture_output=True, text=True, timeout=5,
                               creationflags=subprocess.CREATE_NO_WINDOW).stdout
        return "ps2run.exe" in saida
    except (OSError, subprocess.SubprocessError):
        return False


def montar_comando() -> tuple[list[str], dict]:
    est = instalacao.estado()
    if not est["pronto"]:
        raise RuntimeError(" ".join(est["pendencias"]))
    pref = preferencias.carregar()
    cmd = list(instalacao.ler_runner(pref["build_dir"]))
    if "--disc" in cmd:
        cmd[cmd.index("--disc") + 1] = est["iso"]["caminho"]
    else:
        cmd += ["--disc", est["iso"]["caminho"]]
    saves = Path(pref["saves_dir"])
    cmd += ["--memcard", str(saves / "maximo.ps2"), "--window"]
    env = dict(os.environ)
    clang = ambiente.padroes()["clang"]
    if clang:
        env["PS2_VU_CXX"] = clang
    return cmd, env


def iniciar(simular: bool = False) -> dict:
    global _proc, _log
    if jogo_aberto():
        raise RuntimeError("O jogo já está aberto.")
    cmd, env = montar_comando()
    if simular:
        return {"simulado": True, "comando": cmd}
    Path(preferencias.carregar()["saves_dir"]).mkdir(parents=True, exist_ok=True)
    ambiente.LOG_DIR.mkdir(parents=True, exist_ok=True)
    _log = ambiente.LOG_DIR / time.strftime("jogo-%Y%m%d-%H%M%S.log")
    with _log.open("w", encoding="utf-8") as f:
        f.write("# comando: " + subprocess.list2cmdline(cmd) + "\n")
    saida = _log.open("a", encoding="utf-8")
    _proc = subprocess.Popen(cmd, env=env, cwd=str(Path(cmd[0]).parent), stdout=saida,
                             stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
    return {"iniciado": True, "pid": _proc.pid, "log": str(_log)}


def estado() -> dict:
    rodando = _proc is not None and _proc.poll() is None
    return {"rodando": rodando, "pid": _proc.pid if rodando else None,
            "codigo_saida": _proc.returncode if _proc is not None and not rodando else None,
            "log": str(_log) if _log else ""}
