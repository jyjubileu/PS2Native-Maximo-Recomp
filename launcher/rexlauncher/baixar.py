"""Ferramentas baixadas na instalação (REX-NATIVE-14): llvm-mingw e cmake, na variante leve da distribuição.

Cada item de ferramentas.json é baixado para <dados>\\downloads\\<arquivo>.parcial (retomável por Range), conferido por tamanho e
SHA-256 e só então extraído para ferramentas\\<nome>.tmp; o renomear para ferramentas\\<nome> é o último passo, então uma extração
interrompida nunca vira pasta válida. Marca de pronto: ferramentas\\<nome>\\.installed com "<sha256 do zip>\\r\\n".

Somente para testes: REX_FERRAMENTAS_TESTE=1 aceita http://127.0.0.1 (nenhum outro host) e REX_FERRAMENTAS_JSON=<arquivo> troca a lista.
Sem REX_FERRAMENTAS_TESTE=1 as duas variáveis são ignoradas.
"""
from __future__ import annotations

import hashlib
import http.client
import json
import os
import shutil
import urllib.error
import urllib.request
import zipfile
from pathlib import Path
from urllib.parse import urlsplit

from . import ambiente, idioma

LISTA = Path(__file__).with_name("ferramentas.json")
HOSTS = {"github.com", "objects.githubusercontent.com", "release-assets.githubusercontent.com"}
BLOCO, TIMEOUT = 1 << 20, 30
_REDE = (OSError, http.client.HTTPException)  # URLError, timeout, ssl e conexão recusada são OSError


def _teste() -> bool:
    return os.environ.get("REX_FERRAMENTAS_TESTE") == "1"


def lista() -> list[dict]:
    arq = Path(os.environ["REX_FERRAMENTAS_JSON"]) if _teste() and os.environ.get("REX_FERRAMENTAS_JSON") else LISTA
    return json.loads(arq.read_text(encoding="utf-8"))


def _padroes(ferr_dir, down_dir):
    if ferr_dir is None and ambiente.DIST_DIR is not None:
        ferr_dir = ambiente.DIST_DIR / "ferramentas"
    return ferr_dir, (Path(down_dir) if down_dir else ambiente.DATA_DIR / "downloads")


def _instalada(f: dict, ferr_dir: Path) -> bool:
    try:
        return (ferr_dir / f["nome"] / ".installed").read_bytes().strip().decode("ascii") == f["sha256"]
    except (OSError, ValueError):
        return False


def pendentes(ferr_dir=None) -> list[dict]:
    """Ferramentas que ainda não estão instaladas (vazio fora da distribuição)."""
    ferr_dir, _ = _padroes(ferr_dir, None)
    return [] if ferr_dir is None else [f for f in lista() if not _instalada(f, Path(ferr_dir))]


def faltam_bytes(ferr_dir=None, down_dir=None) -> int:
    """Bytes que ainda faltam baixar (desconta o que já está em .parcial)."""
    _, down = _padroes(ferr_dir, down_dir)
    total = 0
    for f in pendentes(ferr_dir):
        try:
            total += max(0, f["tam"] - (down / (f["arquivo"] + ".parcial")).stat().st_size)
        except OSError:
            total += f["tam"]
    return total


def _recusado() -> RuntimeError:
    return RuntimeError(idioma.t("inst.download_corrompido"))


def _checar_url(url: str) -> None:
    u = urlsplit(url)
    if _teste() and u.scheme in ("http", "https") and u.hostname == "127.0.0.1":
        return
    if u.scheme != "https" or u.hostname not in HOSTS:
        raise _recusado()


class _Redirecionar(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        _checar_url(newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def _seguro(zf, pasta: str) -> list:
    """Membros do zip, todos dentro de <pasta>/; qualquer outro caminho recusa o zip inteiro (antes de extrair algo)."""
    membros = []
    for i in zf.infolist():
        n = i.filename.replace("\\", "/")
        partes = n.split("/")
        if n.startswith("/") or ":" in n or ".." in partes or (partes[0] != pasta) or len(partes) == 1:
            raise _recusado()
        membros.append((i, partes[1:]))
    return membros


def _extrair(zip_arq: Path, f: dict, ferr_dir: Path) -> None:
    with zipfile.ZipFile(zip_arq) as zf:
        membros = _seguro(zf, f["pasta_interna"])
        tmp, final = ferr_dir / (f["nome"] + ".tmp"), ferr_dir / f["nome"]
        shutil.rmtree(tmp, ignore_errors=True)
        tmp.mkdir(parents=True)
        for info, partes in membros:
            alvo = tmp.joinpath(*[p for p in partes if p])
            if info.is_dir() or info.filename.endswith("/"):
                alvo.mkdir(parents=True, exist_ok=True)
                continue
            alvo.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info) as src, alvo.open("wb") as dst:
                shutil.copyfileobj(src, dst, BLOCO)
    (tmp / ".installed").write_bytes((f["sha256"] + "\r\n").encode("ascii"))
    antigo = ferr_dir / (f["nome"] + ".antigo")
    if final.exists():  # sem .installed válido (senão nem teríamos baixado)
        shutil.rmtree(antigo, ignore_errors=True)
        final.rename(antigo)
    tmp.rename(final)
    shutil.rmtree(antigo, ignore_errors=True)


def _baixar_um(f: dict, parcial: Path, ja: int, total: int, progresso) -> None:
    """Baixa f para `parcial`, retomando de onde parou. `ja` = bytes das ferramentas anteriores (para o progresso)."""
    _checar_url(f["url"])
    parcial.parent.mkdir(parents=True, exist_ok=True)
    if parcial.is_file() and parcial.stat().st_size > f["tam"]:
        parcial.unlink()
    op = urllib.request.build_opener(_Redirecionar)
    for tentativa in range(2):
        inicio = parcial.stat().st_size if parcial.is_file() else 0
        if inicio == f["tam"]:
            return
        req = urllib.request.Request(f["url"], headers={"Range": f"bytes={inicio}-"} if inicio else {})
        try:
            r = op.open(req, timeout=TIMEOUT)
        except urllib.error.HTTPError as e:
            if e.code == 416 and tentativa == 0:  # o servidor não aceita o intervalo: recomeça do zero
                parcial.unlink(missing_ok=True)
                continue
            raise RuntimeError(idioma.t("inst.sem_internet")) from e
        except _REDE as e:
            raise RuntimeError(idioma.t("inst.sem_internet")) from e
        break
    with r:
        if r.status != 206:  # 200: o servidor ignorou o Range, o arquivo vem inteiro
            inicio = 0
        with parcial.open("ab" if inicio else "wb") as out:
            feito = inicio
            while True:
                progresso(ja + feito, total)  # levanta para cancelar
                try:
                    bloco = r.read(BLOCO)
                except _REDE as e:
                    raise RuntimeError(idioma.t("inst.sem_internet")) from e
                if not bloco:
                    break
                out.write(bloco)
                feito += len(bloco)
                if feito > f["tam"]:
                    break
            # read(n) não levanta IncompleteRead: conexão fechada antes do prometido = rede; o .parcial fica para a retomada
            prometido = r.headers.get("Content-Length")
            if prometido and prometido.isdigit() and feito < inicio + int(prometido):
                raise RuntimeError(idioma.t("inst.sem_internet"))


def baixar_todas(progresso, ferr_dir=None, down_dir=None, log=print) -> None:
    """Baixa e instala o que falta. progresso(bytes_feitos, bytes_total) é chamado a cada bloco e pode levantar (cancelamento)."""
    ferr_dir, down = _padroes(ferr_dir, down_dir)
    if ferr_dir is None:
        return
    ferr_dir = Path(ferr_dir)
    pend = pendentes(ferr_dir)
    total, ja = sum(f["tam"] for f in pend), 0
    for f in pend:
        parcial = down / (f["arquivo"] + ".parcial")
        log(f"baixando {f['nome']} {f['versao']} ({f['tam'] / 2**20:.0f} MB)")
        _baixar_um(f, parcial, ja, total, progresso)
        h = hashlib.sha256()
        with parcial.open("rb") as p:
            while b := p.read(BLOCO):
                h.update(b)
        if parcial.stat().st_size != f["tam"] or h.hexdigest() != f["sha256"]:
            parcial.unlink(missing_ok=True)  # arquivo corrompido nunca é extraído
            raise _recusado()
        log(f"extraindo {f['nome']}")
        _extrair(parcial, f, ferr_dir)
        parcial.unlink(missing_ok=True)
        ja += f["tam"]
        progresso(ja, total)
