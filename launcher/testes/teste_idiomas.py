"""Testes do idioma do launcher (REX-NATIVE-13): catálogos, chaves usadas e gravação da escolha. Sem janela, sem jogo, sem distribuição.

    <python> -X utf8 -I -B teste_idiomas.py <pasta launcher (a que contém rexlauncher\\)> <pasta de teste nova>

Casos: (1) os 6 catálogos têm as mesmas chaves, as mesmas variáveis {nome} por chave e nenhum valor vazio; (2) toda data-t do RML, toda chave
literal (e as montadas por tabela) usadas no main.cpp e no Python existem no pt-BR, e as variáveis passadas conferem com as da chave;
(3) idioma.definir grava em launcher-settings.json (REX_LAUNCHER_DATA numa pasta de teste), rejeita código inválido e a rota /api/idioma
e o estado respondem; (4) a troca não cria nem altera nenhum rex-settings.ini. Imprime N/N e sai com código != 0 se algo falhar.
"""
import ast
import hashlib
import json
import os
import re
import sys
from pathlib import Path

LAUNCHER, BASE = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
if BASE.exists():
    sys.exit(f"Use uma pasta nova: {BASE}")
BASE.mkdir(parents=True)
os.environ["REX_LAUNCHER_DATA"] = str(BASE / "dados-launcher")
sys.path.insert(0, str(LAUNCHER))
sys.dont_write_bytecode = True
from rexlauncher import idioma, instalador, preferencias  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append(bool(cond))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


IDS = ("pt-BR", "en", "es", "fr", "de", "it")
PASTA = LAUNCHER / "ui-rml" / "idiomas"
VAR = re.compile(r"\{(\w+)\}")
cats = {}
for i in IDS:
    try:
        cats[i] = json.loads((PASTA / f"{i}.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        cats[i] = {}
        print(f"catálogo {i}: {e}")
pt = cats["pt-BR"]
ok(tuple(idioma.IDIOMAS) == IDS, f"idioma.IDIOMAS = {idioma.IDIOMAS}")
ok(all(cats[i] and all(isinstance(v, str) for v in cats[i].values()) for i in IDS), "os 6 catálogos existem, são objetos planos chave -> texto (UTF-8)")
ok(all(set(cats[i]) == set(pt) for i in IDS), f"os 6 catálogos têm as mesmas {len(pt)} chaves")
for i in IDS:
    falta, sobra = set(pt) - set(cats[i]), set(cats[i]) - set(pt)
    if falta or sobra:
        print(f"  {i}: faltam {sorted(falta)[:5]}, sobram {sorted(sobra)[:5]}")
ok(all(v.strip() for i in IDS for v in cats[i].values()), "nenhum valor vazio")
dif = [(i, k) for i in IDS for k in pt if k in cats[i] and set(VAR.findall(cats[i][k])) != set(VAR.findall(pt[k]))]
ok(not dif, f"as mesmas variáveis {{...}} por chave nos 6 catálogos {dif[:5]}")
ok(all(re.sub(r"\{\w+\}", "", v).count("{") == 0 and re.sub(r"\{\w+\}", "", v).count("}") == 0 for i in IDS for v in cats[i].values()),
   "sem chaves { } soltas nos textos")
rml = [k for k in pt if k.endswith(".rml")]
ok(all(re.sub(r"<[^>]*>", "", cats[i][k]).strip() and cats[i][k].count("<") == cats[i][k].count(">") for i in IDS for k in rml),
   f"as chaves .rml ({len(rml)}) têm marcação equilibrada e texto")
ok(all(len(re.findall(r"<(\w+)", cats[i][k])) == len(re.findall(r"<(\w+)", pt[k])) for i in IDS for k in rml),
   "as chaves .rml têm as mesmas marcações em todos os idiomas")
ok(pt["sit.falhou"] == "A instalação falhou." and pt["dlg.fechar.titulo"] == "Fechar o launcher?",
   "o pt-BR guarda os textos originais (amostra)")

# ---- chaves usadas ----
prefixos = {k.split(".")[0] for k in pt}
rml_txt = (LAUNCHER / "ui-rml" / "inicio.rml").read_text(encoding="utf-8")
usadas_rml = set(re.findall(r'data-t="([^"]+)"', rml_txt))
ok(len(usadas_rml) > 40 and usadas_rml <= set(pt), f"data-t do RML ({len(usadas_rml)}) existem no pt-BR: {sorted(usadas_rml - set(pt))}")
sel = re.search(r'<select id="sel-idioma-launcher"(.*?)</select>', rml_txt, re.S)
ok(sel and "data-chave" not in sel.group(0), "o seletor sel-idioma-launcher existe e não tem data-chave (nunca grava no .ini)")
ok(all(f'<option value="{c}">' in sel.group(0) for c in IDS), "o seletor oferece os 6 idiomas")

cpp = (LAUNCHER / "nativo-rmlui" / "src" / "main.cpp").read_text(encoding="utf-8")


def args_de(src, ini):
    """Texto dos argumentos da chamada que abre em src[ini] == '(' (parênteses e literais respeitados)."""
    n, i, aspas = 0, ini, False
    while i < len(src):
        c = src[i]
        if aspas:
            i += 2 if c == "\\" else 1
            aspas = c != '"' if c != "\\" else aspas
            continue
        if c == '"':
            aspas = True
        elif c == "(":
            n += 1
        elif c == ")":
            n -= 1
            if n == 0:
                return src[ini + 1:i]
        i += 1
    return ""


erros_vars, usadas_cpp = [], set()
for m in re.finditer(r'(?<![\w.])(tv|t)\(\s*"([^"]+)"\s*[,)]', cpp):
    chave = m.group(2)
    usadas_cpp.add(chave)
    if m.group(1) == "tv" and chave in pt:
        nomes = set(re.findall(r'\{"(\w+)",', args_de(cpp, m.end(1)).split(",", 1)[1]))
        if nomes != set(VAR.findall(pt[chave])):
            erros_vars.append((chave, nomes))
usadas_cpp |= {s for s in re.findall(r'"([a-z]+(?:\.[A-Za-z0-9_:]+)+)"', cpp) if s.split(".")[0] in prefixos}
usadas_cpp -= {"cfg.restaurar_"} | {f"pad.{x}" for x in ("cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2", "l3", "r3", "start", "select")}  # nomes próprios (nome_botao_ps2)
ok(len(usadas_cpp) > 25 and usadas_cpp <= set(pt), f"chaves literais do main.cpp ({len(usadas_cpp)}) existem no pt-BR: {sorted(usadas_cpp - set(pt))}")
ok(not erros_vars, f"tv() do main.cpp passa exatamente as variáveis da chave: {erros_vars}")

montadas = set()  # chaves montadas por tabela no main.cpp
def ids(tabela):
    return re.findall(r'"([\w.]+)"', re.search(tabela + r" = \{(.*?)\};", cpp, re.S).group(1))


proprios = {"cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2", "l3", "r3", "start", "select"}  # nome_botao_ps2()
for tabela in ("GRAFICOS", "ILUMINACAO", "CAMERA", "TECLADO", "MODS"):
    montadas |= {"rot." + x for x in ids(tabela)}
montadas |= {x for x in ids("CONTROLE") if x[4:] not in proprios}
montadas |= {"pad." + x[5:] if x.startswith("dpad_") else "tecla." + x for x in ids("TECLAS")}
montadas |= {f"mouse.{n}" for n in (1000, 1001, 1002, 1003, 1004, 1010, 1011)}
from rexlauncher.configuracoes import ESQUEMA, TECLAS  # noqa: E402
ok(set(ids("GRAFICOS") + ids("ILUMINACAO") + ids("CAMERA") + ids("MODS") + ids("CONTROLE") + ids("TECLADO")) | {"language", "ui_language"} == set(ESQUEMA),
   "toda opção do esquema tem uma linha no launcher (e vice-versa)")
ok(set(ids("TECLAS")) == set(TECLAS), "toda ação do teclado tem uma linha no launcher")
montadas |= {f"opt.{k}.{x}" for k in ("ao_mode", "ao_quality", "pad.weapon_switch", "pad.icons") for x in ESQUEMA[k][1]}
montadas |= {f"ajuda.{k}" for k in ["camera_mode", *ids("MODS")]}
montadas.add("opt.anisotropic.1")  # os outros valores aparecem como "2x"
montadas |= {"cfg.restaurar_" + g for g in ("iluminacao", "tudo", "controle", "teclado")}
for d in set(re.findall(r'confirmar\("(\w+)"', cpp)):
    montadas |= {f"dlg.{d}.{x}" for x in ("titulo", "texto", "sim", "nao")}
montadas |= {f"sit.{x}" for x in ("nao_instalado", "em_andamento", "instalada", "interrompida", "falhou", "desconhecida")}
montadas |= {"opt.aspect.16:9", "opt.aspect.4:3", "opt.fmv_aspect.stretch", "opt.fmv_aspect.pillarbox", "opt.fmv_aspect.zoom", "opt.menu_aspect.stretch", "opt.menu_aspect.pillarbox", "opt.menu_aspect.art", "opt.camera_mode.classic", "opt.camera_mode.modern", "opt.sync.auto", "opt.sync.fifo", "opt.sync.immediate", "opt.renderer.auto",
             "opt.renderer.cpu", "opt.anti_aliasing.off"}
ok(len(montadas) > 40 and montadas <= set(pt), f"chaves montadas por tabela ({len(montadas)}) existem: {sorted(montadas - set(pt))}")

# Python: idioma.t("chave", var=...) em todo o pacote (ast: literais e variáveis passadas)
usadas_py, erros_py = set(), []
for f in sorted((LAUNCHER / "rexlauncher").glob("*.py")):
    for no in ast.walk(ast.parse(f.read_text(encoding="utf-8"))):
        if (isinstance(no, ast.Call) and isinstance(no.func, ast.Attribute) and no.func.attr == "t"
                and isinstance(no.func.value, ast.Name) and no.func.value.id == "idioma"):
            if no.args and isinstance(no.args[0], ast.Constant):
                chave = no.args[0].value
                usadas_py.add(chave)
                if chave in pt and {k.arg for k in no.keywords} != set(VAR.findall(pt[chave])):
                    erros_py.append((f.name, chave, [k.arg for k in no.keywords]))
            elif no.args and isinstance(no.args[0], ast.IfExp):  # idioma.t("a" if x else "b")
                for r in (no.args[0].body, no.args[0].orelse):
                    usadas_py.add(r.value)
                    erros_py.extend([(f.name, r.value, "?")] if r.value in pt and set(VAR.findall(pt[r.value])) else [])
usadas_py |= {f"etapa.{e}" for e, _, _ in instalador.ETAPAS}
from rexlauncher import futuros  # noqa: E402
usadas_py |= {f"futuro.{m}.{x}" for m in futuros.MODULOS for x in ("titulo", "motivo")}
ok(len(usadas_py) > 40 and usadas_py <= set(pt), f"chaves do Python ({len(usadas_py)}) existem no pt-BR: {sorted(usadas_py - set(pt))}")
ok(not erros_py, f"idioma.t() do Python passa exatamente as variáveis da chave: {erros_py}")

# ---- gravação da escolha e rex-settings.ini ----
saves = BASE / "saves"
saves.mkdir()
ini = saves / "rex-settings.ini"
ini.write_bytes(b"# Maximo Rex Settings\nlanguage = english\naspect = 16:9\n")
sha0 = hashlib.sha256(ini.read_bytes()).hexdigest()
arq = preferencias.arquivo()
ok(str(arq).startswith(str(BASE)), f"REX_LAUNCHER_DATA aponta para a pasta de teste ({arq})")
ok(idioma.atual() in IDS, f"sem escolha gravada, atual() = {idioma.atual()} (idioma do Windows ou en)")
ok(idioma.definir("en") == "en" and json.loads(arq.read_text(encoding="utf-8")).get("idioma") == "en", "definir('en') grava em launcher-settings.json")
ok(idioma.atual() == "en" and idioma.t("sit.falhou") == cats["en"]["sit.falhou"], "atual() e t() passam a usar o inglês")
antes = arq.read_bytes()
for ruim in ("", "xx", "pt", "EN", "../en"):
    try:
        idioma.definir(ruim)
        rejeitou = False
    except ValueError:
        rejeitou = True
    ok(rejeitou and arq.read_bytes() == antes, f"definir({ruim!r}) é rejeitado e não altera o arquivo")
for i in IDS:
    idioma.definir(i)
    ok(idioma.atual() == i and json.loads(arq.read_text(encoding="utf-8"))["idioma"] == i and idioma.t("selo.dev") == cats[i]["selo.dev"],
       f"idioma {i}: gravado, ativo e t() lê o catálogo")
idioma.definir("de")
ok(idioma.t("iso.erro_leitura", erro="X") == cats["de"]["iso.erro_leitura"].format(erro="X"), "t() com variáveis aplica .format")
ok(idioma.t("chave.que.nao.existe") == "chave.que.nao.existe", "chave desconhecida volta como a própria chave")
ok(json.loads(arq.read_text(encoding="utf-8")).get("iso") == "" and "versao_arquivo" in json.loads(arq.read_text(encoding="utf-8")),
   "a escolha convive com as demais preferências (iso, versao_arquivo)")
from rexlauncher import servidor  # noqa: E402
ok(servidor.ROTAS_POST["/api/idioma"]({"idioma": "fr"}) == {"idioma": "fr"} and idioma.atual() == "fr", "rota /api/idioma grava e responde")
try:
    servidor.ROTAS_POST["/api/idioma"]({"idioma": "zz"})
    rejeitou = False
except ValueError:
    rejeitou = True
ok(rejeitou and idioma.atual() == "fr", "rota /api/idioma recusa código inválido")
try:
    ok(servidor.estado_geral()["launcher"]["idioma"] == "fr", "estado_geral() informa launcher.idioma")
    ok(servidor.estado_geral()["futuros"]["saves_backup"]["titulo"] == cats["fr"]["futuro.saves_backup.titulo"], "o estado já vem traduzido (futuros)")
except Exception as e:  # noqa: BLE001
    ok(False, f"estado_geral() falhou: {e!r}")
ok(hashlib.sha256(ini.read_bytes()).hexdigest() == sha0, "a troca de idioma não alterou o rex-settings.ini existente")
achados = [p for p in BASE.rglob("rex-settings.ini*") if p != ini]
ok(not achados and ini.exists(), f"a troca não criou nenhum outro rex-settings.ini ({achados})")
ok(len(list((BASE / "dados-launcher").iterdir())) == 1, "só o launcher-settings.json existe na pasta de dados")

total, falhas = len(resultados), resultados.count(False)
print(f"idiomas: {total - falhas}/{total} verificações")
sys.exit(1 if falhas else 0)
