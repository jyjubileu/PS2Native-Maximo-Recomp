"""Teste isolado dos assets obrigatórios do empacotador (REX-NATIVE-09). Leve: não compila, não copia ferramentas, não chama o Git.

Numa pasta nova, monta um launcher mínimo (só empacotar.py e ui-rml/) e uma bancada falsa vazia, e roda
`empacotar.py <saída> --host nativo --bancada <falsa>`:
- sem cada asset de ASSETS_NATIVO: sai com erro que nomeia o asset, e a pasta de saída não é criada;
- com todos: passa da checagem (falha depois, no Git da bancada falsa) e a saída também não é criada.

    python -X utf8 -I -B teste_assets_empacotador.py <pasta launcher> <pasta de teste nova>
"""
import shutil
import subprocess
import sys
from pathlib import Path

LAUNCHER, BASE = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
if BASE.exists():
    sys.exit(f"Use uma pasta nova: {BASE}")
sys.path.insert(0, str(LAUNCHER))
sys.dont_write_bytecode = True
from empacotar import ASSETS_NATIVO  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append(bool(cond))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


def rodar(caso: str, sem: str | None):
    raiz = BASE / caso
    (raiz / "launcher" / "ui-rml").mkdir(parents=True)
    (raiz / "bancada").mkdir()
    shutil.copy2(LAUNCHER / "empacotar.py", raiz / "launcher" / "empacotar.py")
    for n in ASSETS_NATIVO:
        if n != sem:
            (raiz / "launcher" / "ui-rml" / n).parent.mkdir(parents=True, exist_ok=True)  # idiomas/<código>.json
            shutil.copy2(LAUNCHER / "ui-rml" / n, raiz / "launcher" / "ui-rml" / n)
    saida = raiz / "dist"
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", "-B", str(raiz / "launcher" / "empacotar.py"), str(saida),
                        "--host", "nativo", "--bancada", str(raiz / "bancada"), "--tag", "maximo-rex-base-4"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
    (raiz / "saida.log").write_text(r.stdout + r.stderr, encoding="utf-8")
    return r, saida


ok(set(ASSETS_NATIVO) >= {"icones.png", "inicio.rml", "rex.rcss", "icones.rcss", "idiomas/en.json"}, f"lista de assets: {ASSETS_NATIVO}")
for n in ASSETS_NATIVO:
    r, saida = rodar("sem-" + n.replace(".", "-").replace("/", "-"), n)
    ok(r.returncode != 0 and n in r.stderr and "nada foi empacotado" in r.stderr, f"sem {n}: recusa nomeando o arquivo")
    ok(not saida.exists(), f"sem {n}: a pasta de saída não foi criada")
r, saida = rodar("completo", None)
ok(r.returncode != 0 and "Faltam" not in r.stderr, "com todos os assets: passa da checagem (para depois, no Git da bancada falsa)")
ok(not saida.exists(), "com todos os assets: a pasta de saída não foi criada")
falhas = resultados.count(False)
print(f"assets do empacotador: {len(resultados)} verificações, {falhas} falhas")
sys.exit(1 if falhas else 0)
