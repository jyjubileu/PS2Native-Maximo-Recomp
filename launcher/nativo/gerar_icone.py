"""Gera o ícone do launcher a partir do logo ORIGINAL aprovado (recorte do emblema: punho da espada com a gema verde).
Não cria arte nova: só recorta e reduz. Só biblioteca padrão (decodificador/codificador PNG mínimo).

Uso:  python -I gerar_icone.py <logo.png> <saída .ico> <saída .png da barra de título>
"""
import struct
import sys
import zlib
from pathlib import Path

RECORTE = (640, 0, 330)  # x, y, lado no logo_maximo_rex_vs_army_of_zin.png (1568x1003)
TAMANHOS_ICO = (256, 64, 48, 32, 24, 16)
TAMANHO_BARRA = 64       # exibido a 32 px na barra de título (nitidez em 200%)


def ler_png(caminho):
    dados = Path(caminho).read_bytes()
    assert dados[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, w = 8, b"", None
    while pos < len(dados):
        n, tipo = struct.unpack(">I4s", dados[pos:pos + 8])
        corpo = dados[pos + 8:pos + 8 + n]
        if tipo == b"IHDR":
            w, h, prof, cor, _, _, entrelacado = struct.unpack(">IIBBBBB", corpo)
            assert prof == 8 and cor == 6 and entrelacado == 0, "esperado RGBA 8 bits sem entrelaçamento"
        elif tipo == b"IDAT":
            idat += corpo
        pos += 12 + n
    bruto, bpp, linha = zlib.decompress(idat), 4, w * 4
    saida, anterior, i = bytearray(), bytearray(linha), 0
    for _ in range(h):
        filtro, atual = bruto[i], bytearray(bruto[i + 1:i + 1 + linha])
        i += 1 + linha
        for x in range(linha):
            a = atual[x - bpp] if x >= bpp else 0
            b = anterior[x]
            c = anterior[x - bpp] if x >= bpp else 0
            if filtro == 1:
                atual[x] = (atual[x] + a) & 255
            elif filtro == 2:
                atual[x] = (atual[x] + b) & 255
            elif filtro == 3:
                atual[x] = (atual[x] + (a + b) // 2) & 255
            elif filtro == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                atual[x] = (atual[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        saida += atual
        anterior = atual
    return w, h, saida


def recortar(w, px, x0, y0, lado):
    return [bytes(px[((y0 + y) * w + x0) * 4:((y0 + y) * w + x0 + lado) * 4]) for y in range(lado)]


def reduzir(linhas, lado, novo):
    """Média por área com alfa pré-multiplicado (sem halo escuro nas bordas)."""
    saida = []
    escala = lado / novo
    for ny in range(novo):
        y0, y1 = int(ny * escala), max(int(ny * escala) + 1, int((ny + 1) * escala))
        linha = bytearray()
        for nx in range(novo):
            x0, x1 = int(nx * escala), max(int(nx * escala) + 1, int((nx + 1) * escala))
            r = g = b = a = n = 0
            for y in range(y0, y1):
                l = linhas[y]
                for x in range(x0, x1):
                    pr, pg, pb, pa = l[x * 4:x * 4 + 4]
                    r += pr * pa; g += pg * pa; b += pb * pa; a += pa; n += 1
            linha += bytes((r // a, g // a, b // a, a // n) if a else (0, 0, 0, 0))
        saida.append(bytes(linha))
    return saida


def png(linhas, lado):
    def bloco(tipo, corpo):
        return struct.pack(">I", len(corpo)) + tipo + corpo + struct.pack(">I", zlib.crc32(tipo + corpo))
    bruto = b"".join(b"\x00" + l for l in linhas)
    return (b"\x89PNG\r\n\x1a\n" + bloco(b"IHDR", struct.pack(">IIBBBBB", lado, lado, 8, 6, 0, 0, 0))
            + bloco(b"IDAT", zlib.compress(bruto, 9)) + bloco(b"IEND", b""))


def main():
    logo, ico, barra = map(Path, sys.argv[1:4])
    w, h, px = ler_png(logo)
    x0, y0, lado = RECORTE
    base = recortar(w, px, x0, y0, lado)
    imagens = [png(reduzir(base, lado, t), t) for t in TAMANHOS_ICO]
    cab = struct.pack("<HHH", 0, 1, len(imagens))
    deslocamento = 6 + 16 * len(imagens)
    entradas = b""
    for t, img in zip(TAMANHOS_ICO, imagens):
        entradas += struct.pack("<BBBBHHII", t % 256, t % 256, 0, 0, 1, 32, len(img), deslocamento)
        deslocamento += len(img)
    ico.parent.mkdir(parents=True, exist_ok=True)
    ico.write_bytes(cab + entradas + b"".join(imagens))
    barra.write_bytes(png(reduzir(base, lado, TAMANHO_BARRA), TAMANHO_BARRA))
    print(f"{ico} ({len(TAMANHOS_ICO)} tamanhos) e {barra} ({TAMANHO_BARRA}px) a partir de {logo.name} {RECORTE}")


if __name__ == "__main__":
    main()
