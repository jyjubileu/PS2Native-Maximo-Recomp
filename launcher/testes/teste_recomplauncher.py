"""Teste dos modos sem janela do RecompLauncher (recomplauncher.json): --prepare e --play, chamados como ele chama.

    python -X utf8 -I teste_recomplauncher.py <cópia da distribuição, sem instalação> <iso> [--jogar]

Instala de verdade e ABRE o jogo por alguns segundos. Cobre: arquivo errado, jogo não instalado, cancelar no meio (encerra o processo,
como o Cancel), retomar, "Already built", jogar, fechar e nada gravado fora da pasta. --jogar: só a parte de jogar, numa cópia já instalada.
"""
import ctypes
import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

DIST, ISO = Path(sys.argv[1]), Path(sys.argv[2])
EXE = DIST / "MaximoReX-Native.exe"
TMP = DIST / ".recomplauncher-tmp"
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_", "REX_"))}
SR = os.environ["SystemRoot"]
ENV |= {"PATH": rf"{SR}\System32;{SR}", "RECOMPLAUNCHER": "1", "RECOMPLAUNCHER_MODE": "desktop",
        "RECOMPLAUNCHER_DATA": str(DIST / "recompdata"), "TEMP": str(TMP), "TMP": str(TMP)}
FORA = [Path(os.environ["LOCALAPPDATA"]) / "MaximoReX", Path(os.environ["APPDATA"]) / "MaximoReX"]
PERFIL = json.loads((DIST / "recomplauncher.json").read_text(encoding="utf-8"))
resultados = []


def ok(c, m):
    resultados.append(bool(c))
    print(("PASSOU " if c else "FALHOU ") + m, flush=True)


def comando(parte, iso):
    return [str(DIST / PERFIL[parte]["program"][0]), *(a.replace("{input:game}", str(iso)) for a in PERFIL[parte]["args"])]


def abrir(parte, iso):
    TMP.mkdir(exist_ok=True)
    return subprocess.Popen(comando(parte, iso), env=ENV, cwd=SR, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def rodar(parte, iso):
    p = abrir(parte, iso)
    saida = p.communicate()[0].decode("utf-8")  # estrito: o RecompLauncher lê UTF-8
    return p.returncode, saida.splitlines()


def da_pasta():
    """Processos cujo executável está dentro da distribuição."""
    r = subprocess.run(["powershell", "-NoProfile", "-Command", "[Console]::OutputEncoding = [Text.Encoding]::UTF8; Get-Process | ForEach-Object { $_.Path }"],
                       capture_output=True, encoding="utf-8", check=True)
    return [x for x in r.stdout.splitlines() if x.lower().startswith(str(DIST).lower())]


foto = lambda: sorted((str(p), p.stat().st_mtime_ns) for f in FORA if f.exists() for p in f.rglob("*"))
antes = foto()
done = Path(PERFIL["prepare"]["done"][0].replace("{install}", str(DIST)))
if "--jogar" not in sys.argv:
    ok(not done.exists(), "cópia sem instalação")

    errado = DIST.parent / "outro disco.iso"
    errado.write_bytes(b"\0" * 4_000_000)
    c, s = rodar("prepare", errado)
    ok(c != 0 and any(x.startswith("wrong-input game ") and len(x) > 30 for x in s), f"--prepare com arquivo errado: código {c}, {s[-1:]}")
    c, s = rodar("prepare", DIST.parent / "não existe.iso")
    ok(c != 0 and any(x.startswith("wrong-input game ") for x in s), f"--prepare com arquivo ausente: código {c}, {s[-1:]}")
    c, s = rodar("start", errado)
    ok(c == 40, f"--play com o disco errado: código {c}, {s[-1:]}")
    c, s = rodar("start", ISO)
    ok(c == 41, f"--play sem o jogo instalado: código {c}, {s[-1:]}")
    errado.unlink()

    p = abrir("prepare", ISO)
    for linha in p.stdout:  # cancela durante a compilação
        linha = linha.decode("utf-8").rstrip()
        if linha.startswith("progress") and float(linha.split()[1]) > 0.7:
            break
    p.kill()
    p.wait()
    time.sleep(3)
    ok(not da_pasta(), f"cancelado em '{linha}': nenhum processo da pasta continua {da_pasta()[:3]}")
    ok(not done.exists() or json.loads((DIST / "jogo/instalacao.json").read_text(encoding="utf-8"))["estado"] != "instalada", "cancelado não parece pronto")

    t = time.time()
    c, s = rodar("prepare", ISO)
    prog = [float(x.split()[1]) for x in s if x.startswith("progress")]
    ok(c == 0 and done.is_file(), f"--prepare depois do cancelamento: código {c}, {time.time() - t:.0f} s, {s[-1:]}")
    ok(prog == sorted(prog) and prog[-1] == 1 and all(0 <= x <= 1 for x in prog), f"progresso crescente de 0 a 1 ({len(prog)} linhas)")
    t = time.time()
    c, s = rodar("prepare", ISO)
    ok(c == 0 and s[-1] == "progress 1 Already built" and time.time() - t < 15, f"de novo: {s[-1:]} em {time.time() - t:.1f} s")

p = abrir("start", ISO)
saida = []
threading.Thread(target=lambda: saida.extend(p.stdout), daemon=True).start()
time.sleep(20)
jogo = [x for x in da_pasta() if x.lower().endswith("ps2run.exe")]
ok(p.poll() is None and len(jogo) == 1, f"--play abriu o jogo e espera por ele {jogo}")
u = ctypes.windll.user32
alvo = []


@ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
def janela(h, _):
    pid = ctypes.c_ulong()
    u.GetWindowThreadProcessId(ctypes.c_void_p(h), ctypes.byref(pid))
    k = ctypes.windll.kernel32
    a = k.OpenProcess(0x1000, False, pid.value)
    b, n = ctypes.create_unicode_buffer(1024), ctypes.c_ulong(1024)
    if a and k.QueryFullProcessImageNameW(a, 0, b, ctypes.byref(n)) and jogo and b.value.lower() == jogo[0].lower() and u.IsWindowVisible(ctypes.c_void_p(h)):
        alvo.append(h)
    k.CloseHandle(a)
    return True


ctypes.windll.kernel32.OpenProcess.restype = ctypes.c_void_p
ctypes.windll.kernel32.QueryFullProcessImageNameW.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_wchar_p, ctypes.c_void_p]
ctypes.windll.kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
u.EnumWindows(janela, None)
for h in alvo:
    u.PostMessageW(ctypes.c_void_p(h), 0x0010, None, None)  # WM_CLOSE, como o X da janela
try:
    c = p.wait(30)
except subprocess.TimeoutExpired:
    c = None
    p.kill()
ok(alvo and c == 0, f"fechar a janela do jogo encerra o --play com código {c}")
time.sleep(1)
ok(not da_pasta(), "nenhum processo da pasta continua")
ini = DIST / "jogo/saves/rex-settings.ini"
ok(ini.is_file() and Path(PERFIL["config"][0]["file"][0]["path"].replace("{install}", str(DIST))) == ini, "rex-settings.ini no lugar que o perfil diz")

p = abrir("start", ISO)  # Close Game: encerra só o processo que o RecompLauncher abriu
time.sleep(12)
aberto = da_pasta()
p.kill()
p.wait()
time.sleep(3)
ok(any(x.lower().endswith("ps2run.exe") for x in aberto) and not da_pasta(), "encerrar o --play encerra o jogo junto")
ok(foto() == antes, "nada gravado em AppData")
novos = sorted(x.name for x in DIST.iterdir() if x.name in ("jogo", "dados", "recompdata", "Musica"))
print("pastas criadas:", novos)
print(f"\n{sum(resultados)}/{len(resultados)}")
sys.exit(0 if all(resultados) else 1)
