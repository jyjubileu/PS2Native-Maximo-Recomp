"""LAG-01: _guardar_capturas junta entries.txt e overlays\\ de build\\game em capturas\\ (união, só linhas no formato do runner)."""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from rexlauncher.instalador import _guardar_capturas  # noqa: E402

with tempfile.TemporaryDirectory() as t:
    t = Path(t)
    jogo, dest, msgs = t / "build" / "game", t / "capturas", []
    _guardar_capturas(jogo, dest, msgs.append)
    assert not dest.exists(), "sem build: nada criado"
    (jogo / "overlays").mkdir(parents=True)
    (jogo / "entries.txt").write_text("2b2500\n190720\n00514000_374FA291:1b80\nlixo aqui\n190720\n", encoding="utf-8")
    (jogo / "overlays" / "00514000_374FA291.bin").write_bytes(b"\1" * 16)
    (jogo / "overlays" / "outro.txt").write_text("x")
    _guardar_capturas(jogo, dest, msgs.append)
    assert (dest / "entries.txt").read_text() == "2b2500\n190720\n00514000_374FA291:1b80\n", (dest / "entries.txt").read_text()
    assert sorted(p.name for p in (dest / "overlays").iterdir()) == ["00514000_374FA291.bin"]
    # segunda build: a nova anota outra entrada; a antiga fica (união)
    (jogo / "entries.txt").write_text("2b2500\n1e85d0\n", encoding="utf-8")
    _guardar_capturas(jogo, dest, msgs.append)
    assert (dest / "entries.txt").read_text() == "2b2500\n190720\n00514000_374FA291:1b80\n1e85d0\n"
    assert "1 entradas e 0 imagens" in msgs[-1], msgs
print("teste_capturas: ok")
