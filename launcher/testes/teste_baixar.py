"""REX-NATIVE-14: download das ferramentas (rexlauncher/baixar.py) e entradas 'baixavel' do empacotador. Sem rede externa:
um servidor HTTP local (com Range) serve zips sintéticos. Roda de qualquer pasta, sem distribuição:

    python -X utf8 -I teste_baixar.py
"""
import hashlib
import http.server
import io
import json
import os
import socket
import sys
import tempfile
import threading
import zipfile
from pathlib import Path

AQUI = Path(__file__).resolve().parent
TMP = Path(tempfile.mkdtemp(prefix="rex-baixar-"))
os.environ["REX_LAUNCHER_DATA"] = str(TMP / "dados-launcher")
os.environ["REX_FERRAMENTAS_TESTE"] = "1"
sys.path.insert(0, str(AQUI.parent))
from rexlauncher import baixar, idioma  # noqa: E402

resultados = []


def ok(cond, msg):
    resultados.append((bool(cond), msg))
    print(("PASSOU " if cond else "FALHOU ") + msg, flush=True)


def zip_bytes(membros: dict) -> bytes:
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        for nome, dados in membros.items():
            z.writestr(nome, dados)
    return b.getvalue()


PADRAO = os.urandom(300_000)  # incompressível: o zip passa de um bloco
BOM = zip_bytes({"tool-1/": b"", "tool-1/bin/": b"", "tool-1/bin/x.txt": b"ola", "tool-1/dados.bin": PADRAO})
RUINS = {  # nome do membro -> zip que deve ser recusado
    "relativo": zip_bytes({"tool-1/ok.txt": b"1", "tool-1/../../x.txt": b"2"}),
    "absoluto": zip_bytes({"tool-1/ok.txt": b"1", "/x.txt": b"2"}),
    "unidade": zip_bytes({"tool-1/ok.txt": b"1", "C:/x.txt": b"2"}),
    "fora_da_pasta": zip_bytes({"tool-1/ok.txt": b"1", "outra/x.txt": b"2"}),
}
CORPOS = {"/bom.zip": BOM, "/cortar.zip": BOM, **{f"/{k}.zip": v for k, v in RUINS.items()}}
estado_srv = {"cortar": False, "ranges": [], "pedidos": 0}


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        estado_srv["pedidos"] += 1
        if self.path == "/redireciona.zip":
            self.send_response(302)
            self.send_header("Location", "http://nao-permitido.example/x.zip")
            self.end_headers()
            return
        corpo = CORPOS.get(self.path)
        if corpo is None:
            self.send_error(404)
            return
        rng = self.headers.get("Range")
        estado_srv["ranges"].append(rng)
        ini = int(rng.split("=")[1].rstrip("-")) if rng else 0
        self.send_response(206 if rng else 200)
        if rng:
            self.send_header("Content-Range", f"bytes {ini}-{len(corpo) - 1}/{len(corpo)}")
        self.send_header("Content-Length", str(len(corpo) - ini))
        self.end_headers()
        if self.path == "/cortar.zip" and estado_srv["cortar"] and not rng:
            self.wfile.write(corpo[: len(corpo) // 2])  # promete tudo e fecha no meio
            self.wfile.flush()
            self.close_connection = True
            return
        self.wfile.write(corpo[ini:])


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
PORTA = srv.server_address[1]
threading.Thread(target=srv.serve_forever, daemon=True).start()


def lista(caminho="/bom.zip", **mudar):
    f = {"nome": "tool", "versao": "1", "url": f"http://127.0.0.1:{PORTA}{caminho}", "arquivo": "tool-1.zip",
         "tam": len(BOM), "tam_extraido": 1, "sha256": hashlib.sha256(BOM).hexdigest(), "pasta_interna": "tool-1"}
    f.update(mudar)
    arq = TMP / "lista.json"
    arq.write_text(json.dumps([f]), encoding="utf-8")
    os.environ["REX_FERRAMENTAS_JSON"] = str(arq)
    return f


def cenario(nome):
    d = TMP / nome
    return d / "ferramentas", d / "downloads"


def tenta(ferr, down, progresso=lambda f, t: None):
    """(None, mensagem de erro) ou (None, None) se terminou."""
    try:
        baixar.baixar_todas(progresso, ferr, down, log=lambda m: None)
        return None
    except Exception as e:  # noqa: BLE001
        return e


def vazio(ferr, down):
    nomes = [p.name for p in ferr.iterdir()] if ferr.exists() else []
    return not nomes and not [p for p in down.glob("*.zip")]


# 0. a lista de verdade
os.environ.pop("REX_FERRAMENTAS_JSON", None)
real = baixar.lista()
ok([f["nome"] for f in real] == ["llvm-mingw", "cmake"] and all(f["url"].startswith("https://github.com/") for f in real)
   and all(len(f["sha256"]) == 64 and f["tam"] > 0 and f["tam_extraido"] > f["tam"] for f in real),
   "ferramentas.json: llvm-mingw e cmake, https do GitHub, sha256, tamanhos")

# 1. download completo
ferr, down = cenario("completo")
f = lista()
vistos = []
e = tenta(ferr, down, lambda feito, total: vistos.append((feito, total)))
marca = (ferr / "tool" / ".installed").read_bytes() if (ferr / "tool" / ".installed").exists() else b""
ok(e is None and marca == (f["sha256"] + "\r\n").encode() and len(marca) == 66
   and (ferr / "tool" / "dados.bin").read_bytes() == PADRAO and (ferr / "tool" / "bin" / "x.txt").read_bytes() == b"ola"
   and not (ferr / "tool" / "tool-1").exists(), f"download completo: extraído sem a pasta interna, .installed de 66 bytes ({e!r})")
ok(not list(down.glob("*")) and not (ferr / "tool.tmp").exists(), "zip baixado e .tmp apagados depois do sucesso")
ok(vistos and vistos[-1] == (len(BOM), len(BOM)) and [v[0] for v in vistos] == sorted(v[0] for v in vistos),
   f"progresso em bytes, crescente, termina em {vistos[-1] if vistos else None}")

# 2. já instalado: pula sem rede
antes = estado_srv["pedidos"]
srv_ok = tenta(ferr, down)
ok(srv_ok is None and estado_srv["pedidos"] == antes and baixar.pendentes(ferr) == [], "já instalado: pula, nenhum pedido ao servidor")

# 3. retomada por Range
ferr, down = cenario("retomada")
lista("/cortar.zip")
estado_srv.update(cortar=True, ranges=[])
e = tenta(ferr, down)
parcial = down / "tool-1.zip.parcial"
meio = parcial.stat().st_size if parcial.exists() else -1
ok(isinstance(e, RuntimeError) and str(e) == idioma.t("inst.sem_internet") and 0 < meio < len(BOM) and not (ferr / "tool").exists(),
   f"conexão cortada no meio: erro de rede, .parcial com {meio} de {len(BOM)} bytes, nada extraído")
ok(baixar.faltam_bytes(ferr, down) == len(BOM) - meio, "faltam_bytes desconta o .parcial")
estado_srv["cortar"] = False
e = tenta(ferr, down)
ok(e is None and estado_srv["ranges"][-1] == f"bytes={meio}-" and (ferr / "tool" / ".installed").exists()
   and (ferr / "tool" / "dados.bin").read_bytes() == PADRAO, f"retomada com Range bytes={meio}- termina e extrai ({e!r})")

# 4. SHA e tamanho errados
for rotulo, mud in (("SHA-256 errado", {"sha256": "0" * 64}), ("tamanho errado", {"tam": len(BOM) + 1}),
                    ("tamanho menor que o recebido", {"tam": len(BOM) - 1})):
    ferr, down = cenario("corrompido-" + rotulo.split()[0] + str(mud.get("tam", "")))
    lista(**mud)
    e = tenta(ferr, down)
    ok(isinstance(e, RuntimeError) and str(e) == idioma.t("inst.download_corrompido") and vazio(ferr, down)
       and not list(down.glob("*.parcial")), f"{rotulo}: recusado, .parcial apagado, nada extraído")

# 5. um .parcial maior que o esperado é descartado e o download recomeça
ferr, down = cenario("parcial-grande")
down.mkdir(parents=True)
(down / "tool-1.zip.parcial").write_bytes(b"x" * (len(BOM) + 10))
lista()
e = tenta(ferr, down)
ok(e is None and (ferr / "tool" / ".installed").exists(), f".parcial maior que o tamanho esperado é descartado ({e!r})")

# 6. zips maliciosos
for nome, zb in RUINS.items():
    ferr, down = cenario("malicioso-" + nome)
    lista(f"/{nome}.zip", tam=len(zb), sha256=hashlib.sha256(zb).hexdigest())
    e = tenta(ferr, down)
    ok(isinstance(e, RuntimeError) and not (ferr / "tool").exists() and not (ferr / "tool.tmp").exists()
       and not (TMP / "x.txt").exists() and not (TMP / "malicioso-relativo" / "x.txt").exists(),
       f"zip com membro '{nome}': recusado, nenhuma pasta criada")

# 7. cancelamento
ferr, down = cenario("cancelado")
lista()


class Parar(Exception):
    pass


chamadas = []


def cancela(feito, total):
    chamadas.append(feito)
    if len(chamadas) == 2:
        raise Parar()


e = tenta(ferr, down, cancela)
ok(isinstance(e, Parar) and (down / "tool-1.zip.parcial").exists() and not (ferr / "tool").exists()
   and not (ferr / "tool.tmp").exists(), "cancelamento no meio: sem pasta válida, .parcial mantido")
e = tenta(ferr, down)
ok(e is None and (ferr / "tool" / ".installed").exists(), "depois do cancelamento, a retomada conclui")

# 8. pasta existente sem .installed é substituída; .tmp antigo é limpo
ferr, down = cenario("substitui")
(ferr / "tool").mkdir(parents=True)
(ferr / "tool" / "lixo.txt").write_text("velho")
(ferr / "tool.tmp").mkdir()
(ferr / "tool.tmp" / "resto.txt").write_text("meio extraído")
lista()
e = tenta(ferr, down)
ok(e is None and (ferr / "tool" / ".installed").exists() and not (ferr / "tool" / "lixo.txt").exists()
   and not (ferr / "tool.tmp").exists() and not (ferr / "tool.antigo").exists(), "pasta sem .installed e .tmp antigo são trocados com sucesso")

# 9. redirecionamento para host não permitido
ferr, down = cenario("redireciona")
lista("/redireciona.zip")
e = tenta(ferr, down)
ok(isinstance(e, RuntimeError) and str(e) == idioma.t("inst.download_corrompido") and vazio(ferr, down),
   f"redirecionamento para host fora da lista: recusado ({e!r})")

# 10. servidor fora do ar
s = socket.socket()
s.bind(("127.0.0.1", 0))
morta = s.getsockname()[1]
s.close()
ferr, down = cenario("fora-do-ar")
lista()
arq = json.loads(Path(os.environ["REX_FERRAMENTAS_JSON"]).read_text())
arq[0]["url"] = f"http://127.0.0.1:{morta}/bom.zip"
Path(os.environ["REX_FERRAMENTAS_JSON"]).write_text(json.dumps(arq))
e = tenta(ferr, down)
ok(isinstance(e, RuntimeError) and str(e) == idioma.t("inst.sem_internet"),
   "servidor fora do ar: mensagem inst.sem_internet")

# 11. fora do modo de teste: só https dos hosts do GitHub, e as variáveis de teste são ignoradas
del os.environ["REX_FERRAMENTAS_TESTE"]
recusadas = []
for url in ("http://127.0.0.1:1/x.zip", "http://github.com/x.zip", "https://127.0.0.1/x.zip", "https://evil.example/x.zip",
            "https://github.com.evil.example/x.zip", "ftp://github.com/x.zip"):
    try:
        baixar._checar_url(url)
    except RuntimeError:
        recusadas.append(url)
aceitas = []
for url in ("https://github.com/a/b.zip", "https://objects.githubusercontent.com/x", "https://release-assets.githubusercontent.com/x"):
    try:
        baixar._checar_url(url)
        aceitas.append(url)
    except RuntimeError:
        pass
ok(len(recusadas) == 6 and len(aceitas) == 3, f"URLs: 6 recusadas e 3 aceitas fora do teste ({len(recusadas)}/{len(aceitas)})")
ok([f["nome"] for f in baixar.lista()] == ["llvm-mingw", "cmake"], "sem REX_FERRAMENTAS_TESTE, REX_FERRAMENTAS_JSON é ignorada")

# 12. empacotador: entradas 'baixavel'
sys.path.insert(0, str(AQUI.parent))
import empacotar  # noqa: E402

tc = TMP / "toolchain"
(tc / "tool" / "bin").mkdir(parents=True)
(tc / "tool" / "bin" / "x.txt").write_bytes(b"ola")
(tc / "tool" / "__pycache__").mkdir()
(tc / "tool" / "__pycache__" / "a.cpython-313.pyc").write_bytes(b"c")
(tc / "tool" / "b.pyc").write_bytes(b"c")
(tc / "tool" / ".installed").write_bytes(b"abc\r\n")
item = [{"nome": "tool", "sha256": "abc"}]
ent = empacotar.entradas_baixaveis(tc, item)
ok(sorted(ent) == ["ferramentas/tool/.installed", "ferramentas/tool/bin/x.txt"]
   and all(v["tipo"] == "baixavel" for v in ent.values())
   and ent["ferramentas/tool/bin/x.txt"] == {"tipo": "baixavel", "tam": 3, "sha256": hashlib.sha256(b"ola").hexdigest()}
   and ent["ferramentas/tool/.installed"]["tam"] == 5, "empacotador: entradas baixavel (sem __pycache__ nem .pyc, mesmos caminhos)")
try:
    empacotar.entradas_baixaveis(tc, [{"nome": "tool", "sha256": "outro"}])
    parou = False
except SystemExit:
    parou = True
ok(parou, "empacotador: toolchain com .installed diferente da lista interrompe")

print(f"\n{sum(c for c, _ in resultados)}/{len(resultados)} passaram")
srv.shutdown()
sys.exit(0 if all(c for c, _ in resultados) else 1)
