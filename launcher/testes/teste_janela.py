"""Teste automatizado da janela própria (REX-LAUNCHER-NATIVE-01), pela interface real dentro do WebView2.

    python -X utf8 -I teste_janela.py <distribuição> <pasta de teste> <iso original> <pasta de capturas>

Abre o MaximoReX-Launcher.exe da distribuição com uma pasta de dados própria (REX_LAUNCHER_DATA) e o CDP numa porta local
(WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS). Clica na interface como o jogador. Escreve só na <pasta de teste>; nada é apagado.
Abre o jogo por alguns segundos (botão JOGAR) e fecha o processo do jogo no fim.
"""
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import janela_cdp as J  # noqa: E402

DIST, BASE, ISO, CAPT = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
BASE.mkdir(parents=True, exist_ok=True)
CAPT.mkdir(parents=True, exist_ok=True)
EXE = DIST / "MaximoReX-Launcher.exe"
PORTA = 9333
SR = os.environ.get("SystemRoot", r"C:\Windows")
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_"))}
ENV.update(PATH=os.pathsep.join([SR + r"\System32", SR, SR + r"\System32\WindowsPowerShell\v1.0"]),
           REX_LAUNCHER_DATA=str(BASE / "dados"), WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=f"--remote-debugging-port={PORTA}")
DESTINO = BASE / "Jogos Ação" / "Máximo ReX"
resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)
    return cond


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


LANCADOS = set()  # PIDs do exe do launcher e dos processos dele vistos no teste (evidência para a origem do Edge)


def abrir():
    p = subprocess.Popen([str(EXE)], env=ENV, cwd=str(BASE))
    LANCADOS.add(p.pid)
    h = J.janela()
    LANCADOS.update(J.descendentes(p.pid))
    c = J.CDP(PORTA)
    c.cmd("Page.enable")  # sem isso os diálogos (confirm) não chegam ao teste
    esperar(c, "typeof E !== 'undefined' && E !== null && !!E.instalacao", 30)
    return p, h, c


def esperar(c, expr, limite, passo=0.5):
    fim = time.time() + limite
    while time.time() < fim:
        try:
            if c.js(expr):
                return True
        except RuntimeError:
            pass
        c.bombear(passo)
    return False


def situacao(c):
    return c.js("E && E.instalacao.instalacao.situacao")


def clicar(c, sel):
    c.js(f"document.querySelector({json.dumps(sel)}).click()", aguardar=False)


def preencher(c, sel, valor):
    c.js(f"(() => {{ const e = document.querySelector({json.dumps(sel)}); e.value = {json.dumps(valor)};"
         f" e.dispatchEvent(new Event('input', {{bubbles: true}})); e.dispatchEvent(new Event('change', {{bubbles: true}})); }})()")


def fechar_pela_barra(p, c, limite=40):
    clicar(c, "#jan-fechar")
    try:
        c.bombear(2)
    except (ConnectionError, OSError):
        pass
    try:
        p.wait(limite)
        return True
    except subprocess.TimeoutExpired:
        return False


def edge_convencional():
    return {pid for pid, v in J.processos().items() if v[0].lower() == "msedge.exe"}


def origem_edge(pid, procs, antes):
    """Sobe a árvore de processos de um msedge.exe novo. 'launcher' se a cadeia passa por um processo do launcher
    (PID registrado no teste ou linha de comando com a pasta da distribuição); 'usuario' se a cadeia chega a um
    Edge que já existia antes do teste ou a um processo vivo alheio ao launcher (ex.: explorer.exe); 'indeterminado'
    se a cadeia se perde num pai que já terminou e não é do launcher (conta como falha)."""
    cadeia, atual, visto = [], pid, set()
    while atual in procs and atual not in visto:
        visto.add(atual)
        nome, ppid, cmd = procs[atual]
        cadeia.append(f"{nome}:{atual}")
        if atual in LANCADOS or str(DIST).lower() in cmd.lower():
            return "launcher", cadeia
        if atual != pid and nome.lower() == "msedge.exe" and atual in antes:
            return "usuario", cadeia
        if nome.lower() != "msedge.exe":
            return "usuario", cadeia
        atual = ppid
    if atual in LANCADOS:
        return "launcher", cadeia + [f"(pai {atual} do launcher, já encerrado)"]
    return "indeterminado", cadeia + [f"(pai {atual} encerrado)"]


edge_antes = edge_convencional()
t0 = time.time()

# ---------- 1. abertura ----------
p, h, c = abrir()
ok(h and J.titulo(h) == "Maximo ReX Launcher", f"janela própria aberta pelo exe em {time.time() - t0:.1f} s")
ok(c.js("document.body.classList.contains('nativo') && !$('#barra-titulo').hidden"), "barra de título do kit visível")
ok("v0.9.0" in c.js("$('#rodape-versao').textContent"), "versão 0.7.0 no rodapé")
filhos = J.descendentes(p.pid)
nomes = sorted({v[0].lower() for v in filhos.values()})
ok("python.exe" in nomes and "msedgewebview2.exe" in nomes and "msedge.exe" not in nomes,
   f"processos filhos: {nomes}")
ok(any("--nativo" in v[2] and str(DIST) in v[2] for v in filhos.values()), "backend é o Python da distribuição (--nativo)")

# ---------- 2. offline: tudo em 127.0.0.1 ----------
c.cmd("Network.enable")
c.cmd("Page.reload")
esperar(c, "typeof E !== 'undefined' && E !== null && !!E.instalacao", 30)
externas = [u for u in c.requisicoes if not u.startswith("http://127.0.0.1:") and not u.startswith("data:")]
ok(c.requisicoes and not externas, f"{len(c.requisicoes)} requisições, todas locais (externas: {externas[:3]})")

# ---------- 3. instância única ----------
p2 = subprocess.Popen([str(EXE)], env=ENV, cwd=str(BASE))
try:
    p2.wait(10)
    ok(p2.returncode == 0 and J.u32.FindWindowW(J.CLASSE, None) == h, "segunda abertura só traz a janela existente para a frente")
except subprocess.TimeoutExpired:
    ok(False, "segunda instância não encerrou")

# ---------- 4. abas ----------
for pg in ("jogar", "graficos", "controles", "mods", "inicio"):
    clicar(c, f".aba[data-pagina='{pg}']")
    c.bombear(0.4)
    ok(c.js(f"$('#tela').className === 'pagina-{pg}' && $('.pagina.ativa').id === 'pg-{pg}'"), f"aba {pg}")

# ---------- 5. controles da janela ----------
clicar(c, "#jan-maximizar"); c.bombear(1.0)
ok(J.u32.IsZoomed(h) and c.js("document.body.classList.contains('maximizada')"), "maximizar (ícone troca para restaurar)")
clicar(c, "#jan-maximizar"); c.bombear(1.0)
ok(not J.u32.IsZoomed(h) and not c.js("document.body.classList.contains('maximizada')"), "restaurar")
clicar(c, "#jan-minimizar"); c.bombear(1.0)
ok(J.u32.IsIconic(h), "minimizar")
J.u32.ShowWindow(h, 9); c.bombear(1.0)
ok(not J.u32.IsIconic(h), "restaurar da barra de tarefas")
l, t, r, b = J.retangulo(h)
ok(J.hit_test(h, (l + r) // 2, t + 1) == J.HTTOP, "borda superior redimensiona (HTTOP)")

# ---------- 6. redimensionamento, 1080p/1440p e DPI ----------
def layout():
    return c.js("(() => { const t = $('#tela').getBoundingClientRect(), b = $('#barra-titulo').getBoundingClientRect();"
                " return {w: innerWidth, h: innerHeight, s: +getComputedStyle(document.documentElement).getPropertyValue('--s'),"
                " tl: t.left, tt: t.top, tr: t.right, tb: t.bottom, bh: b.height}; })()")


def confere(nome):
    c.bombear(0.8)
    L = layout()
    dentro = L["tl"] >= -1 and L["tr"] <= L["w"] + 1 and L["tb"] <= L["h"] + 1 and abs(L["tt"] - L["bh"]) <= 1 + (L["h"] - 942 * L["s"]) / 2
    ok(dentro and abs(L["bh"] - 48 * L["s"]) < 1.5, f"{nome}: viewport {L['w']}x{L['h']}, escala {L['s']:.3f}, "
       f"barra {L['bh']:.1f}px, canvas inteiro visível")
    c.captura(str(CAPT / f"janela-{nome}.png"))


for nome, (w, hh) in {"1080p": (1920, 1080), "1440p": (2560, 1440), "1366x768": (1366, 768)}.items():
    J.u32.SetWindowPos(h, None, 0, 0, w, hh, 0x0004 | 0x0010)
    confere(nome)
for nome, (w, hh, f) in {"1080p-125%": (1536, 864, 1.25), "1440p-150%": (1707, 960, 1.5)}.items():
    c.cmd("Emulation.setDeviceMetricsOverride", width=w, height=hh, deviceScaleFactor=f, mobile=False)
    confere(nome)
c.cmd("Emulation.clearDeviceMetricsOverride")
J.u32.SetWindowPos(h, None, 0, 0, 1440, 812, 0x0004 | 0x0010)

# ---------- 7. navegação externa bloqueada ----------
c.js("location.href = 'file:///C:/Windows/win.ini'", aguardar=False)
c.bombear(1.5)
ok(c.js("location.href").startswith("http://127.0.0.1:"), "navegação para fora da origem local é cancelada")
ok(c.js("window.open('about:blank') === null"), "janelas novas não são abertas dentro do launcher")

# ---------- 8. ISO e instalação pela interface ----------
clicar(c, ".aba[data-pagina='jogar']")
preencher(c, "#j-iso", str(ISO))
clicar(c, "#btn-verificar")
ok(esperar(c, "E.instalacao.iso.estado === 'verificada'", 120), "ISO conferida pela interface (caminho com espaço e acento)")
preencher(c, "#j-destino", str(DESTINO))
clicar(c, "#btn-instalar")
amostras, t_inst = [], time.time()
while time.time() - t_inst < 1200:
    c.bombear(1.0)
    e = c.js("E.instalacao.instalacao")
    if e["situacao"] == "em_andamento":
        amostras.append((round(e["progresso"], 3), e["etapa"]))
    elif amostras:
        break
progs = [a for a, _ in amostras]
ok(situacao(c) == "instalada", f"instalação pela interface: {situacao(c)} em {time.time() - t_inst:.0f} s")
# Etapas curtas (extrair, traduzir: < 2 s) podem escapar da amostragem; o log da instalação registra todas, em ordem.
log_inst = Path(c.js("E.instalacao.instalacao.log")).read_text(encoding="utf-8", errors="replace")
etapas_log = [l.split("etapa: ")[1].split(" ")[0] for l in log_inst.splitlines() if l.startswith("===") and "etapa: " in l]
ok(progs == sorted(progs) and [x for x in etapas_log if x != "baixar"] == ["dependencias", "extrair", "recompilador", "traduzir", "compilar", "ganchos", "finalizar"],
   f"progresso real e crescente: {len(amostras)} amostras na interface; etapas no log: {etapas_log}"
   + "".join(f"; RECUO {amostras[i - 1]} -> {amostras[i]}" for i in range(1, len(amostras)) if amostras[i][0] < amostras[i - 1][0]))
c.captura(str(CAPT / "janela-instalado.png"))

# ---------- 9. configurações e saves ----------
clicar(c, ".aba[data-pagina='inicio']")
preencher(c, "#h-lang", "italian")
ok(esperar(c, "E.config.valores.language === 'italian'", 10), "idioma do jogo gravado pela interface")
saves = DESTINO / "saves"
(saves / "maximo.ps2").write_bytes(b"REX-TESTE-NATIVO" + os.urandom(2048))
hashes_saves = {q.name: sha(q) for q in saves.iterdir() if q.is_file()}

# ---------- 10. reparo pela interface ----------
exe_jogo = DESTINO / "build" / "native" / "ps2run.exe"
exe_jogo.rename(exe_jogo.with_name("ps2run.exe.teste-nativo"))
c.js("atualizar()")
clicar(c, ".aba[data-pagina='jogar']")
esperar(c, "!$('#btn-reparar').hidden", 10)
clicar(c, "#btn-reparar")
esperar(c, "E.instalacao.instalacao.situacao === 'em_andamento'", 10)
ok(esperar(c, "E.instalacao.instalacao.situacao === 'instalada'", 300) and exe_jogo.is_file(), "reparo pela interface refez o executável")

# ---------- 11. diálogos do Maximo ReX: reinstalar, cancelar e fechar durante a reinstalação ----------
def dialogo_aberto(c, chave, limite=10):
    return esperar(c, f"!$('#dialogo').hidden && $('#dialogo').dataset.chave === '{chave}'", limite)


def ler_dialogo(c):
    return c.js("({chave: $('#dialogo').dataset.chave, titulo: $('#dialogo-titulo').textContent,"
                " texto: $('#dialogo-texto').textContent, foco: document.activeElement.id})")


def tecla(c, nome):
    c.js(f"document.activeElement.dispatchEvent(new KeyboardEvent('keydown', {{key: '{nome}', bubbles: true}}))")


def caixa_nativa():  # MessageBox do host ("A interface não respondeu...")
    return bool(J.u32.FindWindowW("#32770", "Maximo ReX Launcher"))


vistos = []
c.js("$('#btn-reinstalar').focus()")  # um clique real dá foco ao botão; o .click() do teste, não
clicar(c, "#btn-reinstalar")
ok(dialogo_aberto(c, "reinstalar"), "reinstalar abre o diálogo do Maximo ReX")
d = ler_dialogo(c); vistos.append(d)
ok(d["foco"] == "dialogo-nao", f"foco inicial na opção que não muda nada ({d['foco']})")
tecla(c, "Tab"); f1 = c.js("document.activeElement.id")
tecla(c, "Tab"); f2 = c.js("document.activeElement.id")
ok((f1, f2) == ("dialogo-sim", "dialogo-nao") and c.js("$('#tela').inert"), "Tab fica nos botões e o resto da interface fica inerte")
clicar(c, "#dialogo-nao"); c.bombear(1.5)
_fechado, _sit, _foco = c.js("$('#dialogo').hidden && !$('#tela').inert"), situacao(c), c.js("document.activeElement.id")
ok(_fechado and _sit == "instalada" and _foco == "btn-reinstalar",
   f"Voltar não reinstala e devolve o foco ao botão (fechado={_fechado}, situação={_sit}, foco={_foco})")
clicar(c, "#btn-reinstalar")
dialogo_aberto(c, "reinstalar")
clicar(c, "#dialogo-sim")
ok(esperar(c, "E.instalacao.instalacao.situacao === 'em_andamento' && E.instalacao.instalacao.etapa !== 'verificar'", 300),
   "reinstalação começou (confirmação no diálogo)")
clicar(c, "#btn-cancelar")
ok(dialogo_aberto(c, "cancelar"), "cancelar a instalação abre o diálogo")
vistos.append(ler_dialogo(c))
tecla(c, "Escape"); c.bombear(1.5)
ok(c.js("$('#dialogo').hidden") and situacao(c) == "em_andamento", "Esc no diálogo de cancelar mantém a instalação")
filhos = J.descendentes(p.pid)
J.u32.PostMessageW(h, J.WM_CLOSE, 0, 0)  # Alt+F4: passa pelo temporizador de 8 s do host
ok(dialogo_aberto(c, "fechar"), "fechar com instalação em andamento abre o diálogo")
d = ler_dialogo(c); vistos.append(d)
ok("instalação está em andamento" in d["texto"], "o jogador foi avisado antes de fechar")
clicar(c, "#dialogo-nao")
c.bombear(10)  # mais que os 8 s do host
ok(p.poll() is None and not caixa_nativa() and situacao(c) == "em_andamento",
   "Continuar instalando mantém o launcher aberto, sem a caixa nativa de 'não respondeu'")
clicar(c, "#jan-fechar")
dialogo_aberto(c, "fechar")
clicar(c, "#jan-fechar"); c.bombear(1)
ok(p.poll() is None and c.js("$$('#dialogo:not([hidden])').length") == 1, "segundo clique no X não duplica o diálogo nem fecha")
ok(not c.dialogos, f"nenhum diálogo nativo do navegador ({len(c.dialogos)})")
ok(not any(s in (v["titulo"] + v["texto"]).lower() for v in vistos for s in ("127.0.0.1", "localhost", "http")),
   "os diálogos não mostram endereço local")
clicar(c, "#dialogo-sim")
try:
    c.bombear(2)
except (ConnectionError, OSError):
    pass
try:
    p.wait(60)
    saiu = True
except subprocess.TimeoutExpired:
    saiu = False
ok(saiu, "Fechar mesmo assim: saída limpa durante a reinstalação")
time.sleep(2)
vivos = set(filhos) & set(J.processos())
ok(not vivos, f"backend e WebView2 encerrados ({len(filhos)} processos filhos, {len(vivos)} vivos)")
estado = json.loads((DESTINO / "instalacao.json").read_text(encoding="utf-8"))
ok(estado.get("estado") == "instalada" and exe_jogo.is_file(),
   f"reinstalação interrompida: instalação anterior mantida ({estado.get('aviso')})")
ok({q.name: sha(q) for q in saves.iterdir() if q.is_file()} == hashes_saves, "saves e configurações intactos")

# ---------- 12. reabrir: persistência ----------
p, h, c = abrir()
ok(c.js("$('#h-lang').value") == "italian" and c.js("E.instalacao.instalacao.destino") == str(DESTINO),
   "ao reabrir: idioma do jogo e pasta de instalação preservados")
ok(situacao(c) == "instalada", "ao reabrir: instalação reconhecida e JOGAR liberado")

# ---------- 13. JOGAR; fechar o launcher não fecha o jogo ----------
clicar(c, "#btn-jogar")
ok(esperar(c, "E.jogo.rodando", 30), "JOGAR abriu o jogo")
c.bombear(8)
jogo = [pid for pid, v in J.processos().items() if v[0].lower() == "ps2run.exe"]
ok(fechar_pela_barra(p, c), "launcher fechado com o jogo aberto")
time.sleep(3)
ok(jogo and all(pid in J.processos() for pid in jogo), f"o jogo continua aberto depois de fechar o launcher (pid {jogo})")
for pid in jogo:
    subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True)

# ---------- 14. Alt+F4 / fechar pela barra de tarefas (WM_CLOSE) ----------
p, h, c = abrir()
filhos = J.descendentes(p.pid)
J.u32.PostMessageW(h, J.WM_CLOSE, 0, 0)
try:
    p.wait(30)
    ok(True, "WM_CLOSE (Alt+F4, barra de tarefas) fecha pelo mesmo caminho")
except subprocess.TimeoutExpired:
    ok(False, "WM_CLOSE não fechou")
time.sleep(2)
ok(not (set(filhos) & set(J.processos())), "nenhum processo do launcher ficou para trás")

# ---------- 15. navegador convencional e logs ----------
_procs = J.processos()
_novos = {pid: origem_edge(pid, _procs, edge_antes) for pid, v in _procs.items()
          if v[0].lower() == "msedge.exe" and pid not in edge_antes}
_suspeitos = {pid: o for pid, o in _novos.items() if o[0] != "usuario"}
_do_usuario = sum(1 for o in _novos.values() if o[0] == "usuario")
ok(not _suspeitos, "o Microsoft Edge convencional não foi aberto pelo launcher"
   + (f" ({_do_usuario} processo(s) msedge.exe novos são do Edge do usuário)" if _do_usuario else "")
   + (f": {_suspeitos}" if _suspeitos else ""))
logs = list((BASE / "dados" / "logs").glob("launcher-*-nativo.log"))
ok(len(logs) >= 3, f"logs do backend gravados ({len(logs)} sessões)")

print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} passaram em {time.time() - t0:.0f} s")
(BASE / "resultado.json").write_text(json.dumps(resultados, ensure_ascii=False, indent=1), encoding="utf-8")
sys.exit(0 if all(c for c, _ in resultados) else 1)
