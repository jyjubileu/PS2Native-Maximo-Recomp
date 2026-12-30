"""Encantamentos da espada do primeiro Maximo (Ghosts to Glory PAL, SLES_507.03), tirados do disco do próprio jogador.
Só lê a ISO. Grava em saves\\encantamentos os três arquivos que o jogo lê (host/maximo_sword.cpp e host/maximo_first.cpp):
  maximo1.bin      lâminas, golpes, itens e figuras, convertidos para o formato do Army of Zin
  maximo1.bin.som  os sons das espadas
  maximo1.bin.elf  o programa do disco, que o jogo executa para as partículas
Nada disso vem no pacote do MaximoRex: são dados do disco do jogador e não saem da máquina dele.
"""
from __future__ import annotations

import hashlib
import logging
import math
import shutil
import struct
import threading
import zlib
from pathlib import Path

from . import configuracoes, execucao, idioma, iso, preferencias

log = logging.getLogger("rexlauncher")
SERIAL = "SLES_507.03"
_ELF_SHA256 = "03615557e6291b882a54165e068f653c8613856852e4250f7de4b075abfc3c99"
_ARQUIVOS = ("maximo1.bin", "maximo1.bin.som", "maximo1.bin.elf")
VERSAO = 1  # muda quando a conversão muda: os arquivos de uma versão antiga são pedidos de novo
_trava = threading.Lock()

# GLOBAL.PAK do Army of Zin (SLES_517.59): setor, tamanho, e onde ficam as tabelas de texturas, modelos e movimentos
_PACOTE = (0x31474145, 31651, 8401812, 36, 1753300, 1753336, 1753936, 4905996, 4906000, 4907256, 8401724)
_TEXTURAS = 118  # quantas texturas ele já tem: as novas entram depois

U = lambda b, o: struct.unpack_from("<I", b, o)[0]
K = lambda *v: struct.pack("<%dI" % len(v), *[x & 0xFFFFFFFF for x in v])
F = lambda *v: struct.pack("<%df" % len(v), *v)
H = lambda nome: zlib.crc32(b"g2g_" + nome.encode())


class DiscoErrado(ValueError):
    pass


def _exige(certo, onde) -> None:
    if not certo:
        raise DiscoErrado(f"formato inesperado em {onde}")


# ---------- leitura do disco ----------
class Disco:
    def __init__(self, f):
        self.f = f
        f.seek(16 * iso.SETOR)
        pvd = f.read(iso.SETOR)
        _exige(len(pvd) == iso.SETOR and pvd[:6] == b"\x01CD001", "ISO")
        self.pastas = {"": (U(pvd, 158), U(pvd, 166))}

    def _achar(self, pasta: str, nome: str) -> tuple[int, int]:
        lba, tam = self.pastas[pasta]
        self.f.seek(lba * iso.SETOR)
        for r in iso._registros(self.f.read(min(tam, 256 * iso.SETOR))):
            if len(r) > 33 and r[33:33 + r[32]].split(b";")[0].decode("latin-1").upper() == nome:
                return U(r, 2), U(r, 10)
        raise DiscoErrado(f"{pasta}/{nome} não existe no disco")

    def ler(self, caminho: str) -> bytes:
        *pastas, nome = caminho.split("/")
        atual = ""
        for p in pastas:
            filha = f"{atual}/{p}"
            if filha not in self.pastas:
                self.pastas[filha] = self._achar(atual, p)
            atual = filha
        lba, tam = self._achar(atual, nome)
        _exige(tam < 64 * 2**20, caminho)
        self.f.seek(lba * iso.SETOR)
        dados = self.f.read(tam)
        _exige(len(dados) == tam, caminho)
        return dados


class P:
    """Cursor de leitura: todo pedaço é conferido."""
    def __init__(self, b, p=0):
        self.b, self.p = b, p

    def r(self, n):
        v = self.b[self.p:self.p + n]
        _exige(len(v) == n, hex(self.p))
        self.p += n
        return v

    def u(self):
        return U(self.r(4), 0)

    def exp(self, *v):
        x = self.u()
        _exige(x in v, hex(self.p - 4))
        return x


# ---------- modelos (.PRS) ----------
def _nome(b):
    return b.split(b"\0")[0].decode("latin1")


def _quadros_da_textura(p):
    h = p.r(16)
    o = h
    for _ in range(U(h, 0)):
        c = p.r(16)
        o += c + p.r(U(c, 0) * 8)
    return o


def _malha1(p):
    n, m, _, _ = struct.unpack("<4I", p.r(16))
    _exige(n < 200, hex(p.p))
    fr = []
    for _ in range(n):
        h = struct.unpack("<4I", p.r(16))
        _exige(1 <= h[0] <= 4, hex(p.p))
        ps = []
        for _ in range(h[0]):
            x = p.r(0x28)
            ps.append(x + (_quadros_da_textura(p) if U(x, 20) & 1 else b""))
        fh = p.r(0x3C)
        _exige(U(fh, 12) < 3 and U(fh, 0) & 1 and U(fh, 4) < 1 << 20, hex(p.p))
        for _ in range(U(fh, 12)):
            p.r(4)
            p.r(8 + 32 * p.u())
        fr.append((h, ps, fh, p.r(U(fh, 4))))
    return n, m, fr


def _no1(p):
    rec, k = p.r(0x70), []
    m = _malha1(p)
    while p.exp(1, 2) == 1:
        k.append(_no1(p))
    return dict(nome=_nome(rec[:32]), rec=rec, mesh=m, kids=k)


def _osso1(p):
    rec, k = p.r(0x60), []
    m = _malha1(p)
    while p.exp(8, 9) == 8:
        k.append(_osso1(p))
    return dict(nome=_nome(rec[:32]), rec=rec, mesh=m, kids=k)


def _esqueleto1(p):
    h = struct.unpack("<4I", p.r(16))
    p.exp(8)
    b = _osso1(p)
    if h[0]:
        _malha1(p)
    p.exp(7)
    return b


# ---------- movimentos (.PRS) ----------
def _canal1(p):
    t = p.u()
    i, x, y, z = p.r(4)
    _exige(1 <= t <= 6 and i <= 3, hex(p.p))
    return t, i, (x, y, z), p.r(16 * (x + y + z))


def _trilha1(p):
    nm = _nome(p.r(32))
    p.exp(4)
    h = struct.unpack("<4I", p.r(16))
    _exige(h[1] <= 5, hex(p.p))
    c = [_canal1(p) for _ in range(h[1])]
    p.r(h[3] & 0xFFFF)
    _exige(h[3] >> 16 < 9, hex(p.p))
    p.r(32 * (h[3] >> 16))
    p.exp(5)
    return nm, h, c


def _movimento1(p):
    if p.exp(10, 12) == 12:  # de esqueleto, quadro a quadro: nenhum é usado aqui
        q, n = p.u(), p.u()
        _exige(q < 2000 and n < 200, hex(p.p))
        for _ in range(n):
            p.r(32)
            s = struct.unpack("<5I", p.r(20))
            _exige(s[4] < 9, hex(p.p))
            for x in s[:4]:
                p.r(x)
            p.r(32 * s[4])
        p.u()
        return dict(quadros=q, tr=[])
    p.r(40)
    q = p.u()
    p.r(32)
    n = p.u()
    _exige(n < 200, hex(p.p))
    t = [_trilha1(p) for _ in range(n)]
    p.exp(11)
    return dict(quadros=q, tr=t)


# ---------- conferência do que sai: o mesmo formato que o Army of Zin lê ----------
def _fx2(p):
    n = p.u()
    _exige(n < 50, "saída")
    p.r(0x28 * n)


def _no2(p):
    p.r(0xB4)
    _fx2(p)
    n, _, _, _ = struct.unpack("<4I", p.r(16))
    _exige(n < 200, "saída")
    for _ in range(n):
        h = struct.unpack("<4I", p.r(16))
        _exige(1 <= h[0] <= 4, "saída")
        for _ in range(h[0]):
            if U(p.r(0x40), 12) & 1:
                _quadros_da_textura(p)
        p.r(U(p.r(0x3C), 4))
    while p.exp(1, 2) == 1:
        _no2(p)


def _movimento2(p):
    p.exp(10)
    n = p.u()
    p.r(32)
    for _ in range(n):
        p.u()
        p.exp(4)
        for _ in range(struct.unpack("<4I", p.r(16))[1]):
            p.r(p.u())
        p.exp(5)
        _fx2(p)
    p.exp(11)


def _confere(r, le, ini):
    p = P(r, ini)
    le(p)
    _exige(p.p == len(r), "saída")
    return r


# ---------- texturas (.PRT) ----------
def _texturas1(b):
    """Paletas e texturas; numa textura de vários quadros (bit 17 do tipo) a seguinte é achada pelo formato."""
    np, nt = U(b, 8), U(b, 12)
    _exige(np < 1000 and nt < 1000, "PRT")
    pal = [b[32 + 1024 * i:32 + 1024 * i + 1024] for i in range(np)]
    o, T = 32 + 1024 * np, []

    def ok(o, k):
        for _ in range(k):
            if o == len(b):
                return True
            if o + 16 > len(b):
                return False
            w, h, t, s, m = struct.unpack_from("<HHIII", b, o)
            q = {0: 32, 1: 24, 2: 16, 0x13: 8, 0x14: 4}.get(t & 0xFFFF)
            if not q or w > 10 or h > 10 or s != (1 << w + h) * q // 8:
                return False
            if t >> 16:
                return True
            o += 16 + s
        return True

    for i in range(nt):
        _exige(o + 16 <= len(b), "PRT")
        w, h, k, s, m = struct.unpack_from("<HHIII", b, o)
        e = 0
        if k >> 16:
            while not ok(o + 16 + s + e, 4):
                e += 4
                _exige(o + e < len(b), "PRT")
        T.append((w, h, k & 0xFFFF, s, m, o + 16 + (e % s if k >> 16 else 0)))
        o += 16 + s + e
    return b, pal, T


# a memória de vídeo do PS2 guarda os pontos embaralhados: um de 8 bits é escrito como se fosse de 32
_B32 = ((0, 1, 4, 5, 16, 17, 20, 21), (2, 3, 6, 7, 18, 19, 22, 23), (8, 9, 12, 13, 24, 25, 28, 29), (10, 11, 14, 15, 26, 27, 30, 31))
_C32 = ((0, 1, 4, 5, 8, 9, 12, 13), (2, 3, 6, 7, 10, 11, 14, 15))
_WD = (((0, 1, 4, 5, 8, 9, 12, 13), (2, 3, 6, 7, 10, 11, 14, 15)), ((8, 9, 12, 13, 0, 1, 4, 5), (10, 11, 14, 15, 2, 3, 6, 7)))


def _at32(x, y, bw):
    p = y // 32 * bw + x // 64
    x %= 64
    y %= 32
    return p * 8192 + _B32[y // 8][x // 8] * 256 + y % 8 // 2 * 64 + _C32[y % 2][x % 8] * 4


def _at8(x, y, bw):
    p = y // 64 * bw + x // 128
    x %= 128
    y %= 64
    wx, co, wy = x % 16, y % 16 // 4, y % 4
    return p * 8192 + _B32[y // 16][x // 16] * 256 + co * 64 + _WD[(wy // 2) ^ (co & 1)][wy & 1][wx & 7] * 4 + (wx & 8) // 4 + wy // 2


def _textura2(b, paleta, lw, lh, tipo, o):
    _exige(tipo == 0x13, "textura")
    w, h = 1 << lw, 1 << lh
    mem = bytearray(max(w, 128) * max(h, 64) * 4)
    bw = max(w // 128, 1)
    for y in range(h):
        for x in range(w):
            mem[_at8(x, y, bw)] = b[o + y * w + x]
    px = bytearray()
    for y in range(h // 2):
        for x in range(w // 2):
            a = _at32(x, y, bw)
            px += mem[a:a + 4]
    cab = bytes([lw, lh, 0x13, 0, 0, 4, lw - 1, lh - 1]) + K(len(px) + 16) + b"\0" * 24 + struct.pack("<HHI", 0x410, w * h // 256 + 4, 0xFFFFFFFF)
    return cab + K(0x40, 0x08000000, 0, 0) + paleta + K(len(px) // 16, 0x08000000, 0, 0) + bytes(px)


_troca = lambda i: (i & 0xE7) | (i & 8) << 1 | (i & 16) >> 1  # a ordem das cores na paleta do PS2


def _pacotes(d):
    """Os lotes de vértices de um pacote VIF."""
    o, cur = 0, {}
    while o < len(d):
        c = U(d, o)
        cmd, num = (c >> 24) & 0x7F, (c >> 16) & 255
        o += 4
        if cmd >= 0x60:
            vn, vl = ((cmd >> 2) & 3) + 1, [32, 16, 8, 5][cmd & 3]
            n = ((num or 256) * vn * vl // 8 + 3) & ~3
            cur[(vn, vl, c & 0x3FF)] = d[o:o + n]
            o += n
        elif cmd in (0x17, 0x14, 0x15):
            yield list(cur.values())[0]
            cur = {}
        else:
            _exige(cmd in (0, 1, 3, 4, 0x10, 0x11), "vértices")


# ---------- a conversão ----------
_PRIMEIRO = 0xE00  # número novo = este + o número no primeiro jogo; os golpes montados ficam em 0xF00
_LAMINAS, _ITENS = (0x50, 0x51, 0x52, 0x53, 0x54), (0x2A, 0x2F, 0x31, 0x3A)
_UM, _LONGE = F(0, 0, 0, 1), F(0, 0, 0, 1, 1e5, 1e5, 1e5, 1.74e5)  # caixa que sempre cruza a borda da tela: o jogo então recorta


def _valor(ip, ks, t):
    if t <= ks[0][0]:
        return ks[0][1]
    for a, z in zip(ks, ks[1:]):
        if a[0] <= t < z[0]:
            u = (t - a[0]) / (z[0] - a[0])
            return (a[1] + (z[1] - a[1]) * u if ip == 1 else
                    (2 * u**3 - 3 * u * u + 1) * a[1] + (3 * u * u - 2 * u**3) * z[1] + (u**3 - 2 * u * u + u) * a[3] + (u**3 - u * u) * z[2])
    return ks[-1][1]


_can = lambda d: K(len(d)) + d
_denso = lambda t, v: _can(struct.pack("<I4H4x", t, 7, len(v), len(v), len(v)) + F(*[x[i] for i in range(3) for x in v]))
_fixo = lambda t, *v: _can(K(t, 0x10001, 0, 0) + F(0, *v))
_opac = lambda ks: _can(struct.pack("<I4H4x", 4, 2, len(ks), 0, 0) + b"".join(F(a, v, 0, 0) for a, v in ks))
_trilha = lambda nome, q, cs: K(H(nome), 4, q + 1, len(cs), 0, 0) + b"".join(cs) + K(5, 0)
_mov = lambda trs: K(10, len(trs)) + F(0, 2, -15, 1, 40, 40, 40, 70) + b"".join(trs) + K(11)


def _canais(tr, rec, q, Q):  # as chaves já são o valor final; o eixo sem chaves fica no repouso
    cs = []
    for t, ip, (x, y, z), d in tr[2]:
        ks = [struct.unpack_from("<4f", d, 16 * k) for k in range(x + y + z)]
        if t == 4:
            op = [(k[0] + q * v, min(1, k[1])) for v in range((Q + q - 1) // q) for k in ks if v == 0 or k[0] > 0]
            op = [k for k in op if k[0] < Q - 4] + [(Q - 4, op[-1][1]), (Q, 0)]
            cs.append(_opac(op))
            continue
        e, v = (ks[:x], ks[x:x + y], ks[x + y:]), []
        base = struct.unpack_from("<3f", rec, {1: 32, 2: 48, 3: 64}[t])
        for j in range(Q + 1):
            volta, tt = divmod(j, q) if j < Q or Q % q else (Q // q - 1, q)
            v.append([(_valor(ip, e[i], tt) + (volta * round((e[i][-1][1] - e[i][0][1]) / 360) * 360 if t == 2 else 0)) if e[i] else base[i]
                      for i in range(3)])
        cs.append(_denso(t, v))
    return cs


class _Conversor:
    def __init__(self, disco: Disco):
        b = disco.ler("PSXDATA/GAME/GLOBAL.PRS")
        p = P(b, 32)
        self.G = [(_no1 if p.exp(1, 6) == 1 else _esqueleto1)(p) for _ in range(p.u())]
        p.exp(2)
        self.AN = [_movimento1(p) for _ in range(p.u())]
        self.prt, self.fx = (_texturas1(disco.ler(f"PSXDATA/{n}.PRT")) for n in ("GAME/GLOBAL", "FX/FX"))
        self.folha = disco.ler("PSXDATA/GAME/INTRFACE.TEX")
        _exige(len(self.folha) == 2112 + 2 * 65536, "INTRFACE.TEX")
        self.usa, self.ids, self.aids, self.mod, self.ani = [], [], [], b"", b""

    def tx(self, t):  # as texturas na ordem em que entram
        if t not in self.usa:
            self.usa.append(t)
        return _TEXTURAS + self.usa.index(t)

    def malha(self, ms, luz, base=128):  # base: a cor cheia de um vértice
        n, mm, fr = ms
        if n == 1 and not luz and U(fr[0][1][0], 12) in (2, 4):
            mm = 1  # só soma luz: transparente, sem gravar a profundidade
        fr = [(f, i >= n - mm) for i, f in enumerate(fr) if U(f[1][0], 4) != 0xFFFFFFFF]  # sem textura: só o lugar de onde saem partículas
        o = K(len(fr), sum(t for _, t in fr), 0, 0)
        for i, ((h, ps, fh, d), clara) in enumerate(fr):
            o += K(len(ps), i + 1, 2 * clara, 0)  # 2: depois dos outros transparentes
            for j, p in enumerate(ps):
                _, t, tipo, mist = struct.unpack_from("<4I", p)
                a, = struct.unpack_from("<f", p, 16)
                an, pal = U(p, 20) & 1, [0] * 8
                if tipo == 5:
                    pal[0], pal[1], pal[4], pal[5] = 3, 10, 3, 9  # reflexo, como nas chaves do jogo
                elif len(ps) > 1:
                    pal[4] = 15
                if a == 0:
                    a = 1.0  # o código do primeiro jogo acende
                if j == 0 and not clara:
                    mist = 1  # a primeira camada de uma peça sólida é opaca
                if mist == 4:
                    mist = 2  # soma de luz: no Army of Zin, 4 escurece
                o += K(self.tx(t), 1 if tipo == 5 else 0, mist, an) + F(1, 1, 1, a) + K(*pal) + p[40:]
            v = b""
            for x in _pacotes(d):
                q = U(x, 0) & 0x7FFF
                _exige(3 <= q <= 30, "vértices")
                st = co = po = no = b""
                for k in range(q):
                    a = 16 + 64 * k
                    st += x[a:a + 8]
                    r = struct.unpack_from("<3f", x, a + 16)
                    co += bytes([min(255, int(z * base / 255 + .5)) for z in r[::-1]] + [0x7F])
                    po += x[a + 32:a + 44] + K(0x3F800000 | (U(x, a + 44) & 0x8000))
                    no += x[a + 48:a + 60]
                v += _lote(q, st, co, po, no)
            v += bytes(-len(v) % 16)
            o += K(1, len(v), 0, 0) + fh[16:52] + K(0xFFFFFFFF, 0) + v
        return o

    def no(self, n, luz, base):
        r = n["rec"]
        return (_cabeca(n["nome"], r[32:48], r[48:64], r[64:80], r[80:112]) + self.malha(n["mesh"], luz, base)
                + b"".join(K(1) + self.no(k, luz, base) for k in n["kids"]) + K(2))

    def modelo(self, i, r):
        self.ids.append(i)
        self.mod += _confere(r, _no2, 4)

    def animacao(self, i, trs):
        self.aids.append(i)
        self.ani += _confere(_mov(trs), _movimento2, 0)

    def _nos(self, q, a, trs, Q, *resto):
        T = {t[0]: t for t in a["tr"]}

        def anda(n):
            if n["nome"] in T:
                trs.append(_trilha(n["nome"], Q, _canais(T[n["nome"]], n["rec"], *resto)))
            for k in n["kids"]:
                anda(k)
        anda(q)

    def golpe(self, i, Q, anda, sobe, centro, meia):
        """Um nó que anda, com a área que acerta. O que se vê são partículas (host/maximo_sword_fx.cpp)."""
        q, a, esc = self.G[0x59], self.AN[0xB3], .001
        vazio = K(0, 0, 0, 0)
        self.modelo(i, K(1) + _cabeca("golpe") + vazio + K(1) + _cabeca("acerto") + _NADA + K(2) + K(1) + _cabeca("desenho") + vazio
                    + K(1) + self.no(q, False, 128) + K(2) + K(2))
        passo = lambda y: _denso(1, [(0, y, -anda * j / Q) for j in range(Q + 1)])  # nos filhos: o jogo soma o movimento da raiz sem girar
        raio = math.sqrt(sum(x * x for x in meia))
        acerto = (bytes.fromhex("05000000060004000100040000000000") + F(0) + K(0x81) + F(Q - 6, 0) + F(Q - 5) + K(0) + F(Q, 0)
                  + F(*centro, 1, *meia, raio))
        trs = [_trilha("golpe", Q, [_fixo(1, 0, 0, 0)]), _trilha("acerto", Q, [passo(0), _can(acerto)]),
               _trilha("desenho", Q, [passo(sobe), _fixo(3, esc, esc, esc)])]
        self._nos(q, a, trs, Q, a["quadros"], Q)
        self.animacao(i, trs)

    def marca(self, i, visto, mov):
        """As marcas de impacto: só desenho, uma vez."""
        q, a = self.G[visto], self.AN[mov]
        Q = a["quadros"]
        trs = [_trilha("marca", Q, [_fixo(3, 1, 1, 1)])]
        self.modelo(i, K(1) + _cabeca("marca", caixa=_LONGE) + K(0, 0, 0, 0) + K(1) + self.no(q, False, 128) + K(2))
        self._nos(q, a, trs, Q, Q, Q)
        self.animacao(i, trs)

    def figura(self, t, j):  # a marca no cabeçalho é como o jogo acha a figura
        b, pal, T = self.fx
        w, h, k, _, m, o = T[t]
        return _marcada(_textura2(b, pal[m >> 16], w, h, k, o), j)

    def tudo(self) -> bytes:
        G, AN = self.G, self.AN
        # a altura dos itens vem da animação, que aqui soma com a do modelo
        giros = [G[i]["kids"][0]["kids"][0] for i in _ITENS]
        for k in giros:
            _exige(k["nome"] == "Rotation_and_bob", "itens")
            k["rec"] = k["rec"][:32] + _UM + k["rec"][48:]
        for i in _LAMINAS + _ITENS:
            n = G[i]
            if i == 0x53:  # sólida: sem gravar a profundidade, a névoa de trás passa por cima dela
                n["mesh"] = (n["mesh"][0], 0, n["mesh"][2])
            self.modelo(_PRIMEIRO + i, K(1) + self.no(n, i not in (0x51, 0x53), 48))  # 48: com 128 a luz das fases passa de 255 e dá a volta
        giro = giros[0]
        self.animacao(0xF00, [_trilha(G[_ITENS[0]]["nome"], 120, [_fixo(1, 0, 0, 0)]),
                              _trilha(giro["nome"], 120, _canais(AN[0x5A]["tr"][0], giro["rec"], 120, 120))])
        for g in ((0xF01, 30, 30, 2.8, (0, 2, -1), (3, 3, 3)), (0xF02, 30, 30, 2.8, (0, 2, -1), (3, 3, 3)),
                  (0xF03, 41, 27.3, 0, (0, 4, -7), (9.5, 5, 8)),  # cinco ondas, uma a cada 6 quadros e 4 unidades (0x134C60)
                  (0xF04, 25, 25, 2.8, (0, 0, -1), (6.5, 3, 3)), (0xF15, 12, 0, 0, (0, 2, 0), (5, 4, 5)),
                  (0xF14, 25, 0, 0, (0, 5, 0), (15, 8, 15)), (0xF11, 25, 0, 0, (0, 5, 0), (15, 8, 15)),
                  (0xF12, 39, 0, 0, (0, 5, 0), (15, 8, 15)), (0xF13, 17, 0, 0, (0, 5, -7), (18, 8, 16))):
            self.golpe(*g)
        for m in ((0xF26, 0x56, 0xB1), (0xF27, 0x57, 0xB2), (0xF28, 0x59, 0xB3), (0xF29, 0x84, 0xFF), (0xF2A, 0x86, 0x106)):
            self.marca(*m)
        # o cone de luz da descida: em pé, e maximo_sword_fx.cpp o deita ao longo da lâmina
        k = G[0x8D]["kids"][0]
        k = dict(k, rec=k["rec"][:32] + _UM + _UM + k["rec"][64:])
        u = [min(1, max(0, (j - 2) / 6)) for j in range(17)]
        u = [x * x * (3 - 2 * x) for x in u]
        self.modelo(0xF25, K(1) + _cabeca("cone") + K(0, 0, 0, 0) + K(1) + self.no(k, False, 128) + K(2))
        self.animacao(0xF25, [_trilha("cone", 16, [_fixo(3, 1, 1, 1)]),
                              _trilha(k["nome"], 16, [_denso(1, [(0, -3.09 + 3 * x, 0) for x in u]),
                                                      _denso(3, [(.92 + .57 * x, .12 + .63 * x, .92 + .57 * x) for x in u]),
                                                      _opac([(0, 0), (2, 0), (8, .5), (10, .5), (16, 0)])])])
        # a fita do golpe: maximo_sword_fx.cpp escreve os 24 vértices a cada quadro; .53125 na textura é como ele a acha
        n = 24
        v = _lote(n, F(0, .53125) * n, bytes([128] * 4) * n, b"".join(F(0, 0, 0) + K(0x3F800000 | 0x8000 * (k < 2)) for k in range(n)), F(0, 1, 0) * n)
        v += bytes(-len(v) % 16)
        self.modelo(0xF30, K(1) + _cabeca("fita", caixa=_LONGE) + K(1, 1, 0, 0) + K(1, 1, 2, 0) + K(self.tx("fita"), 0, 1, 0) + F(1, 1, 1, 1)
                    + K(*[0] * 8) + K(1, len(v), 0, 0) + _LONGE + K(1, 0xFFFFFFFF, 0) + v + K(2))
        self.aids.append(0xF30)
        self.ani += _confere(K(10, 1) + _LONGE + _trilha("fita", 1000000, [_fixo(1, 0, 0, 0)]) + K(11), _movimento2, 0)
        for m in ((0xF21, 0xA2, 0xB9), (0xF22, 0x88, 0x10A), (0xF23, 0x5D, 0xB8), (0xF24, 0x5C, 0xB7)):
            self.marca(*m)
        tex = b"".join(self._textura(t) for t in self.usa)
        # as figuras das partículas, na ordem de kPictures em maximo_sword_fx.cpp; as quatro últimas sobem dos itens
        tex += b"".join(self.figura(t, j) for j, t in enumerate((2, 3, 4, 6, 0xD, 0xF, 0x10, 0, 5, 0x1D)))
        for n in range(4):
            px, pal = _reduz(_medalhao(self.folha, n), n + 1)
            tex += _marcada(_textura2(px, pal, 7, 7, 0x13, 0), 10 + n)
        tex += b"".join(self.figura(t, 14 + j) for j, t in enumerate((9, 0xB, 0xC, 0xA)))
        return (K(*_PACOTE, len(self.usa) + 18, len(tex), len(self.ids), len(self.mod), len(self.aids), len(self.ani))
                + K(*self.ids) + K(*self.aids) + tex + self.mod + self.ani)

    def _textura(self, t):
        if t == "fita":  # branca, e a opacidade cresce para a direita
            return _textura2(bytes(range(64)) * 64, b"".join(bytes([255, 255, 255, min(128, (_troca(i) & 63) * 2)]) for i in range(256)), 6, 6, 0x13, 0)
        b, pal, T = self.prt
        w, h, k, _, m, o = T[t]
        return _textura2(b, pal[m >> 16], w, h, k, o)


def _lote(q, st, co, po, no):
    return (K(0x01000404, 0x6C018000, q, 0, 0, 0) + K(0x64008001 | q << 16) + st + K(0x6E00801F | q << 16) + co + K(0x6C00803D | q << 16) + po
            + K(0x6800805B | q << 16) + no + K(0x17000000))


def _nada():  # uma peça invisível: só para a área que acerta existir
    v = _lote(3, bytes(24), bytes(12), (bytes(12) + K(0x3F808000)) * 3, bytes(36)).replace(K(0x64008001 | 3 << 16), K(0x64038001))
    v += bytes(-len(v) % 16)
    return (K(1, 1, 0, 0) + K(1, 1, 2, 0) + K(0xFFFFFFFF, 0, 1, 0) + F(1, 1, 1, 0) + K(*[0] * 8) + K(1, len(v), 0, 0) + F(0, 0, 0, 1, 1, 1, 1, 1.74)
            + K(1, 0xFFFFFFFF, 0) + v)


_NADA = _nada()


def _cabeca(nome, pos=_UM, rot=_UM, esc=F(1, 1, 1, 1), caixa=F(0, 0, 0, 1, 1, 1, 1, 1.74)):
    return K(H(nome)) + pos + rot + esc + _UM + _UM + bytes(64) + caixa + K(0)


def _marcada(t, j):
    _exige(not any(t[12:20]), "figura")
    return t[:12] + b"G2FX" + K(j) + t[20:]


# ---------- o medalhão da HUD, montado das peças da folha do primeiro jogo: aro, pedra e caveira ----------
def _tom(l, *p):  # cor pela clareza: pontos (clareza, r, g, b)
    for a, z in zip(p, p[1:]):
        if l <= z[0]:
            k = max(0, (l - a[0]) / (z[0] - a[0]))
            return [m + (n - m) * k for m, n in zip(a[1:], z[1:])]
    return p[-1][1:]


_PEDRAS = (((0, 0, 0, 0), (80, 95, 5, 1), (195, 205, 38, 13), (230, 240, 110, 35)), ((0, 0, 0, 0), (80, 8, 72, 128), (195, 30, 155, 200), (230, 60, 195, 225)),
           ((0, 0, 0, 0), (80, 110, 100, 3), (195, 210, 202, 3), (230, 250, 242, 20)), ((0, 0, 0, 0), (80, 45, 1, 78), (195, 122, 5, 180), (230, 185, 35, 235)))
_OURO = ((0, 0, 0, 0), (28, 38, 20, 1), (42, 58, 34, 4), (75, 112, 86, 20), (120, 150, 122, 48))


def _peca(folha, x0, y0, w, h):
    """Leitor suavizado de um pedaço da folha, que está de cabeça para baixo: (quanto cobre, clareza média, clareza máxima)."""
    def ponto(x, y):
        i = folha[2112 + (y0 + h - 1 - y) * 256 + (x0 + x) % 256]
        p = [min(255, 2 * v) for v in folha[64 + 4 * i:67 + 4 * i]]
        return (sum(p) / 3, max(p)) if i != 9 else None  # 9: o fundo
    g = [[ponto(x, y) for x in range(w)] for y in range(h)]

    def amostra(x, y):
        x, y = x - .5, y - .5
        a, b = math.floor(x), math.floor(y)
        f = [(max(0, 1 - abs(x - u)) * max(0, 1 - abs(y - v)), *g[v][u]) for u in (a, a + 1) for v in (b, b + 1) if 0 <= u < w and 0 <= v < h and g[v][u]]
        c = sum(q for q, _, _ in f)
        return (c, sum(q * m for q, m, _ in f) / c, sum(q * m for q, _, m in f) / c) if c > .01 else (0, 0, 0)
    return amostra


def _medalhao(folha, n):
    aro, pedra, caveira = _peca(folha, 169, 116, 60, 60), _peca(folha, 25, 135, 36, 36), _peca(folha, 61, 205, 23, 23)
    E, px = 60 / 88, []
    for y in range(96):
        for x in range(96):
            u, v = x - 47.5, y - 47.5
            r, c = math.hypot(u, v), [0, 0, 0]

            def poe(q, p):
                nonlocal c
                q = min(1, q)
                c = [a * (1 - q) + b * q for a, b in zip(c, p)]
            if r < 30:
                poe(1, (12, 6, 2))
            if r > 27.5:
                q, m, _ = aro(30 + u * E, 30 + v * E)
                poe(q, _tom(m, *_OURO))
            q, _, m = pedra(18 + u * E, 18 + v * E)
            poe(q * min(1, max(0, 26.5 - r)), _tom(m, *_PEDRAS[n]))
            q, _, m = caveira(11.5 + (u + .5) * E, 11.5 + (v - 1) * E)
            poe(q, [min(212, max(6, (m - 66) * 2.35))] * 3)
            g = round(math.degrees(math.atan2(u, -v)) / 18) * 18  # os 20 traços em volta, os quatro das pontas maiores
            a = math.radians(g)
            f, d = u * math.sin(a) - v * math.cos(a), abs(u * math.cos(a) + v * math.sin(a))
            w, h = (2.8, 6.7) if g % 90 == 0 else (2.1, 3.4)
            s = min(w - d, h - abs(f - 31))
            if s > -.5:
                poe(s + .5, (225, 45, 40) if s > 1 else (165, 28, 22))
            px.append(tuple(min(255, int(z)) for z in c))
    return px


def _reduz(px, n):
    """96x96 para 128x128 em 256 cores; cada traço tem duas cores só dele na paleta (214+2i): o código do jogo apaga os gastos."""
    R, o = 47, []

    def cor(x, y):
        x0, y0 = int(x), int(y)
        a, b = x - x0, y - y0
        pontos = ((x0, y0, (1 - a) * (1 - b)), (x0 + 1, y0, a * (1 - b)), (x0, y0 + 1, (1 - a) * b), (x0 + 1, y0 + 1, a * b))
        return tuple(sum(w * px[96 * v + u][c] for u, v, w in pontos) for c in range(3))
    for y in range(128):
        for x in range(128):
            u, v = (x - 63.5) / 64 * R, (y - 63.5) / 64 * R
            r, c, i = math.hypot(u, v), cor(47.5 + u, 47.5 + v), None
            if r > 39 and (min(abs(u), abs(v)) > 8.3 or r > 44):
                i = 0  # fora do aro e das quatro pontas
            elif r > 26 and c[0] > 105 and c[0] > 2 * c[1]:
                i = 214 + 2 * (round(math.degrees(math.atan2(u, -v)) / 18) % 20) + (c[0] > 170)
            o.append((i, tuple(int(z) for z in c)))
    faixa = lambda q, c: max(p[c] for p in q) - min(p[c] for p in q)
    grupos = [[c for i, c in o if i is None]]
    while len(grupos) < 212:
        k = max(range(len(grupos)), key=lambda j: len(grupos[j]) * max(faixa(grupos[j], c) for c in range(3)))
        q = grupos.pop(k)
        e = max(range(3), key=lambda c: faixa(q, c))
        q.sort(key=lambda p: p[e])
        grupos += [q[:len(q) // 2], q[len(q) // 2:]]
    cores, perto = [tuple(sum(p[c] for p in q) // len(q) for c in range(3)) for q in grupos], {}
    for i, c in o:
        if i is None and c not in perto:
            perto[c] = 1 + min(range(len(cores)), key=lambda j: sum((a - b) ** 2 for a, b in zip(cores[j], c)))
    pal = [(0xF1, 0xA2, n, 0)] + [(*p, 128) for p in cores]
    pal += [(0, 0, 0, 0)] * (214 - len(pal)) + [(150, 25, 20, 128), (225, 45, 40, 128)] * 21
    return bytes(perto[c] if i is None else i for i, c in o), b"".join(bytes(pal[_troca(i)]) for i in range(256))


# ---------- sons (.BD: volume, número, onde, tom; depois ADPCM do PS2) ----------
_SONS = (16, 17, 19, 21, 22, 24, 26, 28, 30, 32, 190, 339, 437, 438)


def _sons(b: bytes) -> bytes:
    n, T = U(b, 0), {}
    _exige(4 + 12 * n < len(b), "sons")
    for i in range(n):
        v, k, o, p, p2 = struct.unpack_from("<HHIHH", b, 4 + 12 * i)
        T.setdefault(k, (v, o, p, p2))
    saida = K(len(_SONS))
    for i in _SONS:
        _exige(i in T and (T[i][0], *T[i][2:]) == (75, 1024, 1024), "sons")
        o, s, t, r = 4 + 12 * n + T[i][1], 0, 0, []
        while o + 16 <= len(b):
            h, fim = b[o], b[o + 1]
            a, z = ((0, 0), (60, 0), (115, -52), (98, -55), (122, -60))[h >> 4] if h >> 4 < 5 else (0, 0)
            if fim == 7:
                break
            for j in range(28):
                q = (b[o + 2 + j // 2] >> (4 * (j & 1))) & 15
                q -= 16 * (q > 7)
                x = max(-32768, min(32767, (q << 12 >> (h & 15)) + (s * a + t * z) / 64))
                s, t = x, s
                r.append(int(x))
            o += 16
            if fim & 1:
                break
        saida += struct.pack("<II%dh" % len(r), i, len(r), *r)
    return saida


def converter(caminho: Path) -> tuple[bytes, bytes, bytes]:
    with open(caminho, "rb") as f:
        disco = Disco(f)
        _exige(SERIAL.encode() in disco.ler("SYSTEM.CNF"), "SYSTEM.CNF")
        elf = disco.ler(SERIAL)
        _exige(hashlib.sha256(elf).hexdigest() == _ELF_SHA256, SERIAL)
        return _Conversor(disco).tudo(), _sons(disco.ler("PSXDATA/SOUND/GRAVE.BD")), elf


# ---------- launcher ----------
def _pasta() -> Path | None:
    s = preferencias.pasta_saves()
    return s / "encantamentos" if s else None


def pronto() -> bool:
    p = _pasta()
    try:
        return bool(p) and (p / "versao").read_text(encoding="ascii") == str(VERSAO) and all((p / n).is_file() for n in _ARQUIVOS)
    except (OSError, ValueError):
        return False


def estado() -> dict:
    return {"pronto": pronto(), "importando": _trava.locked()}


def importar(caminho: Path) -> dict:
    p = _pasta()
    if p is None or not p.parent.is_dir():
        raise RuntimeError(idioma.t("cfg.instale_primeiro"))
    if execucao.jogo_aberto():
        raise RuntimeError(idioma.t("cfg.feche_jogo"))
    if not _trava.acquire(blocking=False):
        raise RuntimeError(idioma.t("enc.importando"))
    novo = p.with_name("encantamentos.novo")
    try:
        try:
            dados = converter(caminho)
        except (DiscoErrado, struct.error, IndexError, KeyError, UnicodeDecodeError) as e:
            log.warning("encantamentos: disco recusado: %s", e)
            raise ValueError(idioma.t("enc.disco_errado", serial=SERIAL)) from e
        shutil.rmtree(novo, ignore_errors=True)
        novo.mkdir()
        for n, d in zip(_ARQUIVOS, dados):
            (novo / n).write_bytes(d)
        (novo / "versao").write_text(str(VERSAO), encoding="ascii")
        shutil.rmtree(p, ignore_errors=True)
        novo.rename(p)  # só troca no fim: uma falha mantém o que já havia
        configuracoes.gravar("sword_drops", "on")
        log.info("encantamentos importados")
        return estado()
    finally:
        shutil.rmtree(novo, ignore_errors=True)
        _trava.release()


def escolher() -> dict:
    from . import servidor  # import tardio: o servidor importa este módulo
    return {"caminho": servidor._dialogo(servidor._DIALOGO_ISO, idioma.t("enc.dialogo"), idioma.t("iso.dialogo_filtro"))}
