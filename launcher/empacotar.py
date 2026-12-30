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
import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

AQUI = Path(__file__).resolve().parent
FERRAMENTAS = ("python", "llvm-mingw", "cmake", "ninja")
ASSETS_NATIVO = ("inicio.rml", "rex.rcss", "icones.rcss", "icones.png",  # ui-rml/ lido pelo MaximoReX-Native.exe
                 *(f"idiomas/{i}.json" for i in ("pt-BR", "en", "es", "fr", "de", "it")),  # catálogos do idioma do launcher (REX-NATIVE-13)
                 *(f"../../imagens/{i}.png" for i in ("fundo", "esquerda", "centro", "direita", "lua")))  # artes da cena, fora do Git como os outros PNGs
IGNORAR_LAUNCHER = shutil.ignore_patterns("data", "__pycache__", "empacotar.py", "zipar.py", "testes", "nativo", "nativo-rmlui", "ferramentas",
                                          "*.pyc")
# A instalação só roda estes três scripts. Os outros ficam de fora: o Start.cmd do projeto original abre um PowerShell escondido, e o
# Defender já acusou o zip da 0.9.0 como Trojan:Script (REX-NATIVE-19)
SCRIPTS_USADOS = {"scripts/build_maximo.py", "scripts/disc.py", "scripts/pnach.py"}
SCRIPTS_EXT = {".py", ".ps1", ".sh", ".mjs", ".awk", ".cs", ".cmd", ".bat", ".js"}
FORA_DA_FONTE = ("app", "server", "web", "tools", "scripts/espada", "scripts/hud-espada", "third_party/wgpu-native/lib/wgpu_native.dll",
                 "third_party/wgpu-native/lib/libwgpu_native.dll.a", "third_party/sdl2/lib/libSDL2_test.a")
# artes que só a página do WebView2 usa; as do ReX Native estão em imagens/
IMAGENS_WEB = ("logo_maximo_rex_vs_army_of_zin.png", "maximo_e_companheira.png", "fundo_atmosferico_recriado_sem_ui.png",
               "faixa_hero_completa.png", "inimigos_direita_com_fundo.png", "icone_maximo_rex_64.png")
IMAGENS = "imagens"  # fora do manifesto: o usuário troca estas artes, e a verificação não deve acusá-las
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


def arquivos_da_pasta(bancada: Path, fonte: Path) -> tuple[list[str], str]:
    """Os arquivos do Git e os novos ainda sem commit, e o SHA-1 do conteúdo: é ele que diz ao launcher que a build é de outra versão."""
    exe = bancada / "toolchain" / "mingit" / "cmd" / "git.exe"
    saida = subprocess.run([str(exe), "-C", str(fonte), "ls-files", "-coz", "--exclude-standard"], capture_output=True, check=True).stdout
    arquivos = sorted({r for r in saida.decode("utf-8").split("\0") if r and (fonte / r).is_file()})
    soma = hashlib.sha1()
    for r in arquivos:
        soma.update(r.encode() + b"\0" + hashlib.sha1((fonte / r).read_bytes()).digest())
    return arquivos, soma.hexdigest()


def enxugar(fonte: Path) -> None:
    """Tira da cópia da fonte o que a instalação não usa. Os tests/*.cpp ficam: o CMake exige que existam."""
    for rel in FORA_DA_FONTE:
        alvo = fonte / rel
        shutil.rmtree(alvo) if alvo.is_dir() else alvo.unlink(missing_ok=True)
    for p in list(fonte.rglob("*")):
        if p.is_file() and p.suffix.lower() in SCRIPTS_EXT and p.relative_to(fonte).as_posix() not in SCRIPTS_USADOS:
            p.unlink()
    if faltam := [r for r in SCRIPTS_USADOS if not (fonte / r).is_file()]:
        sys.exit(f"Faltam na fonte: {', '.join(faltam)}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("saida", type=Path)
    ap.add_argument("--bancada", type=Path, default=AQUI.parents[2] if len(AQUI.parents) > 2 else Path("C:/MaximoRex-Fenix"))
    ap.add_argument("--tag", default="maximo-rex-base-3")
    ap.add_argument("--fonte", type=Path, help="MaximoRex Plus: leva os arquivos desta pasta como estão (com o que ainda não tem commit) em vez da --tag")
    ap.add_argument("--host", choices=("webview2", "nativo"), default="webview2",
                    help="nativo: ReX Native (C++ + SDL3 + RmlUi + FreeType, REX-NATIVE-03), sem WebView2")
    ap.add_argument("--ferramentas", choices=("completas", "baixar"), default="completas",
                    help="baixar: não leva llvm-mingw nem cmake; o instalador os baixa (REX-NATIVE-14)")
    a = ap.parse_args()
    bancada, saida = a.bancada.resolve(), a.saida.resolve()
    if saida.exists():
        sys.exit(f"A pasta de saída já existe: {saida}")
    # REX-NATIVE-08/09: a proto-05 saiu sem o icones.png; os assets da interface RML são obrigatórios (teste_assets_empacotador.py)
    if a.host == "nativo":
        faltam = [n for n in ASSETS_NATIVO if not (AQUI / "ui-rml" / n).is_file()]
        if faltam:
            sys.exit(f"Faltam em {AQUI / 'ui-rml'}: {', '.join(faltam)} (icones.png: ui-rml/ferramentas/gerar_icones.py); "
                     "nada foi empacotado")
    sys.path.insert(0, str(AQUI))
    from rexlauncher import ambiente, baixar  # noqa: E402

    extras = {}
    if a.ferramentas == "baixar":  # antes de copiar qualquer coisa: a toolchain da bancada precisa ser exatamente a da lista
        extras = entradas_baixaveis(bancada / "toolchain", baixar.lista())

    if a.fonte:
        arquivos, commit = arquivos_da_pasta(bancada, a.fonte.resolve())
        log(f"pasta {a.fonte}: {len(arquivos)} arquivos, conteúdo {commit[:7]}")
    else:
        commit = git(bancada, "rev-parse", f"{a.tag}^{{commit}}")
        log(f"tag {a.tag} = {commit[:7]}")
    runtime = saida / "runtime"
    fonte = runtime / "fonte"
    fonte.mkdir(parents=True)

    if a.fonte:
        for rel in arquivos:
            (fonte / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(a.fonte / rel, fonte / rel)
    else:
        log("fonte: git archive da tag")
        with zipfile.ZipFile(io.BytesIO(git(bancada, "archive", "--format=zip", a.tag, binario=True))) as z:
            z.extractall(fonte)
    log("third_party (wgpu-native, SDL2, shaderc)")
    # O DXC fica de fora: os termos da Microsoft não combinam com a GPL. Só o renderizador antigo o usava; sem ele, vale o FXC do Windows
    shutil.copytree((a.fonte or bancada / "repo") / "third_party", fonte / "third_party", dirs_exist_ok=True, ignore=shutil.ignore_patterns("dxc"))
    enxugar(fonte)

    log("gravações: só entries.txt (endereços); overlays/vu0/vu1 ficam de fora")
    for perfil in ("4x3", "16x9"):
        destino = runtime / "seeds" / f"maximo-pal-{perfil}"
        destino.mkdir(parents=True)
        shutil.copy2(bancada / "repo" / "games" / f"maximo-pal-{perfil}-clean" / "entries.txt", destino / "entries.txt")
    (runtime / "patches").mkdir()
    shutil.copy2(bancada / "repo" / ".local" / "patches" / "SLES-51759_86E533E0.pnach", runtime / "patches")

    for nome in FERRAMENTAS:
        if a.ferramentas == "baixar" and nome in {f["nome"] for f in baixar.lista()}:
            continue
        log(f"ferramenta: {nome}")
        # REX-NATIVE-08: a toolchain da bancada pode ter caches criados depois (REX-NATIVE-07 §2)
        shutil.copytree(bancada / "toolchain" / nome, saida / "ferramentas" / nome,
                        ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))

    log("launcher")
    ignorar = IGNORAR_LAUNCHER
    if a.host == "nativo":  # sem a página web do WebView2 (index.html, css, js); o servidor.py só fornece a tabela de rotas ao --ipc
        web = shutil.ignore_patterns("index.html", "css", "js", "MaximoReX-Launcher.cmd", "LEIA-ME.md", *IMAGENS_WEB)
        ignorar = lambda d, nomes: set(IGNORAR_LAUNCHER(d, nomes)) | set(web(d, nomes))  # noqa: E731
    shutil.copytree(AQUI, saida / "launcher", ignore=ignorar)
    leiame = AQUI / "nativo-rmlui" / "LEIA-ME-native.md" if a.host == "nativo" else AQUI / "LEIA-ME.md"
    shutil.copy2(leiame, saida / "LEIA-ME.md")

    if a.host == "nativo":
        host_nativo(bancada, saida)
        shutil.copytree(AQUI.parent / "imagens", saida / IMAGENS)  # artes da cena, editáveis (lidas pelo ui-rml como ../../imagens)
        # RecompLauncher: o arquivo vale só no topo da distribuição, ao lado do MaximoReX-Native.exe que ele chama
        shutil.copy2(AQUI.parent / "recomplauncher.json", saida / "recomplauncher.json")
    else:
        host_webview2(bancada, saida)

    # O manifesto é sempre o ÚLTIMO passo: qualquer arquivo copiado para a distribuição depois dele a deixa inconsistente
    manifesto_final(saida, runtime, commit, a, ambiente, extras)
    return 0


def entradas_baixaveis(toolchain: Path, lista: list) -> dict:
    """Entradas do manifesto (tipo 'baixavel') das ferramentas que o instalador baixa, calculadas a partir de toolchain\\<nome>.
    Confere antes que a toolchain da bancada é a versão da lista (.installed = sha256 do zip); senão para (REX-NATIVE-14)."""
    entradas = {}
    for f in lista:
        raiz = toolchain / f["nome"]
        marca = raiz / ".installed"
        if not marca.is_file() or marca.read_bytes().strip().decode("ascii", "replace") != f["sha256"]:
            sys.exit(f"{marca} não contém o SHA-256 da lista ({f['sha256']}): a toolchain da bancada não é a versão baixada")
        for p in sorted(raiz.rglob("*")):
            if p.is_file() and "__pycache__" not in p.parts and p.suffix != ".pyc":  # como o copytree das completas
                entradas[f"ferramentas/{f['nome']}/{p.relative_to(raiz).as_posix()}"] = {
                    "tipo": "baixavel", "tam": p.stat().st_size, "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
    return entradas


def host_nativo(bancada: Path, saida: Path) -> None:
    """ReX Native (REX-NATIVE-03): compila o MaximoReX-Native.exe e leva o SDL3.dll e os avisos de licença. Sem WebView2."""
    deps = bancada / "toolchain" / "native-ui"
    log("janela própria: compila MaximoReX-Native.exe (llvm-mingw + SDL3 + RmlUi + FreeType)")
    compilado = AQUI / "nativo-rmlui" / "saida"  # fora do Git; recompilado a cada distribuição
    tc = bancada / "toolchain"
    env = dict(os.environ, PATH=os.pathsep.join([str(tc / "llvm-mingw" / "bin"), str(tc / "cmake" / "bin"), str(tc / "ninja"),
                                                  os.environ.get("PATH", "")]))
    # REX-NATIVE-08: a saída do compilador fica em <saida>\..\<nome>-compilacao.log (fora da distribuição e do manifesto)
    registro = saida.with_name(saida.name + "-compilacao.log")
    log(f"saída do compilador: {registro}")
    with open(registro, "wb") as f:
        subprocess.run([str(tc / "cmake" / "bin" / "cmake.exe"), "-S", str(AQUI / "nativo-rmlui"), "-B", str(compilado), "-G", "Ninja",
                        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_COMPILER=clang++", f"-DREX_DEPS={deps}"], check=True, env=env,
                       stdout=f, stderr=subprocess.STDOUT)
        subprocess.run([str(tc / "cmake" / "bin" / "cmake.exe"), "--build", str(compilado)], check=True, env=env,
                       stdout=f, stderr=subprocess.STDOUT)
    shutil.copy2(compilado / "MaximoReX-Native.exe", saida / "MaximoReX-Native.exe")
    shutil.copy2(deps / "sdl3/SDL3-3.4.20/x86_64-w64-mingw32/bin/SDL3.dll", saida / "SDL3.dll")
    lic = saida / "licencas"
    lic.mkdir()
    shutil.copy2(deps / "sdl3/SDL3-3.4.20/LICENSE.txt", lic / "SDL3-LICENSE.txt")
    shutil.copy2(deps / "rmlui-src/RmlUi-6.3/LICENSE.txt", lic / "RmlUi-LICENSE.txt")
    shutil.copy2(deps / "freetype-src/freetype-2.15.0/LICENSE.TXT", lic / "FreeType-LICENSE.txt")
    shutil.copy2(deps / "freetype-src/freetype-2.15.0/docs/FTL.TXT", lic / "FreeType-FTL.txt")
    for nome in ("LICENSE", "LICENSE-MIT.txt", "NOTICE.txt"):
        shutil.copy2(AQUI.parent / nome, lic / f"MaximoRex-{nome}")
    shutil.copy2(saida / "runtime/fonte/pcsx2-gs/shaderc/LICENSE", lic / "Apache-2.0.txt")
    (lic / "LEIA-ME.txt").write_text(
        "MaximoRex: GPL-3.0-or-later (MaximoRex-LICENSE e MaximoRex-NOTICE.txt). O código do jogo está em runtime\\fonte; o do launcher, em "
        "https://github.com/jyjubileu/PS2Native-Maximo-Recomp.\n"
        "O jogo é da Capcom e não acompanha o programa: vem do disco do próprio jogador.\n"
        "wgpu-native (MIT ou Apache-2.0), shaderc e Ninja (Apache-2.0): Apache-2.0.txt. SDL2: zlib, o mesmo texto de SDL3-LICENSE.txt.\n"
        "Python, CMake e llvm-mingw levam as suas licenças na própria pasta, em ferramentas.\n"
        "O MaximoReX-Native.exe usa SDL3 3.4.20 (zlib), RmlUi 6.3 (MIT) e FreeType 2.15.0 (FreeType License, FTL).\n"
        "Portions of this software are copyright (c) 2026 The FreeType Project (www.freetype.org). All rights reserved.\n"
        "As fontes Segoe UI e Georgia são lidas da pasta de fontes do Windows e não acompanham o launcher.\n", encoding="utf-8")


def host_webview2(bancada: Path, saida: Path) -> None:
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


def manifesto_final(saida: Path, runtime: Path, commit: str, a, ambiente, extras: dict | None = None) -> None:
    # (REX-LAUNCHER-FIX-01). Para mudar algo, gere uma distribuição nova.
    log("manifesto (tipo, tamanho e SHA-256 de cada arquivo)")
    arquivos = {}
    for p in sorted(saida.rglob("*")):
        if p.is_file() and p.relative_to(saida).parts[0] != IMAGENS:
            arquivos[p.relative_to(saida).as_posix()] = {"tipo": tipo_arquivo(p), "tam": p.stat().st_size,
                                                         "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
    arquivos.update(extras or {})  # ferramentas baixadas: ausentes da pasta, presentes no manifesto
    manifesto = {
        "launcher": ambiente.LAUNCHER_VERSAO, "base": "Plus (teste)" if a.fonte else a.tag, "commit": commit, "ferramentas": a.ferramentas,
        "gerado": time.strftime("%Y-%m-%d %H:%M:%S"), "iso_sha256": ambiente.ISO_SHA256,
        "total_bytes": sum(v["tam"] for v in arquivos.values()), "arquivos": arquivos,
    }
    (runtime / "manifesto.json").write_text(json.dumps(manifesto, indent=1), encoding="utf-8")
    log(f"pronto: {saida} ({manifesto['total_bytes'] / 2**20:.0f} MB, {len(arquivos)} arquivos)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
