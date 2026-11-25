"""REX-LAUNCHER-FIX-01: integridade da distribuição. Rodar numa CÓPIA da distribuição (o teste adultera arquivos dela):

    <cópia>\\ferramentas\\python\\python.exe -X utf8 -I teste_integridade.py <cópia da distribuição> <pasta de teste> <iso original>

Nenhuma instalação chega a compilar o jogo: a permitida é cancelada logo depois da etapa de dependências.
"""
import json
import os
import sys
import time
from pathlib import Path

DIST, BASE, ISO = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
BASE.mkdir(parents=True, exist_ok=True)
os.environ["REX_LAUNCHER_DATA"] = str(BASE / "dados-launcher")
sys.path.insert(0, str(DIST / "launcher"))
from rexlauncher import ambiente, instalador, iso  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


def esperar(parar_em=None):
    while instalador.em_andamento():
        e = instalador.estado()
        if parar_em and parar_em(e):
            return e
        time.sleep(0.2)
    return instalador.estado()


ok(ambiente.DIST_DIR == DIST.resolve(), f"cópia da distribuição em uso: {ambiente.DIST_DIR}")
ok(ambiente.LAUNCHER_VERSAO == "0.2.1", "versão 0.2.1")

t = time.time()
v = instalador.conferir_integridade()
ok(not v["faltando"] and not v["alterados"] and not v["avisos"],
   f"distribuição íntegra: {v['criticos']} críticos, SHA-256 de {v['hash_calculados']} calculado em {time.time() - t:.0f} s")
t = time.time()
v = instalador.conferir_integridade()
ok(v["hash_calculados"] == 0, f"segunda conferência pelo cache: {time.time() - t:.1f} s, nenhum hash recalculado")

iso.iniciar_verificacao(str(ISO))
while iso.status(str(ISO))["estado"] == "verificando":
    time.sleep(0.3)
ok(iso.status(str(ISO))["estado"] == "verificada", "ISO original conferida")

# 1. documentação alterada: instalação permitida
for rel in ("LEIA-ME.md", "launcher/LEIA-ME.md"):
    with (DIST / rel).open("a", encoding="utf-8") as f:
        f.write("\nNota local do usuário.\n")
v = instalador.conferir_integridade()
ok(not v["faltando"] and not v["alterados"] and sorted(v["avisos"]) == ["LEIA-ME.md", "launcher/LEIA-ME.md"],
   f"LEIA-ME alterado só gera aviso: {v['avisos']}")
d1 = BASE / "Instalação com LEIA-ME alterado"
instalador.iniciar("instalar", str(d1))
e = esperar(lambda e: e.get("etapa") not in ("verificar", "dependencias"))
etapa = e.get("etapa")
instalador.cancelar()
log = Path(instalador.estado()["log"]).read_text(encoding="utf-8", errors="replace")
ok(etapa not in ("verificar", "dependencias") and "documentação alterada" in log,
   f"instalação permitida: passou das dependências (chegou a '{etapa}'; cancelada sem compilar) e o log registrou o aviso")

# 2. ferramenta crítica alterada (mesmo tamanho, conteúdo diferente)
alvo = DIST / "ferramentas" / "ninja" / "ninja.exe"
dados = bytearray(alvo.read_bytes())
dados[len(dados) // 2] ^= 0xFF
alvo.write_bytes(bytes(dados))
d2 = BASE / "Instalação com ninja alterado"
instalador.iniciar("instalar", str(d2))
e = esperar()
ok(e["situacao"] == "falhou" and e["etapa"] == "dependencias" and "ninja.exe" in (e["erro"] or "")
   and not (d2 / "build").exists(), f"ferramenta crítica alterada bloqueia: {e['erro']}")

# 3. ferramenta crítica ausente
cm = DIST / "ferramentas" / "cmake" / "bin" / "cmake.exe"
cm.rename(cm.with_name("cmake.exe.removido-pelo-teste"))
d3 = BASE / "Instalação com cmake ausente"
instalador.iniciar("instalar", str(d3))
e = esperar()
ok(e["situacao"] == "falhou" and e["etapa"] == "dependencias" and "faltando" in (e["erro"] or "")
   and not (d3 / "build").exists(), f"ferramenta crítica ausente bloqueia: {e['erro']}")

# 4. fonte e launcher também são críticos
v = instalador.conferir_integridade()
ok("ferramentas/cmake/bin/cmake.exe" in v["faltando"] and "ferramentas/ninja/ninja.exe" in v["alterados"],
   "relatório aponta exatamente os dois arquivos")
fonte = DIST / "runtime" / "fonte" / "scripts" / "build_maximo.py"
fonte.write_text(fonte.read_text(encoding="utf-8") + "\n# alterado\n", encoding="utf-8")
lan = DIST / "launcher" / "rexlauncher" / "futuros.py"
lan.write_text(lan.read_text(encoding="utf-8") + "\n# alterado\n", encoding="utf-8")
v = instalador.conferir_integridade()
ok("runtime/fonte/scripts/build_maximo.py" in v["alterados"] and "launcher/rexlauncher/futuros.py" in v["alterados"],
   "fonte e código do launcher alterados também são detectados (sem exceção para launcher/)")

print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} passaram")
(BASE / "resultado.json").write_text(json.dumps(resultados, ensure_ascii=False, indent=1), encoding="utf-8")
sys.exit(0 if all(c for c, _ in resultados) else 1)
