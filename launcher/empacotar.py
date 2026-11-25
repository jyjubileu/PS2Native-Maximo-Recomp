"""Monta a distribuição do Maximo ReX Launcher a partir da bancada Fênix (ferramenta de desenvolvimento).

A pasta gerada não depende da bancada: leva o launcher, as ferramentas portáteis, a fonte da Base 3 (git archive da tag),
third_party, o PNACH de widescreen e só os entries.txt das gravações. NÃO leva a ISO, extrações do disco nem as gravações de
memória (overlays/vu0/vu1), que são dumps do jogo.

Uso:  python -I empacotar.py <pasta de saída nova> [--bancada C:\\MaximoRex-Fenix] [--tag maximo-rex-base-3]
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

AQUI = Path(__file__).resolve().parent
FERRAMENTAS = ("python", "llvm-mingw", "cmake", "ninja")
IGNORAR_LAUNCHER = shutil.ignore_patterns("data", "__pycache__", "empacotar.py", "testes", "nativo", "*.pyc")
WEBVIEW2_SDK = "toolchain/webview2-sdk/1.0.4370.26/pacote"  # Microsoft.Web.WebView2 do nuget.org (REX-LAUNCHER-NATIVE-01)


def tipo_arquivo(p: Path) -> str:
    """'doc': documentação (.md), que não participa da compilação nem da execução; 'critico': todo o resto
    (ferramentas, fontes, bibliotecas, scripts, launcher)."""
    return "doc" if p.suffix.lower() == ".md" else "critico"


def log(msg: str) -> None:
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def git(bancada: Path, *args: str, binario: bool = False):
    exe = bancada / "toolchain" / "mingit" / "cmd" / "git.exe"
    r = subprocess.run([str(exe), "-C", str(bancada / "repo"), *args], capture_output=True, check=True)
    return r.stdout if binario else r.stdout.decode("utf-8").strip()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("saida", type=Path)
    ap.add_argument("--bancada", type=Path, default=AQUI.parents[2] if len(AQUI.parents) > 2 else Path("C:/MaximoRex-Fenix"))
    ap.add_argument("--tag", default="maximo-rex-base-3")
    a = ap.parse_args()
    bancada, saida = a.bancada.resolve(), a.saida.resolve()
    if saida.exists():
        sys.exit(f"A pasta de saída já existe: {saida}")
    sys.path.insert(0, str(AQUI))
    from rexlauncher import ambiente  # noqa: E402

    commit = git(bancada, "rev-parse", f"{a.tag}^{{commit}}")
    log(f"tag {a.tag} = {commit[:7]}")
    runtime = saida / "runtime"
    fonte = runtime / "fonte"
    fonte.mkdir(parents=True)

    log("fonte: git archive da tag")
    with zipfile.ZipFile(io.BytesIO(git(bancada, "archive", "--format=zip", a.tag, binario=True))) as z:
        z.extractall(fonte)
    log("third_party (wgpu-native, SDL2, DXC)")
    shutil.copytree(bancada / "repo" / "third_party", fonte / "third_party")

    log("gravações: só entries.txt (endereços); overlays/vu0/vu1 ficam de fora")
    for perfil in ("4x3", "16x9"):
        destino = runtime / "seeds" / f"maximo-pal-{perfil}"
        destino.mkdir(parents=True)
        shutil.copy2(bancada / "repo" / "games" / f"maximo-pal-{perfil}-clean" / "entries.txt", destino / "entries.txt")
    (runtime / "patches").mkdir()
    shutil.copy2(bancada / "repo" / ".local" / "patches" / "SLES-51759_86E533E0.pnach", runtime / "patches")

    for nome in FERRAMENTAS:
        log(f"ferramenta: {nome}")
        shutil.copytree(bancada / "toolchain" / nome, saida / "ferramentas" / nome)

    log("launcher")
    shutil.copytree(AQUI, saida / "launcher", ignore=IGNORAR_LAUNCHER)
    shutil.copy2(AQUI / "LEIA-ME.md", saida / "LEIA-ME.md")

    log("janela própria: compila MaximoReX-Launcher.exe (llvm-mingw + SDK do WebView2)")
    compilado = AQUI / "nativo" / "saida"  # fora do Git (.gitignore); recompilado a cada distribuição
    subprocess.run([sys.executable, "-X", "utf8", "-I", str(AQUI / "nativo" / "build_nativo.py"),
                    "--sdk", str(bancada / WEBVIEW2_SDK), "--llvm", str(bancada / "toolchain" / "llvm-mingw"),
                    "--saida", str(compilado)], check=True)
    for nome in ("MaximoReX-Launcher.exe", "WebView2Loader.dll", "WebView2-LICENSE.txt"):
        shutil.copy2(compilado / nome, saida / nome)
    # Modo compatível (janela do Edge, como na v0.2.1): para quando o WebView2 Runtime não estiver disponível.
    (saida / "MaximoReX-Launcher (modo compatível).cmd").write_text(
        "@echo off\r\nrem Maximo ReX Launcher no modo compativel (janela do Microsoft Edge). Use o MaximoReX-Launcher.exe.\r\n"
        'start "" "%~dp0ferramentas\\python\\pythonw.exe" "%~dp0launcher\\launcher.py" %*\r\n', encoding="ascii")

    # O manifesto é sempre o ÚLTIMO passo: qualquer arquivo copiado para a distribuição depois dele a deixa inconsistente
    # (REX-LAUNCHER-FIX-01). Para mudar algo, gere uma distribuição nova.
    log("manifesto (tipo, tamanho e SHA-256 de cada arquivo)")
    arquivos = {}
    for p in sorted(saida.rglob("*")):
        if p.is_file():
            arquivos[p.relative_to(saida).as_posix()] = {"tipo": tipo_arquivo(p), "tam": p.stat().st_size,
                                                         "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
    manifesto = {
        "launcher": ambiente.LAUNCHER_VERSAO, "base": a.tag, "commit": commit,
        "gerado": time.strftime("%Y-%m-%d %H:%M:%S"), "iso_sha256": ambiente.ISO_SHA256,
        "total_bytes": sum(v["tam"] for v in arquivos.values()), "arquivos": arquivos,
    }
    (runtime / "manifesto.json").write_text(json.dumps(manifesto, indent=1), encoding="utf-8")
    log(f"pronto: {saida} ({manifesto['total_bytes'] / 2**20:.0f} MB, {len(arquivos)} arquivos)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
