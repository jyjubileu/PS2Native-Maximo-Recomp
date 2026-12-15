"""teste_menu_arte: importar() converte JPG/PNG/BMP para saves\\menu-arte.png (PowerShell + System.Drawing); lixo e imagem grande demais
não mexem no arquivo anterior e não deixam .novo.   <python> -I teste_menu_arte.py"""
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path

LAUNCHER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LAUNCHER))
sys.dont_write_bytecode = True
from rexlauncher import menu_arte  # noqa: E402

GERAR = r"""
Add-Type -AssemblyName System.Drawing
function Nova($w, $h, $caminho, $fmt) {
  $b = New-Object System.Drawing.Bitmap $w, $h
  $g = [System.Drawing.Graphics]::FromImage($b); $g.Clear([System.Drawing.Color]::Crimson); $g.Dispose()
  $b.Save($caminho, $fmt); $b.Dispose()
}
Nova 320 180 "$env:T\a.jpg" ([System.Drawing.Imaging.ImageFormat]::Jpeg)
Nova 16 9 "$env:T\b.png" ([System.Drawing.Imaging.ImageFormat]::Png)
Nova 40 30 "$env:T\c.bmp" ([System.Drawing.Imaging.ImageFormat]::Bmp)
Nova 8200 8 "$env:T\larga.png" ([System.Drawing.Imaging.ImageFormat]::Png)
Nova 4000 3000 "$env:T\grande.png" ([System.Drawing.Imaging.ImageFormat]::Png)
"""


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def dims(p):
    d = p.read_bytes()
    assert d[:8] == b"\x89PNG\r\n\x1a\n", "não é PNG"
    return int.from_bytes(d[16:20], "big"), int.from_bytes(d[20:24], "big")


with tempfile.TemporaryDirectory() as t:
    t = Path(t)
    saves = t / "saves"
    saves.mkdir()
    subprocess.run(["powershell", "-NoProfile", "-Command", GERAR], check=True, env={**os.environ, "T": str(t)}, stdin=subprocess.DEVNULL)
    arte = saves / "menu-arte.png"

    r = menu_arte.importar(t / "a.jpg", saves)
    assert r["ok"] and (r["largura"], r["altura"]) == (320, 180) and dims(arte) == (320, 180), r
    (t / "jpg_como.png").write_bytes((t / "a.jpg").read_bytes())  # JPG renomeado para .png
    assert menu_arte.importar(t / "jpg_como.png", saves)["ok"] and dims(arte) == (320, 180)
    assert menu_arte.importar(t / "b.png", saves)["ok"] and dims(arte) == (16, 9)
    assert menu_arte.importar(t / "c.bmp", saves)["ok"] and dims(arte) == (40, 30)
    r = menu_arte.importar(t / "grande.png", saves)  # acima de 3840x2160: reduzido, mesma proporção
    assert r["ok"] and dims(arte) == (2880, 2160) == (r["largura"], r["altura"]), r

    antes = sha(arte)
    (t / "lixo.png").write_bytes(b"isto nao e uma imagem" * 50)
    for ruim in (t / "lixo.png", t / "larga.png", t / "nao-existe.png"):  # lixo, lado > 8192, ausente
        r = menu_arte.importar(ruim, saves)
        assert not r["ok"] and r["erro"], (ruim, r)
        assert sha(arte) == antes, f"{ruim.name}: menu-arte.png mudou"
    assert sorted(p.name for p in saves.iterdir()) == ["menu-arte.png"], list(saves.iterdir())  # nenhum .novo sobra
print("teste_menu_arte: ok")
