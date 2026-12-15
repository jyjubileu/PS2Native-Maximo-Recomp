"""Arte dos menus em 16:9 (menu_aspect = art): converte a imagem escolhida em saves\\menu-arte.png, que o runtime decodifica sozinho
(limites do runtime: 8192 px por lado; aqui o que passa de 3840x2160 é reduzido, mantendo a proporção)."""
from __future__ import annotations

import os
import subprocess
from pathlib import Path

from . import idioma, preferencias

LADO_MAX = 8192

# Origem e destino por variável de ambiente (sem problemas de aspas). Saída: "<largura> <altura>" ou nada (falha).
_CONVERTER = r"""
Add-Type -AssemblyName System.Drawing
try {
  $i = [System.Drawing.Image]::FromFile($env:REX_ORIGEM)
  try {
    $w = $i.Width; $h = $i.Height
    if ($w -gt %d -or $h -gt %d) { exit 0 }
    $e = [Math]::Min(1.0, [Math]::Min(3840.0 / $w, 2160.0 / $h))
    $nw = [int][Math]::Max(1, [Math]::Round($w * $e)); $nh = [int][Math]::Max(1, [Math]::Round($h * $e))
    $b = New-Object System.Drawing.Bitmap $nw, $nh
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.DrawImage($i, 0, 0, $nw, $nh)
    $g.Dispose()
    $b.Save($env:REX_DESTINO, [System.Drawing.Imaging.ImageFormat]::Png)
    $b.Dispose()
    "$nw $nh"
  } finally { $i.Dispose() }
} catch { }
""" % (LADO_MAX, LADO_MAX)


def importar(origem: Path, saves: Path) -> dict:
    origem, saves = Path(origem), Path(saves)
    erro = {"ok": False, "erro": idioma.t("cfg.menu_arte.erro")}
    novo = saves / "menu-arte.png.novo"
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-Command", _CONVERTER], stdin=subprocess.DEVNULL, capture_output=True,
                           timeout=120, creationflags=subprocess.CREATE_NO_WINDOW,
                           env={**os.environ, "REX_ORIGEM": str(origem), "REX_DESTINO": str(novo)})
        medidas = r.stdout.decode("utf-8", "replace").split()
        if len(medidas) != 2 or not novo.is_file():
            return erro
        novo.replace(saves / "menu-arte.png")  # só troca no fim: o arquivo anterior fica intacto em qualquer falha
        return {"ok": True, "caminho": str(saves / "menu-arte.png"), "largura": int(medidas[0]), "altura": int(medidas[1])}
    except (OSError, ValueError, subprocess.SubprocessError):
        return erro
    finally:
        novo.unlink(missing_ok=True)


def escolher() -> dict:
    from . import servidor  # import tardio: o servidor importa este módulo
    saves = preferencias.pasta_saves()
    if saves is None or not saves.is_dir():
        return {"ok": False, "erro": idioma.t("cfg.sem_pasta")}
    caminho = servidor._dialogo(servidor._DIALOGO_ISO, idioma.t("cfg.menu_arte.escolher"), idioma.t("cfg.menu_arte.filtro"))
    if not caminho:
        return {"ok": False, "cancelado": True}
    return importar(Path(caminho), saves)
