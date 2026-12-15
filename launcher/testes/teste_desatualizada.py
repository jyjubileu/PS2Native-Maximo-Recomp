"""teste_desatualizada (0.7.0): uma instalação compilada por outra versão do runtime é apontada como desatualizada.
    <python> -I teste_desatualizada.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.dont_write_bytecode = True
from rexlauncher import ambiente, instalador  # noqa: E402

ambiente.manifesto = lambda: {"base": "maximo-rex-0.7.0", "commit": "db2b7c9"}
assert instalador.desatualizada_em({"commit": "ffea90b", "base": "maximo-rex-base-4"}), "commit antigo: desatualizada"
assert not instalador.desatualizada_em({"commit": "db2b7c9"}), "mesmo commit: em dia"
assert not instalador.desatualizada_em({}), "sem commit registrado (instalação nova): não acusa"
ambiente.manifesto = lambda: {}
assert not instalador.desatualizada_em({"commit": "ffea90b"}), "fora da distribuição: não acusa"
print("teste_desatualizada: ok")
