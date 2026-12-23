"""Testes do rex-settings.ini pelo launcher (REX-NATIVE-05, Etapa D): leitura tolerante e preservação das chaves da Base 4.
Não abre o jogo nem a janela; só escreve dentro da <pasta de teste> (nova). Nada é apagado.

    <python> -X utf8 -I teste_configuracoes.py <pasta launcher (a que contém rexlauncher\\)> <pasta de teste nova>

Casos: (1) gravar o aspecto num .ini com LF preserva byte a byte as seis ao_* e as demais linhas, inclusive chaves desconhecidas e um
byte não UTF-8; o .launcher-bak é idêntico ao original e não muda numa segunda gravação; (2) idem com CRLF; (3) .ini ausente é criado;
(4) .ini com ACL que nega a leitura: ler() responde com legivel=False e aviso, gravar() recusa, e nada é escrito nem criado.
"""
import getpass
import os
import subprocess
import sys
from pathlib import Path

LAUNCHER, BASE = Path(sys.argv[1]), Path(sys.argv[2])
if BASE.exists():
    sys.exit(f"Use uma pasta nova: {BASE}")
BASE.mkdir(parents=True)
os.environ["REX_LAUNCHER_DATA"] = str(BASE / "dados-launcher")
sys.path.insert(0, str(LAUNCHER))
sys.dont_write_bytecode = True  # REX-NATIVE-08: não deixar __pycache__ no launcher testado (REX-NATIVE-07 §1, teste 6)
from rexlauncher import configuracoes, execucao, preferencias  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


AO = [b"ao_mode = ssao", b"ao_quality = high", b"ao_intensity = 100", b"ao_radius = 100", b"ao_debug = off", b"ao_temporal = on"]
OUTRAS = [b"# Maximo Rex Settings", b"scale = 4", b"aspect = 16:9", b"anti_aliasing = smaa", *AO,
          b"chave_futura = valor qualquer", b"# coment\xe1rio latin-1 (n\xe3o UTF-8)", b"", b"# Gamepad", b"pad.cross = 0"]

saves = {"pasta": None}
preferencias.pasta_saves = lambda: saves["pasta"]  # o teste escolhe a pasta dos saves
execucao.jogo_aberto = lambda: False


def caso(nome, fim):
    pasta = BASE / nome / "saves"
    pasta.mkdir(parents=True)
    saves["pasta"] = pasta
    ini = pasta / "rex-settings.ini"
    original = fim.join(OUTRAS) + fim
    ini.write_bytes(original)
    configuracoes.gravar("aspect", "4:3")
    depois = ini.read_bytes()
    esperado = original.replace(b"aspect = 16:9" + fim, b"aspect = 4:3" + fim)
    ok(depois == esperado, f"{nome}: só a linha do aspecto mudou; o resto do arquivo é idêntico byte a byte")
    linhas = depois.split(fim)
    ok(all(a in linhas for a in AO), f"{nome}: as seis chaves ao_* (incluindo ao_temporal) estão intactas")
    ok(b"chave_futura = valor qualquer" in linhas and b"# coment\xe1rio latin-1 (n\xe3o UTF-8)" in linhas,
       f"{nome}: chave desconhecida e byte não UTF-8 preservados")
    bak = pasta / "rex-settings.ini.launcher-bak"
    ok(bak.is_file() and bak.read_bytes() == original, f"{nome}: .launcher-bak idêntico ao arquivo original")
    configuracoes.gravar("aspect", "16:9")
    ok(ini.read_bytes() == original, f"{nome}: voltar o aspecto devolve o arquivo original byte a byte")
    ok(bak.read_bytes() == original, f"{nome}: a segunda gravação não refaz o .launcher-bak")
    c = configuracoes.ler()
    ok(c["legivel"] and c["existe"] and c["valores"].get("ao_temporal") == "on" and c["aviso"] == "", f"{nome}: ler() devolve as ao_*")
    ok(not list(pasta.glob("*.launcher-tmp")), f"{nome}: nenhum arquivo temporário sobrou")


caso("lf", b"\n")
caso("crlf", b"\r\n")

# (3) ausente
pasta = BASE / "ausente" / "saves"
pasta.mkdir(parents=True)
saves["pasta"] = pasta
c = configuracoes.ler()
ok(not c["existe"] and c["legivel"], "ausente: ler() informa que não existe, sem erro")
configuracoes.gravar("aspect", "4:3")
ini = pasta / "rex-settings.ini"
ok(ini.read_bytes() == b"# Maximo Rex Settings\naspect = 4:3\n", "ausente: gravar() cria o arquivo com a chave")
ok(not (pasta / "rex-settings.ini.launcher-bak").exists(), "ausente: sem .launcher-bak (não havia original)")

# (3a) jogo não instalado: sem a pasta dos saves as opções ficam travadas e a gravação pede a instalação
saves["pasta"] = BASE / "sem-jogo" / "saves"
try:
    configuracoes.gravar("aspect", "4:3")
    ok(False, "sem jogo: gravar() deveria recusar")
except RuntimeError as e:
    ok("Instale o jogo primeiro" in str(e) and configuracoes.ler()["sem_jogo"] and not saves["pasta"].exists(), "sem jogo: recusa e pede a instalação, sem criar a pasta")
saves["pasta"] = pasta
ok(not configuracoes.ler()["sem_jogo"], "com a pasta dos saves as opções ficam livres")

# (3b) camera_mode (classic|modern): grava, lê de volta e recusa valor desconhecido
configuracoes.gravar("camera_mode", "modern")
ok(ini.read_bytes() == b"# Maximo Rex Settings\naspect = 4:3\ncamera_mode = modern\n", "camera_mode: gravar() acrescenta a chave")
ok(configuracoes.ler()["valores"].get("camera_mode") == "modern", "camera_mode: ler() devolve modern")
try:
    configuracoes.gravar("camera_mode", "free")
    ok(False, "camera_mode: valor desconhecido deveria ser recusado")
except Exception:  # noqa: BLE001
    ok(configuracoes.ler()["valores"].get("camera_mode") == "modern", "camera_mode: valor desconhecido recusado, arquivo intacto")
ok(configuracoes.ler()["esquema"]["camera_mode"]["valores"] == ["classic", "modern"], "camera_mode: esquema classic|modern")

# (3c) menu_aspect (stretch|pillarbox|art): grava preservando as outras linhas, lê de volta e recusa valor desconhecido
configuracoes.gravar("menu_aspect", "art")
ok(ini.read_bytes() == b"# Maximo Rex Settings\naspect = 4:3\ncamera_mode = modern\nmenu_aspect = art\n", "menu_aspect: gravar() acrescenta a chave")
configuracoes.gravar("aspect", "16:9")
ok(configuracoes.ler()["valores"].get("menu_aspect") == "art", "menu_aspect: sobrevive a outra gravação e ler() devolve art")
try:
    configuracoes.gravar("menu_aspect", "zoom")
    ok(False, "menu_aspect: valor desconhecido deveria ser recusado")
except Exception:  # noqa: BLE001
    ok(configuracoes.ler()["valores"].get("menu_aspect") == "art", "menu_aspect: valor desconhecido recusado")
ok(configuracoes.ler()["esquema"]["menu_aspect"]["valores"] == ["stretch", "pillarbox", "art"], "menu_aspect: esquema stretch|pillarbox|art")

# (3d) as demais opções do menu do jogo: números, botões, teclas e a volta ao padrão
def recusa(chave, valor):
    antes = ini.read_bytes()
    try:
        configuracoes.gravar(chave, valor)
    except ValueError:
        return ini.read_bytes() == antes
    return False


c = configuracoes.ler()
ok(all(d in vs for _, vs, d in configuracoes.ESQUEMA.values() if d != "65"), "todo padrão é um valor aceito")
configuracoes.gravar("scale", "3")
configuracoes.gravar("ao_intensity", "70")
configuracoes.gravar("mouse_sensitivity", "150")
c = configuracoes.ler()
ok(c["valores"]["scale"] == "3" and c["valores"]["ao_intensity"] == "70" and c["valores"]["mouse_sensitivity"] == "150", "números gravados")
ok(all(recusa(k, v) for k, v in (("look", "5"), ("sharp_2d", "1"), ("sharp_reduction", "on"), ("area_reduction", "on"), ("key.roll", "4"), ("key.rage", "4"))),
   "opções e teclas que o jogo não usa mais são recusadas")
ok(recusa("scale", "5") and recusa("cas_strength", "7") and recusa("pad.cross", "guide") and recusa("key.cross", "58") and recusa("key.voar", "4"),
   "valores e chaves que o jogo não aceita são recusados sem tocar no arquivo")
configuracoes.gravar("pad.cross", "b")
c = configuracoes.ler()
ok(c["controle"]["cross"] == "b" and c["controle"]["circle"] == "a", "botão em uso: os dois trocam, como no menu do jogo")
configuracoes.gravar("pad.weapon_wheel", "16")
ok(recusa("pad.square", "paddle1"), "o botão da roda de armas não pode ir para outra ação")
configuracoes.gravar("key.dpad_up", "44")  # Espaço era do X
c = configuracoes.ler()
ok(c["teclas"]["dpad_up"] == [44] and c["teclas"]["cross"] == [82], "tecla em uso: o X perde o Espaço e fica com a seta")
configuracoes.gravar("key.start", "8")  # E: disputa com Interagir (jogando), não com Confirmar (menus)
c = configuracoes.ler()["teclas"]
ok(c["start"] == [8] and c["interact"] == [41] and c["confirm"] == [8, 40, 88] and c["back"] == [41, 42] and c["skip"] == [41],
   "a mesma tecla só troca entre ações que valem no mesmo momento")
configuracoes.gravar("mouse_invert_y", "on")
configuracoes.gravar("restaurar", "teclado")
c = configuracoes.ler()
ok(c["teclas"] == configuracoes.TECLAS and not {"mouse_invert_y", "mouse_sensitivity"} & set(c["valores"]) and c["controle"]["cross"] == "b", "restaurar teclado não mexe no controle")
configuracoes.gravar("restaurar", "tudo")
configuracoes.gravar("aspect", "16:9")
ok(ini.read_bytes() == b"# Maximo Rex Settings\ndefault_keys = on\naspect = 16:9\n", "restaurar tudo devolve os padrões do jogo")
ini.write_bytes(b"key.l1 = 8\nkey.roll = 224\nlook = 0\n")  # arquivo de uma versão antiga, com o E no L1
c = configuracoes.ler()["teclas"]
ok(c["l1"] == [8] and c["interact"] == [] and c["confirm"] == [40, 88] and "roll" not in c, "arquivo antigo: as ações novas cedem a tecla, como o jogo")
ini.write_bytes(b"pad.cross = a\npad.circle = a\n")
configuracoes.gravar("pad.square", "y")
c = configuracoes.ler()["controle"]
ok(c["square"] == "y" and c["triangle"] == "x" and c["circle"] == "b" and len({c[k] for k in configuracoes.BOTOES}) == 16,
   "arquivo com botões repetidos: parte do mapa padrão, como o jogo")

# (4) ACL que nega a leitura (como no REX-NATIVE-04: icacls /deny R)
pasta = BASE / "acl" / "saves"
pasta.mkdir(parents=True)
saves["pasta"] = pasta
ini = pasta / "rex-settings.ini"
original = b"\n".join(OUTRAS) + b"\n"
ini.write_bytes(original)
usuario = getpass.getuser()
subprocess.run(["icacls", str(ini), "/deny", f"{usuario}:(R)"], check=True, capture_output=True)
try:
    try:
        ini.read_bytes()
        negado = False
    except PermissionError:
        negado = True
    ok(negado, "acl: a leitura está mesmo negada (pré-condição)")
    try:
        c = configuracoes.ler()
        ok(c["existe"] and not c["legivel"] and c["aviso"] and c["valores"] == {}, "acl: ler() responde sem erro, com legivel=False e aviso")
        ok("acesso negado" in c["aviso"] and not c["aviso"].endswith("."), "acl: aviso em português e sem ponto final (REX-NATIVE-08)")
    except Exception as e:  # noqa: BLE001
        ok(False, f"acl: ler() levantou {e!r}")
    try:
        configuracoes.gravar("aspect", "4:3")
        ok(False, "acl: gravar() deveria recusar")
    except RuntimeError as e:
        ok("nada foi alterado" in str(e), "acl: gravar() recusa com mensagem clara")
    ok(not (pasta / "rex-settings.ini.launcher-bak").exists() and not list(pasta.glob("*.launcher-tmp")),
       "acl: nenhum backup ou temporário criado")
finally:
    subprocess.run(["icacls", str(ini), "/remove:d", usuario], check=True, capture_output=True)
ok(ini.read_bytes() == original, "acl: o arquivo continua idêntico depois de restaurar a permissão")

falhas = sum(1 for r, _ in resultados if not r)
print(f"configuracoes: {len(resultados)} verificações, {falhas} falhas")
sys.exit(1 if falhas else 0)
