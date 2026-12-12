"""Compila o MaximoReX-Launcher.exe (host Win32 + WebView2) com o llvm-mingw da bancada.

Saída em nativo\\saida\\: MaximoReX-Launcher.exe (libc++ estática; só DLLs do Windows), WebView2Loader.dll e a licença do
SDK do WebView2 (redistribuição permitida com o aviso). Chamado pelo empacotar.py; pode rodar sozinho:

    python -I build_nativo.py --sdk <pasta do pacote Microsoft.Web.WebView2> --llvm <llvm-mingw>
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

AQUI = Path(__file__).resolve().parent
BIBLIOTECAS = ["-lole32", "-loleaut32", "-lshell32", "-luser32", "-lgdi32", "-ldwmapi", "-luuid", "-ladvapi32"]


def gerar_uuids(webview2_h: Path, destino: Path) -> int:
    """__CRT_UUID_DECL para cada interface do WebView2.h: faz o __uuidof funcionar no mingw."""
    texto = webview2_h.read_text(encoding="utf-8", errors="replace")
    linhas = ["// Gerado por build_nativo.py a partir de " + webview2_h.name + ". Não editar.", "#pragma once"]
    vistos = set()
    for m in re.finditer(r'MIDL_INTERFACE\("([0-9a-fA-F-]{36})"\)\s*\n\s*(\w+)\s*:', texto):
        guid, nome = m.group(1), m.group(2)
        if nome in vistos:
            continue
        vistos.add(nome)
        p = guid.split("-")
        b = p[3] + p[4]
        bytes_ = ", ".join("0x" + b[i:i + 2] for i in range(0, 16, 2))
        linhas.append(f"__CRT_UUID_DECL({nome}, 0x{p[0]}, 0x{p[1]}, 0x{p[2]}, {bytes_})")
    destino.parent.mkdir(parents=True, exist_ok=True)
    destino.write_text("\n".join(linhas) + "\n", encoding="utf-8")
    return len(vistos)


def rodar(cmd: list) -> None:
    print("$", subprocess.list2cmdline([str(c) for c in cmd]), flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", type=Path, required=True)
    ap.add_argument("--llvm", type=Path, required=True)
    ap.add_argument("--saida", type=Path, default=AQUI / "saida")
    a = ap.parse_args()
    nativo_sdk = a.sdk / "build" / "native"
    saida, gerado = a.saida.resolve(), a.saida.resolve() / "gerado"
    saida.mkdir(parents=True, exist_ok=True)
    n = gerar_uuids(nativo_sdk / "include" / "WebView2.h", gerado / "webview2_uuids.h")
    print(f"{n} interfaces com UUID")
    bin_ = a.llvm / "bin"
    rodar([bin_ / "llvm-windres.exe", "-I", AQUI, AQUI / "recursos.rc", "-O", "coff", "-o", gerado / "recursos.o"])
    rodar([bin_ / "clang++.exe", "-std=c++20", "-O2", "-municode", "-mwindows", "-static", "-Wall", "-Wno-unknown-pragmas",
           "-I", nativo_sdk / "include", "-I", gerado, AQUI / "host.cpp", gerado / "recursos.o",
           "-o", saida / "MaximoReX-Launcher.exe", "-s", *BIBLIOTECAS])
    shutil.copy2(nativo_sdk / "x64" / "WebView2Loader.dll", saida / "WebView2Loader.dll")
    shutil.copy2(a.sdk / "LICENSE.txt", saida / "WebView2-LICENSE.txt")
    print("pronto:", saida)
    return 0


if __name__ == "__main__":
    sys.exit(main())
