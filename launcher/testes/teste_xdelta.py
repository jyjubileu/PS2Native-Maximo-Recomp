"""teste_xdelta: aplica arquivos feitos pelo xdelta3 oficial (com e sem lzma) e recusa os danificados, cortados ou de outro disco.
   python -X utf8 -I -B teste_xdelta.py <xdelta3.exe>"""
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from rexlauncher import xdelta  # noqa: E402

XD = sys.argv[1]
rnd = random.Random(7)
with tempfile.TemporaryDirectory() as t:
    t = Path(t)
    a = bytearray(rnd.randbytes(3_000_000) + bytes(2_000_000) + b"Maximo contra o exercito de Zin. " * 60_000)
    b = bytearray(a)
    for _ in range(3000):
        i = rnd.randrange(len(b))
        b[i:i + rnd.randrange(1, 60)] = bytes(rnd.choices(b"abcdefgh ", k=rnd.randrange(0, 80)))
    b = b[2_000_000:] + b[:2_000_000] + b"xyz" * 100_000 + bytes(rnd.choices(b"texto novo ", k=400_000))
    (t / "a").write_bytes(a)
    (t / "b").write_bytes(b)
    boas = {}
    for nome, op in {"sem": ["-S", "none"], "lzma": ["-S", "lzma"], "padrao": [], "janela": ["-W", "65536", "-S", "lzma"], "semsoma": ["-n"], "semfonte": None}.items():
        d = t / nome
        fonte = ["-s", str(t / "a")] if op is not None else []
        subprocess.run([XD, "-e", "-9", "-f", *(op or []), *fonte, str(t / "b"), str(d)], check=True)
        assert xdelta.aplicar(t / "a", d, t / "s") == len(b) and (t / "s").read_bytes() == b, nome
        boas[nome] = d.read_bytes()
    print("aplicados:", {n: len(x) for n, x in boas.items()})
    recusados = 0
    for nome in ("sem", "lzma"):
        casos = [b"", b"PK\3\4" * 50, boas[nome][:len(boas[nome]) // 2]]
        for _ in range(60):
            x = bytearray(boas[nome])
            x[rnd.randrange(5, len(x))] ^= 1 << rnd.randrange(8)
            casos.append(bytes(x))
        for x in casos:
            (t / "ruim").write_bytes(x)
            try:
                xdelta.aplicar(t / "a", t / "ruim", t / "s")
                assert (t / "s").read_bytes() == b, "aplicou errado sem avisar"  # o bit trocado pode cair no cabeçalho informativo
            except xdelta.PatchInvalido:
                recusados += 1
    (t / "outro").write_bytes(a[::-1])
    for fonte in ("outro", "ruim"):
        try:
            xdelta.aplicar(t / fonte, t / "sem", t / "s")
            raise SystemExit("aceitou outro disco")
        except xdelta.PatchInvalido:
            recusados += 1
    try:
        subprocess.run([XD, "-e", "-f", "-S", "djw", "-s", str(t / "a"), str(t / "b"), str(t / "djw")], check=True)
        xdelta.aplicar(t / "a", t / "djw", t / "s")
        raise SystemExit("aceitou djw")
    except xdelta.PatchInvalido as e:
        print("djw:", e)
print(f"teste_xdelta: ok ({recusados} arquivos ruins recusados)")
