// Maximo ReX Launcher — protótipo ReX Native (REX-NATIVE-01, Etapa A): C++17 + SDL3 + RmlUi 6.3 (renderer OpenGL 3.3) + FreeType.
// Só a parte gráfica: a tela principal do launcher v0.3.2 em RML/RCSS (ui-rml\, lido na abertura; F5 recarrega). Sem backend.
//
// Opções (para medir e conferir):
//   --tamanho LxA      tamanho inicial da janela em pixels (padrão: 1670x942, reduzido para caber na tela)
//   --captura arq.png  depois de N quadros (--quadros, padrão 30) grava o quadro renderizado em PNG e sai
//   --pagina id        abre com a aba indicada (inicio, jogar, graficos, controles, mods)
//   --hover id         simula o mouse sobre o elemento (para capturar o estado de hover)
//   --abrir id         abre o seletor (select) indicado (para capturar a lista aberta)
//   --python exe, --launcher pasta   backend (padrão: ferramentas\python e launcher\ ao lado do exe, como na distribuição)
//   --sem-backend      só a parte gráfica (como o protótipo 02)
//   --clicar id        teste: clica no elemento quando o 1º estado chega (diálogos, modal)
// A linha "[native] primeira imagem em N ms" vai para o stdout (tempo de abertura).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "RmlUi_Include_GL3.h"
#include "RmlUi_Platform_SDL.h"
#include "RmlUi_Renderer_GL3.h"
#include "backend.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

constexpr float kLargura = 1670.f, kAltura = 942.f, kBarra = 48.f;  // canvas do kit (layout.json), barra de título incluída
const auto kInicio = std::chrono::steady_clock::now();

// PNG pelo SDL 3.4 (SDL_LoadPNG); o RmlUi 6 espera RGBA com alfa pré-multiplicado.
class Renderer final : public RenderInterface_GL3 {
public:
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dim, const Rml::String& fonte) override {
        SDL_Surface* bruta = SDL_LoadPNG(fonte.c_str());
        if (!bruta) {
            Rml::Log::Message(Rml::Log::LT_WARNING, "imagem não carregada: %s (%s)", fonte.c_str(), SDL_GetError());
            return 0;
        }
        SDL_Surface* rgba = SDL_ConvertSurface(bruta, SDL_PIXELFORMAT_ABGR8888);  // bytes R,G,B,A
        SDL_DestroySurface(bruta);
        if (!rgba) return 0;
        dim = {rgba->w, rgba->h};
        std::vector<Rml::byte> px(static_cast<size_t>(rgba->w) * rgba->h * 4);
        for (int y = 0; y < rgba->h; ++y) {
            const auto* src = static_cast<const Rml::byte*>(rgba->pixels) + static_cast<size_t>(y) * rgba->pitch;
            Rml::byte* dst = px.data() + static_cast<size_t>(y) * rgba->w * 4;
            for (int x = 0; x < rgba->w * 4; x += 4) {
                const unsigned a = src[x + 3];
                dst[x] = static_cast<Rml::byte>(src[x] * a / 255);
                dst[x + 1] = static_cast<Rml::byte>(src[x + 1] * a / 255);
                dst[x + 2] = static_cast<Rml::byte>(src[x + 2] * a / 255);
                dst[x + 3] = static_cast<Rml::byte>(a);
            }
        }
        SDL_DestroySurface(rgba);
        return GenerateTexture(px, dim);
    }
};

struct App {
    SDL_Window* janela = nullptr;
    Rml::Context* ctx = nullptr;
    Rml::ElementDocument* doc = nullptr;
    std::string pasta_ui, pagina = "inicio", hover, abrir, python, launcher, clicar;
    bool sem_backend = false;
    float escala = 1.f;
    bool rodando = true;
} g;

std::string pasta_do_exe() {
    const char* base = SDL_GetBasePath();  // termina com a barra
    return base ? base : "";
}

void selecionar_aba(const std::string& id) {
    if (!g.doc) return;
    g.pagina = id;
    Rml::ElementList abas;
    g.doc->GetElementsByClassName(abas, "aba");
    for (auto* a : abas) a->SetClass("atual", a->GetAttribute<Rml::String>("data-pagina", "") == id);
    if (auto* tela = g.doc->GetElementById("tela")) tela->SetClassNames("pagina-" + id);
}

// ---------- backend e aba Início (REX-NATIVE-03, rodada B1) ----------
Backend g_back;
Uint32 g_evt_backend = 0;
json::Valor g_E;  // /api/estado, o mesmo objeto que a v0.3.2 recebia por HTTP
bool g_estado = false, g_render = false;
Uint64 g_prox_estado = 0, g_aviso_fim = 0;

std::string esc(const std::string& s) {
    std::string r;
    for (char c : s) r += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : std::string(1, c);
    return r;
}
Rml::Element* el(const char* id) { return g.doc ? g.doc->GetElementById(id) : nullptr; }
void texto(const char* id, const std::string& s) {
    if (auto* e = el(id)) e->SetInnerRML(esc(s));
}
void aviso(const std::string& msg) {
    if (auto* a = el("aviso")) a->SetInnerRML(esc(msg)), a->SetClass("visivel", true);
    g_aviso_fim = SDL_GetTicks() + 6000;
}
std::string trocar(std::string s, const std::string& a, const std::string& b) {
    for (size_t i = s.find(a); i != std::string::npos; i = s.find(a, i + b.size())) s.replace(i, a.size(), b);
    return s;
}
std::string nome_base(const std::string& b) {
    return b.empty() ? "Maximo ReX" : "Maximo ReX · " + trocar(trocar(b, "maximo-rex-", ""), "base-", "Base ");
}
std::string data_br(const std::string& s) {
    return s.size() >= 10 ? s.substr(8, 2) + "/" + s.substr(5, 2) + "/" + s.substr(0, 4) : "";
}
std::string situacao_texto(const std::string& s) {
    if (s == "nao_instalado") return "Ainda não instalado.";
    if (s == "em_andamento") return "Instalando…";
    if (s == "instalada") return "✔ Instalado";
    if (s == "interrompida") return "Instalação interrompida.";
    if (s == "falhou") return "A instalação falhou.";
    if (s == "desconhecida") return "A pasta tem uma build sem registro do launcher: use Reinstalar.";
    return "";
}

void render_jogar();

void render() {
    if (!g_estado || !g.doc) return;
    const json::Valor &E = g_E, &ins = E["instalacao"], &inst = ins["instalacao"], &jogo = E["jogo"];
    const bool pronto = ins["pronto"].verdade(), rodando = jogo["rodando"].verdade();
    if (auto* est = el("estado-jogar")) {
        est->SetClass("ok", rodando || pronto);
        est->SetClass("alerta", !rodando && !pronto);
        est->SetInnerRML(esc(rodando ? "Jogo em execução." : pronto ? "Pronto · " + nome_base(inst["base"].str()) + " · ISO conferida"
                                                               : "Preparação pendente: " + ins["pendencias"][0].str()));
    }
    if (auto* b = el("btn-jogar")) b->SetClass("desabilitado", !pronto || rodando);
    const bool ok = inst["situacao"].str() == "instalada";
    texto("cv-titulo", ok ? nome_base(inst["base"].str()) : "Maximo ReX");
    const std::string commit = inst["commit"].str();
    texto("cv-desc", ok ? "Instalado em " + data_br(inst["fim"].str()) + (commit.empty() ? "" : " · " + commit.substr(0, 7))
                        : situacao_texto(inst["situacao"].str()));
    const std::string pasta = E["saves"]["pasta"].str();
    texto("h-saves", pasta.empty() ? "(instale o jogo primeiro)" : pasta);
    const std::string base = inst["base"].str();
    texto("rodape-versao", "Launcher v" + E["launcher"]["versao"].str() + " (" + E["launcher"]["canal"].str() + ")" +
                               (base.empty() ? "" : " · " + base));
    // painel de configurações (mesmas regras da v0.3.2: travado com o jogo aberto)
    g_render = true;
    const json::Valor& v = E["config"]["valores"];
    for (const char* id : {"sel-aspect", "sel-idioma"})
        if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(el(id))) {
            const std::string k = s->GetAttribute<Rml::String>("data-chave", "");
            std::string val = v[k].str();
            if (val.empty()) val = k == "language" ? "english" : s->GetOption(0) ? s->GetOption(0)->GetAttribute<Rml::String>("value", "") : "";
            s->SetValue(val);
            s->SetClass("desabilitado", rodando);
            if (rodando) s->SetAttribute("disabled", "");
            else s->RemoveAttribute("disabled");
        }
    for (const char* id : {"chave-fullscreen", "chave-sync"})
        if (auto* c = el(id)) {
            const std::string k = c->GetAttribute<Rml::String>("data-chave", ""), val = v[k].str();
            c->SetClass("ligada", k == "sync" ? val != "immediate" : val == c->GetAttribute<Rml::String>("data-on", ""));
            c->SetClass("desabilitada", rodando);
        }
    g_render = false;
    render_jogar();
}

void atualizar_estado() {
    g_prox_estado = ~Uint64(0);  // nenhum novo pedido até esta resposta chegar
    g_back.pedir("/api/estado", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (ok) g_E = d, g_estado = true, render();
        else aviso(erro);
        const bool ocupado = g_estado && (g_E["instalacao"]["iso"]["estado"].str() == "verificando" || g_E["jogo"]["rodando"].verdade() ||
                                          g_E["instalacao"]["instalacao"]["situacao"].str() == "em_andamento");
        g_prox_estado = SDL_GetTicks() + (ocupado ? 1500 : 15000);  // como a v0.3.2: frequente só com algo acontecendo
    });
}

void gravar_config(const std::string& chave, const std::string& valor) {
    g_back.pedir("/api/config", "{\"chave\":" + json::aspas(chave) + ",\"valor\":" + json::aspas(valor) + "}",
                 [](bool ok, const json::Valor& d, const std::string& erro) {
                     if (ok) g_E.o["config"] = d;
                     else aviso(erro);
                     render();  // em erro, volta ao valor real do arquivo
                 });
}

void jogar() {
    if (!g_estado) return;
    const json::Valor& ins = g_E["instalacao"];
    if (g_E["jogo"]["rodando"].verdade()) return aviso("O jogo já está aberto.");
    if (!ins["pronto"].verdade()) {
        std::string p;
        for (const auto& x : ins["pendencias"].l) p += (p.empty() ? "" : " ") + x.str();
        selecionar_aba("jogar");
        return aviso(p);
    }
    g_back.pedir("/api/jogo/iniciar", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        aviso(ok ? "Jogo iniciado (PID " + d["pid"].str() + ")." : erro);
        atualizar_estado();
    });
}

void pedir_simples(const char* rota) {
    g_back.pedir(rota, "{}", [](bool ok, const json::Valor&, const std::string& erro) { if (!ok) aviso(erro); });
}

// ---------- aba Jogar, modal e diálogo de confirmação (REX-NATIVE-03, B2; app.js da v0.3.2) ----------
bool g_destino_editado = false;

std::string num(double v, int casas) {
    char b[32];
    std::snprintf(b, sizeof b, "%.*f", casas, v);
    return b;
}
void classe(const char* id, const char* c, bool on) {
    if (auto* e = el(id)) e->SetClass(c, on);
}
std::string valor_input(const char* id) {
    auto* i = dynamic_cast<Rml::ElementFormControlInput*>(el(id));
    return i ? i->GetValue() : "";
}
void definir_input(const char* id, const std::string& v) {  // não mexe no campo que o jogador está editando
    auto* i = dynamic_cast<Rml::ElementFormControlInput*>(el(id));
    if (i && g.ctx->GetFocusElement() != i && i->GetValue() != v) i->SetValue(v);
}
std::string corpo_futuro(const json::Valor& f) {
    return "<strong>" + esc(f["titulo"].str()) + "<span class=\"selo\">EM DESENVOLVIMENTO</span></strong>" + esc(f["motivo"].str());
}

// Diálogo de confirmação: textos por chave (futuros idiomas), resposta por callback na thread gráfica.
const std::map<std::string, std::string> TEXTOS = {
    {"fechar.titulo", "Fechar o launcher?"},
    {"fechar.texto", "Uma instalação está em andamento. Fechar agora interrompe a instalação; ela poderá ser retomada depois."},
    {"fechar.sim", "Fechar mesmo assim"}, {"fechar.nao", "Continuar instalando"},
    {"reinstalar.titulo", "Reinstalar o jogo?"},
    {"reinstalar.texto", "Reinstalar recompila o jogo do zero. A pasta saves (Memory Card e configurações) é preservada, e a "
                         "instalação atual só é substituída quando a nova terminar."},
    {"reinstalar.sim", "Reinstalar"}, {"reinstalar.nao", "Voltar"},
    {"cancelar.titulo", "Cancelar a instalação?"},
    {"cancelar.texto", "A instalação é interrompida e poderá ser retomada depois."},
    {"cancelar.sim", "Cancelar instalação"}, {"cancelar.nao", "Continuar instalando"},
};
std::string t(const std::string& k) {
    auto it = TEXTOS.find(k);
    return it == TEXTOS.end() ? k : it->second;
}
struct {
    bool aberto = false;
    std::string chave;
    std::function<void(bool)> resposta;
    Rml::Element* anterior = nullptr;
} g_dlg;

void fechar_dialogo(bool sim) {
    if (!g_dlg.aberto) return;
    g_dlg.aberto = false;
    classe("dialogo", "visivel", false);
    auto r = std::move(g_dlg.resposta);
    if (g_dlg.anterior && g.doc && g.doc->Contains(g_dlg.anterior)) g_dlg.anterior->Focus();
    g_dlg = {};
    if (r) r(sim);
}
// Um diálogo por vez; o foco começa na opção que não muda nada; Esc e o fundo não confirmam.
void confirmar(const std::string& chave, bool perigo, std::function<void(bool)> resposta) {
    if (g_dlg.aberto) return;
    g_dlg.aberto = true, g_dlg.chave = chave, g_dlg.resposta = std::move(resposta), g_dlg.anterior = g.ctx->GetFocusElement();
    texto("dialogo-titulo", t(chave + ".titulo"));
    texto("dialogo-texto", t(chave + ".texto"));
    texto("dialogo-sim-texto", t(chave + ".sim"));
    texto("dialogo-nao-texto", t(chave + ".nao"));
    classe("dialogo-caixa", "perigo", perigo);
    classe("dialogo", "visivel", true);
    if (auto* n = el("dialogo-nao")) n->Focus();
}
void modal(const std::string& titulo, const std::string& corpo_rml) {
    texto("modal-titulo", titulo);
    if (auto* c = el("modal-corpo")) c->SetInnerRML(corpo_rml);
    classe("modal", "visivel", true);
    if (auto* f = el("modal-fechar")) f->Focus();
}
bool modal_aberto() { return el("modal") && el("modal")->IsClassSet("visivel"); }

std::string situacao_classe(const std::string& s) {
    return s == "instalada" ? "ok" : s == "interrompida" || s == "desconhecida" ? "alerta" : s == "falhou" ? "erro" : "";
}

void render_jogar() {
    if (!g_estado || !g.doc) return;
    const json::Valor &E = g_E, &ins = E["instalacao"], &iso = ins["iso"], &inst = ins["instalacao"], &jogo = E["jogo"], &sv = E["saves"];
    const bool rodando = jogo["rodando"].verdade(), pronto = ins["pronto"].verdade();
    const std::string sit = inst["situacao"].str();
    const bool ok = sit == "instalada", andando = sit == "em_andamento", disponivel = inst["disponivel"].verdade();
    // ISO
    definir_input("j-iso", iso["caminho"].str());
    const std::string ie = iso["estado"].str();
    std::string itxt = ie == "ausente" ? "Nenhuma ISO selecionada." : ie == "verificando" ? "Conferindo SHA-256…" : iso["motivo"].str();
    if (ie == "verificada") itxt = "✔ " + itxt;
    if (ie == "invalida") itxt = "✖ " + itxt;
    if (auto* e = el("j-iso-estado")) {
        e->SetClassNames("iso-estado" + std::string(ie == "verificada" ? " ok" : ie == "invalida" ? " erro"
                                                    : ie == "nao_verificada" || ie == "versao_diferente" ? " alerta" : ""));
        e->SetInnerRML(esc(itxt));
    }
    classe("j-iso-barra", "oculto", ie != "verificando");
    if (auto* b = el("j-iso-barra-int")) b->SetProperty("width", num(iso["progresso"].num() * 100, 1) + "%");
    classe("btn-verificar", "desabilitado", ie == "verificando");
    // pasta e espaço
    if (!g_destino_editado) definir_input("j-destino", inst["destino"].str().empty() ? inst["destino_padrao"].str() : inst["destino"].str());
    texto("j-espaco", inst["livre_mb"].nulo() ? "" : "Espaço livre: " + num(inst["livre_mb"].num() / 1024, 1) + " GB · necessário: " +
                                                     inst["necessario_mb"].str() + " MB (o jogo instalado ocupa ~130 MB)");
    // situação da instalação
    std::string msg = situacao_texto(sit);
    if (msg.empty()) msg = sit;
    if (ok) msg += " · " + nome_base(inst["base"].str()) + " · " + data_br(inst["fim"].str());
    if ((sit == "interrompida" || sit == "falhou") && !inst["rotulo"].str().empty()) msg += " Etapa: " + inst["rotulo"].str() + ".";
    if (!inst["erro"].str().empty() && !ok) msg += " " + inst["erro"].str();
    if (!inst["aviso"].str().empty()) msg += " " + inst["aviso"].str();
    if (!disponivel) msg = "Instalação disponível só na distribuição do launcher (MaximoReX-Native.exe da pasta do programa).";
    if (auto* e = el("j-inst-estado")) e->SetClassNames("iso-estado " + situacao_classe(sit)), e->SetInnerRML(esc(msg));
    // progresso real (o backend publica etapa e fração juntas: correção de corrida da v0.3.2)
    classe("j-inst-progresso", "oculto", !andando);
    if (andando) {
        const double f = inst["fracao_etapa"].num();
        texto("j-inst-etapa", inst["rotulo"].str() + (f > 0 && f < 1 ? " (" + num(f * 100, 0) + "%)" : ""));
        texto("j-inst-pct", num(inst["progresso"].num() * 100, 0) + "% · " + inst["decorrido_s"].str() + " s");
        if (auto* b = el("j-inst-barra")) b->SetProperty("width", num(inst["progresso"].num() * 100, 1) + "%");
        texto("j-inst-linha", inst["ultima_linha"].str());
    }
    texto("j-inst-log", inst["log"].str().empty() ? "" : "Log completo: " + inst["log"].str());
    // botões conforme a situação (mesma tabela da v0.3.2)
    const std::pair<const char*, std::vector<std::string>> mostra[] = {
        {"btn-instalar", {"nao_instalado"}}, {"btn-retomar", {"interrompida", "falhou"}},
        {"btn-reparar", {"instalada", "interrompida", "falhou"}}, {"btn-reinstalar", {"instalada", "desconhecida", "falhou", "interrompida"}}};
    for (const auto& [id, sits] : mostra) {
        bool vis = false;
        for (const auto& x : sits) vis |= x == sit;
        classe(id, "oculto", !vis);
        classe(id, "desabilitado", !disponivel || rodando);
    }
    classe("btn-cancelar", "oculto", !andando);
    classe("j-destino", "desabilitado", andando);
    classe("btn-pasta", "desabilitado", andando);
    if (auto* d = el("j-destino")) andando ? d->SetAttribute("disabled", "") : d->RemoveAttribute("disabled");
    // Memory Card e execução
    texto("j-cartao", sv["cartao"].str().empty() ? "—" : sv["cartao"].str());
    texto("j-cartao-info", sv["cartao_existe"].verdade() ? num(sv["tamanho"].num() / 1048576, 1) + " MB · modificado em " + sv["modificado"].str()
                                                         : "Ainda não criado (o jogo cria na primeira execução).");
    if (auto* f = el("futuro-saves_backup")) f->SetInnerRML(E["futuros"]["saves_backup"].nulo() ? "" : corpo_futuro(E["futuros"]["saves_backup"]));
    std::string pend;
    for (const auto& x : ins["pendencias"].l) pend += "<div>• " + esc(x.str()) + "</div>";
    if (auto* e = el("j-pendencias")) e->SetInnerRML(pend);
    classe("btn-jogar-2", "desabilitado", !pronto || rodando);
    texto("j-log", jogo["log"].str().empty() ? "" : "Log da última execução: " + jogo["log"].str() +
                       (jogo["codigo_saida"].nulo() ? "" : " (saiu com código " + jogo["codigo_saida"].str() + ")"));
}

void verificar() {
    const std::string caminho = valor_input("j-iso");
    if (caminho.empty()) return aviso("Selecione a ISO primeiro.");
    g_back.pedir("/api/iso/verificar", "{\"caminho\":" + json::aspas(caminho) + "}",
                 [](bool ok, const json::Valor&, const std::string& erro) { if (!ok) aviso(erro); atualizar_estado(); });
}
void procurar_iso() {  // seletor nativo do Windows, aberto pelo backend como na v0.3.2
    g_back.pedir("/api/iso/escolher", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (!ok) return aviso(erro);
        if (d["caminho"].str().empty()) return;
        if (auto* i = dynamic_cast<Rml::ElementFormControlInput*>(el("j-iso"))) i->SetValue(d["caminho"].str());
        verificar();
    });
}
void escolher_pasta() {
    g_back.pedir("/api/pasta/escolher", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (!ok) return aviso(erro);
        if (d["caminho"].str().empty()) return;
        if (auto* i = dynamic_cast<Rml::ElementFormControlInput*>(el("j-destino"))) i->SetValue(d["caminho"].str());
        g_destino_editado = true;
    });
}
void iniciar_instalacao(const std::string& modo) {
    auto vai = [modo] {
        g_back.pedir("/api/instalacao/iniciar", "{\"modo\":" + json::aspas(modo) + ",\"destino\":" + json::aspas(valor_input("j-destino")) + "}",
                     [](bool ok, const json::Valor&, const std::string& erro) {
                         if (ok) g_destino_editado = false;
                         else aviso(erro);
                         atualizar_estado();
                     });
    };
    if (modo == "reinstalar") confirmar("reinstalar", false, [vai](bool sim) { if (sim) vai(); });
    else vai();
}
void cancelar_instalacao() {
    confirmar("cancelar", true, [](bool sim) {
        if (!sim) return;
        if (g_E["instalacao"]["instalacao"]["situacao"].str() != "em_andamento") return atualizar_estado();  // terminou enquanto decidia
        g_back.pedir("/api/instalacao/cancelar", "{}", [](bool ok, const json::Valor&, const std::string& erro) {
            if (!ok) aviso(erro);
            atualizar_estado();
        });
    });
}
// Fechar (X da barra, Alt+F4): com instalação em andamento, pergunta; ao confirmar, cancela de forma limpa e sai.
void pedir_fechar() {
    if (g_dlg.aberto) {
        if (g_dlg.chave == "fechar") return;  // novo pedido de fechar: a resposta do diálogo aberto decide
        fechar_dialogo(false);  // outra confirmação aberta vale "não"
    }
    if (g_estado && g_E["instalacao"]["instalacao"]["situacao"].str() == "em_andamento") {
        confirmar("fechar", true, [](bool sim) {
            if (!sim) return;
            g_back.pedir("/api/instalacao/cancelar", "{}", [](bool, const json::Valor&, const std::string&) { g.rodando = false; });
        });
        return;
    }
    g.rodando = false;
}
const char* const kNotas =
    "<p>Fonte da tag <b>maximo-rex-base-3</b> (commit 0ce1d87, aprovada em 25/11/2026), compilada nesta máquina a partir da sua ISO.</p>"
    "<li>• Boot Moderno: sem telas de idioma e de 50/60 Hz; 60 Hz / 60 FPS.</li>"
    "<li>• Widescreen 16:9 em tempo de execução (F1 → Gráficos → Proporção), com a HUD ancorada nas bordas.</li>"
    "<li>• Anel da habilidade carregada.</li>"
    "<li>• Nitidez na redução (Etapa 11B), ligada por padrão.</li>"
    "<li>• Menu F1 com tema medieval; FXAA, SMAA 1x e FidelityFX CAS.</li>"
    "<p>Atualizações automáticas ainda não existem no launcher.</p>";

// Teclado da camada de cima: diálogo (Esc = não, Tab entre os botões, Enter/Espaço ativa) e modal (Esc fecha).
bool tecla_camada(SDL_Keycode k) {
    if (g_dlg.aberto) {
        auto* foco = g.ctx->GetFocusElement();
        if (k == SDLK_ESCAPE) return fechar_dialogo(false), true;
        if (k == SDLK_TAB) {
            if (auto* x = el(foco && foco->GetId() == "dialogo-sim" ? "dialogo-nao" : "dialogo-sim")) x->Focus();
            return true;
        }
        if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) return fechar_dialogo(foco && foco->GetId() == "dialogo-sim"), true;
        return true;  // o resto da interface não recebe teclas com o diálogo aberto
    }
    if (modal_aberto()) {
        if (k == SDLK_ESCAPE || k == SDLK_RETURN || k == SDLK_SPACE) return classe("modal", "visivel", false), true;
        return true;
    }
    if ((k == SDLK_RETURN || k == SDLK_KP_ENTER) && g.ctx->GetFocusElement() == el("j-iso")) return verificar(), true;
    return false;
}

// Escala uniforme do canvas 1670x942 (dp), centrado; a barra de título ocupa a largura toda (como na v0.3.2).
void ajustar_layout() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g.janela, &w, &h);
    g.escala = std::min(w / kLargura, h / kAltura);
    g.ctx->SetDimensions({w, h});
    g.ctx->SetDensityIndependentPixelRatio(g.escala);
    if (!g.doc) return;
    if (auto* tela = g.doc->GetElementById("tela")) {
        tela->SetProperty("left", Rml::ToString((w - kLargura * g.escala) / 2.f) + "px");
        tela->SetProperty("top", Rml::ToString(kBarra * g.escala + (h - kAltura * g.escala) / 2.f) + "px");
    }
    const bool maximizada = SDL_GetWindowFlags(g.janela) & SDL_WINDOW_MAXIMIZED;
    if (auto* b = g.doc->GetElementById("jan-maximizar")) b->SetClass("restaurar", maximizada);
}

class Ouvinte final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event& ev) override {
        Rml::Element* alvo = ev.GetTargetElement();
        if (alvo && alvo->GetId() == "modal") return classe("modal", "visivel", false);  // fundo do modal fecha; o do diálogo não
        for (Rml::Element* e = alvo; e; e = e->GetParentNode()) {
            const Rml::String id = e->GetId();
            if (id == "jan-minimizar") return void(SDL_MinimizeWindow(g.janela));
            if (id == "jan-maximizar") {
                (SDL_GetWindowFlags(g.janela) & SDL_WINDOW_MAXIMIZED) ? SDL_RestoreWindow(g.janela) : SDL_MaximizeWindow(g.janela);
                return;
            }
            if (id == "jan-fechar") return pedir_fechar();
            if (e->IsClassSet("aba")) return selecionar_aba(e->GetAttribute<Rml::String>("data-pagina", "inicio"));
            if (id == "dialogo-sim") return fechar_dialogo(true);
            if (id == "dialogo-nao") return fechar_dialogo(false);
            if (id == "dialogo" || g_dlg.aberto) return;
            if (id == "modal-fechar") return classe("modal", "visivel", false);
            if (modal_aberto()) continue;
            if (e->IsClassSet("desabilitado") && (e->IsClassSet("btn") || e->IsClassSet("botao-jogar"))) return;
            if (id == "btn-jogar" || id == "btn-jogar-2") return jogar();
            if (id == "btn-abrir-saves-2") return pedir_simples("/api/saves/abrir");
            if (id == "btn-procurar") return procurar_iso();
            if (id == "btn-verificar") return verificar();
            if (id == "btn-pasta") return escolher_pasta();
            if (id == "btn-cancelar") return cancelar_instalacao();
            if (e->HasAttribute("data-modo")) return iniciar_instalacao(e->GetAttribute<Rml::String>("data-modo", ""));
            if (id == "btn-notas") return modal("Notas da versão — Base 3", kNotas);
            if (e->IsClassSet("indisponivel")) {
                const json::Valor& f = g_E["futuros"][e->GetAttribute<Rml::String>("data-motivo", "")];
                return modal(e->GetInnerRML().find("Suporte") != Rml::String::npos ? "Suporte" : "Discord",
                             "<p><span class=\"selo\">EM DESENVOLVIMENTO</span></p><p>" + esc(f.nulo() ? "Indisponível." : f["motivo"].str()) + "</p>");
            }
            if (id == "btn-abrir-saves") return pedir_simples("/api/saves/abrir");
            if (id == "btn-leiame") return pedir_simples("/api/leiame/abrir");
            if (e->IsClassSet("chave") && e->HasAttribute("data-chave")) {
                if (e->IsClassSet("desabilitada") || !g_estado) return;
                const bool on = e->IsClassSet("ligada");
                return gravar_config(e->GetAttribute<Rml::String>("data-chave", ""),
                                     e->GetAttribute<Rml::String>(on ? "data-off" : "data-on", ""));
            }
        }
    }
} g_ouvinte;

// Mudança de um seletor do painel: grava no rex-settings.ini pelo backend (ignora as mudanças feitas pelo render()).
class OuvinteMudanca final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event& ev) override {
        Rml::Element* e = ev.GetTargetElement();
        if (e && e->GetId() == "j-destino" && !g_render) g_destino_editado = true;
        if (g_render || !e || !e->HasAttribute("data-chave") || !g_estado) return;
        gravar_config(e->GetAttribute<Rml::String>("data-chave", ""), ev.GetParameter<Rml::String>("value", ""));
    }
} g_ouvinte_mudanca;

void carregar_documento() {
    if (g.doc) {
        g.doc->Close();
        g.ctx->Update();
    }
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    g.doc = g.ctx->LoadDocument(g.pasta_ui + "inicio.rml");
    if (!g.doc) {
        std::fprintf(stderr, "[native] ui-rml\\inicio.rml não carregou\n");
        return;
    }
    g.doc->AddEventListener(Rml::EventId::Click, &g_ouvinte);
    g.doc->AddEventListener(Rml::EventId::Change, &g_ouvinte_mudanca);
    g.doc->Show();
    selecionar_aba(g.pagina);
    ajustar_layout();
    render();  // F5: os dados do backend voltam ao documento recarregado
}

// Barra de título do kit: arrastar (inclui duplo clique para maximizar e o encaixe do Windows) e bordas de redimensionar.
SDL_HitTestResult SDLCALL teste_clique(SDL_Window* jan, const SDL_Point* p, void*) {
    int w = 0, h = 0;
    SDL_GetWindowSize(jan, &w, &h);
    const bool max = SDL_GetWindowFlags(jan) & SDL_WINDOW_MAXIMIZED;
    const int b = max ? 0 : 6;
    const bool esq = p->x < b, dir = p->x >= w - b, cima = p->y < b, baixo = p->y >= h - b;
    if (cima && esq) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (cima && dir) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (baixo && esq) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    if (baixo && dir) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (cima) return SDL_HITTEST_RESIZE_TOP;
    if (baixo) return SDL_HITTEST_RESIZE_BOTTOM;
    if (esq) return SDL_HITTEST_RESIZE_LEFT;
    if (dir) return SDL_HITTEST_RESIZE_RIGHT;
    float sx = 1.f, sy = 1.f;  // pontos -> pixels (DPI)
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(jan, &pw, &ph);
    if (w > 0 && h > 0) sx = float(pw) / w, sy = float(ph) / h;
    const float barra = kBarra * g.escala / sy, botoes = 3 * 58.f * g.escala / sx;
    if (p->y < barra && p->x < w - botoes) return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}

bool salvar_captura(const char* arquivo) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g.janela, &w, &h);
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    for (int y = 0; y < h; ++y)  // o OpenGL lê de baixo para cima
        SDL_memcpy(static_cast<unsigned char*>(s->pixels) + static_cast<size_t>(y) * s->pitch, px.data() + static_cast<size_t>(h - 1 - y) * w * 4, w * 4);
    for (int i = 0; i < w * h; ++i) static_cast<unsigned char*>(s->pixels)[i * 4 + 3] = 255;
    const bool ok = SDL_SavePNG(s, arquivo);
    SDL_DestroySurface(s);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    int larg = 0, alt = 0, quadros_captura = 30;
    const char* captura = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--tamanho" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &larg, &alt);
        else if (a == "--captura" && i + 1 < argc) captura = argv[++i];
        else if (a == "--quadros" && i + 1 < argc) quadros_captura = std::atoi(argv[++i]);
        else if (a == "--pagina" && i + 1 < argc) g.pagina = argv[++i];
        else if (a == "--hover" && i + 1 < argc) g.hover = argv[++i];
        else if (a == "--abrir" && i + 1 < argc) g.abrir = argv[++i];
        else if (a == "--python" && i + 1 < argc) g.python = argv[++i];
        else if (a == "--launcher" && i + 1 < argc) g.launcher = argv[++i];
        else if (a == "--sem-backend") g.sem_backend = true;
        else if (a == "--clicar" && i + 1 < argc) g.clicar = argv[++i];  // teste: clica no elemento quando o estado chega
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "[native] SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);  // máscaras e recortes do RmlUi

    if (!larg || !alt) {  // 1670x942, reduzido para caber na área útil
        larg = 1670, alt = 942;
        SDL_Rect util{};
        if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &util) && (util.w < larg || util.h < alt)) {
            const float f = std::min(util.w * 0.95f / larg, util.h * 0.95f / alt);
            larg = int(larg * f), alt = int(alt * f);
        }
    }
    g.janela = SDL_CreateWindow("Maximo ReX Launcher", larg, alt,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN);
    if (!g.janela) {
        std::fprintf(stderr, "[native] janela: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(g.janela, 835, 471);
    SDL_SetWindowHitTest(g.janela, teste_clique, nullptr);
    SDL_GLContext gl = SDL_GL_CreateContext(g.janela);
    SDL_GL_MakeCurrent(g.janela, gl);
    SDL_GL_SetSwapInterval(1);
    if (!RmlGL3::Initialize()) {
        std::fprintf(stderr, "[native] OpenGL 3.3 indisponível\n");
        return 1;
    }

    Renderer render;
    SystemInterface_SDL sistema(g.janela);
    Rml::SetRenderInterface(&render);
    Rml::SetSystemInterface(&sistema);
    Rml::Initialise();
    // Fontes do próprio Windows, lidas da pasta do sistema (não são redistribuídas).
    const char* windir = std::getenv("WINDIR");
    const std::string fontes = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    for (const char* f : {"segoeui.ttf", "segoeuib.ttf", "seguisb.ttf", "segoeuil.ttf", "georgia.ttf", "georgiab.ttf", "georgiai.ttf"})
        Rml::LoadFontFace(fontes + f);
    Rml::LoadFontFace(fontes + "seguisym.ttf", true);  // reserva para símbolos (✔ ✖ •) que a Segoe UI não tem

    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g.janela, &w, &h);
    render.SetViewport(w, h);
    g.ctx = Rml::CreateContext("principal", {w, h});
    const std::string raiz = pasta_do_exe();
    if (g.launcher.empty()) g.launcher = SDL_GetPathInfo((raiz + "launcher/ui-rml").c_str(), nullptr) ? raiz + "launcher" : raiz;
    g.pasta_ui = g.launcher + "/ui-rml/";
    for (char& c : g.pasta_ui) if (c == '\\') c = '/';  // o RmlUi resolve os caminhos relativos (../ui/assets) pela URL do documento
    carregar_documento();
    g_evt_backend = SDL_RegisterEvents(1);
    if (!g.sem_backend) {
        if (g.python.empty()) g.python = raiz + "ferramentas\\python\\python.exe";
        auto largo = [](const std::string& s) {
            std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), int(w.size()));
            if (!w.empty() && w.back() == L'\0') w.pop_back();
            for (auto& c : w) if (c == L'/') c = L'\\';
            return w;
        };
        if (g_back.iniciar(largo(g.python), largo(g.launcher + "/launcher.py"), largo(g.launcher), g_evt_backend)) atualizar_estado();
        else aviso("O backend do launcher não iniciou (Python não encontrado em " + g.python + ").");
    }

    bool mostrada = false;
    int quadro = 0;
    while (g.rodando) {
        SDL_Event ev;
        // Ocioso: só redesenha com um evento ou uma animação/transição do RmlUi em andamento. Sem nada a animar
        // (GetNextUpdateDelay infinito), dorme até o próximo evento: CPU e GPU paradas com a tela estática.
        bool tem;
        if (!mostrada || captura || !g.hover.empty()) {
            tem = SDL_PollEvent(&ev);
        } else {
            // Próximo compromisso: animação do RmlUi, atualização do estado do backend ou fim do aviso.
            const Uint64 agora = SDL_GetTicks();
            double espera = g.ctx->GetNextUpdateDelay();
            for (Uint64 t : {g_prox_estado, g_aviso_fim ? g_aviso_fim : ~Uint64(0)})
                if (t != ~Uint64(0)) espera = std::min(espera, t > agora ? (t - agora) / 1000.0 : 0.0);
            if (espera <= 0.0) tem = SDL_PollEvent(&ev);
            else if (espera > 3600.0) tem = SDL_WaitEvent(&ev);
            else tem = SDL_WaitEventTimeout(&ev, std::max(1, int(espera * 1000)));  // falso = hora do próximo compromisso
        }
        while (tem) {
            if (ev.type == g_evt_backend) {  // respostas do backend: entregues aqui, na thread gráfica
                g_back.processar();
                tem = SDL_PollEvent(&ev);
                continue;
            }
            switch (ev.type) {
            case SDL_EVENT_QUIT: pedir_fechar(); break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                render.SetViewport(ev.window.data1, ev.window.data2);
                ajustar_layout();
                break;
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_RESTORED: ajustar_layout(); break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.key == SDLK_F5) { carregar_documento(); break; }  // editar ui-rml\ sem recompilar
                if (tecla_camada(ev.key.key)) break;
                RmlSDL::InputEventHandler(g.ctx, g.janela, ev);
                break;
            default: RmlSDL::InputEventHandler(g.ctx, g.janela, ev); break;
            }
            tem = SDL_PollEvent(&ev);
        }
        {
            const Uint64 agora = SDL_GetTicks();
            if (!g.sem_backend && agora >= g_prox_estado) atualizar_estado();
            if (g_aviso_fim && agora >= g_aviso_fim) {
                if (auto* a = el("aviso")) a->SetClass("visivel", false);
                g_aviso_fim = 0;
            }
        }
        if (!g.hover.empty() && g.doc)
            if (auto* e = g.doc->GetElementById(g.hover)) {  // posiciona o mouse virtual no centro do elemento
                const auto c = e->GetAbsoluteOffset(Rml::BoxArea::Border) + e->GetBox().GetSize(Rml::BoxArea::Border) / 2.f;
                g.ctx->ProcessMouseMove(int(c.x), int(c.y), 0);
            }
        if (!g.clicar.empty() && g_estado && g.doc)
            if (auto* e = g.doc->GetElementById(g.clicar)) e->Click(), g.clicar.clear();
        if (!g.abrir.empty() && g.doc && quadro == 2)  // depois do 1º layout: a posição da lista depende dele
            if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(g.doc->GetElementById(g.abrir))) s->ShowSelectBox();
        g.ctx->Update();
        render.Clear();
        render.BeginFrame();
        g.ctx->Render();
        render.EndFrame();
        // com backend, a captura espera o 1º estado chegar (os dados reais na tela)
        if (captura && (g.sem_backend || g_estado || g_back.terminou()) && ++quadro >= quadros_captura) {
            const bool ok = salvar_captura(captura);
            std::printf("[native] captura %s: %s\n", captura, ok ? "ok" : SDL_GetError());
            break;
        }
        SDL_GL_SwapWindow(g.janela);
        if (!mostrada) {
            SDL_ShowWindow(g.janela);
            mostrada = true;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - kInicio).count();
            std::printf("[native] primeira imagem em %lld ms\n", static_cast<long long>(ms));
            std::fflush(stdout);
        }
    }

    // Fechar: a janela some na hora; o backend recebe o fim do stdin e sai (cancela de forma limpa uma instalação).
    SDL_HideWindow(g.janela);
    g_back.encerrar(20000);
    Rml::Shutdown();
    RmlGL3::Shutdown();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(g.janela);
    SDL_Quit();
    return 0;
}
