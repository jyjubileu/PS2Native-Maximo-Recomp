"""teste_encantamentos: importar() tira os encantamentos do disco do primeiro Maximo e recusa qualquer outra coisa sem mexer no que já havia.
<python> -I teste_encantamentos.py "<ISO do Ghosts to Glory PAL>" "<ISO do Army of Zin PAL>"   (nada do disco fica no repositório)"""
import hashlib
import os
import shutil
import sys
import tempfile
from pathlib import Path

LAUNCHER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LAUNCHER))
sys.dont_write_bytecode = True
BASE = Path(tempfile.mkdtemp(prefix="rex-enc-"))
os.environ["REX_LAUNCHER_DATA"] = str(BASE / "dados")
from rexlauncher import configuracoes, encantamentos as e, execucao, preferencias  # noqa: E402

CERTA, OUTRA = Path(sys.argv[1]), Path(sys.argv[2])
SHA = {"maximo1.bin": "5210f6e92f98c40c3706aea28d83de698e87a2fdeaa7c938e71a01cdb7a7cdb0",
       "maximo1.bin.som": "5157598118e0fdaef14e2a1ca7b751be6931afb449ffecf8be8f515c8a80d662",
       "maximo1.bin.elf": e._ELF_SHA256}
falhas = 0


def ok(c, m):
    global falhas
    falhas += not c
    print("OK  " if c else "FALHA", m)


def recusa(caminho, m, erros=(ValueError, OSError)):
    try:
        e.importar(caminho)
        ok(False, m)
    except erros as x:
        ok(True, f"{m}: {x}")


jogo = BASE / "jogo"
preferencias.destino = lambda: jogo
recusa(CERTA, "sem o jogo instalado", RuntimeError)
(jogo / "saves").mkdir(parents=True)
ini = jogo / "saves" / "rex-settings.ini"
ini.write_text("aspect = 16:9\n", encoding="utf-8")
pasta = jogo / "saves" / "encantamentos"
ok(not e.estado()["pronto"], "nada importado no começo")

lixo, cortada, vazia = BASE / "lixo.iso", BASE / "cortada.iso", BASE / "vazia.iso"
lixo.write_bytes(os.urandom(200000))
vazia.write_bytes(b"")
with open(CERTA, "rb") as f:
    cortada.write_bytes(f.read(3 * 2**20))
ruins = ((OUTRA, "o disco do Army of Zin"), (lixo, "um arquivo qualquer"), (cortada, "uma ISO cortada"), (vazia, "um arquivo vazio"),
         (BASE / "nao-existe.iso", "um arquivo que não existe"))
for c, m in ruins:
    recusa(c, m)
ok(not pasta.exists() and ini.read_text(encoding="utf-8") == "aspect = 16:9\n", "as recusas não deixam nada")

ok(e.importar(CERTA) == {"pronto": True, "importando": True}, "o disco certo é importado")
ok(e.estado() == {"pronto": True, "importando": False}, "e o estado fica pronto")
for n, h in SHA.items():
    ok(hashlib.sha256((pasta / n).read_bytes()).hexdigest() == h, f"{n} é o esperado")
ok(configuracoes.ler()["valores"].get("sword_drops") == "on", "a opção já fica ligada")
for c, m in ruins[:2]:
    recusa(c, m + " depois")
ok(e.pronto() and hashlib.sha256((pasta / "maximo1.bin").read_bytes()).hexdigest() == SHA["maximo1.bin"], "uma recusa mantém o que já havia")
execucao.jogo_aberto, antes = (lambda: True), execucao.jogo_aberto
recusa(CERTA, "com o jogo aberto", RuntimeError)
execucao.jogo_aberto = antes
(pasta / "versao").write_text("0", encoding="ascii")
ok(not e.pronto(), "arquivos de outra versão são pedidos de novo")
e.importar(CERTA)
(pasta / "maximo1.bin.elf").unlink()
ok(not e.pronto(), "faltando um arquivo, volta o botão")
ok(not list((jogo / "saves").glob("*.novo")), "nenhuma sobra")
shutil.rmtree(BASE, ignore_errors=True)
print("FALHAS:", falhas)
sys.exit(1 if falhas else 0)
