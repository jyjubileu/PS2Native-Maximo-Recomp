// Maximo ReX Launcher — interface. Toda ação real passa pelo backend local (/api/*).
"use strict";

const TOKEN = new URLSearchParams(location.search).get("t") || "";
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
let E = null;            // último estado recebido do backend
let timerEstado = null;

// ---------- escala do canvas 1670×894 ----------
function ajustarEscala() {
  const s = Math.min(innerWidth / 1670, innerHeight / 894);
  const tela = $("#tela");
  tela.style.transform = `translate(${(innerWidth - 1670 * s) / 2}px, ${(innerHeight - 894 * s) / 2}px) scale(${s})`;
}
addEventListener("resize", ajustarEscala);
ajustarEscala();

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

function renderInstalacao() {
  const ins = E.instalacao, b = ins.build, iso = ins.iso, jogo = E.jogo;
  // cartão da versão
  $("#cv-titulo").textContent = b.base ? `Maximo ReX · ${b.base.replace("maximo-rex-", "").replace("base-", "Base ")}` : "Maximo ReX";
  $("#cv-desc").textContent = b.presente ? `Build ${b.nome}${b.commit ? " · " + b.commit : ""}${b.data ? " · " + b.data : ""}`
                                         : "Nenhuma build encontrada.";
  // jogar
  $("#j-build").innerHTML = b.presente ? `<span style="color:#8fe3a5">✔</span> ${esc(b.nome)}${b.base ? ` (${esc(b.base)} · ${esc(b.commit)})` : ""}`
                                       : `<span style="color:#ff8b97">✖ não encontrada</span>`;
  $("#j-build-dir").textContent = b.dir || "—";
  const campo = $("#j-iso");
  if (document.activeElement !== campo) campo.value = iso.caminho || iso.sugerida || "";
  const [cls, txt] = TXT_ISO[iso.estado] || ["", ""];
  const el = $("#j-iso-estado");
  el.className = "iso-estado " + cls;
  el.textContent = (iso.estado === "verificada" ? "✔ " : iso.estado === "invalida" ? "✖ " : "") + (txt || iso.motivo || "") +
    (!iso.caminho && iso.sugerida ? " Sugestão: a ISO usada pela build de desenvolvimento (clique em Verificar)." : "");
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
  else if (ins.pronto) { est.className = "estado-jogar ok"; est.textContent = `Pronto · build ${b.nome} · ISO conferida`; }
  else { est.className = "estado-jogar alerta"; est.textContent = "Preparação pendente: " + ins.pendencias[0]; }

  // saves
  const s = E.saves;
  $("#h-saves").textContent = s.pasta; $("#h-saves").title = s.pasta;
  $("#j-cartao").textContent = s.cartao;
  $("#j-cartao-info").textContent = s.cartao_existe ? `${(s.tamanho / 1048576).toFixed(1)} MB · modificado em ${s.modificado}`
                                                    : "Ainda não criado (o jogo cria na primeira execução).";
  $("#rodape-versao").textContent = `Launcher v${E.launcher.versao} (${E.launcher.canal})` + (b.base ? ` · ${b.base}` : "");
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
  const ocupado = E && (E.instalacao.iso.estado === "verificando" || E.jogo.rodando);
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
  <p>Build de referência <b>rex-i3</b>, tag <b>maximo-rex-base-3</b> (commit 0ce1d87), aprovada em 25/11/2026.</p>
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
