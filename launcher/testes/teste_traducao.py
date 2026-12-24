"""teste_traducao: instala, troca e remove uma tradução de verdade numa cópia JÁ INSTALADA da distribuição.
   python -X utf8 -I -B teste_traducao.py <pasta launcher> <cópia instalada> <tradução .xdelta> <xdelta3.exe>"""
import subprocess
import sys
from pathlib import Path

LAUNCHER, DIST, PATCH, XD = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4]
sys.path.insert(0, str(LAUNCHER))
from rexlauncher import ambiente  # noqa: E402

ambiente.PORTATIL, ambiente.DIST_DIR = True, DIST  # o código desta pasta sobre a instalação da cópia
ambiente.INSTALACAO_DIR, ambiente.DATA_DIR = DIST / "jogo", DIST / "dados"
from rexlauncher import configuracoes, execucao, preferencias, traducao  # noqa: E402

J, ISO = DIST / "jogo", Path(preferencias.carregar()["iso"])
marca = lambda p: (p.stat().st_size, p.stat().st_mtime_ns)
iso0, exe0 = marca(ISO), marca(J / "build/native/ps2run.exe")
traducao.remover()
original = execucao.montar_comando()[0]
configuracoes.gravar("language", "english")

e = traducao.instalar(PATCH)
print("instalada:", e)
assert e == {"nome": PATCH.stem, "lingua": "portuguese", "vaga": "spanish"} == traducao.estado()
assert configuracoes.ler()["valores"]["language"] == "portuguese"
cmd, env, _ = execucao.montar_comando()
assert env["PS2_MAXIMO_LANGUAGE"] == "spanish"  # a vaga dela no disco traduzido
assert cmd[1] == str(J / "traducao/SLES_517.59") and cmd[cmd.index("--disc") + 1] == str(J / "traducao/disco.iso") and len(cmd) == len(original)
for outro in ("spanish", "english"):  # os outros idiomas continuam no disco do jogador
    configuracoes.gravar("language", outro)
    assert execucao.montar_comando()[0] == original and "PS2_MAXIMO_LANGUAGE" not in execucao.montar_comando()[1]
configuracoes.gravar("language", "portuguese")


def recusa(p, trecho):
    try:
        traducao.instalar(p)
    except ValueError as x:
        assert trecho in str(x) and traducao.estado() == e and not (J / "traducao.nova").exists(), x
        return
    raise SystemExit(f"aceitou {p}")


t = DIST.parent / "teste-traducao"
t.mkdir(exist_ok=True)
(t / "lixo.xdelta").write_bytes(b"nao sou uma traducao")
recusa(t / "lixo.xdelta", "SLES_517.59")
(t / "cortada.xdelta").write_bytes(PATCH.read_bytes()[:700_000])
recusa(t / "cortada.xdelta", "SLES_517.59")
# uma tradução que troca um byte do código: o mesmo disco com o executável mexido
dados = ISO.read_bytes()
i = dados.index((J / "build/game/disc/SLES_517.59").read_bytes()[:4096]) + 0x1000
(t / "codigo.iso").write_bytes(dados[:i] + bytes([dados[i] ^ 1]) + dados[i + 1:])
subprocess.run([XD, "-e", "-f", "-1", "-s", str(ISO), str(t / "codigo.iso"), str(t / "codigo.xdelta")], check=True)
from rexlauncher import idioma  # noqa: E402
recusa(t / "codigo.xdelta", idioma.t("trad.erro_codigo"))
for p in t.iterdir():
    p.unlink()
t.rmdir()

(J / "traducao/disco.iso").open("ab").write(b"x")  # cópia estragada: o jogo volta ao disco original
assert not traducao.estado()["nome"] and execucao.montar_comando()[0] == original
assert execucao.montar_comando()[1]["PS2_MAXIMO_LANGUAGE"] == "english"  # português sem a tradução
assert traducao.instalar(PATCH) == e
assert not traducao.remover()["nome"] and not (J / "traducao").exists() and execucao.montar_comando()[0] == original
assert configuracoes.ler()["valores"]["language"] == "english"
try:
    configuracoes.gravar("language", "portuguese")
    raise SystemExit("aceitou português sem a tradução")
except ValueError:
    pass
assert (marca(ISO), marca(J / "build/native/ps2run.exe")) == (iso0, exe0)
print("teste_traducao: ok")
