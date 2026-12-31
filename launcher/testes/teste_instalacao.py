"""Testes automatizados da instalação (REX-LAUNCHER-02). Rodar com o Python da distribuição e PATH limpo:

    <dist>\\ferramentas\\python\\python.exe -X utf8 -I teste_instalacao.py <dist> <pasta de teste> <iso original>

Usa uma pasta de dados própria (REX_LAUNCHER_DATA) e só escreve dentro da <pasta de teste>. Nada é apagado.
"""
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

DIST, BASE, ISO_ORIGINAL = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
BASE.mkdir(parents=True, exist_ok=True)
os.environ["REX_LAUNCHER_DATA"] = str(BASE / "dados-launcher")
sys.path.insert(0, str(DIST / "launcher"))
from rexlauncher import ambiente, configuracoes, execucao, instalador, iso, preferencias  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def esperar_iso(caminho):
    iso.iniciar_verificacao(str(caminho))
    while iso.status(str(caminho))["estado"] == "verificando":
        time.sleep(0.3)
    return iso.status(str(caminho))


def esperar_instalacao(limite=1200, parar_em=None):
    t0 = time.time()
    while instalador.em_andamento():
        e = instalador.estado()
        if parar_em and parar_em(e):
            return e
        if time.time() - t0 > limite:
            raise TimeoutError("instalação passou do limite")
        time.sleep(0.5)
    return instalador.estado()


ok(ambiente.DIST_DIR == DIST.resolve(), f"modo distribuição detectado: {ambiente.DIST_DIR}")
ok(not any(k.startswith("FENIX") for k in os.environ) and "MaximoRex-Fenix\\toolchain" not in os.environ.get("PATH", ""),
   "ambiente limpo: sem FENIX_* e sem a toolchain da bancada no PATH")

# 1. ISO incompatível e modificada
falsa = BASE / "não é iso.iso"
falsa.write_bytes(os.urandom(4 * 2**20))
ok(iso.inspecionar(str(falsa))["estado"] == "invalida", "ISO incompatível recusada: " + iso.inspecionar(str(falsa))["motivo"])
modificada = BASE / "ISO modificada (64 MB).iso"
if not modificada.exists():
    with ISO_ORIGINAL.open("rb") as f, modificada.open("wb") as g:
        g.write(f.read(64 * 2**20))
st = esperar_iso(modificada)
ok(st["estado"] == "versao_diferente", f"ISO modificada: {st['estado']} - {st.get('motivo')}")
d_errada = BASE / "Destino ISO errada"
instalador.iniciar("instalar", str(d_errada))
e = esperar_instalacao()
ok(e["situacao"] == "falhou" and "ISO" in (e["erro"] or "") and not (d_errada / "build").exists(),
   f"instalação recusada com a ISO modificada: {e['erro']}")

# 2. destinos inválidos
estranha = BASE / "pasta de outra coisa"
estranha.mkdir(exist_ok=True)
(estranha / "documento.txt").write_text("não é do launcher", encoding="utf-8")
for caminho, nome in ((str(estranha), "pasta com arquivos alheios"), ("C:\\", "raiz do disco"), ("relativo\\pasta", "caminho relativo"),
                      (str(DIST / "launcher" / "jogo"), "dentro do launcher")):
    try:
        instalador.validar_destino(caminho)
        ok(False, f"destino recusado: {nome}")
    except ValueError as ex:
        ok(True, f"destino recusado: {nome} ({ex})")
ok((estranha / "documento.txt").is_file(), "pasta alheia intacta")

# 3. ISO original (caminho com espaços e acento)
st = esperar_iso(ISO_ORIGINAL)
ok(st["estado"] == "verificada", f"ISO original conferida: {ISO_ORIGINAL.name}")

# 4. instalação interrompida no meio da compilação e retomada
destino = BASE / "Jogos Ação" / "Máximo ReX"
t0 = time.time()
instalador.iniciar("instalar", str(destino))
etapas_vistas, ultimo = [], None
def parar(e):
    if e.get("etapa") not in etapas_vistas:
        etapas_vistas.append(e.get("etapa"))
    return e.get("etapa") == "compilar" and e.get("fracao_etapa", 0) > 0.25
e = esperar_instalacao(parar_em=parar)
ok(e["situacao"] == "em_andamento" and e["etapa"] == "compilar", f"progresso real: etapas {etapas_vistas}, "
   f"compilar {e.get('fracao_etapa', 0):.0%}, total {e.get('progresso', 0):.0%}")
e = instalador.cancelar()
ok(e["situacao"] == "interrompida" and e["pode_retomar"], f"cancelada: {e['situacao']} na etapa {e['etapa']}")
try:
    execucao.iniciar(simular=True)
    ok(False, "JOGAR bloqueado com a instalação interrompida")
except RuntimeError as ex:
    ok(True, f"JOGAR bloqueado com a instalação interrompida: {ex}")

# launcher fechado no meio: estado gravado como em_andamento sem trabalho vivo
outra = BASE / "Simulação launcher fechado"
outra.mkdir(exist_ok=True)
(outra / "instalacao.json").write_text(json.dumps({"estado": "em_andamento", "etapa": "compilar"}), encoding="utf-8")
preferencias.atualizar(destino=str(outra))
e = instalador.estado()
ok(e["situacao"] == "interrompida" and e["pode_retomar"], "launcher fechado no meio é detectado como interrompida")
preferencias.atualizar(destino=str(destino))

instalador.iniciar("retomar", str(destino))
e = esperar_instalacao()
ok(e["situacao"] == "instalada", f"retomada concluída: {e['situacao']} em {e.get('duracao_s')} s; {e.get('erro') or ''}")
ok((destino / "descartadas").is_dir(), "build incompleta movida para descartadas (nada apagado)")
print(f"   tempo total (com interrupção): {time.time() - t0:.0f} s")

# 5. independência da bancada
runner = (destino / "build" / "runner.json").read_text(encoding="utf-8")
ok("MaximoRex-Fenix" not in runner.replace(str(DIST), "<dist>"), "runner.json não aponta para a bancada")
cmd, env, _ = execucao.montar_comando()
ok(env.get("PS2_VU_CXX", "").startswith(str(DIST)), f"compilador do jogo vem da distribuição: {env.get('PS2_VU_CXX')}")
v = instalador.verificar_instalacao(destino)
ok(v["ok"], f"verificação da instalação: {v}")

# 6. saves e configurações preservados na reinstalação
saves = destino / "saves"
cartao = saves / "maximo.ps2"
cartao.write_bytes(b"REX-TESTE" + os.urandom(1024))
configuracoes.gravar("language", "german")
configuracoes.gravar("aspect", "4:3")
antes = {p.name: sha(p) for p in saves.iterdir() if p.is_file()}
instalador.iniciar("reinstalar", str(destino))
e = esperar_instalacao()
depois = {p.name: sha(p) for p in saves.iterdir() if p.is_file()}
ok(e["situacao"] == "instalada", f"reinstalação: {e['situacao']} em {e.get('duracao_s')} s")
ok(antes == depois, f"saves e configurações idênticos após a reinstalação ({len(antes)} arquivos)")
ok(not (destino / "build.antigo").exists() and any((destino / "descartadas").glob("build.antigo-*")),
   "instalação anterior guardada em descartadas")

# 7. reparo: executável sumiu
exe = destino / "build" / "native" / "ps2run.exe"
exe.rename(exe.with_name("ps2run.exe.teste-removido"))
ok(not instalador.verificar_instalacao(destino)["ok"], "verificação detecta o executável ausente")
instalador.iniciar("reparar", str(destino))
e = esperar_instalacao()
ok(e["situacao"] == "instalada" and exe.is_file(), f"reparo refez o executável em {e.get('duracao_s')} s (incremental)")
instalador.iniciar("reparar", str(destino))
e = esperar_instalacao()
ok(e["situacao"] == "instalada", "reparo numa instalação íntegra não refaz nada")

# 8. JOGAR
r = execucao.iniciar()
time.sleep(20)
vivo = execucao.estado()["rodando"]
log = Path(r["log"]).read_text(encoding="utf-8", errors="replace")
subprocess.run(["taskkill", "/PID", str(r["pid"]), "/T", "/F"], capture_output=True)
ok(vivo and "drawing with pcsx2" in log, f"JOGAR abriu o jogo (vivo após 20 s, log {len(log.splitlines())} linhas: {r['log']})")

falhas = [m for c, m in resultados if not c and m]
print(f"\n{sum(1 for c, m in resultados if c and m)}/{sum(1 for _, m in resultados if m)} passaram")
(BASE / "resultado.json").write_text(json.dumps({"resultados": resultados, "destino": str(destino)}, ensure_ascii=False, indent=1),
                                     encoding="utf-8")
sys.exit(1 if falhas else 0)
