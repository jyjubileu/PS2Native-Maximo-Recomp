"""teste_idioma_f1 (F1IDIOMA-01): o idioma do launcher e o do F1 (ui_language do rex-settings.ini) andam juntos.
    <python> -I teste_idioma_f1.py"""
import json
import os
import sys
import tempfile
from pathlib import Path

with tempfile.TemporaryDirectory() as t:
    dados, jogo = Path(t) / "dados", Path(t) / "jogo"
    (jogo / "saves").mkdir(parents=True)
    dados.mkdir()
    (dados / "launcher-settings.json").write_text(json.dumps({"destino": str(jogo), "idioma": "en"}), encoding="utf-8")
    os.environ.update(REX_LAUNCHER_DATA=str(dados), REX_PORTATIL="0")
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    sys.dont_write_bytecode = True
    from rexlauncher import idioma  # noqa: E402
    ini = jogo / "saves" / "rex-settings.ini"

    assert idioma.atual() == "en", "sem ui_language no ini vale a escolha do launcher"
    idioma.sincronizar()
    assert "ui_language = en" in ini.read_text(encoding="utf-8"), "ao abrir o jogo o ini recebe o idioma do launcher"
    ini.write_text(ini.read_text(encoding="utf-8").replace("ui_language = en", "ui_language = de"), encoding="utf-8")
    os.utime(ini, ns=(ini.stat().st_mtime_ns + 10**9,) * 2)
    assert idioma.atual() == "de", "a escolha feita no F1 vale para o launcher"
    idioma.definir("fr")
    assert "ui_language = fr" in ini.read_text(encoding="utf-8") and idioma.atual() == "fr", "a escolha do launcher vai para o F1"
    ini.write_text("ui_language = klingon\n", encoding="utf-8")
    os.utime(ini, ns=(ini.stat().st_mtime_ns + 2 * 10**9,) * 2)
    assert idioma.atual() == "fr", "um valor desconhecido no ini é ignorado"
print("teste_idioma_f1: ok")
