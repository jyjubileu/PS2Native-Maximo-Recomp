"""Teste automatizado da janela do ReX Native (REX-NATIVE-03, B4): a porta do teste_janela.py da v0.3.2 (55 conferências).

    python -X utf8 -I teste_janela_nativo.py <distribuição nativa> <pasta de teste> <iso original> <pasta de capturas>

Abre o MaximoReX-Native.exe da distribuição com uma pasta de dados própria (REX_LAUNCHER_DATA) e o canal de teste do host
(--teste: comandos pelo stdin, estado pelo stdout; o lugar do CDP do WebView2). Clica na interface como o jogador.
Escreve só na <pasta de teste>; nada é apagado. Abre o jogo por alguns segundos (JOGAR) e o fecha no fim.

Equivalências com a v0.3.2: as conferências do navegador (requisições locais, navegação externa, window.open, diálogos do
navegador, Edge convencional) viram conferências de que não há navegador nem rede (nenhum processo do WebView2/Edge,
nenhum socket TCP dos processos do launcher, nenhum WebView2Loader.dll); o DPI emulado pelo CDP vira tamanhos de janela em
pixels físicos equivalentes (o host desenha em pixels físicos).
"""
import ctypes
import hashlib
import json
import os
import queue
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import janela_cdp as J  # noqa: E402  (só os utilitários Win32 e de processos)

DIST, BASE, ISO_ORIG, CAPT = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
BASE.mkdir(parents=True, exist_ok=True)
CAPT.mkdir(parents=True, exist_ok=True)
EXE = DIST / "MaximoReX-Native.exe"
TITULO = "Maximo ReX Launcher"
SR = os.environ.get("SystemRoot", r"C:\Windows")
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_"))}
ENV.update(PATH=os.pathsep.join([SR + r"\System32", SR, SR + r"\System32\WindowsPowerShell\v1.0"]),
           REX_LAUNCHER_DATA=str(BASE / "dados"))
DESTINO = DIST / "jogo"  # instalação portátil (REX-NATIVE-04): pasta fixa ao lado do exe
ISO = BASE / "ISOs Ação" / "Máximo vs Zin.iso"  # caminho com espaço e acento
resultados = []
u32 = J.u32
u32.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong)]


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)
    return cond


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


class Nativo:
    """O exe com o canal de teste: cmd() manda uma linha e devolve a resposta JSON."""

    def __init__(self):
        self.p = subprocess.Popen([str(EXE), "--teste"], env=ENV, cwd=str(BASE), stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.fila = queue.Queue()
        threading.Thread(target=self._ler, daemon=True).start()

    def _ler(self):
        for b in iter(self.p.stdout.readline, b""):
            linha = b.decode("utf-8", "replace").rstrip()
            if not linha.startswith("[teste] "):  # diagnóstico do host (ex.: [change]) para o log do teste
                with (BASE / "saida-exe.log").open("a", encoding="utf-8") as f:
                    f.write(f"{time.strftime('%H:%M:%S')} pid {self.p.pid}: {linha}\n")
            if linha.startswith("[teste] "):
                self.fila.put(json.loads(linha[8:]))

    def cmd(self, linha, limite=15):
        self.p.stdin.write((linha + "\n").encode("utf-8"))
        self.p.stdin.flush()
        return self.fila.get(timeout=limite)

    def estado(self):
        return self.cmd("estado")

    def esperar(self, cond, limite, passo=0.5):
        fim = time.time() + limite
        while time.time() < fim:
            try:
                e = self.estado()
                if e["E"] and cond(e):
                    return True
            except (queue.Empty, OSError, KeyError, TypeError):
                pass
            time.sleep(passo)
        return False


def janela(pid, espera=30.0):
    fim = time.time() + espera
    while time.time() < fim:
        h = u32.FindWindowW(None, TITULO)
        while h:
            dono = ctypes.c_ulong()
            u32.GetWindowThreadProcessId(h, ctypes.byref(dono))
            if dono.value == pid and u32.IsWindowVisible(h):
                return h
            h = u32.FindWindowExW(None, h, None, TITULO)
        time.sleep(0.2)
    return None


u32.FindWindowExW.restype = ctypes.c_void_p
u32.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
LANCADOS = set()


def abrir():
    n = Nativo()
    LANCADOS.add(n.p.pid)
    h = janela(n.p.pid)
    n.esperar(lambda e: bool(e["E"]["instalacao"]), 30)
    LANCADOS.update(J.descendentes(n.p.pid))
    return n, h


def situacao(n):
    return n.estado()["E"]["instalacao"]["instalacao"]["situacao"]


def tcp_dos(pids):
    r = subprocess.run(["netstat", "-ano", "-p", "TCP"], capture_output=True, text=True, errors="replace")
    return [l.split() for l in r.stdout.splitlines() if l.split()[-1:] and l.split()[-1].isdigit() and int(l.split()[-1]) in pids]


def fechar_pela_barra(n, limite=40):
    n.cmd("clicar jan-fechar")
    try:
        n.p.wait(limite)
        return True
    except subprocess.TimeoutExpired:
        return False


def captura(nome, h):  # quadro da janela pelo Win32 (PrintWindow): a área cliente do host
    import ctypes.wintypes as wt
    g32 = ctypes.WinDLL("gdi32")
    l, t, r, b = J.retangulo(h, cliente=True)
    w, hh = r - l, b - t
    u32.GetDC.restype = ctypes.c_void_p
    u32.GetDC.argtypes = [ctypes.c_void_p]
    g32.CreateCompatibleDC.restype = ctypes.c_void_p
    g32.CreateCompatibleDC.argtypes = [ctypes.c_void_p]
    g32.CreateCompatibleBitmap.restype = ctypes.c_void_p
    g32.CreateCompatibleBitmap.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    g32.SelectObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    u32.PrintWindow.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    dc = u32.GetDC(h)
    mem = g32.CreateCompatibleDC(dc)
    bmp = g32.CreateCompatibleBitmap(dc, w, hh)
    g32.SelectObject(mem, bmp)
    u32.PrintWindow(h, mem, 3)
    cab = (ctypes.c_byte * 40)()
    ctypes.memmove(cab, (ctypes.c_int * 10)(40, w, -hh, 0x00200001, 0, 0, 0, 0, 0, 0), 40)
    px = (ctypes.c_ubyte * (w * hh * 4))()
    g32.GetDIBits.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    g32.GetDIBits(mem, bmp, 0, hh, px, cab, 0)
    import struct
    import zlib
    linhas = b"".join(b"\0" + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(hh))
    linhas = bytearray(linhas)
    for y in range(hh):  # BGRA -> RGBA
        base = y * (w * 4 + 1) + 1
        linhas[base:base + w * 4:4], linhas[base + 2:base + w * 4:4] = linhas[base + 2:base + w * 4:4], linhas[base:base + w * 4:4]
        linhas[base + 3:base + w * 4:4] = b"\xff" * w

    def bloco(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    png = b"\x89PNG\r\n\x1a\n" + bloco(b"IHDR", struct.pack(">IIBBBBB", w, hh, 8, 6, 0, 0, 0)) + \
        bloco(b"IDAT", zlib.compress(bytes(linhas), 6)) + bloco(b"IEND", b"")
    (CAPT / f"janela-{nome}.png").write_bytes(png)


t0 = time.time()
ISO.parent.mkdir(parents=True, exist_ok=True)
if not ISO.exists():
    try:
        os.link(ISO_ORIG, ISO)  # mesmo conteúdo sem copiar 1,2 GB
    except OSError:
        shutil.copy2(ISO_ORIG, ISO)

# ---------- 1. abertura ----------
n, h = abrir()
p = n.p
ok(h and J.titulo(h) == TITULO, f"janela própria aberta pelo exe em {time.time() - t0:.1f} s")
e = n.estado()
ok(e["barra_visivel"] and e["barra"][3] > 0, "barra de título do kit visível")
ok("v1.0.0" in e["rodape"], f"versão no rodapé ({e['rodape']})")
filhos = J.descendentes(p.pid)
nomes = sorted({v[0].lower() for v in filhos.values()})
ok(set(nomes) <= {"python.exe", "conhost.exe"} and "python.exe" in nomes,  # conhost: console oculto do backend
   f"processos filhos: {nomes} (sem WebView2 nem Edge)")
ok(any("--ipc" in v[2] and str(DIST) in v[2] for v in filhos.values()), "backend é o Python da distribuição (--ipc)")

# ---------- 2. offline e sem servidor HTTP ----------
pids = {p.pid, *filhos}
n.cmd("atualizar")
time.sleep(2)
conexoes = tcp_dos(pids)
ok(not conexoes, f"nenhum socket TCP dos processos do launcher, nem servidor HTTP ({conexoes[:3]})")
ok(not (DIST / "WebView2Loader.dll").exists() and not (DIST / "MaximoReX-Launcher.exe").exists()
   and not (DIST / "launcher" / "ui" / "index.html").exists(), "distribuição sem WebView2 e sem a página web")

# ---------- 3. instância única ----------
p2 = subprocess.Popen([str(EXE)], env=ENV, cwd=str(BASE))
try:
    p2.wait(10)
    ok(p2.returncode == 0 and janela(p.pid, 2) == h and not J.descendentes(p2.pid), "segunda abertura só traz a janela existente para a frente")
except subprocess.TimeoutExpired:
    ok(False, "segunda instância não encerrou")
    p2.kill()

# ---------- 4. abas ----------
for pg in ("jogar", "graficos", "controles", "mods", "inicio"):
    n.cmd(f"aba {pg}")
    time.sleep(0.4)
    e = n.estado()
    ok(e["pagina"] == pg and e["pagina_visivel"] == f"pg-{pg}", f"aba {pg}")

# ---------- 5. controles da janela ----------
n.cmd("clicar jan-maximizar"); time.sleep(1.0)
ok(u32.IsZoomed(h) and n.estado()["maximizada"], "maximizar (ícone troca para restaurar)")
n.cmd("clicar jan-maximizar"); time.sleep(1.0)
ok(not u32.IsZoomed(h) and not n.estado()["maximizada"], "restaurar")
n.cmd("clicar jan-minimizar"); time.sleep(1.0)
ok(u32.IsIconic(h), "minimizar")
u32.ShowWindow(h, 9); time.sleep(1.0)
ok(not u32.IsIconic(h), "restaurar da barra de tarefas")
l, t, r, b = J.retangulo(h)
ok(J.hit_test(h, (l + r) // 2, t + 1) == J.HTTOP, "borda superior redimensiona (HTTOP)")


# ---------- 6. redimensionamento e escalas (pixels físicos) ----------
def confere(nome):
    time.sleep(0.8)
    L = n.estado()
    w, hh = L["janela"]
    s = L["escala"]
    tl, tt, tw, th = L["tela"]
    bh = L["barra"][3]
    dentro = tl >= -1 and tl + tw <= w + 1 and tt + th <= hh + 1 and abs(tt - bh - (hh - 942 * s) / 2) <= 1.5
    ok(dentro and abs(bh - 48 * s) < 1.5 and abs(s - min(w / 1670, hh / 942)) < 0.002,
       f"{nome}: janela {w}x{hh}, escala {s:.3f}, barra {bh:.1f}px, canvas inteiro visível")
    captura(nome, h)


# 1536x864 e 1707x960 = 1080p a 125% e 1440p a 150% em pixels lógicos; o host desenha em pixels físicos
for nome, (w, hh) in {"1080p": (1920, 1080), "1440p": (2560, 1440), "1366x768": (1366, 768),
                      "1536x864": (1536, 864), "1707x960": (1707, 960)}.items():
    u32.SetWindowPos(h, None, 0, 0, w, hh, 0x0004 | 0x0010)
    confere(nome)
u32.SetWindowPos(h, None, 0, 0, 1440, 812, 0x0004 | 0x0010)

# ---------- 7. sem navegador ----------
procs = J.processos()
ok(not any(v[0].lower() in ("msedgewebview2.exe", "msedge.exe") and (pid in LANCADOS or v[1] in LANCADOS) for pid, v in procs.items()),
   "nenhum processo do WebView2 ou do Edge na árvore do launcher")
ok(not [pid for pid, v in J.descendentes(p.pid, procs).items() if v[0].lower() not in ("python.exe", "conhost.exe")],
   "a árvore do launcher é só o exe e o Python do backend")

# ---------- 8. ISO e instalação pela interface ----------
n.cmd("aba jogar")
n.cmd(f"valor j-iso {ISO}")
n.cmd("clicar btn-verificar")
ok(n.esperar(lambda e: e["E"]["instalacao"]["iso"]["estado"] == "verificada", 120), "ISO conferida pela interface (caminho com espaço e acento)")
ok(n.estado()["E"]["instalacao"]["instalacao"]["destino"] == str(DESTINO), "pasta de instalação portátil: jogo, ao lado do exe")
n.cmd("clicar btn-instalar")
amostras, t_inst = [], time.time()
while time.time() - t_inst < 1200:
    time.sleep(1.0)
    i = n.estado()["E"]["instalacao"]["instalacao"]
    if i["situacao"] == "em_andamento":
        amostras.append((round(i["progresso"], 3), i["etapa"]))
    elif amostras:
        break
progs = [a for a, _ in amostras]
ok(situacao(n) == "instalada", f"instalação pela interface: {situacao(n)} em {time.time() - t_inst:.0f} s")
log_inst = Path(n.estado()["E"]["instalacao"]["instalacao"]["log"]).read_text(encoding="utf-8", errors="replace")
etapas_log = [l.split("etapa: ")[1].split(" ")[0] for l in log_inst.splitlines() if l.startswith("===") and "etapa: " in l]
ok(progs == sorted(progs) and [x for x in etapas_log if x != "baixar"] == ["dependencias", "extrair", "recompilador", "traduzir", "compilar", "ganchos", "finalizar"],
   f"progresso real e crescente: {len(amostras)} amostras na interface; etapas no log: {etapas_log}")
captura("instalado", h)

# ---------- 9. configurações e saves ----------
n.cmd("aba inicio")
n.cmd("valor sel-idioma italian")
ok(n.esperar(lambda e: e["E"]["config"]["valores"].get("language") == "italian", 10), "idioma do jogo gravado pela interface")
saves = DESTINO / "saves"
(saves / "maximo.ps2").write_bytes(b"REX-TESTE-NATIVO" + os.urandom(2048))
hashes_saves = {q.name: sha(q) for q in saves.iterdir() if q.is_file()}

# ---------- 10. reparo pela interface ----------
exe_jogo = DESTINO / "build" / "native" / "ps2run.exe"
exe_jogo.rename(exe_jogo.with_name("ps2run.exe.teste-nativo"))
n.cmd("atualizar")
n.cmd("aba jogar")
time.sleep(2)
n.cmd("clicar btn-reparar")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento", 10)
ok(n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "instalada", 300) and exe_jogo.is_file(),
   "reparo pela interface refez o executável")

# ---------- 11. diálogos do Maximo ReX: reinstalar, cancelar e fechar durante a reinstalação ----------
vistos = []
n.cmd("focar btn-reinstalar")
n.cmd("clicar btn-reinstalar")
ok(n.esperar(lambda e: e["dialogo"] and e["dialogo_chave"] == "reinstalar", 10), "reinstalar abre o diálogo do Maximo ReX")
d = n.estado(); vistos.append(d)
ok(d["foco"] == "#dialogo-nao", f"foco inicial na opção que não muda nada ({d['foco']})")
n.cmd("tecla tab"); time.sleep(0.3); f1 = n.estado()["foco"]
n.cmd("tecla tab"); time.sleep(0.3); f2 = n.estado()["foco"]
n.cmd("aba graficos"); time.sleep(0.3)
ok((f1, f2) == ("#dialogo-sim", "#dialogo-nao") and n.estado()["pagina"] == "jogar",
   f"Tab fica nos botões e o resto da interface não responde ({f1}, {f2})")
n.cmd("clicar dialogo-nao"); time.sleep(1.5)
d = n.estado()
ok(not d["dialogo"] and situacao(n) == "instalada" and d["foco"] == "#btn-reinstalar",
   f"Voltar não reinstala e devolve o foco ao botão (foco={d['foco']})")
n.cmd("clicar btn-reinstalar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("clicar dialogo-sim")
ok(n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento"
             and e["E"]["instalacao"]["instalacao"]["etapa"] != "verificar", 300), "reinstalação começou (confirmação no diálogo)")
n.cmd("clicar btn-cancelar")
ok(n.esperar(lambda e: e["dialogo"] and e["dialogo_chave"] == "cancelar", 10), "cancelar a instalação abre o diálogo")
vistos.append(n.estado())
n.cmd("tecla esc"); time.sleep(1.5)
ok(not n.estado()["dialogo"] and situacao(n) == "em_andamento", "Esc no diálogo de cancelar mantém a instalação")
# cancelar de fato, com o mouse no texto do botão (o caminho do relato manual): resposta imediata e interface responsiva
n.cmd("clicar btn-cancelar")
n.esperar(lambda e: e["dialogo"] and e["dialogo_chave"] == "cancelar", 10)
t_c = time.time()
n.cmd("mouse #dialogo-sim 0 0.5 0.5")
# linha do tempo a cada ~20 ms: o diálogo fecha, "Cancelando…" (enquanto o backend encerra os processos) e o estado final
atrasos, t_fechou, viu_cancelando = [], None, False
while time.time() - t_c < 120:
    t1 = time.time()
    e = n.estado()
    atrasos.append(time.time() - t1)
    if t_fechou is None and not e["dialogo"]:
        t_fechou = time.time() - t_c
    viu_cancelando |= e["cancelando"] and "Cancelando" in e["inst_estado"]
    if t_fechou is not None and e["E"]["instalacao"]["instalacao"]["situacao"] != "em_andamento" and not e["cancelando"]:
        break
    time.sleep(0.02)
ok(t_fechou is not None and t_fechou < 0.5,
   f"cancelar pelo texto do botão: o diálogo fecha em {(t_fechou or 0) * 1000:.0f} ms"
   f" ({'Cancelando… visto' if viu_cancelando else 'o cancelamento terminou antes da 1ª amostra'})")
ok(max(atrasos) < 1.0 and e["E"]["instalacao"]["instalacao"]["situacao"] == "instalada" and "mantida" in e["inst_estado"],
   f"durante o cancelamento ({time.time() - t_c:.1f} s) a interface respondeu (pior resposta {max(atrasos) * 1000:.0f} ms) "
   f"e mostra o estado real: {e['inst_estado'][:80]}")
n.cmd("clicar btn-reinstalar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("clicar dialogo-sim")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento"
          and e["E"]["instalacao"]["instalacao"]["etapa"] != "verificar", 300)
filhos = J.descendentes(p.pid)
u32.PostMessageW(h, J.WM_CLOSE, 0, 0)  # Alt+F4
ok(n.esperar(lambda e: e["dialogo"] and e["dialogo_chave"] == "fechar", 10), "fechar com instalação em andamento abre o diálogo")
d = n.estado(); vistos.append(d)
ok("instalação está em andamento" in d["dialogo_texto"], "o jogador foi avisado antes de fechar")
n.cmd("clicar dialogo-nao")
time.sleep(10)
ok(p.poll() is None and not u32.FindWindowW("#32770", TITULO) and situacao(n) == "em_andamento",
   "Continuar instalando mantém o launcher aberto, sem caixa nativa")
n.cmd("clicar jan-fechar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("clicar jan-fechar"); time.sleep(1)
ok(p.poll() is None and n.estado()["dialogo_chave"] == "fechar", "segundo clique no X não duplica o diálogo nem fecha")
ok(not u32.FindWindowW("#32770", TITULO), "nenhuma caixa de diálogo do sistema (só o diálogo do Maximo ReX)")
ok(not any(s in (v["dialogo_titulo"] + v["dialogo_texto"]).lower() for v in vistos for s in ("127.0.0.1", "localhost", "http")),
   "os diálogos não mostram endereço local")
n.cmd("clicar dialogo-sim")
try:
    p.wait(60)
    saiu = True
except subprocess.TimeoutExpired:
    saiu = False
ok(saiu, "Fechar mesmo assim: saída limpa durante a reinstalação")
time.sleep(2)
vivos2 = {filhos[p][0] for p in set(filhos) & set(J.processos())}
for _ in range(8):  # taskkill /T /F é assíncrono numa árvore grande (compilação em andamento)
    vivos = set(filhos) & set(J.processos())
    if not vivos:
        break
    time.sleep(1)
ok(not vivos, f"backend e processos da instalação encerrados ({len(filhos)} processos filhos; vivos aos 2 s: "
   f"{sorted(vivos2) or 'nenhum'}; aos 10 s: {sorted(filhos[p][0] for p in vivos) or 'nenhum'})")
estado = json.loads((DESTINO / "instalacao.json").read_text(encoding="utf-8"))
ok(estado.get("estado") == "instalada" and exe_jogo.is_file(), f"reinstalação interrompida: instalação anterior mantida ({estado.get('aviso')})")
ok({q.name: sha(q) for q in saves.iterdir() if q.is_file()} == hashes_saves, "saves e configurações intactos")

# ---------- 12. reabrir: persistência ----------
n, h = abrir()
p = n.p
e = n.estado()
ok(e["E"]["config"]["valores"].get("language") == "italian" and e["E"]["instalacao"]["instalacao"]["destino"] == str(DESTINO),
   "ao reabrir: idioma do jogo e pasta de instalação preservados")
ok(situacao(n) == "instalada" and e["E"]["instalacao"]["pronto"], "ao reabrir: instalação reconhecida e JOGAR liberado")

# ---------- 13. JOGAR; fechar o launcher não fecha o jogo ----------
alheios = set(J.processos())  # um jogo que o usuário já tenha aberto não pode ser fechado aqui
n.cmd("clicar btn-jogar")
ok(n.esperar(lambda e: e["E"]["jogo"]["rodando"], 30), "JOGAR abriu o jogo")
time.sleep(8)
ok(n.estado()["E"]["config"]["valores"] and n.cmd("valor sel-idioma english")["ok"] and
   (time.sleep(2) or n.estado()["E"]["config"]["valores"].get("language") == "italian"), "configurações travadas com o jogo aberto")
jogo = [pid for pid, v in J.processos().items() if v[0].lower() == "ps2run.exe" and pid not in alheios]
ok(fechar_pela_barra(n), "launcher fechado com o jogo aberto")
time.sleep(3)
ok(jogo and all(pid in J.processos() for pid in jogo), f"o jogo continua aberto depois de fechar o launcher (pid {jogo})")
for pid in jogo:
    subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True)

# ---------- 14. Alt+F4 / fechar pela barra de tarefas (WM_CLOSE) ----------
n, h = abrir()
p = n.p
filhos = J.descendentes(p.pid)
u32.PostMessageW(h, J.WM_CLOSE, 0, 0)
try:
    p.wait(30)
    ok(True, "WM_CLOSE (Alt+F4, barra de tarefas) fecha pelo mesmo caminho")
except subprocess.TimeoutExpired:
    ok(False, "WM_CLOSE não fechou")
time.sleep(2)
ok(not (set(filhos) & set(J.processos())), "nenhum processo do launcher ficou para trás")

# ---------- 15. logs e __pycache__ ----------
logs = list((BASE / "dados" / "logs").glob("launcher-*-ipc.log"))
ok(len(logs) >= 3, f"logs do backend gravados ({len(logs)} sessões)")
ok(not list(DIST.rglob("__pycache__")), "nenhum __pycache__ na distribuição")

print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} passaram em {time.time() - t0:.0f} s")
(BASE / "resultado.json").write_text(json.dumps(resultados, ensure_ascii=False, indent=1), encoding="utf-8")
sys.exit(0 if all(c for c, _ in resultados) else 1)
