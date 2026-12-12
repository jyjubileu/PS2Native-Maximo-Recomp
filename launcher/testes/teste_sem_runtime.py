"""Sem WebView2 Runtime: simula a ausência com WEBVIEW2_BROWSER_EXECUTABLE_FOLDER apontando para uma pasta vazia e confere
a mensagem do exe (download oficial / modo compatível / cancelar). Responde "Cancelar": nada é aberto.

    python -X utf8 -I teste_sem_runtime.py <distribuição> <pasta de teste>
"""
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import time
from pathlib import Path

DIST, BASE = Path(sys.argv[1]), Path(sys.argv[2])
vazia = BASE / "runtime-vazio"
vazia.mkdir(parents=True, exist_ok=True)
u32 = ctypes.WinDLL("user32")
u32.FindWindowW.restype = wt.HWND
u32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
u32.FindWindowExW.restype = wt.HWND
u32.FindWindowExW.argtypes = [wt.HWND, wt.HWND, wt.LPCWSTR, wt.LPCWSTR]
u32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
u32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]

env = dict(os.environ, WEBVIEW2_BROWSER_EXECUTABLE_FOLDER=str(vazia), REX_LAUNCHER_DATA=str(BASE / "dados"))
p = subprocess.Popen([str(DIST / "MaximoReX-Launcher.exe")], env=env)
texto, fim = "", time.time() + 20
while time.time() < fim and not texto:
    h = u32.FindWindowW("#32770", "Maximo ReX Launcher")
    if h:
        s = u32.FindWindowExW(h, None, "Static", None)
        while s:
            b = ctypes.create_unicode_buffer(1024)
            u32.GetWindowTextW(s, b, 1024)
            texto += b.value
            s = u32.FindWindowExW(h, s, "Static", None)
        if texto:
            u32.PostMessageW(h, 0x0111, 2, 0)  # WM_COMMAND IDCANCEL
    time.sleep(0.2)
try:
    p.wait(15)
    saiu = True
except subprocess.TimeoutExpired:
    saiu = False
janela = u32.FindWindowW("MaximoReXLauncher", None)
okk = "WebView2 Runtime não está instalado" in texto and "modo compatível" in texto and saiu and not janela
print(("PASSOU " if okk else "FALHOU ") + f"sem WebView2 Runtime: mensagem exibida, Cancelar encerra sem abrir nada "
      f"(saiu={saiu}, código {p.returncode}).\n   Texto: {texto!r}")
sys.exit(0 if okk else 1)
