"""Gera ui-rml/icones.png (folha de sprites 64x64, branco sobre transparente) a partir dos <symbol> SVG da interface
aprovada (ui/index.html), para o RmlUi, que não desenha SVG sem plugin. A cor vem depois, pelo image-color do RCSS.

Rasteriza com o Microsoft Edge em modo headless (perfil temporário; não toca no Edge do usuário).
Origem e licença: os desenhos são os <symbol> SVG feitos para o próprio launcher (ui/index.html, mais EXTRA abaixo), sem
biblioteca de ícones de terceiros; mesma licença do projeto. A folha aprovada (proto-04/05-b) tem SHA-256
00F5DA3ADCAF6C9BAC8A28D2031D0F531603E1B4BAE7D92260D982BBBEF8B3C2 e fica no Git (REX-NATIVE-09).
uso: python gerar_icones.py [pasta de saída]   (padrão: ui-rml/, que sobrescreve a folha aprovada)
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RAIZ = Path(__file__).resolve().parents[2]          # launcher/
HTML = RAIZ / "ui" / "index.html"
DESTINO = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else RAIZ / "ui-rml"  # outra pasta: conferir a reprodução
SAIDA = DESTINO / "icones.png"
LADO = 64
# ícones da janela (inline no index.html, sem <symbol>) e a seta do <select> (data URI no CSS)
EXTRA = {
    "jan-min": ('0 0 10 10', '<path d="M0 5.5h10" stroke="currentColor" stroke-width="1"/>'),
    "jan-max": ('0 0 10 10', '<rect x=".5" y=".5" width="9" height="9" fill="none" stroke="currentColor" stroke-width="1"/>'),
    "jan-rest": ('0 0 10 10', '<path d="M2.5 2.5V.5h7v7h-2M.5 2.5h7v7h-7z" fill="none" stroke="currentColor" stroke-width="1"/>'),
    "jan-fechar": ('0 0 10 10', '<path d="M.5.5l9 9M9.5.5l-9 9" stroke="currentColor" stroke-width="1"/>'),
    "seta": ('0 0 12 8', '<path d="M1 1l5 5 5-5" fill="none" stroke="currentColor" stroke-width="1.6"/>'),
}


def edge():
    for p in (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"):
        if Path(p).is_file():
            return p
    sys.exit("Microsoft Edge não encontrado")


def main():
    DESTINO.mkdir(parents=True, exist_ok=True)
    texto = HTML.read_text(encoding="utf-8")
    simbolos = [(m.group(1), m.group(2), m.group(3)) for m in
                re.finditer(r'<symbol id="i-([\w-]+)" viewBox="([^"]+)">(.*?)</symbol>', texto, re.S)]
    simbolos += [(k, v[0], v[1]) for k, v in EXTRA.items()]
    celulas = "".join(f'<svg viewBox="{vb}" style="width:{LADO}px;height:{LADO}px;display:block;float:left;color:#fff;'
                      f'overflow:visible">{corpo}</svg>' for _, vb, corpo in simbolos)
    largura = LADO * len(simbolos)
    pagina = (f'<!doctype html><html><body style="margin:0;background:transparent;width:{largura}px;height:{LADO}px">'
              f'{celulas}</body></html>')
    tmp = Path(tempfile.mkdtemp(prefix="rex-icones-"))
    try:
        (tmp / "icones.html").write_text(pagina, encoding="utf-8")
        subprocess.run([edge(), "--headless=new", "--disable-gpu", f"--user-data-dir={tmp / 'perfil'}",
                        "--hide-scrollbars", "--force-device-scale-factor=1", "--default-background-color=00000000",
                        f"--window-size={largura},{LADO}", f"--screenshot={SAIDA}", (tmp / "icones.html").as_uri()],
                       check=True, capture_output=True, timeout=120)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    # @spritesheet para o RCSS
    linhas = [f"\t\ti-{nome}: {i * LADO}px 0px {LADO}px {LADO}px;" for i, (nome, _, _) in enumerate(simbolos)]
    (DESTINO / "icones.rcss").write_text(
        "/* Gerado por ferramentas/gerar_icones.py a partir dos <symbol> de ui/index.html. Não editar à mão. */\n"
        "@spritesheet icones\n{\n\tsrc: icones.png;\n" + "\n".join(linhas) + "\n}\n", encoding="utf-8")
    print(f"{len(simbolos)} ícones -> {SAIDA}")


if __name__ == "__main__":
    main()
