"""Utilitários dos testes da janela própria (REX-LAUNCHER-NATIVE-01): Win32 por ctypes e o protocolo de depuração do
WebView2 (CDP), ligado só nos testes por WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=--remote-debugging-port=N.
As capturas são da página dentro do WebView2 (Page.captureScreenshot), nunca da área de trabalho.
Só biblioteca padrão.
"""
from __future__ import annotations

import base64
import ctypes
import ctypes.wintypes as wt
import json
import os
import socket
import struct
import subprocess
import time
import urllib.request

u32 = ctypes.WinDLL("user32", use_last_error=True)
u32.FindWindowW.restype = wt.HWND
u32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
u32.SendMessageW.restype = ctypes.c_ssize_t
u32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
u32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
for f in ("IsZoomed", "IsIconic", "IsWindowVisible", "IsWindow"):
    getattr(u32, f).argtypes = [wt.HWND]
u32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
u32.GetClientRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
u32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
u32.ShowWindow.argtypes = [wt.HWND, ctypes.c_int]
u32.GetDpiForWindow.argtypes = [wt.HWND]
u32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]

CLASSE = "MaximoReXLauncher"
WM_CLOSE, WM_NCHITTEST, HTTOP, HTCAPTION, HTCLIENT = 0x10, 0x84, 12, 2, 1


def janela(espera=30.0):
    fim = time.time() + espera
    while time.time() < fim:
        h = u32.FindWindowW(CLASSE, None)
        if h and u32.IsWindowVisible(h):
            return h
        time.sleep(0.2)
    return None


def titulo(h):
    b = ctypes.create_unicode_buffer(256)
    u32.GetWindowTextW(h, b, 256)
    return b.value


def retangulo(h, cliente=False):
    r = wt.RECT()
    (u32.GetClientRect if cliente else u32.GetWindowRect)(h, ctypes.byref(r))
    return r.left, r.top, r.right, r.bottom


def hit_test(h, x, y):
    return u32.SendMessageW(h, WM_NCHITTEST, 0, (y << 16) | (x & 0xFFFF))


def processos():
    """{pid: (nome, pid_pai, linha de comando)} via CIM (PowerShell)."""
    # saída em UTF-8 qualquer que seja a página de código do console (com 850, "Pasta Ação" chegava ilegível)
    script = ("[Console]::OutputEncoding = [Text.Encoding]::UTF8; Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name,CommandLine | "
              "ConvertTo-Json -Compress")
    r = subprocess.run(["powershell", "-NoProfile", "-Command", script], capture_output=True, timeout=60)
    dados = json.loads(r.stdout.decode("utf-8", "replace") or "[]")
    return {p["ProcessId"]: (p["Name"], p["ParentProcessId"], p.get("CommandLine") or "") for p in dados}


def descendentes(raiz, procs=None):
    procs = procs or processos()
    filhos, fila = set(), [raiz]
    while fila:
        pai = fila.pop()
        for pid, (_, ppid, _) in procs.items():
            if ppid == pai and pid not in filhos:
                filhos.add(pid)
                fila.append(pid)
    return {pid: procs[pid] for pid in filhos}


class CDP:
    """Cliente mínimo de WebSocket + CDP. Aceita automaticamente os diálogos JavaScript (confirm/alert) e guarda as
    requisições de rede vistas (para o teste offline)."""

    def __init__(self, porta, espera=30.0):
        fim, alvo = time.time() + espera, None
        while time.time() < fim and not alvo:
            try:
                lista = json.load(urllib.request.urlopen(f"http://127.0.0.1:{porta}/json", timeout=2))
                alvo = next((t for t in lista if t.get("type") == "page" and "127.0.0.1" in t.get("url", "")), None)
            except OSError:
                pass
            if not alvo:
                time.sleep(0.3)
        if not alvo:
            raise RuntimeError("página do launcher não apareceu no CDP")
        ws = alvo["webSocketDebuggerUrl"]
        host, resto = ws[len("ws://"):].split("/", 1)
        h, p = host.split(":")
        self.s = socket.create_connection((h, int(p)), timeout=60)
        chave = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET /{resto} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Sec-WebSocket-Key: {chave}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        resp = b""
        while b"\r\n\r\n" not in resp:
            resp += self.s.recv(4096)
        assert b" 101 " in resp.split(b"\r\n")[0], resp[:200]
        self.buf = resp.split(b"\r\n\r\n", 1)[1]
        self.id, self.dialogos, self.requisicoes, self.aceitar = 0, [], [], True

    def _enviar(self, texto):
        dados = texto.encode()
        cab = bytearray([0x81])
        n = len(dados)
        if n < 126:
            cab.append(0x80 | n)
        elif n < 65536:
            cab += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            cab += bytes([0x80 | 127]) + struct.pack(">Q", n)
        masc = os.urandom(4)
        self.s.sendall(bytes(cab) + masc + bytes(b ^ masc[i % 4] for i, b in enumerate(dados)))

    def _ler(self, n):
        while len(self.buf) < n:
            parte = self.s.recv(1 << 20)
            if not parte:
                raise ConnectionError("CDP fechado")
            self.buf += parte
        d, self.buf = self.buf[:n], self.buf[n:]
        return d

    def _quadro(self):
        texto = b""
        while True:
            b0, b1 = self._ler(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._ler(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._ler(8))[0]
            texto += self._ler(n)
            if b0 & 0x80:
                return json.loads(texto)

    def _evento(self, m):
        metodo = m.get("method")
        if metodo == "Page.javascriptDialogOpening":
            self.dialogos.append(m["params"].get("message", ""))
            print(f"   [diálogo {time.strftime('%H:%M:%S')}] {self.dialogos[-1][:90]!r} -> "
                  f"{'aceito' if self.aceitar else 'recusado'}", flush=True)
            self.id += 1
            self._enviar(json.dumps({"id": self.id, "method": "Page.handleJavaScriptDialog",
                                     "params": {"accept": self.aceitar}}))
        elif metodo == "Network.requestWillBeSent":
            self.requisicoes.append(m["params"]["request"]["url"])

    def cmd(self, metodo, **params):
        self.id += 1
        meu = self.id
        self._enviar(json.dumps({"id": meu, "method": metodo, "params": params}))
        while True:
            m = self._quadro()
            if m.get("id") == meu:
                if "error" in m:
                    raise RuntimeError(f"{metodo}: {m['error']}")
                return m.get("result", {})
            if "method" in m:
                self._evento(m)

    def js(self, expr, aguardar=True):
        r = self.cmd("Runtime.evaluate", expression=expr, returnByValue=True, awaitPromise=aguardar)
        if "exceptionDetails" in r:
            raise RuntimeError(f"JS: {r['exceptionDetails'].get('text')} {r['exceptionDetails'].get('exception', {}).get('description', '')}")
        return r.get("result", {}).get("value")

    def bombear(self, segundos):
        """Processa eventos (diálogos, rede) por um tempo, sem comando pendente. Só lê um quadro quando há dados
        (select), para um timeout nunca cortar um quadro no meio."""
        import select
        fim = time.time() + segundos
        while time.time() < fim:
            if self.buf or select.select([self.s], [], [], min(0.2, max(0.0, fim - time.time())))[0]:
                self._evento(self._quadro())

    def captura(self, caminho):
        dados = base64.b64decode(self.cmd("Page.captureScreenshot", format="png")["data"])
        with open(caminho, "wb") as f:
            f.write(dados)
        return len(dados)
