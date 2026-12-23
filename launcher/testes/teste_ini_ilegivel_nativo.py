"""Teste do rex-settings.ini ilegível na janela do ReX Native (REX-NATIVE-09): "Valor desconhecido", bloqueio e recuperação.

Pasta temporária própria (perfil e saves de exemplo); o .ini recebe uma ACL que nega a leitura ao usuário atual e a ACL é
removida no fim, sempre. Pelo canal --teste do host (sem captura da área de trabalho):
1. ilegível: todo seletor mostra "Valor desconhecido" e fica travado; as chaves ficam travadas e desligadas; o aviso aparece;
2. cliques de mouse reais em seletores e chaves não pedem gravação (config_pedidos não muda) e nada é criado nos saves;
3. legível de novo (ACL removida + atualizar): valores reais de volta, "Valor desconhecido" some, controles destravados;
4. uma gravação normal funciona (chave fullscreen) e as ao_* continuam byte a byte.

    python -X utf8 -I -B teste_ini_ilegivel_nativo.py --exe <MaximoReX-Native.exe> --python <python.exe> --launcher <pasta> --saida <pasta>
"""
from __future__ import annotations

import argparse
import getpass
import json
import os
import queue
import subprocess
import sys
import threading
import time
from pathlib import Path

INI = ("# Maximo Rex Settings\naspect = 4:3\nfullscreen = off\nsync = auto\nrenderer = auto\nanti_aliasing = fxaa\n"
       "ao_mode = ssao\nao_quality = high\nao_intensity = 100\nao_radius = 100\nao_debug = off\nao_temporal = on\n")
AO = [l for l in INI.splitlines() if l.startswith("ao_")]
resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("  ok  " if cond else "FALHA ") + msg, flush=True)
    return cond


class Nativo:  # o mesmo cliente do teste_cliques_nativo.py
    def __init__(self, cmd, env):
        self.p = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.fila = queue.Queue()
        threading.Thread(target=self._ler, daemon=True).start()

    def _ler(self):
        for b in iter(self.p.stdout.readline, b""):
            l = b.decode("utf-8", "replace").rstrip()
            if l.startswith("[teste] "):
                self.fila.put(json.loads(l[8:]))

    def cmd(self, linha, pausa=0.0):
        self.p.stdin.write((linha + "\n").encode("utf-8"))
        self.p.stdin.flush()
        r = self.fila.get(timeout=20)
        if pausa:
            time.sleep(pausa)
        return r


def acl(ini: Path, negar: bool) -> None:
    args = ["/deny", f"{getpass.getuser()}:(R)"] if negar else ["/remove:d", getpass.getuser()]
    subprocess.run(["icacls", str(ini), *args], check=True, capture_output=True)


def esperar(n: Nativo, cond, segundos=30):
    fim = time.time() + segundos
    while True:
        n.cmd("atualizar", 0.3)
        e = n.cmd("estado")
        if (e.get("E") and cond(e)) or time.time() > fim:
            return e


def main() -> int:
    ap = argparse.ArgumentParser()
    for a in ("--exe", "--python", "--launcher", "--saida"):
        ap.add_argument(a, required=True)
    a = ap.parse_args()
    saida = Path(a.saida)
    if saida.exists():
        sys.exit(f"Use uma pasta nova: {saida}")
    saida.mkdir(parents=True)
    # mkdir simples, sem tempfile.mkdtemp: no Python 3.13 o mkdtemp grava uma ACL protegida com "Direitos do proprietário", que tira do
    # dono o READ_CONTROL implícito; com a negação (R) ninguém sem privilégio restaura a ACL (REX-NATIVE-11 §2)
    tmp = saida / "perfil"
    tmp.mkdir()
    saves = tmp / "jogo" / "saves"
    saves.mkdir(parents=True)
    ini = saves / "rex-settings.ini"
    ini.write_bytes(INI.encode("utf-8"))
    (tmp / "dados").mkdir()
    (tmp / "dados" / "launcher-settings.json").write_text(json.dumps({"versao_arquivo": 2, "destino": str(tmp / "jogo")}), encoding="utf-8")
    env = dict(os.environ, REX_LAUNCHER_DATA=str(tmp / "dados"), REX_PORTATIL="0")
    acl(ini, True)
    n = None
    try:
        n = Nativo([a.exe, "--python", a.python, "--launcher", a.launcher, "--tamanho", "1440x812", "--teste"], env)
        e = esperar(n, lambda e: e["E"].get("config", {}).get("legivel") is False)
        ok(e["E"]["config"].get("legivel") is False, "backend: legivel=false com a ACL de negação")
        n.cmd("aba graficos", 0.5)
        e = n.cmd("estado")
        # pelo tipo, não pelo nome: "sync" é seletor na aba Gráficos e chave no painel do Início (inicio.rml); uma chave informa
        # on/off, um seletor informa "?" ou um valor real (nenhum seletor tem on/off)
        sel = [c for c in e["config"] if c["valor"] not in ("on", "off")]
        chaves = [c for c in e["config"] if c["valor"] in ("on", "off")]
        ok(len(sel) == 38 and len(chaves) == 17, f"controles: 38 seletores e 17 chaves ({len(sel)} e {len(chaves)})")
        ok(sel and all(c["valor"] == "?" and c["texto"] == "Valor desconhecido" for c in sel),
           f"ilegível: seletores com 'Valor desconhecido' ({[(c['chave'], c['texto']) for c in sel]})")
        ok(sel and all(c["travado"] for c in sel), "ilegível: seletores travados")
        ok(chaves and all(c["travado"] and c["valor"] == "off" for c in chaves), "ilegível: chaves travadas e desligadas")
        ok("acesso negado" in e["g_ini"], f"ilegível: aviso na aba Gráficos ({e['g_ini']})")
        pedidos = e["config_pedidos"]
        n.cmd("mouse .chave 0 0.5 0.5", 0.8)
        n.cmd("mouse select 0 0.5 0.5", 0.8)
        e = n.cmd("estado")
        ok(e["config_pedidos"] == pedidos, f"ilegível: cliques não pedem gravação ({pedidos} -> {e['config_pedidos']})")
        ok(sorted(p.name for p in saves.iterdir()) == ["rex-settings.ini"], "ilegível: nada criado nos saves")

        acl(ini, False)
        e = esperar(n, lambda e: e["E"]["config"].get("legivel") is True)
        ok(e["E"]["config"].get("legivel") is True, "legível de novo: backend legivel=true")
        e = n.cmd("estado")
        por = {c["chave"]: c for c in e["config"]}
        ok(por.get("aspect", {}).get("valor") == "4:3", f"legível: aspect volta ao valor real ({por.get('aspect')})")
        ok(all(c["texto"] != "Valor desconhecido" for c in e["config"]), "legível: 'Valor desconhecido' sumiu")
        ok(not any(c["travado"] for c in e["config"] if c["chave"] in por), "legível: controles destravados")
        ok("acesso negado" not in e["g_ini"], "legível: aviso sumiu")
        n.cmd("mouse .chave 0 0.5 0.5", 1.0)
        e = esperar(n, lambda e: e["E"]["config"]["valores"].get("fullscreen") == "on", 10)
        linhas = ini.read_text(encoding="utf-8").splitlines()
        ok("fullscreen = on" in linhas, "legível: a gravação normal funciona (fullscreen = on)")
        ok([l for l in linhas if l.startswith("ao_")] == AO, "legível: ao_* preservadas")
        ok((saves / "rex-settings.ini.launcher-bak").read_bytes() == INI.encode("utf-8"), "legível: .launcher-bak = original")

        # jogo não instalado (sem a pasta dos saves): tudo travado e o clique diz o que falta
        saves.rename(saves.with_name("saves-fora"))
        e = esperar(n, lambda e: e["E"]["config"].get("sem_jogo") is True)
        ok(e["config"] and all(c["travado"] for c in e["config"]), "sem jogo: todos os controles travados")
        pedidos = e["config_pedidos"]
        for alvo in (".chave", "select", "[data-chave=aspect]"):
            n.cmd(f"mouse {alvo} 0 0.5 0.5", 0.5)
            e = n.cmd("estado")
            ok("Instale o jogo primeiro" in e["aviso"] and e["config_pedidos"] == pedidos, f"sem jogo: clique em {alvo} pede a instalação ({e['aviso']})")
        ok(n.cmd("caixas #g-instale")["caixas"], "sem jogo: aviso fixo na aba Gráficos")
        saves.with_name("saves-fora").rename(saves)
        e = esperar(n, lambda e: e["E"]["config"].get("sem_jogo") is False)
        ok(not any(c["travado"] for c in e["config"]) and not n.cmd("caixas #g-instale")["caixas"], "instalado: controles livres e aviso some")
    finally:
        try:
            acl(ini, False)
        except subprocess.CalledProcessError:
            pass
        if n:
            n.p.kill()  # como o teste_cliques_nativo.py
    (saida / "resultado.json").write_text(json.dumps(resultados, ensure_ascii=False, indent=1), encoding="utf-8")
    falhas = sum(1 for c, _ in resultados if not c)
    print(f"ini ilegível (nativo): {len(resultados)} verificações, {falhas} falhas (pasta temporária preservada: {tmp})")
    return 1 if falhas else 0


if __name__ == "__main__":
    sys.exit(main())
