"""Músicas do jogador na janela do ReX Native: toca as da pasta em ordem, pula arquivo estragado, para no botão e grava a escolha.

Sem barulho: o driver "disk" do SDL grava o que seria tocado em <saida>\\som.raw.

    python -X utf8 -I -B teste_musica_nativo.py --exe <MaximoReX-Native.exe> --python <python.exe> --launcher <pasta> --saida <pasta nova> [--mp3 <arquivo>]
"""
import argparse
import array
import json
import math
import os
import shutil
import sys
import time
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from teste_ini_ilegivel_nativo import Nativo, esperar, ok, resultados  # noqa: E402

ap = argparse.ArgumentParser()
for a in ("--exe", "--python", "--launcher", "--saida"):
    ap.add_argument(a, required=True)
ap.add_argument("--mp3")
a = ap.parse_args()
a.exe, a.python, a.launcher = (str(Path(x).resolve()) for x in (a.exe, a.python, a.launcher))
saida = Path(a.saida).resolve()
dados, musicas, raw = saida / "dados", saida / "Músicas do João", saida / "som.raw"
dados.mkdir(parents=True)
pref = dados / "launcher-settings.json"


def tom(nome, hz, taxa, canais):
    with wave.open(str(musicas / nome), "wb") as w:
        w.setnchannels(canais), w.setsampwidth(2), w.setframerate(taxa)
        w.writeframes(array.array("h", (int(16000 * math.sin(2 * math.pi * hz * i / taxa)) for i in range(taxa) for _ in range(canais))).tobytes())


def abrir():
    env = {**os.environ, "REX_LAUNCHER_DATA": str(dados), "SDL_AUDIO_DRIVER": "disk", "SDL_AUDIO_DISK_OUTPUT_FILE": str(raw)}
    return Nativo([a.exe, "--teste", "--musicas", str(musicas), "--python", a.python, "--launcher", a.launcher], env)


def fechar(n):
    n.p.stdin.close()
    n.p.terminate()
    n.p.wait(20)


def frequencias():  # Hz de cada 0,25 s do canal esquerdo, pelas passagens por zero (o driver grava 44,1 kHz, estéreo, S16)
    s = array.array("h", raw.read_bytes()[: raw.stat().st_size // 4 * 4])[::2]
    return [round(sum((s[i] < 0) != (s[i + 1] < 0) for i in range(p, p + 11024)) / 2 * 4, -1) for p in range(0, len(s) - 11025, 11025)], s


n = abrir()
try:
    e = esperar(n, lambda e: e.get("E"), 10)
    ok(musicas.is_dir() and not e["musica"], "a pasta que falta é criada e, vazia, fica em silêncio")
    n.cmd("mouse #btn-musica 0", 0.5)
    ok(not pref.is_file() or "musica" not in json.loads(pref.read_text(encoding="utf-8")) or json.loads(pref.read_text(encoding="utf-8"))["musica"], "com a pasta vazia o botão não desliga a música")
    tom("b.wav", 1000, 44100, 2)
    (musicas / "a estragada.mp3").write_bytes(b"isto nao e uma musica" * 50)
    (musicas / "leia.txt").write_text("nada", encoding="utf-8")
    tom("C.WAV", 500, 22050, 1)
    e = esperar(n, lambda e: e["musica"], 10)
    ok(e["musica"], "músicas postas com o launcher aberto começam a tocar")
    time.sleep(4)
    n.cmd("mouse #btn-musica 0")
    e = esperar(n, lambda e: not e["musica"], 10)
    ok(not e["musica"] and json.loads(pref.read_text(encoding="utf-8"))["musica"] is False, "um clique para a música e a escolha fica gravada")
finally:
    fechar(n)
f, s = frequencias()
print("       Hz a cada 0,25 s:", f)
trocas = [x for i, x in enumerate(f) if x in (1000, 500) and (i == 0 or next((y for y in reversed(f[:i]) if y in (1000, 500)), 0) != x)]
ok(trocas[:3] == [1000, 500, 1000], f"em ordem alfabética, sem a estragada, e recomeça ({trocas})")
ini, fim = next(i for i, v in enumerate(s) if v), len(s) - next(i for i, v in enumerate(reversed(s)) if v)
calado = maior = 0
for v in s[ini:fim]:
    calado = calado + 1 if abs(v) < 40 else 0
    maior = max(maior, calado)
ok(maior < 441, f"sem buraco no som, nem na troca de música (maior silêncio: {maior / 44.1:.1f} ms)")

n = abrir()
try:
    time.sleep(2)
    e = esperar(n, lambda e: False, 2)
    ok(e.get("E") and not e["musica"], "desligada, continua desligada ao abrir de novo")
    if a.mp3:
        shutil.rmtree(musicas), musicas.mkdir(), shutil.copy(a.mp3, musicas)
    n.cmd("mouse #btn-musica 0")
    ok(esperar(n, lambda e: e["musica"])["musica"], "outro clique liga de novo")
    time.sleep(8 if a.mp3 else 0)
finally:
    fechar(n)
if a.mp3:
    _, s = frequencias()
    ok(max(s) > 1000, f"o mp3 toca: {len(s) / 44100:.1f} s, pico {max(s)}")
certos = sum(c for c, _ in resultados)
print(f"{certos}/{len(resultados)}")
sys.exit(certos != len(resultados))
