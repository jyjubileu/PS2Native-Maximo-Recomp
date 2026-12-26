"""Instalação a partir da ISO do usuário, reaproveitando o pipeline da bancada sem alterá-lo:
scripts/build_maximo.py (perfil unificado + PNACH 16:9 + entries.txt) e, depois, a mesma reconfiguração do fenix\\build.ps1
-EstiloArmas (cmake -DPS2_MAXIMO_STYLE_SWITCH=ON; cmake --build --target ps2run ps2f1assets).

Pasta de instalação:
    instalacao.json   estado (etapas concluídas, versão, ISO, log)
    build\\            saída do build_maximo.py (native\\ps2run.exe, game\\, runner.json)
    descartadas\\      builds incompletas ou substituídas (o instalador move, nunca apaga)
    build.antigo\\     instalação anterior durante uma reinstalação (volta se a nova falhar)
    capturas\\         código que o jogo traduziu ao vivo (entries.txt e overlays\\ de build\\game, LAG-01): semente das próximas builds
    saves\\            Memory Card e rex-settings.ini: nunca é apagada nem alterada pelo instalador
    logs\\             logs completos de cada instalação e do jogo
"""
from __future__ import annotations

import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import threading
import time
from pathlib import Path

from . import ambiente, baixar, idioma, iso, preferencias

# Pesos = fração do tempo medido numa instalação de referência (REX-LAUNCHER-02, seção 4).
# "baixar" (REX-NATIVE-14) só pesa se faltar alguma ferramenta; o peso real é fixado em Trabalho.__init__.
ETAPAS = [
    ("verificar", "Conferindo ISO, pasta e espaço livre", 1),
    ("baixar", "Baixando ferramentas", 40),
    ("dependencias", "Conferindo ferramentas e fontes", 3),
    ("extrair", "Extraindo o executável da ISO", 1),
    ("recompilador", "Compilando o recompilador", 13),
    ("traduzir", "Traduzindo o código do jogo", 4),
    ("compilar", "Compilando o jogo", 68),
    ("ganchos", "Ativando a troca de estilo das armas e o menu de opções", 9),
    ("finalizar", "Verificando a instalação", 1),
]
ROTULO = {e: r for e, r, _ in ETAPAS}  # em português: só o log técnico; o que o jogador vê vem de idioma.t("etapa.<id>")


def _rotulo(etapa) -> str:
    return idioma.t(f"etapa.{etapa}") if etapa in ROTULO else ""
ESPACO_NECESSARIO = 500 * 2**20  # medido: build 130 MB; margem para objetos temporários e a cópia antiga na reinstalação
ESTADO_ARQ = "instalacao.json"
_NINJA = re.compile(rb"^\[(\d+)/(\d+)\]")


class Cancelado(Exception):
    pass


class Trabalho:
    """Uma instalação em andamento (no máximo uma por vez)."""

    def __init__(self, destino: Path, modo: str):
        self.destino, self.modo = destino, modo
        # (etapa, fração) numa só tupla: a thread da interface lê as duas de uma vez. Com dois atributos, ela podia ver a
        # etapa nova com a fração (1.0) da anterior, e o progresso subia e voltava (REX-LAUNCHER-PROMOCAO-04).
        self.posicao: tuple[str, float] = ("verificar", 0.0)
        self.ultima_linha = ""
        self.cancelar = False
        # A 1ª conferência (sem cache) calcula ~1 GB de SHA-256. O peso é fixado aqui, antes da 1ª leitura do progresso:
        # mudar o total no meio da instalação fazia a porcentagem recuar (REX-LAUNCHER-PROMOCAO-04).
        try:
            self.peso_dependencias: int | None = 3 if _cache_integridade().is_file() else 250
        except Exception:  # sem manifesto (fora da distribuição): decide em _conferir_dependencias, como antes
            self.peso_dependencias = None
        try:
            self.peso_baixar = 40 if baixar.pendentes() else 0  # também fixo: o total não muda no meio da instalação
        except (OSError, ValueError):
            self.peso_baixar = 0
        self.proc: subprocess.Popen | None = None
        self.log: Path | None = None
        self.inicio = time.time()
        self.thread = threading.Thread(target=self._rodar, daemon=True)

    @property
    def etapa(self) -> str:
        return self.posicao[0]

    @property
    def fracao(self) -> float:
        return self.posicao[1]

    # ---------- utilidades ----------
    def _escrever(self, texto: str) -> None:
        with self.log.open("a", encoding="utf-8") as f:
            f.write(texto if texto.endswith("\n") else texto + "\n")

    def _passo(self, etapa: str, fracao: float = 0.0) -> None:
        if self.cancelar:
            raise Cancelado()
        if etapa != self.etapa:
            self._escrever(f"=== {time.strftime('%H:%M:%S')} etapa: {etapa} ({ROTULO[etapa]})")
        self.posicao = (etapa, fracao)

    def _executar(self, cmd: list, env: dict, cwd: Path, fase=None) -> None:
        """Roda um processo, grava a saída inteira no log e atualiza a etapa/progresso pelas linhas."""
        self._escrever(f"$ {subprocess.list2cmdline([str(c) for c in cmd])}")
        # stdin=DEVNULL: nenhum processo da instalação herda o stdin do launcher (REX-LAUNCHER-NATIVE-01)
        self.proc = subprocess.Popen([str(c) for c in cmd], env=env, cwd=str(cwd), stdin=subprocess.DEVNULL,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
        with self.log.open("ab") as f:
            for linha in self.proc.stdout:
                f.write(linha)
                f.flush()
                if fase:
                    fase(linha)
                m = _NINJA.match(linha)
                if m and int(m.group(2)):
                    self.posicao = (self.posicao[0], int(m.group(1)) / int(m.group(2)))  # só esta thread grava
                texto = linha.decode("utf-8", "replace").strip()
                if texto:
                    self.ultima_linha = texto[-160:]
                if self.cancelar:
                    _matar_arvore(self.proc.pid)
        codigo = self.proc.wait()
        self.proc = None
        if self.cancelar:
            raise Cancelado()
        if codigo != 0:
            raise RuntimeError(idioma.t("inst.passo_codigo", codigo=codigo, linha=self.ultima_linha))

    # ---------- fases do build_maximo.py, reconhecidas pelos comandos que ele imprime ----------
    def _fase_build_maximo(self, linha: bytes) -> None:
        # build_maximo.py imprime cada comando antes de rodá-lo; a fase sai do caminho exato que o comando usa.
        t = linha.decode("utf-8", "replace")
        b = self.destino / "build"
        tools, native = str(b / "tools"), str(b / "native")
        if "disc.py" in t or "pnach.py" in t:
            self._passo("extrair")
        elif tools + "\\eerecomp" in t or tools + "\\vurecomp" in t:
            self._passo("traduzir")
        elif native in t and ("-B" in t or "--build" in t):
            self._passo("compilar")
        elif tools in t and ("-B" in t or "--build" in t):
            self._passo("recompilador")

    # ---------- execução ----------
    def _rodar(self) -> None:
        d = self.destino
        d.mkdir(parents=True, exist_ok=True)
        (d / "logs").mkdir(exist_ok=True)
        (d / "saves").mkdir(exist_ok=True)
        self.log = d / "logs" / time.strftime(f"instalacao-%Y%m%d-%H%M%S-{self.modo}.log")
        self._escrever(f"Maximo ReX Launcher {ambiente.LAUNCHER_VERSAO}: {self.modo} em {d}")
        anterior = ler_estado(d)
        estado = {**anterior, "formato": 1, "estado": "em_andamento", "modo": self.modo, "log": str(self.log),
                  "inicio": time.strftime("%Y-%m-%d %H:%M:%S"), "pid_launcher": os.getpid(), "erro": None}
        estado.setdefault("etapas_ok", [])
        reinstalando = False
        # build de outra versão (ex.: a 0.7.0 extraída sobre a 0.6.0): reparar e retomar compilam de novo, do início
        desatualizada = desatualizada_em(anterior)
        try:
            # 1. verificar
            self._passo("verificar")
            pref = preferencias.carregar()
            st_iso = iso.status(pref.get("iso") or "")
            if st_iso.get("estado") != "verificada":
                raise RuntimeError(idioma.t("inst.iso_nao_conferida"))
            caminho_iso = pref["iso"]
            livre = shutil.disk_usage(_ancestral_existente(d)).free
            precisa = ESPACO_NECESSARIO if not (d / "build").is_dir() or self.modo == "reinstalar" or desatualizada else 0
            faltam = baixar.pendentes()
            precisa += sum(f["tam"] + f["tam_extraido"] for f in faltam)  # o zip e a pasta extraída (REX-NATIVE-14)
            self._escrever(f"espaço livre {livre / 2**20:.0f} MB; necessário {precisa / 2**20:.0f} MB")
            if livre < precisa:
                raise RuntimeError(idioma.t("inst.espaco_insuficiente", livre=f"{livre / 2**20:.0f}", precisa=f"{precisa / 2**20:.0f}"))
            estado.update(iso=caminho_iso, iso_sha256=st_iso.get("sha256"))
            _salvar_estado(d, estado)

            # 1b. baixar as ferramentas que faltam (variante leve); o .parcial fica se cancelar, para retomar
            if faltam:
                self._passo("baixar")
                baixar.baixar_todas(lambda feito, total: self._passo("baixar", feito / total), log=self._escrever)

            # 2. dependências
            self._passo("dependencias")
            rec = _conferir_dependencias(self)
            man = ambiente.manifesto()

            # plano conforme o modo e o que já existe
            build = d / "build"
            _guardar_capturas(build / "game", d / "capturas", self._escrever)  # antes de a build sair do caminho
            pronto_bm = estado.get("build_maximo_ok") and (build / "runner.json").is_file()
            movida = _build_movida(build)
            if movida:  # o CMake grava caminhos absolutos: compilar de novo nesta pasta exige recomeçar a build
                self._escrever(f"a instalação foi movida ou copiada (a build era de {movida}): "
                               "se for preciso compilar, a build recomeça nesta pasta")
            if desatualizada:
                self._escrever(f"a build é de outra versão ({anterior.get('base')} {str(anterior.get('commit'))[:7]}): "
                               f"compila de novo com {man.get('base')} {str(man.get('commit'))[:7]}; saves e capturas ficam")
                pronto_bm = False
            if self.modo == "reparar" and not desatualizada and verificar_instalacao(d)["ok"]:
                self._escrever("instalação íntegra: nada a reparar")
                completo = True
            else:
                completo = False
            if not completo:
                # a versão só é gravada quando esta distribuição compila (antes, um reparo sem nada a fazer a gravava)
                estado.update(launcher=ambiente.LAUNCHER_VERSAO, base=man.get("base"), commit=man.get("commit"))
                if self.modo == "reinstalar" and build.exists():
                    _descartar(d / "build.antigo")
                    build.rename(d / "build.antigo")
                    # O estado ANTERIOR (lido no início): instalacao.json já foi regravado como "em_andamento" aqui.
                    # Copiar o arquivo restaurava "em_andamento" ao cancelar (REX-LAUNCHER-NATIVE-01).
                    if anterior.get("estado") == "instalada":
                        (d / "instalacao.antigo.json").write_text(json.dumps(anterior, ensure_ascii=False, indent=2),
                                                                   encoding="utf-8")
                    reinstalando, pronto_bm = True, False
                    estado["etapas_ok"] = []
                elif self.modo in ("retomar", "reparar") and pronto_bm and not movida and (build / "native" / "build.ninja").is_file():
                    self._escrever("build_maximo.py já concluído: retomando nos ganchos (o Ninja recompila só o que falta)")
                elif build.exists():
                    self._escrever("build anterior " + ("de outra versão" if desatualizada else "de outra pasta" if movida else "incompleta")
                                   + ": movida para descartadas\\ para recomeçar do início")
                    _descartar(build)
                    pronto_bm = False
                    estado["etapas_ok"] = []
                estado["build_maximo_ok"] = bool(pronto_bm)
                _salvar_estado(d, estado)
                env = _ambiente_build(rec)

                # 3–6. build_maximo.py (extrair, recompilador, traduzir, compilar)
                if not pronto_bm:
                    self._passo("extrair")
                    cmd = [rec["python"], "-X", "utf8", "-I", "-B", rec["build_maximo"], "--profile", "unified",
                           "--disc", caminho_iso, "--work", build, "--jobs", str(_jobs()),
                           "--cxx", rec["clang"], "--cmake", rec["cmake"], "--ninja", rec["ninja"],
                           "--pnach", rec["pnach"], "--section", "Widescreen 16:9"]
                    for s in rec["seeds"]:
                        cmd += ["--seeds", s]
                    if (d / "capturas" / "entries.txt").is_file():  # depois das sementes da distribuição: em nome repetido, elas valem
                        cmd += ["--seeds", d / "capturas"]
                    self._executar(cmd, env, rec["fonte"], self._fase_build_maximo)
                    estado["build_maximo_ok"] = True
                    estado["etapas_ok"] = ["verificar", "baixar", "dependencias", "extrair", "recompilador", "traduzir", "compilar"]
                    _salvar_estado(d, estado)

                # 7. ganchos (idêntico ao fenix\build.ps1 -EstiloArmas)
                self._passo("ganchos")
                native = build / "native"
                self._executar([rec["cmake"], "-DPS2_MAXIMO_STYLE_SWITCH=ON", native], env, rec["fonte"])
                self._executar([rec["cmake"], "--build", native, "--target", "ps2run", "ps2f1assets"], env, rec["fonte"])
                estado["etapas_ok"].append("ganchos")
                _salvar_estado(d, estado)

            # 8. finalizar
            self._passo("finalizar")
            v = verificar_instalacao(d)
            self._escrever("verificação: " + json.dumps(v, ensure_ascii=False))
            if not v["ok"]:
                raise RuntimeError(idioma.t("inst.falha_verificacao", problemas="; ".join(v["problemas"])))
            if reinstalando or (d / "build.antigo").exists():
                _descartar(d / "build.antigo")
                (d / "instalacao.antigo.json").unlink(missing_ok=True)
            estado.update(estado="instalada", etapa="finalizar", elf_sha256=v["elf_sha256"],
                          fim=time.strftime("%Y-%m-%d %H:%M:%S"), duracao_s=round(time.time() - self.inicio))
            estado["etapas_ok"] = [e for e, _, _ in ETAPAS]
            _salvar_estado(d, estado)
            self._escrever(f"=== instalação concluída em {estado['duracao_s']} s")
            self.posicao = ("finalizar", 1.0)
        except Cancelado:
            self._escrever("=== cancelada pelo usuário")
            estado.update(estado="interrompida", etapa=self.etapa, erro=idioma.t("inst.cancelada"))
            _salvar_estado(d, estado)
            self._restaurar_se_reinstalacao(reinstalando)
        except Exception as e:  # noqa: BLE001 - toda falha vira mensagem na interface e fica no log
            self._escrever(f"=== falha: {e!r}")
            estado.update(estado="falhou", etapa=self.etapa, erro=str(e))
            _salvar_estado(d, estado)
            self._restaurar_se_reinstalacao(reinstalando)

    def _restaurar_se_reinstalacao(self, reinstalando: bool) -> None:
        """Reinstalação que não terminou: a instalação anterior (íntegra) volta para o lugar."""
        d = self.destino
        if reinstalando and (d / "build.antigo").is_dir():
            try:
                _descartar(d / "build")
                (d / "build.antigo").rename(d / "build")
                if (d / "instalacao.antigo.json").is_file():
                    antigo = json.loads((d / "instalacao.antigo.json").read_text(encoding="utf-8"))
                    antigo["aviso"] = idioma.t("inst.reinstalacao_mantida")
                    _salvar_estado(d, antigo)
                    (d / "instalacao.antigo.json").unlink()
                self._escrever("instalação anterior restaurada")
            except OSError as e:
                self._escrever(f"não foi possível restaurar a instalação anterior: {e}")


# ---------- funções do módulo ----------
_trabalho: Trabalho | None = None
_lock = threading.Lock()


def _build_movida(build: Path) -> str:
    """Pasta de origem da build, se ela foi compilada em outro lugar (CMAKE_CACHEFILE_DIR do CMakeCache); senão ''."""
    try:
        for linha in (build / "native" / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace").splitlines():
            if linha.startswith("CMAKE_CACHEFILE_DIR:"):
                origem = Path(linha.split("=", 1)[1].strip()).parent
                return "" if os.path.normcase(str(origem)) == os.path.normcase(str(build)) else str(origem)
    except OSError:
        pass
    return ""


def _matar_arvore(pid: int) -> None:
    subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], stdin=subprocess.DEVNULL, capture_output=True,
                   creationflags=subprocess.CREATE_NO_WINDOW)


def _ancestral_existente(p: Path) -> Path:
    while not p.exists() and p.parent != p:
        p = p.parent
    return p


_ENTRADA = re.compile(r"(?:[0-9A-Fa-f]{8}_[0-9A-Fa-f]{8}:)?[0-9A-Fa-f]{1,8}")
_IMAGEM = re.compile(r"[0-9A-Fa-f]{8}_[0-9A-Fa-f]{8}\.bin")


def _guardar_capturas(jogo: Path, destino: Path, escrever) -> None:
    """LAG-01: o runner anota em build\\game o código que precisou traduzir durante o jogo (o jogo para ~1 s a cada vez):
    pontos de entrada no entries.txt e imagens das janelas em overlays\\. Junta tudo em capturas\\ (união, nunca apaga), que
    entra como semente nas próximas builds: a reinstalação ou a atualização não volta a parar o jogo no mesmo lugar.
    São dados desta máquina (vindos da ISO do jogador); não saem daqui. Linhas fora do formato do runner ficam de fora."""
    try:
        linhas = [x.strip() for x in (jogo / "entries.txt").read_text(encoding="utf-8").splitlines()]
    except (OSError, UnicodeDecodeError):
        linhas = []
    imagens = [p for p in (jogo / "overlays").glob("*.bin") if _IMAGEM.fullmatch(p.name)] if (jogo / "overlays").is_dir() else []
    if not linhas and not imagens:
        return
    try:
        destino.mkdir(exist_ok=True)
        arq = destino / "entries.txt"
        tem = arq.read_text(encoding="utf-8").splitlines() if arq.is_file() else []
        ja = set(tem)
        novas = [x for x in dict.fromkeys(linhas) if _ENTRADA.fullmatch(x) and x not in ja]
        arq.write_text("".join(x + "\n" for x in tem + novas), encoding="utf-8", newline="\n")
        copiadas = 0
        if imagens:
            (destino / "overlays").mkdir(exist_ok=True)
            for p in imagens:
                if not (destino / "overlays" / p.name).exists():
                    shutil.copy2(p, destino / "overlays" / p.name)
                    copiadas += 1
        escrever(f"capturas do jogo guardadas em {destino}: {len(novas)} entradas e {copiadas} imagens novas")
    except OSError as e:  # sem as capturas a build sai igual à de antes: não é motivo para parar a instalação
        escrever(f"capturas do jogo não guardadas ({e})")


def _descartar(p: Path) -> None:
    """O instalador nunca apaga: o que sai do caminho vai para <instalação>\\descartadas\\<nome>-<data>.
    O usuário decide se apaga essa pasta."""
    if not p.exists():
        return
    alvo = p.parent / "descartadas" / f"{p.name}-{time.strftime('%Y%m%d-%H%M%S')}"
    alvo.parent.mkdir(exist_ok=True)
    p.rename(alvo)


def desatualizada_em(est: dict) -> bool:
    """A build registrada em instalacao.json veio de outro commit do runtime que não o desta distribuição."""
    atual = ambiente.manifesto().get("commit")
    return bool(est.get("commit") and atual and est["commit"] != atual)


def ler_estado(d: Path) -> dict:
    try:
        return json.loads((d / ESTADO_ARQ).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def _salvar_estado(d: Path, estado: dict) -> None:
    tmp = d / (ESTADO_ARQ + ".tmp")
    tmp.write_text(json.dumps(estado, ensure_ascii=False, indent=2), encoding="utf-8")
    tmp.replace(d / ESTADO_ARQ)


def _memoria_gb() -> int:
    m = (ctypes.c_ulonglong * 8)(64)  # MEMORYSTATUSEX: dwLength e dwMemoryLoad na 1ª palavra, ullTotalPhys na 2ª
    return round(m[1] / 2**30) if ctypes.WinDLL("kernel32").GlobalMemoryStatusEx(ctypes.byref(m)) else 8


def _jobs() -> int:
    """Compiladores simultâneos: REX_JOBS (inteiro >= 1) se definido e válido; senão max(2, CPUs), como antes (REX-NATIVE-08),
    mas no máximo um a cada 2 GB de memória do PC: o renderizador do PCSX2 passa de 300 MB em cada um."""
    v = os.environ.get("REX_JOBS", "").strip()
    return int(v) if v.isdigit() and int(v) >= 1 else max(2, min(os.cpu_count() or 4, _memoria_gb() // 2))


def _ambiente_build(rec: dict) -> dict:
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("FENIX", "PS2_"))}
    sistema = os.environ.get("SystemRoot", r"C:\Windows")
    env["PATH"] = os.pathsep.join([*(str(p) for p in rec["path"]), str(Path(sistema) / "System32"), sistema,
                                   str(Path(sistema) / "System32" / "WindowsPowerShell" / "v1.0")])
    return env


def _conferir_dependencias(t: Trabalho) -> dict:
    rec = ambiente.recursos()
    if rec is None:
        raise RuntimeError(idioma.t("inst.so_distribuicao"))
    # Peso medido (REX-LAUNCHER-FIX-01): sem cache, ~150 s de SHA-256 contra ~60 s da compilação inteira.
    if t.peso_dependencias is None:  # normalmente já fixado em Trabalho.__init__
        t.peso_dependencias = 3 if _cache_integridade().is_file() else 250
    v = conferir_integridade(lambda f: t._passo("dependencias", f))
    t._escrever(f"integridade: {v['criticos']} arquivos críticos conferidos ({v['hash_calculados']} com SHA-256 calculado agora, "
                f"o resto pelo cache)")
    if v["avisos"]:
        t._escrever("aviso, documentação alterada ou ausente (não impede a instalação): " + ", ".join(v["avisos"][:50]))
    if v["faltando"] or v["alterados"]:
        t._escrever("críticos faltando: " + ", ".join(v["faltando"][:50]) + "\ncríticos alterados: " + ", ".join(v["alterados"][:50]))
        exemplos = ", ".join((v["faltando"] + v["alterados"])[:3])
        raise RuntimeError(idioma.t("inst.danificada", faltando=len(v["faltando"]), alterados=len(v["alterados"]), exemplos=exemplos))
    for nome in ("clang", "cmake", "ninja"):
        r = subprocess.run([str(rec[nome]), "--version"], stdin=subprocess.DEVNULL, capture_output=True, timeout=60,
                           creationflags=subprocess.CREATE_NO_WINDOW, env=_ambiente_build(rec))
        primeira = r.stdout.decode("utf-8", "replace").strip().splitlines()[:1]
        t._escrever(f"{nome}: {primeira[0] if primeira else '?'} (código {r.returncode})")
        if r.returncode != 0:
            raise RuntimeError(idioma.t("inst.ferramenta", nome=nome, codigo=r.returncode))
    return rec


def _tipo(rel: str, info: dict) -> str:
    return info.get("tipo") or ("doc" if rel.lower().endswith(".md") else "critico")  # manifestos da v0.2.0 não têm 'tipo'


# 'baixavel' (variante leve, REX-NATIVE-14): ferramenta baixada na etapa "baixar", que roda antes da conferência; depois é crítica.
_CRITICOS = ("critico", "baixavel")


def _cache_integridade() -> Path:
    man = ambiente.manifesto()
    return ambiente.DATA_DIR / f"integridade-{man.get('commit', 'x')[:12]}-{man.get('gerado', '').replace(':', '')}.json"


def conferir_integridade(progresso=None) -> dict:
    """Confere a distribuição contra o runtime\\manifesto.json.
    Críticos (ferramentas, fontes, bibliotecas, scripts, launcher): existência, tamanho e SHA-256. O SHA-256 de um arquivo já
    conferido não é recalculado enquanto o tamanho e a data de modificação forem os mesmos (cache em DATA_DIR).
    Documentação (.md): só gera aviso."""
    man = ambiente.manifesto()
    arquivos = man.get("arquivos", {})
    cache_arq = _cache_integridade()
    try:
        cache = json.loads(cache_arq.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        cache = {}
    faltando, alterados, avisos, calculados, novos = [], [], [], 0, {}
    total = sum(i["tam"] for i in arquivos.values()) or 1
    feito = 0
    for rel, info in arquivos.items():
        p = ambiente.DIST_DIR / rel
        critico = _tipo(rel, info) in _CRITICOS
        feito += info["tam"]
        if not p.is_file():
            (faltando if critico else avisos).append(rel)
            continue
        st = p.stat()
        if st.st_size != info["tam"]:
            (alterados if critico else avisos).append(rel)
            continue
        if not critico:
            continue
        marca = [st.st_size, st.st_mtime_ns]
        if cache.get(rel) != marca:
            calculados += 1
            h = hashlib.sha256()
            with p.open("rb") as f:
                while bloco := f.read(4 * 2**20):
                    h.update(bloco)
            if h.hexdigest() != info["sha256"]:
                alterados.append(rel)
                continue
        novos[rel] = marca
        if progresso and calculados % 200 == 0:
            progresso(feito / total)
    try:
        ambiente.DATA_DIR.mkdir(parents=True, exist_ok=True)
        cache_arq.write_text(json.dumps(novos), encoding="utf-8")
    except OSError:
        pass  # sem cache, a próxima conferência só demora mais
    return {"faltando": faltando, "alterados": alterados, "avisos": avisos, "hash_calculados": calculados,
            "criticos": sum(1 for r, i in arquivos.items() if _tipo(r, i) in _CRITICOS)}


def verificar_instalacao(d: Path) -> dict:
    """Confere os arquivos que o jogo precisa e se o executável abre (todas as DLLs encontradas)."""
    b = d / "build"
    problemas = []
    for rel in ("native/ps2run.exe", "native/SDL2.dll", "runner.json", "game/disc/SLES_517.59"):
        if not (b / rel).is_file():
            problemas.append(f"falta {rel}")
    elf_sha = None
    if not problemas:
        elf_sha = hashlib.sha256((b / "game" / "disc" / "SLES_517.59").read_bytes()).hexdigest()
        anterior = ler_estado(d).get("elf_sha256")
        if anterior and anterior != elf_sha:
            problemas.append("o executável do jogo extraído foi alterado")
        try:
            r = subprocess.run([str(b / "native" / "ps2run.exe"), "--help"], stdin=subprocess.DEVNULL,
                               capture_output=True, timeout=30,
                               creationflags=subprocess.CREATE_NO_WINDOW)
            if r.returncode in (0xC0000135, -1073741515, 0xC000007B, -1073741701):
                problemas.append("o executável não abre: DLL ausente ou incompatível")
            elif b"usage: ps2run" not in r.stderr + r.stdout:
                problemas.append(f"o executável respondeu de forma inesperada (código {r.returncode})")
        except (OSError, subprocess.TimeoutExpired) as e:
            problemas.append(f"o executável não respondeu: {e}")
    return {"ok": not problemas, "problemas": problemas, "elf_sha256": elf_sha}


def validar_destino(texto: str) -> Path:
    if ambiente.PORTATIL:  # instalação portátil: a pasta é sempre jogo\ ao lado do exe; o texto é ignorado
        d = ambiente.INSTALACAO_DIR
        if d.is_file():
            raise ValueError(idioma.t("inst.arquivo_no_lugar", pasta=d))
        if not ambiente.gravavel(d):
            raise ValueError(idioma.t("inst.sem_gravacao"))
        return d
    if not texto or not texto.strip():
        raise ValueError(idioma.t("inst.escolha_pasta"))
    d = Path(texto.strip().strip('"'))
    if not d.is_absolute():
        raise ValueError(idioma.t("inst.caminho_completo"))
    if d.parent == d:
        raise ValueError(idioma.t("inst.raiz_disco"))
    if ambiente.DIST_DIR and (d == ambiente.DIST_DIR or ambiente.DIST_DIR in d.parents):
        raise ValueError(idioma.t("inst.fora_launcher"))
    if d.is_file():
        raise ValueError(idioma.t("inst.caminho_arquivo"))
    if d.is_dir() and any(d.iterdir()) and not (d / ESTADO_ARQ).is_file():
        raise ValueError(idioma.t("inst.pasta_ocupada"))
    return d


def iniciar(modo: str, texto_destino: str) -> dict:
    global _trabalho
    from . import execucao  # evita import circular
    if modo not in ("instalar", "retomar", "reparar", "reinstalar"):
        raise ValueError(idioma.t("inst.op_desconhecida"))
    with _lock:
        if _trabalho and _trabalho.thread.is_alive():
            raise RuntimeError(idioma.t("inst.ja_andamento"))
        if execucao.jogo_aberto():
            raise RuntimeError(idioma.t("inst.feche_jogo"))
        d = validar_destino(texto_destino)
        preferencias.atualizar(destino=str(d))
        _trabalho = Trabalho(d, modo)
        _trabalho.thread.start()
    return estado()


def cancelar() -> dict:
    t = _trabalho
    if t and t.thread.is_alive():
        t.cancelar = True
        if t.proc:
            _matar_arvore(t.proc.pid)
        t.thread.join(timeout=30)
    return estado()


def em_andamento() -> bool:
    return bool(_trabalho and _trabalho.thread.is_alive())


_gravavel = {"t": 0.0, "ok": True}


def _gravavel_cache() -> bool:
    """Permissão de escrita da pasta portátil, conferida no máximo a cada 10 s (o estado é pedido a cada 1,5 s)."""
    if time.time() - _gravavel["t"] > 10:
        _gravavel.update(t=time.time(), ok=ambiente.gravavel(ambiente.DIST_DIR / "dados"))
    return _gravavel["ok"]


def estado() -> dict:
    """Situação da instalação da pasta escolhida, para a interface."""
    d = preferencias.destino()
    rec = ambiente.recursos()
    base = {"disponivel": rec is not None, "destino": str(d) if d else "", "destino_padrao": ambiente.destino_padrao(),
            "portatil": ambiente.PORTATIL, "gravavel": _gravavel_cache() if ambiente.PORTATIL else True,
            "etapas": [{"id": e, "rotulo": _rotulo(e)} for e, _, _ in ETAPAS
                                                         if e != "baixar" or ambiente.manifesto().get("ferramentas") == "baixar"], "necessario_mb": ESPACO_NECESSARIO // 2**20}
    try:  # MB que a instalação ainda vai baixar (0 na distribuição completa)
        base["download_mb"] = -(-baixar.faltam_bytes() // 2**20)
    except (OSError, ValueError):
        base["download_mb"] = 0
    if d:
        try:
            base["livre_mb"] = shutil.disk_usage(_ancestral_existente(d)).free // 2**20
        except OSError:
            base["livre_mb"] = None
    t = _trabalho
    if t and t.thread.is_alive() and d and t.destino == d:
        pesos = {e: p for e, _, p in ETAPAS}
        if t.peso_dependencias:
            pesos["dependencias"] = t.peso_dependencias
        pesos["baixar"] = t.peso_baixar
        ordem = [x for x, _, _ in ETAPAS]
        etapa, fracao = t.posicao  # uma leitura só: etapa e fração da mesma atualização
        antes = sum(pesos[e] for e in ordem[: ordem.index(etapa)])
        total = sum(pesos.values())
        return {**base, "situacao": "em_andamento", "modo": t.modo, "etapa": etapa, "rotulo": _rotulo(etapa),
                "progresso": round((antes + pesos[etapa] * min(fracao, 1.0)) / total, 4),
                "fracao_etapa": round(fracao, 4), "ultima_linha": t.ultima_linha, "log": str(t.log or ""),
                "decorrido_s": round(time.time() - t.inicio)}
    est = ler_estado(d) if d else {}
    situacao = est.get("estado") or ("nao_instalado" if not d or not (d / "build").exists() else "desconhecida")
    if situacao == "em_andamento":
        situacao = "interrompida"  # o launcher foi fechado no meio
        est.setdefault("erro", idioma.t("inst.interrompida_fechado"))
    log = est.get("log", "")
    if log and d and not Path(log).is_file() and (d / "logs" / Path(log).name).is_file():
        log = str(d / "logs" / Path(log).name)  # instalação movida: o log está na pasta logs\ atual
    return {**base, "situacao": situacao, "etapa": est.get("etapa"), "rotulo": _rotulo(est.get("etapa") or ""),
            "erro": est.get("erro"), "aviso": est.get("aviso"), "log": log, "fim": est.get("fim"),
            "duracao_s": est.get("duracao_s"), "base": est.get("base"), "commit": est.get("commit"),
            "launcher": est.get("launcher"), "pode_retomar": situacao in ("interrompida", "falhou"),
            "desatualizada": situacao == "instalada" and desatualizada_em(est)}
