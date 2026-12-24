"""Teste da instalação portátil do ReX Native (REX-NATIVE-04, Etapa C).

    python -X utf8 -I teste_portatil.py <cópia da distribuição JÁ INSTALADA pelo teste_janela_nativo.py> <iso original>
                                        <pasta de destino da mudança (mesma unidade)> [<pasta noutra unidade>]

Roda SEM REX_LAUNCHER_DATA: o launcher usa as pastas reais da instalação portátil (<cópia>\\jogo e <cópia>\\dados).
Abre o exe como um atalho (diretório de trabalho diferente), confere a ISO de dentro da pasta (caminho relativo), JOGA,
move a pasta inteira (mesma unidade e outra unidade) e JOGA de novo sem recompilar, repara depois da mudança, interrompe
uma reinstalação matando o launcher e retoma, confere a pasta sem permissão de escrita (ACL de teste, removida no fim), a
integridade da distribuição e que nada foi gravado fora da pasta portátil. No fim a pasta volta para o lugar de origem.
Saves e configurações são fotografados (SHA-256) imediatamente antes de cada operação do launcher (mover, reparar,
cancelar, retomar) e comparados logo depois, sem partida no meio: o próprio jogo grava os saves ao rodar.
Rodar com um Python FORA da pasta testada (ex.: o da bancada): o Windows não deixa mover a DLL de um interpretador em uso.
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

DIST0, ISO_ORIG, MOVIDA = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
OUTRA = Path(sys.argv[4]) if len(sys.argv) > 4 else None
SR = os.environ.get("SystemRoot", r"C:\Windows")
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_", "REX_"))}
ENV["PATH"] = os.pathsep.join([SR + r"\System32", SR, SR + r"\System32\WindowsPowerShell\v1.0"])
LOCAL = Path(os.environ["LOCALAPPDATA"]) / "MaximoReX"
resultados = []


def ok(c, m):
    resultados.append((bool(c), m))
    print(("PASSOU " if c else "FALHOU ") + m, flush=True)
    return c


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""):
            h.update(b)
    return h.hexdigest()


def foto_saves(dist):
    s = dist / "jogo" / "saves"
    return {str(q.relative_to(s)): sha(q) for q in s.rglob("*") if q.is_file() and q.suffix != ".log"}


def foto_local():
    return sorted((str(p), p.stat().st_mtime_ns) for p in LOCAL.rglob("*")) if LOCAL.exists() else []


ABERTOS = []


def _encerrar_abertos():  # o teste nunca deixa um launcher aberto segurando os arquivos da pasta (nem se quebrar)
    for p in ABERTOS:
        if p.poll() is None:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)


import atexit  # noqa: E402
atexit.register(_encerrar_abertos)


class Nativo:
    def __init__(self, dist, cwd=SR + r"\System32"):  # como um atalho com "Iniciar em" diferente da pasta do exe
        self.p = subprocess.Popen([str(dist / "MaximoReX-Native.exe"), "--teste"], env=ENV, cwd=cwd,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        ABERTOS.append(self.p)
        self.f = queue.Queue()
        threading.Thread(target=self._ler, daemon=True).start()
        self.esperar(lambda e: True, 40)

    def _ler(self):
        for b in iter(self.p.stdout.readline, b""):
            l = b.decode("utf-8", "replace").rstrip()
            if l.startswith("[teste] "):
                self.f.put(json.loads(l[8:]))

    def cmd(self, l, t=20):
        self.p.stdin.write((l + "\n").encode())
        self.p.stdin.flush()
        return self.f.get(timeout=t)

    def estado(self):
        return self.cmd("estado")

    def inst(self):
        return self.estado()["E"]["instalacao"]

    def esperar(self, cond, limite):
        fim = time.time() + limite
        while time.time() < fim:
            try:
                e = self.estado()
                if e["E"] and cond(e):
                    return True
            except (queue.Empty, OSError, KeyError, TypeError):
                pass
            time.sleep(0.5)
        return False

    def fechar(self):
        try:
            self.cmd("clicar jan-fechar")
            self.p.wait(60)
        except Exception:  # noqa: BLE001
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(self.p.pid)], capture_output=True)


def jogo_pids():
    for _ in range(4):  # a 1ª consulta CIM de uma sessão às vezes volta vazia
        d = _jogo_pids()
        if d:
            return d
        time.sleep(1.5)
    return []


def _jogo_pids():
    r = subprocess.run(["powershell", "-NoProfile", "-Command",
                        "[Console]::OutputEncoding = [Text.Encoding]::UTF8; Get-CimInstance Win32_Process -Filter \"Name='ps2run.exe'\" | Select-Object ProcessId,ExecutablePath | ConvertTo-Json -Compress"],
                       capture_output=True, text=True)
    d = json.loads(r.stdout or "[]")
    return [d] if isinstance(d, dict) else d


def jogar(n, dist, rotulo):
    n.cmd("aba inicio")  # o JOGAR grande fica na aba Início (numa aba escondida o clique não age, como para o jogador)
    time.sleep(0.5)
    n.cmd("clicar btn-jogar")
    rodou = n.esperar(lambda e: e["E"]["jogo"]["rodando"], 30)
    time.sleep(6)
    ps = jogo_pids()
    caminho_ok = bool(ps) and all(str(dist).lower() in (p.get("ExecutablePath") or "").lower() for p in ps)
    ok(rodou and caminho_ok, f"{rotulo}: JOGAR abriu o jogo da pasta atual ({[p.get('ExecutablePath') for p in ps]})")
    for p in ps:
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p["ProcessId"])], capture_output=True)
    n.esperar(lambda e: not e["E"]["jogo"]["rodando"], 20)


def mover(de, para):
    para.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(de), str(para))
    return para


t0 = time.time()
dist = DIST0
local_antes = foto_local()
marca_exe = (dist / "jogo" / "build" / "native" / "ps2run.exe").stat().st_mtime_ns
instjson = sha(dist / "jogo" / "instalacao.json")

# ---------- 1. atalho com outro diretório de trabalho; pastas portáteis ----------
n = Nativo(dist)
i = n.inst()["instalacao"]
ok(i["portatil"] and i["gravavel"] and i["destino"] == str(dist / "jogo"), f"aberto por 'atalho' (cwd System32): instalação em {i['destino']}")
ok(i["situacao"] == "instalada", f"instalação existente reconhecida: {i['situacao']}")
ok((dist / "dados" / "logs").is_dir() and any((dist / "dados" / "logs").glob("launcher-*-ipc.log")),
   "logs do launcher em <pasta>\\dados\\logs")

# ---------- 2. ISO de dentro da pasta portátil: caminho relativo ----------
iso_dentro = dist / "ISO do jogo" / "Máximo vs Army of Zin.iso"
iso_dentro.parent.mkdir(exist_ok=True)
if not iso_dentro.exists():
    os.link(ISO_ORIG, iso_dentro)  # mesmo conteúdo, sem copiar 1,2 GB
n.cmd("aba jogar")
n.cmd(f"valor j-iso {iso_dentro}")
n.cmd("clicar btn-verificar")
ok(n.esperar(lambda e: e["E"]["instalacao"]["iso"]["estado"] == "verificada", 120), "ISO de dentro da pasta conferida")
pref = json.loads((dist / "dados" / "launcher-settings.json").read_text(encoding="utf-8"))
ok(pref["iso"] == "ISO do jogo\\Máximo vs Army of Zin.iso" and not Path(pref["iso"]).is_absolute(),
   f"launcher-settings.json guarda a ISO relativa à pasta: {pref['iso']!r}")
ok(n.inst()["pronto"], "pronto para jogar")
jogar(n, dist, "na pasta original")
n.fechar()

# ---------- 3. mudança de pasta (mesma unidade, espaços e acentos) ----------
saves0 = foto_saves(dist)
dist = mover(dist, MOVIDA)
ok(foto_saves(dist) == saves0, "saves e configurações intactos depois de mover")
n = Nativo(dist)
i = n.inst()
ok(i["instalacao"]["destino"] == str(dist / "jogo") and i["instalacao"]["situacao"] == "instalada" and i["pronto"],
   f"depois de mover para {dist}: instalação reconhecida e pronta (ISO relativa acompanhou a pasta)")
jogar(n, dist, "depois de mover a pasta")
n.fechar()
ok((dist / "jogo" / "build" / "native" / "ps2run.exe").stat().st_mtime_ns == marca_exe and sha(dist / "jogo" / "instalacao.json") == instjson,
   "sem recompilar nem regravar a instalação ao mover")

# ---------- 4. outra unidade ----------
if OUTRA:
    saves0 = foto_saves(dist)
    dist = mover(dist, OUTRA)
    ok(foto_saves(dist) == saves0, "saves intactos noutra unidade")
    n = Nativo(dist)
    i = n.inst()
    ok(i["instalacao"]["situacao"] == "instalada" and i["pronto"], f"noutra unidade ({dist}): instalação reconhecida e pronta")
    jogar(n, dist, "noutra unidade")
    n.fechar()
    dist = mover(dist, MOVIDA)
else:
    print("(sem outra unidade: mudança de unidade não testada)")

# ---------- 5. reparar depois da mudança: a build recomeça na pasta nova ----------
saves0 = foto_saves(dist)
cache = (dist / "jogo" / "build" / "native" / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
origem = next(l.split("=", 1)[1].strip() for l in cache.splitlines() if l.startswith("CMAKE_CACHEFILE_DIR:"))
esperar_mudanca = os.path.normcase(str(Path(origem).parent)) != os.path.normcase(str(dist / "jogo" / "build"))
exe = dist / "jogo" / "build" / "native" / "ps2run.exe"
exe.rename(exe.with_name("ps2run.exe.teste-portatil"))
n = Nativo(dist)
n.cmd("aba jogar")
n.cmd("clicar btn-reparar")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento", 15)
ok(n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "instalada", 900) and exe.is_file(),
   "reparar depois de mover: instalação refeita na pasta nova")
log = Path(n.inst()["instalacao"]["log"]).read_text(encoding="utf-8", errors="replace")
if esperar_mudanca:
    ok("foi movida ou copiada" in log and "de outra pasta" in log,
       f"o reparo detectou a mudança (build compilada em {origem}) e guardou a build anterior em descartadas")
else:  # a build já era desta pasta (histórico da cópia de teste): reparo incremental, sem falsa detecção
    ok("foi movida ou copiada" not in log, "a build já era desta pasta: reparo incremental, sem detectar mudança")
ok(foto_saves(dist) == saves0, "saves intactos depois do reparo")

# ---------- 6. reinstalar e cancelar (rollback) ----------
n.cmd("clicar btn-reinstalar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("mouse #dialogo-sim 0 0.5 0.5")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento"
          and e["E"]["instalacao"]["instalacao"]["etapa"] not in ("verificar", "dependencias"), 300)
n.cmd("clicar btn-cancelar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("mouse #dialogo-sim 0 0.5 0.5")
ok(n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "instalada", 120)
   and "mantida" in (n.inst()["instalacao"].get("aviso") or ""), "reinstalar e cancelar: a instalação anterior volta")
ok(foto_saves(dist) == saves0, "saves intactos depois do cancelamento")

# ---------- 7. reinstalação interrompida (launcher morto) e retomada ----------
n.cmd("clicar btn-reinstalar")
n.esperar(lambda e: e["dialogo"], 10)
n.cmd("mouse #dialogo-sim 0 0.5 0.5")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento"
          and e["E"]["instalacao"]["instalacao"]["etapa"] == "compilar", 300)
subprocess.run(["taskkill", "/T", "/F", "/PID", str(n.p.pid)], capture_output=True)  # queda do launcher no meio
time.sleep(3)
n = Nativo(dist)
i = n.inst()["instalacao"]
ok(i["situacao"] == "interrompida" and i["pode_retomar"], f"launcher fechado à força no meio: {i['situacao']}")
n.cmd("aba jogar")
n.cmd("clicar btn-retomar")
n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "em_andamento", 15)
ok(n.esperar(lambda e: e["E"]["instalacao"]["instalacao"]["situacao"] == "instalada", 900) and n.inst()["pronto"],
   "retomar: instalação concluída e pronta")
ok(foto_saves(dist) == saves0, "saves intactos depois da retomada")
jogar(n, dist, "depois da retomada")
n.fechar()

# ---------- 8. pasta sem permissão de escrita (ACL de teste nas pastas geradas; removida em seguida) ----------
usuario = os.environ.get("USERNAME", "")
alvos = [dist / "dados", dist / "jogo"]
for a in alvos:
    # só gravação: o "W" do icacls inclui SYNCHRONIZE, que a leitura também exige (uma pasta só leitura de verdade lê)
    subprocess.run(["icacls", str(a), "/deny", f"{usuario}:(OI)(CI)(WD,AD,WEA,WA,DC)"], capture_output=True)
try:
    n = Nativo(dist)
    e = n.estado()
    pend = " ".join(e["E"]["instalacao"]["pendencias"])
    ok(not e["E"]["instalacao"]["instalacao"]["gravavel"] and "não permite gravação" in pend and not e["E"]["instalacao"]["pronto"],
       "sem permissão de escrita: o launcher abre e mostra a pendência")
    n.cmd("aba jogar")
    n.cmd("clicar btn-reparar")
    time.sleep(2)
    ok(n.inst()["instalacao"]["situacao"] == "instalada", "sem permissão de escrita: nenhuma operação começa")
    n.fechar()
finally:
    for a in alvos:
        subprocess.run(["icacls", str(a), "/remove:d", usuario], capture_output=True)
n = Nativo(dist)
ok(n.inst()["instalacao"]["gravavel"] and n.inst()["pronto"], "permissão devolvida: pronto de novo")
n.fechar()

# ---------- 9. separação e integridade ----------
cod = ("import json,sys; sys.path.insert(0, r'%s'); from rexlauncher import instalador; v = instalador.conferir_integridade();"
       "print(json.dumps({k: v[k] for k in ('faltando','alterados','avisos')}))") % (dist / "launcher")
r = subprocess.run([str(dist / "ferramentas" / "python" / "python.exe"), "-B", "-I", "-c", cod], capture_output=True, text=True, env=ENV)
v = json.loads(r.stdout.strip().splitlines()[-1]) if r.returncode == 0 else {"faltando": ["erro"], "alterados": [], "avisos": []}
ok(not v["faltando"] and not v["alterados"] and not v["avisos"], f"arquivos da distribuição íntegros depois de tudo (manifesto): {v}")
geradas = sorted(p.name for p in dist.iterdir() if p.name not in ("MaximoReX-Native.exe", "SDL3.dll", "LEIA-ME.md", "licencas", "imagens",
                                                                    "ferramentas", "runtime", "launcher", "recomplauncher.json"))
ok(geradas == ["ISO do jogo", "Musica", "dados", "jogo"], f"gerado pela instalação e pelo launcher só em jogo\\, dados\\ e Musica\\ (+ a ISO do teste): {geradas}")
ok(foto_local() == local_antes, "nada gravado em %LOCALAPPDATA%\\MaximoReX")
ok(not list(dist.rglob("__pycache__")), "nenhum __pycache__")

# volta ao lugar de origem
mover(dist, DIST0)
print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} passaram em {time.time() - t0:.0f} s")
(DIST0 / "jogo" / "logs" / "teste-portatil.json").write_text(json.dumps(resultados, ensure_ascii=False, indent=1), encoding="utf-8")
sys.exit(0 if all(c for c, _ in resultados) else 1)
