// Maximo ReX Launcher — interface. Toda ação real passa pelo backend local (/api/*).
"use strict";

const TOKEN = new URLSearchParams(location.search).get("t") || "";
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
let E = null;            // último estado recebido do backend
let timerEstado = null;

// ---------- janela própria (MaximoReX-Launcher.exe, WebView2) ----------
const HOST = window.chrome && window.chrome.webview ? window.chrome.webview : null;
if (HOST) {
  document.body.classList.add("nativo");
  $("#barra-titulo").hidden = false;
  $("#jan-minimizar").onclick = () => HOST.postMessage("minimizar");
  $("#jan-maximizar").onclick = () => HOST.postMessage("maximizar");
  $("#jan-fechar").onclick = () => pedirFechar();
  HOST.addEventListener("message", (e) => {
    const m = String(e.data);
    if (m === "pedido-fechar") pedirFechar();
    else if (m === "janela:maximizada" || m === "janela:normal") {
      document.body.classList.toggle("maximizada", m === "janela:maximizada");
      $("#jan-maximizar").setAttribute("aria-label", m === "janela:maximizada" ? "Restaurar" : "Maximizar");
    }
  });
}

// Fechar a janela: com instalação em andamento, pergunta e cancela de forma limpa (pode ser retomada). O jogo continua.
async function pedirFechar() {
  HOST.postMessage("fechar-aguardando");  // o host desliga o temporizador de 8 s: a interface está respondendo
  if (dialogo) {
    if ($("#dialogo").dataset.chave === "fechar") return;  // novo clique no X: a resposta do diálogo aberto decide
    dialogo.fim(false);  // outra confirmação aberta (ex.: reinstalar) vale como "não" e o fechamento segue
  }
  const inst = E && E.instalacao && E.instalacao.instalacao;
  if (inst && inst.situacao === "em_andamento") {
    if (!(await confirmar("fechar", { perigo: true }))) {
      HOST.postMessage("fechar-cancelado");
      return;
    }
    try { await api("/api/instalacao/cancelar", {}); } catch { /* o backend cancela de novo ao sair */ }
  }
  HOST.postMessage("fechar");
}

// ---------- escala do canvas 1670×894 (na janela própria, 1670×942 com a barra de título do kit) ----------
function ajustarEscala() {
  const alturaBase = HOST ? 942 : 894;
  const s = Math.min(innerWidth / 1670, innerHeight / alturaBase);
  document.documentElement.style.setProperty("--s", s);
  const barra = HOST ? 48 * s : 0;
  const tela = $("#tela");
  tela.style.transform = `translate(${(innerWidth - 1670 * s) / 2}px, ${barra + (innerHeight - alturaBase * s) / 2}px) scale(${s})`;
}
addEventListener("resize", ajustarEscala);
ajustarEscala();
if (HOST) HOST.postMessage("pronto");

// ---------- API ----------
async function api(rota, corpo) {
  const op = { headers: { "X-Rex-Token": TOKEN } };
  if (corpo !== undefined) {
    op.method = "POST";
    op.headers["Content-Type"] = "application/json";
    op.body = JSON.stringify(corpo);
  }
  let r;
  try { r = await fetch(rota, op); }
  catch { throw new Error("O launcher parou de responder. Feche esta janela e abra de novo."); }
  const dados = await r.json().catch(() => ({}));
  if (!r.ok) throw new Error(dados.erro || `Falha (${r.status})`);
  return dados;
}

function aviso(msg) {
  const a = $("#aviso");
  a.textContent = msg;
  a.hidden = false;
  clearTimeout(aviso.t);
  aviso.t = setTimeout(() => (a.hidden = true), 6000);
}

function modal(titulo, html) {
  $("#modal-titulo").textContent = titulo;
  $("#modal-corpo").innerHTML = html;
  $("#modal").hidden = false;
  $("#modal-fechar").focus();
}
$("#modal-fechar").onclick = () => ($("#modal").hidden = true);
$("#modal").onclick = (e) => { if (e.target.id === "modal") $("#modal").hidden = true; };
addEventListener("keydown", (e) => { if (e.key === "Escape") $("#modal").hidden = true; });

// ---------- diálogo de confirmação do Maximo ReX (substitui confirm(), que mostrava "127.0.0.1:porta diz") ----------
// Textos por chave, para futuros idiomas: <chave>.titulo, .texto, .sim, .nao.
const TEXTOS = {
  "fechar.titulo": "Fechar o launcher?",
  "fechar.texto": "Uma instalação está em andamento. Fechar agora interrompe a instalação; ela poderá ser retomada depois.",
  "fechar.sim": "Fechar mesmo assim",
  "fechar.nao": "Continuar instalando",
  "reinstalar.titulo": "Reinstalar o jogo?",
  "reinstalar.texto": "Reinstalar recompila o jogo do zero. A pasta saves (Memory Card e configurações) é preservada, e a " +
                      "instalação atual só é substituída quando a nova terminar.",
  "reinstalar.sim": "Reinstalar",
  "reinstalar.nao": "Voltar",
  "cancelar.titulo": "Cancelar a instalação?",
  "cancelar.texto": "A instalação é interrompida e poderá ser retomada depois.",
  "cancelar.sim": "Cancelar instalação",
  "cancelar.nao": "Continuar instalando",
};
const t = (chave) => TEXTOS[chave] ?? chave;

// confirmar(chave) -> Promise<boolean>. Um diálogo por vez: um segundo pedido enquanto ele está aberto recebe a mesma resposta.
// O foco começa na opção que não muda nada; Esc e o fundo não fecham por engano (Esc equivale a "não").
let dialogo = null;
function confirmar(chave, { perigo = false } = {}) {
  if (dialogo) return dialogo.promessa;
  const caixa = $("#dialogo"), anterior = document.activeElement;
  $("#dialogo-titulo").textContent = t(chave + ".titulo");
  $("#dialogo-texto").textContent = t(chave + ".texto");
  $("#dialogo-sim").textContent = t(chave + ".sim");
  $("#dialogo-nao").textContent = t(chave + ".nao");
  caixa.querySelector(".dialogo").classList.toggle("perigo", perigo);
  caixa.dataset.chave = chave;
  $("#tela").inert = true;
  caixa.hidden = false;
  let resolver;
  const promessa = new Promise((r) => (resolver = r));
  dialogo = {
    promessa,
    fim(resposta) {
      caixa.hidden = true;
      delete caixa.dataset.chave;
      $("#tela").inert = false;
      dialogo = null;
      if (anterior && document.contains(anterior)) anterior.focus();
      resolver(resposta);
    },
  };
  $("#dialogo-nao").focus();
  return promessa;
}
$("#dialogo-sim").onclick = () => dialogo?.fim(true);
$("#dialogo-nao").onclick = () => dialogo?.fim(false);
$("#dialogo").addEventListener("keydown", (e) => {
  if (e.key === "Escape") { e.preventDefault(); e.stopPropagation(); dialogo?.fim(false); return; }
  if (e.key === "Tab") {  // o foco fica entre os dois botões
    e.preventDefault();
    ($(document.activeElement === $("#dialogo-sim") ? "#dialogo-nao" : "#dialogo-sim")).focus();
  }
});

const esc = (s) => String(s ?? "").replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);

// ---------- navegação ----------
function irPara(pagina) {
  $$(".aba").forEach((b) => (b.dataset.pagina === pagina ? b.setAttribute("aria-current", "page") : b.removeAttribute("aria-current")));
  $$(".pagina").forEach((p) => p.classList.toggle("ativa", p.id === "pg-" + pagina));
  $("#tela").className = "pagina-" + pagina;
}
$$(".aba").forEach((b) => (b.onclick = () => irPara(b.dataset.pagina)));
// setas esquerda/direita entre as abas
$(".nav").addEventListener("keydown", (e) => {
  if (e.key !== "ArrowRight" && e.key !== "ArrowLeft") return;
  const abas = $$(".aba"), i = abas.indexOf(document.activeElement);
  if (i < 0) return;
  const n = abas[(i + (e.key === "ArrowRight" ? 1 : abas.length - 1)) % abas.length];
  n.focus(); n.click();
});

// ---------- textos ----------
const ROTULOS = {
  aspect: ["Proporção", { "16:9": "16:9 (widescreen)", "4:3": "4:3 (original)" }],
  fullscreen: ["Tela cheia"],
  sync: ["Sincronização vertical", { auto: "Automática", fifo: "Ligada (FIFO)", immediate: "Desligada" }],
  language: ["Idioma do jogo", { english: "English", french: "Français", spanish: "Español", german: "Deutsch", italian: "Italiano" }],
  renderer: ["Renderizador", { auto: "Automático", dx12: "DirectX 12", vulkan: "Vulkan", cpu: "CPU (software)" }],
  anti_aliasing: ["Anti-serrilhado", { off: "Desligado", fxaa: "FXAA", smaa: "SMAA 1x" }],
  cas: ["Nitidez FidelityFX CAS"],
  sharp_reduction: ["Nitidez na redução"],
  fps: ["Contador de FPS"],
  scale: ["Escala interna"], cas_strength: ["Força do CAS (%)"], look: ["Aparência (look)"],
  sharp_2d: ["Nitidez 2D"], area_reduction: ["Redução por área"],
};
const PAD = { cross: "✕ Cross", circle: "○ Circle", square: "□ Square", triangle: "△ Triangle", l1: "L1", r1: "R1", l2: "L2", r2: "R2",
  l3: "L3", r3: "R3", start: "Start", select: "Select", up: "Direcional ↑", down: "Direcional ↓", left: "Direcional ←", right: "Direcional →" };
const PAD_AJUSTES = { deadzone: "Zona morta", sensitivity: "Sensibilidade", rumble: "Vibração", weapon_switch: "Troca de arma",
  left_reference_gain: "Ganho do analógico esq.", invert_lx: "Inverter LX", invert_ly: "Inverter LY", invert_rx: "Inverter RX", invert_ry: "Inverter RY" };

function futuroHtml(titulo, motivo) {
  return `<strong>${esc(titulo)}<span class="selo">EM DESENVOLVIMENTO</span></strong>${esc(motivo)}`;
}

// ---------- configuração do jogo ----------
function controleOpcao(chave, valor, esq, editavel) {
  const [rot, nomes = {}] = ROTULOS[chave] || [chave];
  if (esq.tipo === "flag") {
    const on = valor === "on";
    return `<div class="linha"><span id="lb-g-${chave}">${esc(rot)}</span><button class="chave" role="switch" aria-labelledby="lb-g-${chave}"
      aria-checked="${on}" data-chave="${chave}" data-on="on" data-off="off" ${editavel ? "" : "disabled"}></button></div>`;
  }
  const ops = esq.valores.map((v) => `<option value="${esc(v)}" ${v === valor ? "selected" : ""}>${esc(nomes[v] || v)}</option>`).join("");
  return `<div class="linha"><label for="g-${chave}">${esc(rot)}</label><select id="g-${chave}" data-chave="${chave}">${ops}</select></div>`;
}

async function gravarConfig(chave, valor) {
  try {
    const cfg = await api("/api/config", { chave, valor });
    E.config = cfg;
    renderConfig();
  } catch (e) {
    aviso(e.message);
    renderConfig(); // volta ao valor real do arquivo
  }
}

document.addEventListener("change", (e) => {
  const el = e.target.closest("select[data-chave]");
  if (el) gravarConfig(el.dataset.chave, el.value);
});
document.addEventListener("click", (e) => {
  const el = e.target.closest("button.chave[data-chave]");
  if (!el || el.disabled) return;
  const on = el.getAttribute("aria-checked") === "true";
  gravarConfig(el.dataset.chave, on ? el.dataset.off : el.dataset.on);
});

function renderConfig() {
  const c = E.config, v = c.valores, esq = c.esquema, bloqueado = E.jogo.rodando;
  // painel da página inicial
  $$("#pg-inicio [data-chave]").forEach((el) => {
    const k = el.dataset.chave, val = v[k];
    if (el.tagName === "SELECT") el.value = val ?? (k === "language" ? "english" : el.options[0].value);
    else el.setAttribute("aria-checked", String(k === "sync" ? val !== "immediate" : val === el.dataset.on));
    el.disabled = bloqueado;
    el.title = bloqueado ? "Feche o jogo para mudar" : k === "sync" && val === "auto" ? "Atual: automática" : "";
  });
  // página Gráficos
  const graf = ["aspect", "fullscreen", "sync", "renderer", "anti_aliasing", "cas", "sharp_reduction", "fps"];
  $("#g-editaveis").innerHTML = graf.map((k) => controleOpcao(k, v[k], esq[k], true)).join("");
  $("#g-leitura").innerHTML = Object.keys(esq).filter((k) => !esq[k].editavel)
    .map((k) => `<div class="linha"><span>${esc(ROTULOS[k]?.[0] || k)}</span><span class="valor">${esc(v[k] ?? "—")}</span></div>`).join("");
  $$("#g-editaveis [data-chave]").forEach((el) => (el.disabled = bloqueado));
  $("#g-ini").textContent = c.arquivo;
  // página Controles
  const p = c.controle;
  $("#c-botoes tbody").innerHTML = Object.keys(PAD).map((k) => `<tr><td>${esc(PAD[k])}</td><td>${esc(p[k] ?? "—")}</td></tr>`).join("");
  $("#c-ajustes").innerHTML = Object.keys(PAD_AJUSTES).map((k) => `<dt>${esc(PAD_AJUSTES[k])}</dt><dd>${esc(p[k] ?? "—")}</dd>`).join("");
}

// ---------- instalação / execução ----------
const TXT_ISO = {
  ausente: ["", "Nenhuma ISO selecionada."],
  invalida: ["erro", null], nao_verificada: ["alerta", null], verificando: ["", "Conferindo SHA-256…"],
  verificada: ["ok", null], versao_diferente: ["alerta", null],
};

const SITUACAO = {
  nao_instalado: ["", "Ainda não instalado."],
  em_andamento: ["", "Instalando…"],
  instalada: ["ok", "✔ Instalado"],
  interrompida: ["alerta", "Instalação interrompida."],
  falhou: ["erro", "A instalação falhou."],
  desconhecida: ["alerta", "A pasta tem uma build sem registro do launcher: use Reinstalar."],
};
const nomeBase = (b) => (b ? `Maximo ReX · ${b.replace("maximo-rex-", "").replace("base-", "Base ")}` : "Maximo ReX");
const dataBR = (s) => (s ? s.slice(0, 10).split("-").reverse().join("/") : "");

function renderInstalador(inst) {
  // cartão da versão (Início)
  const ok = inst.situacao === "instalada";
  $("#cv-titulo").textContent = ok ? nomeBase(inst.base) : "Maximo ReX";
  $("#cv-desc").textContent = ok ? `Instalado em ${dataBR(inst.fim)}${inst.commit ? " · " + inst.commit.slice(0, 7) : ""}`
                                 : (SITUACAO[inst.situacao] || ["", ""])[1];
  // pasta e espaço
  const campo = $("#j-destino");
  if (document.activeElement !== campo && !campo.dataset.editado) campo.value = inst.destino || inst.destino_padrao || "";
  $("#j-espaco").textContent = inst.livre_mb != null
    ? `Espaço livre: ${(inst.livre_mb / 1024).toFixed(1)} GB · necessário: ${inst.necessario_mb} MB (o jogo instalado ocupa ~130 MB)` : "";
  // situação
  const [cls, txt] = SITUACAO[inst.situacao] || ["", inst.situacao];
  let msg = txt;
  if (ok) msg += ` · ${nomeBase(inst.base)} · ${dataBR(inst.fim)}`;
  if (["interrompida", "falhou"].includes(inst.situacao) && inst.rotulo) msg += ` Etapa: ${inst.rotulo}.`;
  if (inst.erro && !ok) msg += " " + inst.erro;
  if (inst.aviso) msg += " " + inst.aviso;
  if (!inst.disponivel) msg = "Instalação disponível só na distribuição do launcher (MaximoReX-Launcher.exe da pasta do programa).";
  const el = $("#j-inst-estado");
  el.className = "iso-estado " + cls;
  el.textContent = msg;
  // progresso real
  const andando = inst.situacao === "em_andamento";
  $("#j-inst-progresso").hidden = !andando;
  if (andando) {
    const f = inst.fracao_etapa;
    $("#j-inst-etapa").textContent = inst.rotulo + (f > 0 && f < 1 ? ` (${Math.round(f * 100)}%)` : "");
    $("#j-inst-pct").textContent = `${Math.round(inst.progresso * 100)}% · ${inst.decorrido_s} s`;
    $("#j-inst-barra").style.width = (inst.progresso * 100).toFixed(1) + "%";
    $("#j-inst-linha").textContent = inst.ultima_linha || "";
  }
  $("#j-inst-log").textContent = inst.log ? `Log completo: ${inst.log}` : "";
  // botões conforme a situação
  const mostra = { instalar: ["nao_instalado"], retomar: ["interrompida", "falhou"],
                   reparar: ["instalada", "interrompida", "falhou"], reinstalar: ["instalada", "desconhecida", "falhou", "interrompida"] };
  for (const [modo, sits] of Object.entries(mostra)) {
    const b = $(`#btn-${modo}`);
    b.hidden = !sits.includes(inst.situacao);
    b.disabled = !inst.disponivel || E.jogo.rodando;
  }
  $("#btn-cancelar").hidden = !andando;
  campo.disabled = $("#btn-pasta").disabled = andando;
}

function renderInstalacao() {
  const ins = E.instalacao, iso = ins.iso, jogo = E.jogo, inst = ins.instalacao;
  renderInstalador(inst);
  const campoIso = $("#j-iso");
  if (document.activeElement !== campoIso) campoIso.value = iso.caminho || "";
  const [cls, txt] = TXT_ISO[iso.estado] || ["", ""];
  const el = $("#j-iso-estado");
  el.className = "iso-estado " + cls;
  el.textContent = (iso.estado === "verificada" ? "✔ " : iso.estado === "invalida" ? "✖ " : "") + (txt || iso.motivo || "");
  const barra = $("#j-iso-barra");
  barra.hidden = iso.estado !== "verificando";
  barra.firstElementChild.style.width = ((iso.progresso || 0) * 100).toFixed(1) + "%";
  $("#btn-verificar").disabled = iso.estado === "verificando";

  $("#j-pendencias").innerHTML = ins.pendencias.map((p) => `<div>${esc(p)}</div>`).join("");
  $("#j-log").textContent = jogo.log ? `Log da última execução: ${jogo.log}` +
    (jogo.codigo_saida != null ? ` (saiu com código ${jogo.codigo_saida})` : "") : "";

  // botão principal e estado
  const est = $("#estado-jogar");
  for (const btn of [$("#btn-jogar"), $("#btn-jogar-2")]) {
    btn.setAttribute("aria-disabled", String(!ins.pronto || jogo.rodando));
  }
  if (jogo.rodando) { est.className = "estado-jogar ok"; est.textContent = "Jogo em execução."; }
  else if (ins.pronto) { est.className = "estado-jogar ok"; est.textContent = `Pronto · ${nomeBase(inst.base)} · ISO conferida`; }
  else { est.className = "estado-jogar alerta"; est.textContent = "Preparação pendente: " + ins.pendencias[0]; }

  // saves
  const s = E.saves;
  $("#h-saves").textContent = s.pasta || "(instale o jogo primeiro)"; $("#h-saves").title = s.pasta;
  $("#j-cartao").textContent = s.cartao || "—";
  $("#j-cartao-info").textContent = s.cartao_existe ? `${(s.tamanho / 1048576).toFixed(1)} MB · modificado em ${s.modificado}`
                                                    : "Ainda não criado (o jogo cria na primeira execução).";
  $("#rodape-versao").textContent = `Launcher v${E.launcher.versao} (${E.launcher.canal})` + (inst.base ? ` · ${inst.base}` : "");
}

function renderFuturos() {
  $$("[data-futuro]").forEach((el) => {
    const f = E.futuros[el.dataset.futuro];
    if (f) el.innerHTML = futuroHtml(f.titulo, f.motivo);
  });
  $$("[data-futuro-txt]").forEach((el) => { const [t, m] = el.dataset.futuroTxt.split("|"); el.innerHTML = futuroHtml(t, m); });
}

function render() { renderInstalacao(); renderConfig(); }

async function atualizar() {
  clearTimeout(timerEstado);
  try {
    E = await api("/api/estado");
    render();
  } catch (e) { aviso(e.message); }
  // mais frequente só enquanto algo está acontecendo; senão, só o sinal de vida
  const ocupado = E && (E.instalacao.iso.estado === "verificando" || E.jogo.rodando ||
                        E.instalacao.instalacao.situacao === "em_andamento");
  timerEstado = setTimeout(atualizar, ocupado ? 1500 : 15000);
}

async function jogar() {
  if (!E) return;
  if (E.jogo.rodando) return aviso("O jogo já está aberto.");
  if (!E.instalacao.pronto) { irPara("jogar"); return aviso(E.instalacao.pendencias.join(" ")); }
  try {
    const r = await api("/api/jogo/iniciar", {});
    aviso(`Jogo iniciado (PID ${r.pid}).`);
  } catch (e) { aviso(e.message); }
  atualizar();
}
$("#btn-jogar").onclick = jogar;
$("#btn-jogar-2").onclick = jogar;

$("#btn-procurar").onclick = async () => {
  try {
    const { caminho } = await api("/api/iso/escolher", {});
    if (caminho) { $("#j-iso").value = caminho; await verificar(); }
  } catch (e) { aviso(e.message); }
};
async function verificar() {
  const caminho = $("#j-iso").value.trim();
  if (!caminho) return aviso("Selecione a ISO primeiro.");
  try { await api("/api/iso/verificar", { caminho }); } catch (e) { aviso(e.message); }
  atualizar();
}
$("#btn-verificar").onclick = verificar;

// ---------- instalação ----------
$("#j-destino").addEventListener("input", (e) => (e.target.dataset.editado = "1"));
$("#btn-pasta").onclick = async () => {
  try {
    const { caminho } = await api("/api/pasta/escolher", {});
    if (caminho) { const c = $("#j-destino"); c.value = caminho; c.dataset.editado = "1"; }
  } catch (e) { aviso(e.message); }
};
const CONFIRMA = { reinstalar: "reinstalar" };  // modo -> chave do diálogo de confirmação
$$(".botoes-inst [data-modo]").forEach((b) => (b.onclick = async () => {
  const modo = b.dataset.modo;
  if (CONFIRMA[modo] && !(await confirmar(CONFIRMA[modo]))) return;
  try {
    await api("/api/instalacao/iniciar", { modo, destino: $("#j-destino").value });
    delete $("#j-destino").dataset.editado;
  } catch (e) { aviso(e.message); }
  atualizar();
}));
$("#btn-cancelar").onclick = async () => {
  if (!(await confirmar("cancelar", { perigo: true }))) return;
  if (E?.instalacao?.instalacao?.situacao !== "em_andamento") return atualizar();  // terminou enquanto o jogador decidia
  try { await api("/api/instalacao/cancelar", {}); } catch (e) { aviso(e.message); }
  atualizar();
};
$("#j-iso").addEventListener("keydown", (e) => { if (e.key === "Enter") verificar(); });

const abrirSaves = () => api("/api/saves/abrir", {}).catch((e) => aviso(e.message));
$("#btn-abrir-saves").onclick = abrirSaves;
$("#btn-abrir-saves-2").onclick = abrirSaves;
$("#btn-leiame").onclick = () => api("/api/leiame/abrir", {}).catch((e) => aviso(e.message));
$$(".indisponivel").forEach((b) => (b.onclick = () => {
  const f = E?.futuros[b.dataset.motivo];
  modal(b.textContent.trim(), `<p><span class="selo">EM DESENVOLVIMENTO</span></p><p>${esc(f ? f.motivo : "Indisponível.")}</p>`);
}));
$("#btn-notas").onclick = () => modal("Notas da versão — Base 3", `
  <p>Fonte da tag <b>maximo-rex-base-3</b> (commit 0ce1d87, aprovada em 25/11/2026), compilada nesta máquina a partir da sua ISO.</p>
  <ul>
    <li>Boot Moderno: sem telas de idioma e de 50/60 Hz; 60 Hz / 60 FPS.</li>
    <li>Widescreen 16:9 em tempo de execução (F1 → Gráficos → Proporção), com a HUD ancorada nas bordas.</li>
    <li>Anel da habilidade carregada.</li>
    <li>Nitidez na redução (Etapa 11B), ligada por padrão.</li>
    <li>Menu F1 com tema medieval; FXAA, SMAA 1x e FidelityFX CAS.</li>
  </ul>
  <p>Atualizações automáticas ainda não existem no launcher.</p>`);

irPara(["jogar", "graficos", "controles", "mods"].includes(location.hash.slice(1)) ? location.hash.slice(1) : "inicio");
api("/api/estado").then((e) => { E = e; renderFuturos(); render(); atualizar(); }).catch((e) => aviso(e.message));
