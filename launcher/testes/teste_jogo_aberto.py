"""jogo_aberto(): o ps2run.exe desta instalação conta como aberto; o de outra pasta (outro jogo do PS2Native), não."""
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from rexlauncher import execucao, preferencias  # noqa: E402

with tempfile.TemporaryDirectory(prefix="rex-aberto-") as t:
    nosso, outro = Path(t) / "Instalação nossa", Path(t) / "outro"
    preferencias.destino = lambda: nosso
    def abrir(raiz: Path) -> subprocess.Popen:
        exe = raiz / "build" / "native" / "ps2run.exe"
        exe.parent.mkdir(parents=True)
        shutil.copy2(Path(os.environ["SystemRoot"]) / "System32" / "ping.exe", exe)
        p = subprocess.Popen([str(exe), "-n", "30", "127.0.0.1"], stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        time.sleep(0.5)
        return p
    a = abrir(outro)
    try:
        assert not execucao.jogo_aberto(), "o jogo de outra pasta foi tomado pelo nosso"
        b = abrir(nosso)
        try:
            assert execucao.jogo_aberto(), "o nosso jogo aberto não foi visto"
        finally:
            b.kill(), b.wait()
    finally:
        a.kill(), a.wait()
    time.sleep(0.3)
    assert not execucao.jogo_aberto()
print("ok")
