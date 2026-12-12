"""Recorta uma região de um PNG (RGB ou RGBA, 8 bits, sem entrelaçamento) e grava um PNG RGBA. Só biblioteca padrão.
Usado para tirar o elmo da barra de título da imagem de referência aprovada (o kit não traz esse ícone como asset).

Uso:  python -I recortar_png.py <entrada.png> <x> <y> <largura> <altura> <saída.png>
"""
import struct
import sys
import zlib
from pathlib import Path


def ler_png(caminho):
    dados = Path(caminho).read_bytes()
    assert dados[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat = 8, b""
    while pos < len(dados):
        n, tipo = struct.unpack(">I4s", dados[pos:pos + 8])
        corpo = dados[pos + 8:pos + 8 + n]
        if tipo == b"IHDR":
            w, h, prof, cor, _, _, entrelacado = struct.unpack(">IIBBBBB", corpo)
            assert prof == 8 and cor in (2, 6) and entrelacado == 0, "esperado RGB/RGBA 8 bits sem entrelaçamento"
        elif tipo == b"IDAT":
            idat += corpo
        pos += 12 + n
    bpp = 4 if cor == 6 else 3
    bruto, linha = zlib.decompress(idat), w * bpp
    saida, anterior, i = [], bytearray(linha), 0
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
        saida.append(bytes(atual))
        anterior = atual
    return w, h, bpp, saida


def gravar_png(caminho, linhas, w, h):
    def bloco(tipo, corpo):
        return struct.pack(">I", len(corpo)) + tipo + corpo + struct.pack(">I", zlib.crc32(tipo + corpo))
    bruto = b"".join(b"\x00" + l for l in linhas)
    Path(caminho).write_bytes(b"\x89PNG\r\n\x1a\n" + bloco(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                              + bloco(b"IDAT", zlib.compress(bruto, 9)) + bloco(b"IEND", b""))


def main():
    entrada, x, y, lw, lh, saida = sys.argv[1], *map(int, sys.argv[2:6]), sys.argv[6]
    w, h, bpp, linhas = ler_png(entrada)
    rec = []
    for l in linhas[y:y + lh]:
        trecho = l[x * bpp:(x + lw) * bpp]
        if bpp == 3:
            trecho = b"".join(trecho[i:i + 3] + b"\xff" for i in range(0, len(trecho), 3))
        rec.append(trecho)
    gravar_png(saida, rec, lw, lh)
    print(f"{saida}: {lw}x{lh} de {Path(entrada).name} ({x},{y})")


if __name__ == "__main__":
    main()
