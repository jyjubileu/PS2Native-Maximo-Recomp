"""Aplica um .xdelta (VCDIFF, RFC 3284, como o xdelta3 grava) só com a biblioteca padrão. O arquivo vem da internet: tudo é conferido
e qualquer coisa fora do formato levanta PatchInvalido, sem gravar além do tamanho anunciado de cada janela.
"""
from __future__ import annotations

import lzma
import zlib
from pathlib import Path
from typing import Callable

JANELA_MAX = 256 * 2**20
SAIDA_MAX = 9 * 10**9  # um DVD de duas camadas


class PatchInvalido(ValueError):
    pass


def _tabela() -> list[tuple]:
    """A tabela de códigos padrão (RFC 3284, 5.6): (tipo, tamanho, modo, tipo2, tamanho2, modo2)."""
    t = [("R", 0, 0, None, 0, 0)]
    t += [("A", n, 0, None, 0, 0) for n in range(18)]
    t += [("C", n, m, None, 0, 0) for m in range(9) for n in (0, *range(4, 19))]
    t += [("A", a, 0, "C", c, m) for m in range(6) for a in range(1, 5) for c in range(4, 7)]
    t += [("A", a, 0, "C", 4, m) for m in range(6, 9) for a in range(1, 5)]
    t += [("C", 4, m, "A", 1, 0) for m in range(9)]
    return t


_TABELA = _tabela()


class _Leitor:
    def __init__(self, b: bytes, i: int = 0, fim: int | None = None):
        self.b, self.i, self.fim = b, i, len(b) if fim is None else fim

    def byte(self) -> int:
        if self.i >= self.fim:
            raise PatchInvalido("arquivo cortado")
        self.i += 1
        return self.b[self.i - 1]

    def inteiro(self) -> int:
        v = 0
        for _ in range(10):
            c = self.byte()
            v = v << 7 | c & 127
            if c < 128:
                return v
        raise PatchInvalido("número longo demais")

    def pular(self, n: int) -> int:
        """Reserva n bytes e devolve onde começam."""
        i = self.i
        if n > self.fim - i:
            raise PatchInvalido("arquivo cortado")
        self.i += n
        return i


def aplicar(original: Path, patch: Path, saida: Path, progresso: Callable[[float], None] = lambda f: None) -> int:
    """Grava em `saida` o original com o patch aplicado e devolve o tamanho. `progresso` recebe de 0 a 1 e pode levantar para cancelar."""
    b = Path(patch).read_bytes()
    r = _Leitor(b)
    if b[:3] != b"\xd6\xc3\xc4":
        raise PatchInvalido("não é um arquivo .xdelta")
    r.i = 4
    h = r.byte()
    if h & ~5 or b[3] or (h & 1 and r.byte() != 2):  # 2 = lzma, a que o xdelta3 usa por padrão
        raise PatchInvalido("compressão não suportada")
    # um fluxo xz por seção (dados, instruções, endereços), que continua de uma janela para a outra
    xz = [lzma.LZMADecompressor(lzma.FORMAT_XZ, memlimit=512 * 2**20) for _ in range(3)] if h & 1 else None
    if h & 4:
        r.pular(r.inteiro())
    total = 0
    with open(original, "rb") as f, open(saida, "w+b") as s:
        tam_original = f.seek(0, 2)
        while r.i < r.fim:
            w = r.byte()
            fonte = b""
            if w & 3 == 3 or w & ~7:
                raise PatchInvalido("janela desconhecida")
            if w & 3:
                n, pos = r.inteiro(), r.inteiro()
                de, limite = (f, tam_original) if w & 1 else (s, total)
                if n > JANELA_MAX or pos + n > limite:
                    raise PatchInvalido("o patch é de outro disco")
                de.seek(pos)
                fonte = de.read(n)
            n = r.inteiro()
            i = r.pular(n)
            alvo = _janela(_Leitor(b, i, i + n), fonte, w & 4, xz)
            s.seek(total)
            s.write(alvo)
            total += len(alvo)
            if total > SAIDA_MAX:
                raise PatchInvalido("resultado grande demais")
            progresso(r.i / r.fim)
    return total


def _secao(r: _Leitor, n: int, xz) -> _Leitor:
    i = r.pular(n)
    if xz is None:
        return _Leitor(r.b, i, i + n)
    comprimida = _Leitor(r.b, i, i + n)
    tam = comprimida.inteiro()
    if tam > JANELA_MAX:
        raise PatchInvalido("seção grande demais")
    try:
        saida = xz.decompress(r.b[comprimida.i:i + n], tam) if tam else b""
        while len(saida) < tam and not xz.eof and not xz.needs_input:
            saida += xz.decompress(b"", tam - len(saida))
    except lzma.LZMAError as e:
        raise PatchInvalido(f"compressão danificada: {e}") from e
    if len(saida) != tam:
        raise PatchInvalido("compressão danificada")
    return _Leitor(saida)


def _janela(r: _Leitor, fonte: bytes, com_soma: int, xz) -> bytearray:
    tam = r.inteiro()
    comprimidas = r.byte()  # bits: 1 dados, 2 instruções, 4 endereços
    if tam > JANELA_MAX or comprimidas & ~7 or (comprimidas and not xz):
        raise PatchInvalido("compressão não suportada")
    nd, ni, ne = r.inteiro(), r.inteiro(), r.inteiro()
    soma = int.from_bytes(r.b[(i := r.pular(4)):i + 4], "big") if com_soma else None
    dados, inst, ender = [_secao(r, n, xz[k] if comprimidas >> k & 1 else None) for k, n in enumerate((nd, ni, ne))]
    alvo, base = bytearray(), len(fonte)
    perto, prox, iguais = [0] * 4, 0, [0] * 768
    while inst.i < inst.fim:
        e = _TABELA[inst.byte()]
        for tipo, n, modo in (e[:3], e[3:]):
            if tipo is None:
                continue
            n = n or inst.inteiro()
            if len(alvo) + n > tam:
                raise PatchInvalido("janela maior que o anunciado")
            if tipo == "A":
                i = dados.pular(n)
                alvo += dados.b[i:i + n]
            elif tipo == "R":
                alvo += bytes([dados.byte()]) * n
            else:
                aqui = base + len(alvo)
                if modo >= 6:
                    a = iguais[(modo - 6) * 256 + ender.byte()]
                else:
                    v = ender.inteiro()
                    a = v if modo == 0 else aqui - v if modo == 1 else perto[modo - 2] + v
                if not 0 <= a < aqui:
                    raise PatchInvalido("endereço fora do disco")
                perto[prox], prox, iguais[a % 768] = a, (prox + 1) % 4, a
                if a < base:
                    k = min(n, base - a)
                    alvo += fonte[a:a + k]
                    n, a = n - k, base
                a -= base
                while n:  # a cópia pode alcançar o que ela mesma acabou de escrever
                    k = min(n, len(alvo) - a)
                    alvo += alvo[a:a + k]
                    n, a = n - k, a + k
    if len(alvo) != tam or (soma is not None and zlib.adler32(alvo) != soma):
        raise PatchInvalido("a conferência não bateu: o patch é de outro disco ou está danificado")
    return alvo
