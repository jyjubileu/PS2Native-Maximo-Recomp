"""Compara o protótipo ReX Native com o launcher v0.3.2 nas mesmas condições (REX-NATIVE-01, Etapa A).

Para cada execução: tempo até a janela visível (e, na v0.3.2, até a interface carregar, pelo CDP do WebView2), e com o
launcher parado por 5 s: RAM (working set e memória privada somados em toda a árvore de processos), CPU (média de 10 s)
e GPU (contadores "GPU Engine" do Windows, média de 10 s). Nada é gravado nas distribuições: a v0.3.2 usa
REX_LAUNCHER_DATA numa pasta própria e PYTHONDONTWRITEBYTECODE=1.

uso: python medir_desempenho.py <dist v0.3.2> <dist protótipo> <pasta nova de resultados> [execuções=3] [launcher-settings.json]

REX-NATIVE-03 (B4): os dois com o backend, cada um com uma pasta de dados própria semeada com o mesmo launcher-settings.json
(a mesma instalação), e a "interface" do nativo medida até o 1º estado do backend chegar à tela (canal --teste).
"""
import ctypes
import ctypes.wintypes as wt
import json
import shutil
import os
import statistics
import subprocess
import sys
import time
from pathlib import Path

V032, PROTO, SAIDA = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
N = int(sys.argv[4]) if len(sys.argv) > 4 else 3
SEMENTE = Path(sys.argv[5]) if len(sys.argv) > 5 else None
TESTES = Path(r"C:\MaximoRex-Fenix\worktrees\launcher-dialogs\launcher\testes")  # janela_cdp.py (CDP mínimo)
sys.path.insert(0, str(TESTES))
import janela_cdp as J  # noqa: E402

PORTA = 9444
k32, u32 = ctypes.WinDLL("kernel32", use_last_error=True), ctypes.WinDLL("user32", use_last_error=True)
NUCLEOS = os.cpu_count() or 1


class PMC(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t), ("PrivateUsage", ctypes.c_size_t)]


def arvore(raiz):
    procs = J.processos()
    pids, fila = {raiz}, [raiz]
    while fila:
        pai = fila.pop()
        for pid, (_, ppid, _) in procs.items():
            if ppid == pai and pid not in pids:
                pids.add(pid); fila.append(pid)
    return {p: procs[p][0] for p in pids if p in procs}


def amostra(pids):
    ws = priv = cpu = 0
    for pid in pids:
        h = k32.OpenProcess(0x1000 | 0x0010, False, pid)  # QUERY_LIMITED_INFORMATION | VM_READ
        if not h:
            continue
        m = PMC(); m.cb = ctypes.sizeof(PMC)
        if ctypes.WinDLL("psapi").GetProcessMemoryInfo(h, ctypes.byref(m), m.cb):
            ws += m.WorkingSetSize; priv += m.PrivateUsage
        c, e, kt, ut = (wt.FILETIME() for _ in range(4))
        if k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut)):
            cpu += ((kt.dwHighDateTime << 32 | kt.dwLowDateTime) + (ut.dwHighDateTime << 32 | ut.dwLowDateTime)) / 1e7
        k32.CloseHandle(h)
    return ws, priv, cpu


def gpu(pids, segundos=10):
    filtro = "|".join(f"pid_{p}_" for p in pids)
    ps = ("$s = Get-Counter '\\GPU Engine(*)\\Utilization Percentage' -SampleInterval 1 -MaxSamples %d; "
          "$s.CounterSamples | Where-Object { $_.InstanceName -match '%s' } | Group-Object InstanceName | "
          "ForEach-Object { ($_.Group | Measure-Object CookedValue -Sum).Sum } | Measure-Object -Sum | "
          "ForEach-Object { $_.Sum / %d }" % (segundos, filtro, segundos))
    r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, timeout=120)
    try:
        return round(float(r.stdout.strip().replace(",", ".") or 0), 2)
    except ValueError:
        return None


def janela_visivel(pids):
    achou = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, _):
        pid = wt.DWORD()
        u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value in pids and u32.IsWindowVisible(h):
            buf = ctypes.create_unicode_buffer(256)
            u32.GetWindowTextW(h, buf, 256)
            if buf.value == "Maximo ReX Launcher":
                r = wt.RECT(); u32.GetWindowRect(h, ctypes.byref(r))
                achou.append((r.right - r.left, r.bottom - r.top))
        return True
    u32.EnumWindows(cb, 0)
    return achou[0] if achou else None


def medir(nome, cmd, env, cwd):
    t0 = time.perf_counter()
    nativo = nome != "v0.3.2"
    p = subprocess.Popen(cmd, env=env, cwd=str(cwd), stdin=subprocess.PIPE if nativo else None,
                         stdout=subprocess.PIPE if nativo else None, stderr=subprocess.DEVNULL if nativo else None)
    t_janela = t_ui = None
    tam = None
    while time.perf_counter() - t0 < 60:
        tam = janela_visivel(set(arvore(p.pid)) | {p.pid})
        if tam:
            t_janela = time.perf_counter() - t0
            break
        time.sleep(0.02)
    if nome == "v0.3.2":  # a janela abre antes do conteúdo do WebView2: mede também a interface carregada
        c = J.CDP(PORTA)
        while time.perf_counter() - t0 < 60:
            try:
                if c.js("typeof E !== 'undefined' && E !== null && !!E.instalacao"):
                    t_ui = time.perf_counter() - t0
                    break
            except Exception:
                pass
            time.sleep(0.05)
        c.s.close()
    else:  # nativo: canal de teste; a interface está pronta quando o 1º /api/estado chegou (E não nulo)
        while time.perf_counter() - t0 < 60:
            p.stdin.write(b"estado\n"); p.stdin.flush()
            linha = p.stdout.readline()
            while linha and not linha.startswith(b"[teste] "):
                linha = p.stdout.readline()
            if linha and b'"E":null' not in linha:
                t_ui = time.perf_counter() - t0
                break
            time.sleep(0.05)
    time.sleep(5)
    pids = arvore(p.pid)
    ws0, priv0, cpu0 = amostra(pids)
    t1 = time.perf_counter()
    g = gpu(pids)
    ws1, priv1, cpu1 = amostra(pids)
    dt = time.perf_counter() - t1
    r = {"launcher": nome, "janela_ms": round(t_janela * 1000) if t_janela else None,
         "interface_ms": round((t_ui or t_janela) * 1000) if (t_ui or t_janela) else None, "janela_px": tam,
         "processos": sorted(pids.values()), "n_processos": len(pids),
         "ram_ws_mb": round(max(ws0, ws1) / 2**20, 1), "ram_privada_mb": round(max(priv0, priv1) / 2**20, 1),
         "cpu_pct_1nucleo": round((cpu1 - cpu0) / dt * 100, 2), "cpu_pct_total": round((cpu1 - cpu0) / dt * 100 / NUCLEOS, 3),
         "gpu_pct": g}
    subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
    time.sleep(3)
    print(json.dumps(r, ensure_ascii=False), flush=True)
    return r


def main():
    SAIDA.mkdir(parents=True, exist_ok=False)
    base = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_"))}
    for d in ("dados-v032", "dados-native"):
        (SAIDA / d).mkdir()
        if SEMENTE:
            shutil.copy2(SEMENTE, SAIDA / d / "launcher-settings.json")
    env032 = dict(base, REX_LAUNCHER_DATA=str(SAIDA / "dados-v032"), PYTHONDONTWRITEBYTECODE="1",
                  WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=f"--remote-debugging-port={PORTA}")
    casos = {"v0.3.2": ([str(V032 / "MaximoReX-Launcher.exe")], env032, SAIDA),
             "native": ([str(PROTO / "MaximoReX-Native.exe"), "--tamanho", "1440x812", "--teste"],
                        dict(base, REX_LAUNCHER_DATA=str(SAIDA / "dados-native")), SAIDA)}
    res = []
    for i in range(N):
        for nome in ("v0.3.2", "native") if i % 2 == 0 else ("native", "v0.3.2"):
            res.append(medir(nome, *casos[nome]))
    resumo = {}
    for nome in casos:
        rs = [r for r in res if r["launcher"] == nome]
        resumo[nome] = {k: statistics.median([r[k] for r in rs if r[k] is not None]) for k in
                        ("janela_ms", "interface_ms", "ram_ws_mb", "ram_privada_mb", "cpu_pct_1nucleo", "cpu_pct_total", "gpu_pct", "n_processos")
                        if any(r[k] is not None for r in rs)}
        resumo[nome]["processos"] = rs[0]["processos"]; resumo[nome]["janela_px"] = rs[0]["janela_px"]
    (SAIDA / "resultado.json").write_text(json.dumps({"execucoes": res, "mediana": resumo}, indent=2, ensure_ascii=False) + "\n",
                                         encoding="utf-8")
    print(json.dumps(resumo, indent=1, ensure_ascii=False))


if __name__ == "__main__":
    main()
