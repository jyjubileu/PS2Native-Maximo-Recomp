"""Teste da área clicável do ReX Native (REX-NATIVE-03, correção da hitbox): cliques de mouse reais em toda a superfície.

Os testes de janela e de controle clicavam por Element::Click() no próprio botão, que não passa pelo ponteiro: o defeito
"o botão do diálogo só responde no canto" (o clique no texto chegava ao <span> do rótulo e o laço de eventos parava nele)
passou por eles. Aqui o host recebe eventos de mouse do SDL (movimento, botão) em pontos da janela, pelo canal --teste:
coordenadas, escala da janela, hit test do RmlUi e propagação do clique, como o jogador.

1. Hit test: em cada aba, cada elemento clicável visível (abas, botões, seletores, chaves, links, JOGAR, botões da
   janela) em 9 pontos (centro, bordas e cantos a 6%): o elemento sob o ponteiro tem de ser o próprio ou um filho dele.
   O mesmo no diálogo e no modal abertos. E o WM_NCHITTEST do Windows no centro de cada um tem de ser HTCLIENT (a área
   de arrastar da barra de título não pode roubar o clique).
2. Funcional por mouse no centro (texto), no ícone/borda e no canto: botões do diálogo, modal, abas, chave, links.
Tudo em janela normal e maximizada.

    python -X utf8 -I teste_cliques_nativo.py --exe <MaximoReX-Native.exe> --python <python.exe> --launcher <pasta> --saida <pasta>
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

INI = "# Maximo Rex Settings\nrenderer = auto\nsync = auto\nfullscreen = off\nfps = off\nanti_aliasing = fxaa\ncas = off\n" \
      "sharp_reduction = on\naspect = 16:9\nlanguage = english\npad.cross = a\n"
PONTOS = [(0.5, 0.5), (0.06, 0.5), (0.94, 0.5), (0.5, 0.1), (0.5, 0.9), (0.06, 0.1), (0.94, 0.1), (0.06, 0.9), (0.94, 0.9)]
CLICAVEIS = [".aba", ".btn", "select", ".chave", ".link", ".link-vermelho", ".abrir", ".botao-jogar", ".jan", "input"]
u32 = ctypes.WinDLL("user32")
u32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # coordenadas físicas, como o host
u32.FindWindowW.restype = wt.HWND
u32.SendMessageW.restype = ctypes.c_ssize_t
u32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
u32.ClientToScreen.argtypes = [wt.HWND, ctypes.POINTER(wt.POINT)]
u32.IsZoomed.argtypes = [wt.HWND]
resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("  ok  " if cond else "FALHA ") + msg, flush=True)
    return cond


class Nativo:
    def __init__(self, cmd, env):
        self.p = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.fila = queue.Queue()
        self.urls = []  # linhas "[url] ..." (--teste não abre o navegador)
        threading.Thread(target=self._ler, daemon=True).start()

    def _ler(self):
        for b in iter(self.p.stdout.readline, b""):
            l = b.decode("utf-8", "replace").rstrip()
            if l.startswith("[url] "):
                self.urls.append(l[6:])
            if l.startswith("[teste] "):
                self.fila.put(json.loads(l[8:]))

    def cmd(self, linha, pausa=0.0):
        self.p.stdin.write((linha + "\n").encode("utf-8"))
        self.p.stdin.flush()
        r = self.fila.get(timeout=20)
        if pausa:
            time.sleep(pausa)
        return r


def main() -> int:
    ap = argparse.ArgumentParser()
    for a in ("--exe", "--python", "--launcher", "--saida"):
        ap.add_argument(a, required=True)
    a = ap.parse_args()
    tmp = Path(tempfile.mkdtemp(prefix="rex-cliques-"))
    try:
        (tmp / "jogo" / "saves").mkdir(parents=True)
        ini = tmp / "jogo" / "saves" / "rex-settings.ini"
        ini.write_text(INI, encoding="utf-8")
        (tmp / "dados").mkdir()
        (tmp / "dados" / "launcher-settings.json").write_text(json.dumps({"versao_arquivo": 2, "destino": str(tmp / "jogo")}), encoding="utf-8")
        env = dict(os.environ, REX_LAUNCHER_DATA=str(tmp / "dados"))
        n = Nativo([a.exe, "--python", a.python, "--launcher", a.launcher, "--tamanho", "1440x812", "--teste"], env)
        fim = time.time() + 30
        while time.time() < fim and not n.cmd("estado").get("E"):
            time.sleep(0.3)
        achadas = []

        @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
        def cb(hw, _):  # a janela deste processo (o launcher do jogador pode estar aberto)
            pid = wt.DWORD()
            u32.GetWindowThreadProcessId(hw, ctypes.byref(pid))
            if pid.value == n.p.pid and u32.IsWindowVisible(hw):
                achadas.append(hw)
            return True
        u32.EnumWindows(cb, 0)
        h = achadas[0]
        falhas_hit = []

        def hit_test(rotulo, seletores=CLICAVEIS):
            """9 pontos em cada clicável visível; WM_NCHITTEST no centro."""
            total = 0
            for sel in seletores:
                caixas = n.cmd(f"caixas {sel}")["caixas"]
                for i, (x, y, w, hh, nome) in enumerate(caixas):
                    for fx, fy in PONTOS:
                        n.cmd(f"mover {sel} {i} {fx} {fy}", 0.03)
                        r = n.cmd("hover")
                        total += 1
                        if not r["no_alvo"]:
                            falhas_hit.append(f"{rotulo}: {nome} ({fx},{fy}) -> {r['hover']}")
                    pt = wt.POINT(int(x + w / 2), int(y + hh / 2))
                    u32.ClientToScreen(h, ctypes.byref(pt))
                    ht = u32.SendMessageW(h, 0x84, 0, (pt.y << 16) | (pt.x & 0xFFFF))
                    if ht != 1:
                        falhas_hit.append(f"{rotulo}: {nome} WM_NCHITTEST={ht}")
            return total

        def estado():
            return n.cmd("estado")

        for modo in ("normal", "maximizada"):
            if modo == "maximizada":
                n.cmd("mouse #jan-maximizar 0 0.5 0.5", 1.0)
                ok(u32.IsZoomed(h) and estado()["maximizada"], "maximizar pelo clique no centro do botão")
            antes = len(falhas_hit)
            pontos = 0
            abas = [c[4] for c in n.cmd("caixas .aba")["caixas"]]
            for i, aba in enumerate(abas):
                n.cmd(f"mouse .aba {i} 0.5 0.5", 0.5)  # centro: texto da aba
                pg = aba.split(":")[1]
                ok(estado()["pagina"] == pg, f"[{modo}] aba {pg} pelo clique no texto")
                pontos += hit_test(f"{modo}/{pg}")
            n.cmd("mouse .aba 0 0.08 0.5", 0.5)  # borda esquerda da aba Início
            ok(estado()["pagina"] == "inicio", f"[{modo}] aba pelo clique na borda")
            # diálogo: texto, borda e canto dos dois botões
            for alvo, esperado in (("#dialogo-sim", "sim"), ("#dialogo-nao", "nao")):
                for fx, fy, onde in ((0.5, 0.5, "texto/centro"), (0.12, 0.5, "borda"), (0.94, 0.9, "canto")):
                    n.cmd("confirmar reinstalar", 0.4)
                    if fx == 0.5 and alvo == "#dialogo-sim":
                        pontos += hit_test(f"{modo}/dialogo", ["#dialogo .btn"])
                    n.cmd(f"mouse {alvo} 0 {fx} {fy}", 0.4)
                    e = estado()
                    ok(not e["dialogo"] and e["resposta"] == esperado, f"[{modo}] diálogo: {alvo} no {onde} responde '{e['resposta']}'")
            # modal: link "Notas da versão" (texto) e "Fechar" (texto e canto)
            n.cmd("mouse #btn-notas 0 0.5 0.5", 0.5)
            ok(estado()["modal"], f"[{modo}] Notas da versão pelo clique no texto")
            pontos += hit_test(f"{modo}/modal", ["#modal .btn"])
            n.cmd("mouse #modal-fechar 0 0.5 0.5", 0.4)
            ok(not estado()["modal"], f"[{modo}] Fechar do modal pelo clique no texto")
            n.cmd("mouse .link 1 0.15 0.5", 0.5)  # Suporte: ícone
            ok(estado()["modal"], f"[{modo}] Suporte pelo clique no ícone")
            vis = lambda sel: len(n.cmd(f"caixas {sel}")["caixas"])
            ok(vis("#btn-kofi") == 1 and vis("#btn-livepix") == 1 and vis(".pix-qr img") == 0,
               f"[{modo}] modal de Suporte tem Ko-fi e LivePix, sem QR")
            for alvo, url in (("#btn-kofi", "https://ko-fi.com/jubiyatogami"), ("#btn-livepix", "https://livepix.gg/jyjubileu")):
                n.urls.clear()
                n.cmd(f"mouse {alvo} 0 0.5 0.5", 0.5)
                ok(n.urls == [url], f"[{modo}] {alvo} em --teste só imprime a URL ({n.urls})")
                ok(estado()["modal"], f"[{modo}] modal de Suporte segue aberto após {alvo}")
            n.cmd("mouse #modal-fechar 0 0.94 0.9", 0.4)
            ok(not estado()["modal"], f"[{modo}] Fechar do modal pelo clique no canto")
            # seletor pelo mouse: abre pelo texto e escolhe a opção pelo texto; exatamente um pedido de gravação
            antes_ped = estado()["config_pedidos"]
            n.cmd("mouse #sel-aspect 0 0.4 0.5", 0.5)
            ok(n.cmd("opcao sel-aspect 1")["ok"], f"[{modo}] seletor aberto pelo clique no texto"); time.sleep(1.2)
            e = estado()
            ok("aspect = 4:3" in ini.read_text(encoding="utf-8") and e["config_pedidos"] - antes_ped == 1,
               f"[{modo}] seletor Proporção pelo mouse grava 4:3 com {e['config_pedidos'] - antes_ped} pedido(s)")
            n.cmd("mouse #sel-aspect 0 0.4 0.5", 0.5)
            n.cmd("opcao sel-aspect 0", 1.2)
            ok("aspect = 16:9" in ini.read_text(encoding="utf-8"), f"[{modo}] seletor de volta a 16:9")
            # chave liga/desliga (Tela cheia, Início) no centro: grava e volta
            n.cmd("mouse #chave-fullscreen 0 0.5 0.5", 1.0)
            ok("fullscreen = on" in ini.read_text(encoding="utf-8"), f"[{modo}] chave Tela cheia pelo clique no centro grava")
            n.cmd("mouse #chave-fullscreen 0 0.9 0.5", 1.0)
            ok("fullscreen = off" in ini.read_text(encoding="utf-8"), f"[{modo}] chave Tela cheia pela borda volta")
            novas = falhas_hit[antes:]
            ok(not novas, f"[{modo}] hit test: {pontos} pontos em todos os clicáveis, nas 5 abas, no diálogo e no modal"
               + (f"; falhas: {novas[:6]}" if novas else ""))
        n.cmd("mouse #jan-maximizar 0 0.5 0.5", 1.0)
        ok(not u32.IsZoomed(h), "restaurar pelo clique no centro do botão")
        n.cmd("clicar jan-fechar")
        try:
            n.p.wait(30)
        except subprocess.TimeoutExpired:
            n.p.kill()
        saida = Path(a.saida)
        saida.mkdir(parents=True, exist_ok=True)
        (saida / "cliques-falhas.json").write_text(json.dumps(falhas_hit, ensure_ascii=False, indent=1), encoding="utf-8")
        print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} ok")
        return 0 if all(c for c, _ in resultados) else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
