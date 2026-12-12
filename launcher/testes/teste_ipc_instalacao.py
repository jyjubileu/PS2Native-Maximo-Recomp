"""Fluxos de instalação pela ponte IPC do ReX Native (REX-NATIVE-03, B2), sem HTTP: os cenários do teste_instalacao.py da
v0.3.2 (ISO, instalar, reparar, reinstalar e cancelar, interromper e retomar, saves, encerramento seguro).

uso: <dist>\\ferramentas\\python\\python.exe -X utf8 -I teste_ipc_instalacao.py <dist nativa> <pasta de teste nova> <iso original>
A ISO e a pasta de teste precisam ficar fora de C:\\MaximoRex-Fenix (a instalação não pode apontar para a bancada).
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

DIST, BASE, ISO_ORIGINAL = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
PY = DIST / "ferramentas" / "python" / "python.exe"
falhas, total = [], 0


def ok(cond, msg):
    global total
    total += 1
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)
    if not cond:
        falhas.append(msg)
    return cond


class Ponte:
    def __init__(self):
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_"))}
        env.update(REX_LAUNCHER_DATA=str(BASE / "dados"), PATH=r"C:\Windows\System32;C:\Windows")
        self.p = subprocess.Popen([str(PY), "-X", "utf8", "-I", "-B", str(DIST / "launcher" / "launcher.py"), "--ipc"],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, cwd=str(DIST / "launcher"), env=env,
                                  creationflags=subprocess.CREATE_NO_WINDOW)
        self.id = 0
        pronto = json.loads(self.p.stdout.readline())
        ok(pronto["id"] == 0 and pronto["dados"]["pronto"], "backend IPC anunciou pronto")

    def pedir(self, rota, corpo=None):
        self.id += 1
        self.p.stdin.write((json.dumps({"id": self.id, "rota": rota, "corpo": corpo or {}}) + "\n").encode())
        self.p.stdin.flush()
        while True:
            r = json.loads(self.p.stdout.readline())
            if r["id"] == self.id:
                if not r["ok"]:
                    raise RuntimeError(r["erro"])
                return r["dados"]

    def fechar(self, espera=60):
        self.p.stdin.close()
        try:
            return self.p.wait(espera)
        except subprocess.TimeoutExpired:
            return None


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def esperar(b, cond, limite, passo=0.3, amostras=None):
    fim = time.time() + limite
    while time.time() < fim:
        e = b.pedir("/api/estado")
        if amostras is not None and e["instalacao"]["instalacao"].get("situacao") == "em_andamento":
            i = e["instalacao"]["instalacao"]
            amostras.append((i["progresso"], i["etapa"]))
        if cond(e):
            return e
        time.sleep(passo)
    return b.pedir("/api/estado")


def main():
    BASE.mkdir(parents=True, exist_ok=False)
    iso = BASE / "maximo pal (cópia).iso"
    shutil.copyfile(ISO_ORIGINAL, iso)
    destino = BASE / "Jogos Ação" / "Máximo ReX"
    t0 = time.time()
    b = Ponte()
    e = b.pedir("/api/estado")
    ok(e["instalacao"]["instalacao"]["disponivel"], "instalação disponível na distribuição nativa (manifesto próprio)")

    # 1. ISO pelo SHA-256
    b.pedir("/api/iso/verificar", {"caminho": str(iso)})
    e = esperar(b, lambda e: e["instalacao"]["iso"]["estado"] != "verificando", 300)
    ok(e["instalacao"]["iso"]["estado"] == "verificada", f"ISO conferida pelo SHA-256 (caminho com espaço e acento): {e['instalacao']['iso']['estado']}")

    # 2. instalar, com o progresso real e crescente
    b.pedir("/api/instalacao/iniciar", {"modo": "instalar", "destino": str(destino)})
    am = []
    e = esperar(b, lambda e: e["instalacao"]["instalacao"]["situacao"] != "em_andamento", 1200, amostras=am)
    inst = e["instalacao"]["instalacao"]
    progs = [a for a, _ in am]
    recuos = [(am[i - 1], am[i]) for i in range(1, len(am)) if am[i][0] < am[i - 1][0]]
    ok(inst["situacao"] == "instalada", f"instalação concluída: {inst['situacao']} {inst.get('erro') or ''}")
    ok(len(am) > 10 and not recuos, f"progresso sempre crescente: {len(am)} amostras, recuos {recuos[:2]}")
    ok(e["instalacao"]["pronto"], "pronto para jogar depois de instalar")
    runner = (destino / "build" / "runner.json").read_text(encoding="utf-8")
    ok("MaximoRex-Fenix" not in runner, "runner.json não aponta para a bancada")

    # 3. saves: um arquivo do jogador e uma preferência, conferidos depois de cada operação
    saves = Path(e["saves"]["pasta"])
    saves.mkdir(parents=True, exist_ok=True)
    (saves / "jogador.txt").write_text("progresso do jogador", encoding="utf-8")
    b.pedir("/api/config", {"chave": "language", "valor": "italian"})
    marca = {p.name: sha(p) for p in saves.iterdir() if p.is_file()}
    ok("rex-settings.ini" in marca and "jogador.txt" in marca, "saves com arquivo do jogador e rex-settings.ini")

    # 4. reparar
    b.pedir("/api/instalacao/iniciar", {"modo": "reparar", "destino": str(destino)})
    e = esperar(b, lambda e: e["instalacao"]["instalacao"]["situacao"] != "em_andamento", 900)
    ok(e["instalacao"]["instalacao"]["situacao"] == "instalada", "reparo concluído")
    ok({p.name: sha(p) for p in saves.iterdir() if p.is_file()} == marca, "saves intactos depois do reparo")

    # 5. reinstalar e cancelar no meio: a instalação anterior fica
    exe_antes = sha(destino / "build" / "native" / "ps2run.exe") if (destino / "build" / "native" / "ps2run.exe").is_file() else None
    b.pedir("/api/instalacao/iniciar", {"modo": "reinstalar", "destino": str(destino)})
    esperar(b, lambda e: e["instalacao"]["instalacao"].get("etapa") in ("traduzir", "compilar"), 600)
    b.pedir("/api/instalacao/cancelar")
    e = esperar(b, lambda e: e["instalacao"]["instalacao"]["situacao"] != "em_andamento", 120)
    ok(e["instalacao"]["instalacao"]["situacao"] == "instalada" and e["instalacao"]["pronto"],
       f"reinstalação cancelada: instalação anterior mantida ({e['instalacao']['instalacao'].get('aviso')})")
    ok(exe_antes is not None and sha(destino / "build" / "native" / "ps2run.exe") == exe_antes, "executável anterior intacto")
    ok({p.name: sha(p) for p in saves.iterdir() if p.is_file()} == marca, "saves intactos depois da reinstalação cancelada")

    # 6. interromper uma instalação nova e retomar
    destino2 = BASE / "Outro Disco" / "Maximo"
    b.pedir("/api/instalacao/iniciar", {"modo": "instalar", "destino": str(destino2)})
    esperar(b, lambda e: e["instalacao"]["instalacao"].get("etapa") == "compilar", 600)
    b.pedir("/api/instalacao/cancelar")
    e = esperar(b, lambda e: e["instalacao"]["instalacao"]["situacao"] != "em_andamento", 120)
    ok(e["instalacao"]["instalacao"]["situacao"] == "interrompida", f"instalação nova interrompida: {e['instalacao']['instalacao']['situacao']}")
    b.pedir("/api/instalacao/iniciar", {"modo": "retomar", "destino": str(destino2)})
    e = esperar(b, lambda e: e["instalacao"]["instalacao"]["situacao"] != "em_andamento", 1200)
    ok(e["instalacao"]["instalacao"]["situacao"] == "instalada", "retomada concluída")

    # 7. encerramento seguro: fechar o stdin durante uma reinstalação cancela de forma limpa
    b.pedir("/api/instalacao/iniciar", {"modo": "reinstalar", "destino": str(destino2)})
    esperar(b, lambda e: e["instalacao"]["instalacao"].get("etapa") in ("traduzir", "compilar"), 600)
    codigo = b.fechar(120)
    ok(codigo == 0, f"backend encerrou ao fechar o stdin com instalação em andamento (código {codigo})")
    estado = json.loads((destino2 / "instalacao.json").read_text(encoding="utf-8"))
    ok(estado.get("estado") == "instalada" and (destino2 / "build" / "native" / "ps2run.exe").is_file(),
       f"depois do encerramento: instalação anterior mantida ({estado.get('estado')})")
    time.sleep(2)
    filhos = subprocess.run(["powershell", "-NoProfile", "-Command",
                             "@(Get-CimInstance Win32_Process | Where-Object { $_.Name -in 'python.exe','cmake.exe','ninja.exe',"
                             f"'clang++.exe','clang.exe','eerecomp.exe','vurecomp.exe' -and $_.CommandLine -like '*{destino2}*' }}).Count"],
                            capture_output=True, text=True).stdout.strip()
    ok(filhos == "0", f"nenhum processo da instalação ficou para trás ({filhos})")

    # 8. distribuição intacta
    pyc = [str(p) for p in DIST.rglob("__pycache__")]
    ok(not pyc, f"nenhum __pycache__ criado na distribuição ({len(pyc)})")
    print(f"\n{total - len(falhas)}/{total} passaram em {time.time() - t0:.0f} s")
    return 1 if falhas else 0


if __name__ == "__main__":
    sys.exit(main())
