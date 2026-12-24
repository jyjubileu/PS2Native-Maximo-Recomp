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
    ap.add_argument("--ipc", action="store_true",
                    help="chamado pelo MaximoReX-Native.exe: pedidos e respostas JSON por linha no stdin/stdout, sem HTTP")
    ap.add_argument("--prepare", action="store_true",
                    help="RecompLauncher: instala ou atualiza o jogo sem janela a partir da ISO de --game, com linhas 'progress'")
    ap.add_argument("--play", action="store_true", help="RecompLauncher: abre o jogo instalado com a ISO de --game e espera ele fechar")
    ap.add_argument("--game", default="", help="a ISO PAL (SLES_517.59) do jogador, para --prepare e --play")
    args = ap.parse_args()
    if args.prepare:
        return preparar(args.game)
    if args.play:
        return jogar(args.game)
    if args.ipc:
        return ipc()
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


def ipc() -> int:
    """Backend do ReX Native (REX-NATIVE-03): sem servidor HTTP local. Cada linha do stdin é um pedido
    {"id": n, "rota": "/api/estado", "corpo": {...}}; cada resposta é uma linha no stdout {"id": n, "ok": true, "dados": ...}
    ou {"id": n, "ok": false, "erro": "..."}. As rotas e os erros são os do servidor HTTP (servidor.ROTAS_GET/POST).
    Cada pedido roda numa thread: os diálogos de arquivo e as verificações não travam os outros pedidos.
    O fim do stdin é o sinal de saída (também se o exe for encerrado à força); uma instalação em andamento é cancelada
    de forma limpa, como no modo --nativo."""
    import ctypes
    import json
    import msvcrt
    import threading
    from rexlauncher import instalador

    ambiente.EXECUTAVEL = "MaximoReX-Native.exe"
    try:  # pasta portátil sem permissão de escrita: o launcher abre sem log e mostra a pendência (REX-NATIVE-04)
        ambiente.LOG_DIR.mkdir(parents=True, exist_ok=True)
        logging.basicConfig(filename=ambiente.LOG_DIR / time.strftime("launcher-%Y%m%d-%H%M%S-ipc.log"),
                            level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s", encoding="utf-8")
    except OSError:
        logging.basicConfig(handlers=[logging.NullHandler()])
    logging.info("launcher %s (ReX Native, IPC por pipes)", ambiente.LAUNCHER_VERSAO)

    # Os pipes ficam com cópias privadas (os.dup não é herdável); o stdin e o stdout do processo passam a ser NUL, para
    # nenhum processo filho da instalação herdar um pipe com leitura pendente (REX-LAUNCHER-NATIVE-01).
    fd_entrada, fd_saida = os.dup(0), os.dup(1)
    nul_r, nul_w = os.open(os.devnull, os.O_RDONLY), os.open(os.devnull, os.O_WRONLY)
    os.dup2(nul_r, 0)
    os.dup2(nul_w, 1)
    k32 = ctypes.WinDLL("kernel32")
    k32.SetStdHandle(-10, msvcrt.get_osfhandle(0))  # STD_INPUT_HANDLE
    k32.SetStdHandle(-11, msvcrt.get_osfhandle(1))  # STD_OUTPUT_HANDLE
    saida = os.fdopen(fd_saida, "w", encoding="utf-8", newline="\n")
    trava = threading.Lock()
    rotas = {**servidor.ROTAS_GET, **servidor.ROTAS_POST}

    def responder(resposta: dict) -> None:
        with trava:
            saida.write(json.dumps(resposta, ensure_ascii=False) + "\n")
            saida.flush()

    def atender(pedido: dict) -> None:
        pid, nome = pedido.get("id"), str(pedido.get("rota", ""))
        rota = rotas.get(nome)
        corpo = pedido.get("corpo") if isinstance(pedido.get("corpo"), dict) else {}
        try:
            if rota is None:
                raise LookupError("rota desconhecida")
            responder({"id": pid, "ok": True, "dados": rota(corpo)})
        except (ValueError, RuntimeError, OSError, LookupError) as e:
            logging.warning("falha em %s: %s", nome, e)
            responder({"id": pid, "ok": False, "erro": str(e)})
        except Exception as e:  # noqa: BLE001
            logging.exception("erro inesperado em %s", nome)
            responder({"id": pid, "ok": False, "erro": f"Erro interno: {e}"})

    responder({"id": 0, "ok": True, "dados": {"pronto": True, "versao": ambiente.LAUNCHER_VERSAO}})
    with os.fdopen(fd_entrada, "r", encoding="utf-8") as entrada:
        for linha in entrada:
            try:
                pedido = json.loads(linha)
            except json.JSONDecodeError:
                logging.warning("linha inválida no IPC: %r", linha[:120])
                continue
            threading.Thread(target=atender, args=(pedido,), daemon=True).start()
    if instalador.em_andamento():
        logging.info("janela fechada com instalação em andamento: cancelando de forma limpa")
        instalador.cancelar()
    logging.info("encerrando (janela fechada); o jogo, se aberto, continua")
    return 0


def _log_sem_janela(modo: str) -> None:
    ambiente.EXECUTAVEL = "MaximoReX-Native.exe"
    try:
        ambiente.LOG_DIR.mkdir(parents=True, exist_ok=True)
        logging.basicConfig(filename=ambiente.LOG_DIR / time.strftime(f"launcher-%Y%m%d-%H%M%S-{modo}.log"),
                            level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s", encoding="utf-8")
    except OSError:
        logging.basicConfig(handlers=[logging.NullHandler()])
    logging.info("launcher %s (RecompLauncher, %s)", ambiente.LAUNCHER_VERSAO, modo)


def _iso_conferida(caminho: str) -> dict:
    """A ISO pelo mesmo caminho do launcher (serial e SHA-256 do dump de referência), conferida aqui mesmo se ainda não foi.
    Fica gravada como a ISO do launcher: a instalação e o jogo a leem das preferências."""
    from rexlauncher import iso, preferencias
    st = iso.status(caminho)
    if st.get("estado") == "nao_verificada":
        print("progress 0 Checking your disc image", flush=True)
        iso._hash(caminho, iso.inspecionar(caminho))
        st = iso.status(caminho)
    if st.get("estado") == "verificada":
        preferencias.atualizar(iso=caminho)
    return st


def preparar(caminho_iso: str) -> int:
    """Passo de preparação do RecompLauncher (prepare em recomplauncher.json): instala sem janela, como o botão Instalar.
    Imprime 'progress <0-1> <etapa>'; uma ISO errada sai como 'wrong-input game <motivo>'. Uma instalação já feita com esta
    fonte e esta ISO, com os arquivos íntegros, termina na hora ('progress 1 Already built'). Uma
    instalação interrompida (o RecompLauncher encerra o processo ao cancelar) fica 'interrompida' e é retomada aqui."""
    from rexlauncher import instalador
    _log_sem_janela("prepare")
    st = _iso_conferida(caminho_iso)
    if st.get("estado") != "verificada":
        print(f"wrong-input game {st.get('motivo') or 'Not the PAL disc image SLES-51759.'}", flush=True)
        return 2
    try:
        d = instalador.validar_destino("")
    except ValueError as e:
        print(e, flush=True)
        return 1
    est, commit = instalador.ler_estado(d), ambiente.manifesto().get("commit")
    mesma_fonte = est.get("commit") == commit
    if est.get("estado") == "instalada" and mesma_fonte and est.get("iso_sha256") == st.get("sha256") \
            and instalador.verificar_instalacao(d)["ok"]:
        print("progress 1 Already built", flush=True)
        return 0
    if est.get("estado") == "instalada":
        modo = "reparar" if mesma_fonte else "reinstalar"  # reinstalar: a build anterior volta se a nova falhar
    elif est.get("estado") in ("em_andamento", "interrompida", "falhou") and est.get("commit") == commit:
        modo = "retomar"
    else:
        modo = "instalar"  # o que houver de outra fonte vai para descartadas\ e a build recomeça
    logging.info("prepare: %s em %s", modo, d)
    try:
        instalador.iniciar(modo, "")
    except (ValueError, RuntimeError) as e:
        print(e, flush=True)
        return 1
    ultimo, desde = None, 0.0
    while instalador.em_andamento():
        e = instalador.estado()
        linha = f"progress {e.get('progresso', 0):.3f} {e.get('rotulo', '')}"
        if linha != ultimo or time.monotonic() - desde > 300:  # pelo menos uma linha a cada 5 min: o RecompLauncher para um passo mudo por 1 h
            print(linha, flush=True)
            ultimo, desde = linha, time.monotonic()
        time.sleep(1)
    e = instalador.estado()
    if e.get("situacao") == "instalada":
        print("progress 1 Installed", flush=True)
        return 0
    print(f"Log: {e.get('log', '')}", flush=True)
    print(e.get("erro") or "The installation did not finish.", flush=True)  # o motivo por último: é o que o jogador lê
    return 1


def jogar(caminho_iso: str) -> int:
    """Start do RecompLauncher: abre o jogo como o botão JOGAR (mesmo comando, saves\\ e logs\\ da instalação) e devolve o
    código de saída dele. A ISO continua necessária enquanto o jogo roda."""
    from rexlauncher import execucao
    _log_sem_janela("play")
    if caminho_iso and _iso_conferida(caminho_iso).get("estado") != "verificada":
        print("This is not the PAL disc image SLES-51759 that the game was installed from.", file=sys.stderr, flush=True)
        return 40  # 40 e 41: exit_codes do recomplauncher.json
    try:
        execucao.iniciar(tela_cheia=os.environ.get("RECOMPLAUNCHER_MODE") == "bigpicture")
    except RuntimeError as e:
        print(e, file=sys.stderr, flush=True)
        return 41
    codigo = execucao.esperar()
    logging.info("play: o jogo fechou com o código %s", codigo)
    return codigo


if __name__ == "__main__":
    raise SystemExit(main())
