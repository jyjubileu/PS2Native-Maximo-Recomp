"""Servidor HTTP local (127.0.0.1, porta livre, token por sessão) que liga a interface aos módulos.

A interface é estática (ui/); toda ação real passa por /api/* com o cabeçalho X-Rex-Token.
"""
from __future__ import annotations

import json
import logging
import mimetypes
import os
import secrets
import subprocess
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

from . import ambiente, configuracoes, encantamentos, execucao, futuros, idioma, instalacao, instalador, iso, menu_arte, preferencias, saves, traducao

log = logging.getLogger("rexlauncher")
TOKEN = secrets.token_urlsafe(24)
_ultimo_contato = time.monotonic()

# Textos dos diálogos do Windows: entram no script por @TITULO@ e @FILTRO@ (idioma do launcher; aspas simples dobradas)
_DIALOGO_ISO = r"""
Add-Type -AssemblyName System.Windows.Forms
$dono = New-Object System.Windows.Forms.Form -Property @{TopMost=$true; ShowInTaskbar=$false}
$d = New-Object System.Windows.Forms.OpenFileDialog
$d.Title = '@TITULO@'
$d.Filter = '@FILTRO@'
if ($d.ShowDialog($dono) -eq 'OK') { [Console]::OutputEncoding=[Text.Encoding]::UTF8; $d.FileName }
"""


_DIALOGO_PASTA = r"""
Add-Type -AssemblyName System.Windows.Forms
$dono = New-Object System.Windows.Forms.Form -Property @{TopMost=$true; ShowInTaskbar=$false}
$d = New-Object System.Windows.Forms.FolderBrowserDialog
$d.Description = '@TITULO@'
$d.ShowNewFolderButton = $true
if ($d.ShowDialog($dono) -eq 'OK') { [Console]::OutputEncoding=[Text.Encoding]::UTF8; $d.SelectedPath }
"""


def _dialogo(script: str, titulo: str, filtro: str = "") -> str:
    script = script.replace("@TITULO@", titulo.replace("'", "''")).replace("@FILTRO@", filtro.replace("'", "''"))
    r = subprocess.run(["powershell", "-NoProfile", "-STA", "-Command", script], stdin=subprocess.DEVNULL,
                       capture_output=True, timeout=600, creationflags=subprocess.CREATE_NO_WINDOW)
    return r.stdout.decode("utf-8", "replace").strip().lstrip("﻿")


def escolher_iso() -> str:
    return _dialogo(_DIALOGO_ISO, idioma.t("iso.dialogo_titulo"), idioma.t("iso.dialogo_filtro"))


def escolher_pasta() -> str:
    return _dialogo(_DIALOGO_PASTA, idioma.t("iso.dialogo_pasta"))


def estado_geral() -> dict:
    return {
        "launcher": {"versao": ambiente.LAUNCHER_VERSAO, "canal": ambiente.LAUNCHER_CANAL,
                     "distribuicao": str(ambiente.DIST_DIR or ""), "idioma": idioma.atual(),
                     "musica": preferencias.carregar().get("musica") is not False},
        "instalacao": instalacao.estado(),
        "jogo": execucao.estado(),
        "saves": saves.estado(),
        "traducao": traducao.estado(),
        "encantamentos": encantamentos.estado(),
        "config": configuracoes.ler(),
        "futuros": futuros.estado(),
    }


ROTAS_GET = {
    "/api/estado": lambda _: estado_geral(),
    "/api/iso/status": lambda _: iso.status(preferencias.carregar().get("iso") or ""),
}

ROTAS_POST = {
    "/api/iso/escolher": lambda _: {"caminho": escolher_iso()},
    "/api/iso/verificar": lambda c: iso.iniciar_verificacao(str(c.get("caminho", "")).strip().strip('"')),
    "/api/idioma": lambda c: {"idioma": idioma.definir(str(c.get("idioma", "")))},
    "/api/musica": lambda c: {"musica": preferencias.atualizar(musica=c.get("ligada") is True)["musica"]},
    "/api/config": lambda c: configuracoes.gravar(str(c.get("chave")), str(c.get("valor"))),
    "/api/menu_arte/escolher": lambda _: menu_arte.escolher(),
    "/api/encantamentos/escolher": lambda _: encantamentos.escolher(),
    "/api/encantamentos/importar": lambda c: encantamentos.importar(Path(str(c.get("caminho", "")))),
    "/api/traducao/escolher": lambda _: traducao.escolher(),
    "/api/traducao/instalar": lambda c: traducao.instalar(Path(str(c.get("caminho", "")))),
    "/api/traducao/remover": lambda _: traducao.remover(),
    "/api/pasta/escolher": lambda _: {"caminho": escolher_pasta()},
    "/api/instalacao/iniciar": lambda c: instalador.iniciar(str(c.get("modo", "")), str(c.get("destino", ""))),
    "/api/instalacao/cancelar": lambda _: instalador.cancelar(),
    "/api/jogo/iniciar": lambda c: execucao.iniciar(simular=bool(c.get("simular"))),
    "/api/saves/abrir": lambda _: (saves.abrir_pasta(), {"ok": True})[1],
    "/api/leiame/abrir": lambda _: (os.startfile(ambiente.DIST_DIR / "LEIA-ME.md" if ambiente.DIST_DIR else ambiente.LAUNCHER_DIR / "LEIA-ME.md"), {"ok": True})[1],
}


class Manipulador(BaseHTTPRequestHandler):
    server_version = "MaximoReXLauncher"

    def log_message(self, fmt, *args):  # vai para o log do launcher, não para o console
        log.info("%s %s", self.address_string(), fmt % args)

    def _json(self, codigo: int, dados) -> None:
        corpo = json.dumps(dados, ensure_ascii=False).encode("utf-8")
        self.send_response(codigo)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(corpo)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(corpo)

    def _api(self, rotas, corpo) -> None:
        global _ultimo_contato
        if self.headers.get("X-Rex-Token") != TOKEN:
            return self._json(HTTPStatus.FORBIDDEN, {"erro": "token inválido"})
        _ultimo_contato = time.monotonic()
        rota = rotas.get(urlparse(self.path).path)
        if rota is None:
            return self._json(HTTPStatus.NOT_FOUND, {"erro": "rota desconhecida"})
        try:
            self._json(HTTPStatus.OK, rota(corpo))
        except (ValueError, RuntimeError, OSError) as e:
            log.warning("falha em %s: %s", self.path, e)
            self._json(HTTPStatus.CONFLICT, {"erro": str(e)})
        except Exception as e:  # noqa: BLE001
            log.exception("erro inesperado em %s", self.path)
            self._json(HTTPStatus.INTERNAL_SERVER_ERROR, {"erro": f"Erro interno: {e}"})

    def do_GET(self):
        caminho = urlparse(self.path).path
        if caminho.startswith("/api/"):
            return self._api(ROTAS_GET, {})
        if caminho == "/":
            caminho = "/index.html"
        alvo = (ambiente.UI_DIR / caminho.lstrip("/")).resolve()
        if ambiente.UI_DIR.resolve() not in alvo.parents or not alvo.is_file():
            return self._json(HTTPStatus.NOT_FOUND, {"erro": "não encontrado"})
        dados = alvo.read_bytes()
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", mimetypes.guess_type(alvo.name)[0] or "application/octet-stream")
        self.send_header("Content-Length", str(len(dados)))
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        self.wfile.write(dados)

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        try:
            corpo = json.loads(self.rfile.read(n) or b"{}") if n else {}
        except ValueError:
            return self._json(HTTPStatus.BAD_REQUEST, {"erro": "JSON inválido"})
        self._api(ROTAS_POST, corpo if isinstance(corpo, dict) else {})


def iniciar(porta: int = 0) -> ThreadingHTTPServer:
    srv = ThreadingHTTPServer(("127.0.0.1", porta), Manipulador)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def ocioso_ha() -> float:
    return time.monotonic() - _ultimo_contato
