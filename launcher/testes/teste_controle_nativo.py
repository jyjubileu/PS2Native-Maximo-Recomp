"""Teste da rodada B3 do ReX Native (REX-NATIVE-03): abas Gráficos/Controles/Mods e navegação por controle.

Roda o MaximoReX-Native.exe com um joystick virtual do SDL (--roteiro-controle) sobre dados próprios numa pasta temporária
(rex-settings.ini de exemplo) e confere, passo a passo, o foco, a aba, o seletor aberto, o diálogo, o modal, os controles
abertos e o destaque; no fim, confere o que foi gravado no rex-settings.ini e grava uma captura com o destaque.

    python teste_controle_nativo.py --exe <MaximoReX-Native.exe> --python <python.exe> --launcher <pasta launcher> --saida <pasta>
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

INI = """# Maximo Rex Settings
renderer = auto
sync = auto
scale = 2
sharp_2d = 0
look = 0
fullscreen = off
fps = off
anti_aliasing = fxaa
cas = off
cas_strength = 50
area_reduction = on
sharp_reduction = on
aspect = 16:9
language = english

# Gamepad inputs after SDL's device mapping
pad.deadzone = 12
pad.sensitivity = 100
pad.rumble = on
pad.weapon_switch = r3
pad.cross = a
pad.start = start
"""

# (passo, conferências); "foco~" = o foco está dentro da página (não é uma aba nem vazio)
ROTEIRO = [
    ("base", {}),  # passo neutro: quantos controles físicos o launcher já abriu
    ("conectar", {"pads+": 1}),
    ("baixo", {"foco": "aba:inicio", "navegando": "1"}),
    ("rb", {"foco": "aba:jogar", "aba": "jogar"}),
    ("rb", {"foco": "aba:graficos", "aba": "graficos"}),
    ("baixo", {"foco": "select:aspect"}),
    ("a", {"lista": "select:aspect@0"}),
    ("baixo", {"lista": "select:aspect@1"}),
    ("a", {"lista": "-", "valor": "4:3"}),
    # 0.7.0: a grade de Gráficos tem 2 colunas (aspect|fmv_aspect, menu_aspect|camera_mode, fullscreen|texture_pack, sync|renderer...)
    ("dir", {"foco": "select:fmv_aspect"}),
    ("baixo", {"foco": "select:camera_mode"}),
    ("baixo", {"foco": "div:texture_pack"}),
    ("esq", {"foco": "div:fullscreen"}),
    ("a", {"foco": "div:fullscreen"}),
    ("dir", {"foco": "div:texture_pack"}),
    ("baixo", {"foco": "select:renderer"}),
    ("a", {"lista": "select:renderer@0"}),
    ("b", {"lista": "-", "valor": "auto"}),  # B fecha a lista sem mudar o valor
    ("b", {"foco": "aba:graficos"}),
    ("dir", {"foco": "aba:controles", "aba": "controles"}),
    ("b", {"foco": "aba:inicio", "aba": "inicio"}),
    ("dialogo", {"dialogo": "1", "foco": "#dialogo-nao"}),
    ("dir", {"foco": "#dialogo-sim"}),
    ("a", {"dialogo": "0"}),
    ("dialogo", {"dialogo": "1", "foco": "#dialogo-nao"}),
    ("b", {"dialogo": "0"}),
    ("modal", {"modal": "1", "foco": "#modal-fechar"}),
    ("a", {"modal": "0"}),
    ("modal", {"modal": "1"}),
    ("b", {"modal": "0", "foco": "aba:inicio"}),
    ("eixo-dir", {"foco": "aba:jogar"}),
    ("jogo1", {"pads": "0"}),
    ("lb", {"foco": "aba:jogar"}),  # jogo aberto: o controle não age
    ("a", {"foco": "aba:jogar", "dialogo": "0", "modal": "0"}),
    ("jogo0", {"pads+": 1}),
    ("lb", {"foco": "aba:inicio"}),
    ("desconectar", {"pads+": 0, "foco": "aba:inicio"}),
    ("rb", {"foco": "aba:inicio"}),
    ("conectar", {"pads+": 1}),
    ("rb", {"foco": "aba:jogar"}),
    ("mouse", {"navegando": "0"}),
    ("tecla-esq", {"foco": "aba:inicio", "navegando": "1"}),
    ("tecla-dir", {"foco": "aba:jogar"}),
    ("baixo", {"foco~": "jogar"}),
    ("baixo", {"foco~": "jogar"}),
    ("dir", {"foco~": "jogar"}),
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--python", required=True)
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--saida", required=True)
    a = ap.parse_args()
    saida = Path(a.saida)
    saida.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix="rex-b3-"))
    try:
        (tmp / "jogo" / "saves").mkdir(parents=True)
        ini = tmp / "jogo" / "saves" / "rex-settings.ini"
        ini.write_text(INI, encoding="utf-8")
        (tmp / "dados").mkdir()
        (tmp / "dados" / "launcher-settings.json").write_text(
            json.dumps({"versao_arquivo": 2, "destino": str(tmp / "jogo")}), encoding="utf-8")
        env = dict(os.environ, REX_LAUNCHER_DATA=str(tmp / "dados"))
        roteiro = ",".join(p for p, _ in ROTEIRO)
        cmd = [a.exe, "--python", a.python, "--launcher", a.launcher, "--tamanho", "1670x942", "--quadros", "10",
               "--roteiro-controle", roteiro, "--captura", str(saida / "b3-controle-destaque.png")]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
        (saida / "b3-controle.log").write_text(r.stdout, encoding="utf-8")
        linhas = [l for l in r.stdout.splitlines() if l.startswith("[controle] ") and "foco=" in l]
        respostas = re.findall(r"\[controle\] resposta=(\d)", r.stdout)
        ok = falhas = 0

        def conferir(cond: bool, nome: str) -> None:
            nonlocal ok, falhas
            ok, falhas = (ok + 1, falhas) if cond else (ok, falhas + 1)
            print(("  ok  " if cond else "FALHA ") + nome)

        conferir(r.returncode == 0, f"saiu com 0 (saiu com {r.returncode})")
        conferir(len(linhas) == len(ROTEIRO), f"{len(ROTEIRO)} passos executados ({len(linhas)})")
        base = int(dict(re.findall(r"(\w+)=(\S+)", linhas[0])).get("pads", 0)) if linhas else 0
        print(f"  controles físicos já abertos: {base}")
        for (passo, esperado), linha in zip(ROTEIRO, linhas):
            campos = dict(re.findall(r"(\w+)=(\S+)", linha))
            for k, v in esperado.items():
                if k == "pads+":
                    conferir(int(campos.get("pads", -1)) == base + v, f"{passo}: pads={base + v} ({campos.get('pads')}; {base} físico(s))")
                elif k == "foco~":
                    f = campos.get("foco", "-")
                    conferir(f != "-" and not f.startswith("aba:") and campos.get("aba") == v, f"{passo}: foco na página {v} ({f})")
                else:
                    conferir(campos.get(k) == v, f"{passo}: {k}={v} ({campos.get(k)})")
        conferir(respostas == ["1", "0"], f"diálogo: A no 'sim' confirma e B responde 'não' ({respostas})")
        texto = ini.read_text(encoding="utf-8")
        conferir(re.search(r"^aspect = 4:3$", texto, re.M) is not None, "rex-settings.ini: aspect = 4:3 (seletor pelo controle)")
        conferir(re.search(r"^fullscreen = on$", texto, re.M) is not None, "rex-settings.ini: fullscreen = on (chave pelo controle)")
        conferir(re.search(r"^renderer = auto$", texto, re.M) is not None, "rex-settings.ini: renderer intacto (B cancelou)")
        conferir("pad.cross = a" in texto and "# Gamepad inputs" in texto, "rex-settings.ini: resto do arquivo preservado")
        conferir((saida / "b3-controle-destaque.png").is_file(), "captura com o destaque gravada")
        print(f"\n{ok} ok, {falhas} falha(s)")
        return 0 if falhas == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
