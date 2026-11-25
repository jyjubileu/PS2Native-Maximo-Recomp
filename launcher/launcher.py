"""Maximo ReX Launcher — ponto de entrada.

Sobe o servidor local e abre a interface numa janela do Microsoft Edge em modo app (perfil próprio em data\\).
Encerra sozinho quando a janela deixa de chamar o servidor por 3 min (a janela chama a cada 15 s;
minimizada, o Edge reduz para 1 por minuto). O jogo, se aberto, continua rodando.

Uso:  python launcher.py                 (abre a janela)
      python launcher.py --sem-janela    (só o servidor; imprime a URL)
"""
from __future__ import annotations

import argparse
import logging
import os
import shutil
import subprocess
import sys
import time
import webbrowser
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from rexlauncher import ambiente, servidor  # noqa: E402

LARGURA, ALTURA = 1400, 790  # janela inicial; a interface escala para qualquer tamanho


def achar_edge() -> str | None:
    for base in (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles"), os.environ.get("LOCALAPPDATA")):
        if base:
            p = Path(base) / "Microsoft" / "Edge" / "Application" / "msedge.exe"
            if p.is_file():
                return str(p)
    return shutil.which("msedge")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sem-janela", action="store_true")
    ap.add_argument("--nativo", action="store_true",
                    help="chamado pelo MaximoReX-Launcher.exe: imprime a URL e encerra quando o stdin fecha")
    ap.add_argument("--porta", type=int, default=0)
    args = ap.parse_args()
    if args.nativo:
        return nativo(args.porta)

    ambiente.LOG_DIR.mkdir(parents=True, exist_ok=True)
    logging.basicConfig(filename=ambiente.LOG_DIR / time.strftime("launcher-%Y%m%d-%H%M%S.log"),
                        level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s", encoding="utf-8")

    srv = servidor.iniciar(args.porta)
    url = f"http://127.0.0.1:{srv.server_address[1]}/?t={servidor.TOKEN}"
    logging.info("launcher %s em %s", ambiente.LAUNCHER_VERSAO, url.split("?")[0])

    if args.sem_janela:
        print(url, flush=True)
    else:
        edge = achar_edge()
        if edge:
            subprocess.Popen([edge, f"--app={url}", f"--window-size={LARGURA},{ALTURA}",
                              f"--user-data-dir={ambiente.DATA_DIR / 'edge-perfil'}",
                              "--no-first-run", "--no-default-browser-check"])
        else:
            webbrowser.open(url)

    try:
        while servidor.ocioso_ha() < (10 ** 9 if args.sem_janela else 180):
            time.sleep(2)
    except KeyboardInterrupt:
        pass
    logging.info("encerrando (janela fechada)")
    srv.shutdown()
    return 0


def nativo(porta: int) -> int:
    """Backend da janela própria (REX-LAUNCHER-NATIVE-01). O exe lê a 1ª linha (a URL) do stdout e, ao fechar, fecha o
    stdin. Sem tempo ocioso: o fim do stdin é o único sinal de saída (também acontece se o exe for encerrado à força)."""
    import threading
    from rexlauncher import instalador

    ambiente.LOG_DIR.mkdir(parents=True, exist_ok=True)
    logging.basicConfig(filename=ambiente.LOG_DIR / time.strftime("launcher-%Y%m%d-%H%M%S-nativo.log"),
                        level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s", encoding="utf-8")
    srv = servidor.iniciar(porta)
    url = f"http://127.0.0.1:{srv.server_address[1]}/?t={servidor.TOKEN}"
    logging.info("launcher %s (janela própria) em %s", ambiente.LAUNCHER_VERSAO, url.split("?")[0])
    fim = threading.Event()

    # O pipe do stdin fica só com a thread de vigia; o stdin do processo passa a ser NUL. No Windows, com uma leitura
    # síncrona pendente num pipe, outro processo que herde o mesmo pipe trava ao consultá-lo (o Python filho faz isso ao
    # iniciar): foi o que travou o build_maximo.py no 1º teste da janela própria (REX-LAUNCHER-NATIVE-01).
    import ctypes
    import msvcrt
    fd_vigia = os.dup(0)
    nul = os.open(os.devnull, os.O_RDONLY)
    os.dup2(nul, 0)
    ctypes.WinDLL("kernel32").SetStdHandle(-10, msvcrt.get_osfhandle(0))  # STD_INPUT_HANDLE

    def vigiar_stdin():
        try:
            while os.read(fd_vigia, 4096):
                pass
        except OSError:
            pass
        fim.set()

    threading.Thread(target=vigiar_stdin, daemon=True).start()
    print(url, flush=True)
    fim.wait()
    if instalador.em_andamento():
        # Normalmente a interface já cancelou (pediu confirmação ao jogador). Aqui é a garantia: o estado fica
        # "interrompida" e a instalação pode ser retomada; nada fica pela metade sem registro.
        logging.info("janela fechada com instalação em andamento: cancelando de forma limpa")
        instalador.cancelar()
    logging.info("encerrando (janela fechada); o jogo, se aberto, continua")
    srv.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
