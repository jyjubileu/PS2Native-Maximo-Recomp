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
//   --musicas pasta    músicas do jogador (padrão: Musica ao lado do exe)
//   --sem-backend      só a parte gráfica (como o protótipo 02)
//   --clicar id        teste: clica no elemento quando o 1º estado chega (diálogos, modal)
//   --teste            canal de teste: comandos no stdin, respostas "[teste] {json}" no stdout (testes de janela)
//   --roteiro-controle a,b,...  teste (B3): joystick virtual do SDL; passos cima baixo esq dir a b lb rb eixo-dir conectar
//                      desconectar jogo1 jogo0; cada passo escreve "[controle] ..." (foco, aba, lista, diálogo) no stdout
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
#include "musica.hpp"
#include <shellapi.h>

#include <algorithm>
#include <functional>
#include <map>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <thread>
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

// Leitura dos arquivos da interface (RML, RCSS, fontes) com caminho UTF-8: o FileInterface padrão do RmlUi usa fopen, que
// no Windows não abre caminhos com acentos ("Pasta Ação"): a tela ficava vazia. REX-NATIVE-04 (instalação portátil).
std::wstring largo(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), int(w.size()));
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}
class Arquivos final : public Rml::FileInterface {
public:
    Rml::FileHandle Open(const Rml::String& caminho) override { return reinterpret_cast<Rml::FileHandle>(_wfopen(largo(caminho).c_str(), L"rb")); }
    void Close(Rml::FileHandle f) override { std::fclose(reinterpret_cast<FILE*>(f)); }
    size_t Read(void* b, size_t n, Rml::FileHandle f) override { return std::fread(b, 1, n, reinterpret_cast<FILE*>(f)); }
    bool Seek(Rml::FileHandle f, long o, int origem) override { return std::fseek(reinterpret_cast<FILE*>(f), o, origem) == 0; }
    size_t Tell(Rml::FileHandle f) override { return size_t(std::ftell(reinterpret_cast<FILE*>(f))); }
};

struct App {
    SDL_Window* janela = nullptr;
    Rml::Context* ctx = nullptr;
    Rml::ElementDocument* doc = nullptr;
    std::string pasta_ui, pagina = "inicio", hover, abrir, python, launcher, clicar, musicas;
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

// ---------- idiomas do launcher (REX-NATIVE-13) ----------
// Catálogos ui-rml\idiomas\<código>.json: objeto plano chave -> texto, com variáveis {nome}. Chave ausente: pt-BR, depois a própria chave.
// As mensagens do backend já chegam traduzidas (rexlauncher\idioma.py). Os logs do stderr e o canal --teste ficam em português.
const char* const IDIOMAS[] = {"pt-BR", "en", "es", "fr", "de", "it"};
std::map<std::string, std::map<std::string, std::string>> g_catalogos;
std::string g_idioma = "en";
int g_idioma_pedidos = 0;  // pedidos /api/idioma em andamento: enquanto houver, o idioma do estado do backend não vale

bool idioma_valido(const std::string& c) {
    for (const char* i : IDIOMAS) if (c == i) return true;
    return false;
}
std::string idioma_do_windows() {  // mesmo mapeamento do rexlauncher\idioma.py
    switch (GetUserDefaultUILanguage() & 0x3FF) {
    case 0x16: return "pt-BR";
    case 0x0A: return "es";
    case 0x0C: return "fr";
    case 0x07: return "de";
    case 0x10: return "it";
    default: return "en";
    }
}
void carregar_catalogos() {
    for (const char* i : IDIOMAS) {
        std::string dados;
        if (FILE* f = _wfopen(largo(g.pasta_ui + "idiomas/" + i + ".json").c_str(), L"rb")) {
            char b[8192];
            for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) dados.append(b, n);
            std::fclose(f);
        }
        if (dados.compare(0, 3, "\xEF\xBB\xBF") == 0) dados.erase(0, 3);
        json::Valor v;
        auto& cat = g_catalogos[i];
        cat.clear();
        if (!json::ler(dados, v)) {
            std::fprintf(stderr, "[native] catálogo de idioma inválido ou ausente: %s\n", i);
            continue;
        }
        for (const auto& [k, x] : v.o) cat[k] = x.str();
    }
}
bool tem_texto(const std::string& k) { return g_catalogos["pt-BR"].count(k) != 0; }
std::string t(const std::string& k) {
    const auto& cat = g_catalogos[g_idioma];
    auto a = cat.find(k);
    if (a != cat.end() && !a->second.empty()) return a->second;
    const auto& base = g_catalogos["pt-BR"];
    auto b = base.find(k);
    return b != base.end() ? b->second : k;
}
// t() com variáveis: cada {nome} vira o valor
std::string tv(const std::string& k, std::initializer_list<std::pair<const char*, std::string>> vars) {
    std::string r = t(k);
    for (const auto& [n, v] : vars) r = trocar(r, std::string("{") + n + "}", v);
    return r;
}
std::string rotulo_opcao(const std::string& chave, const std::string& valor) {  // texto de uma opção de seletor do rex-settings.ini
    const std::string k = "opt." + chave + "." + valor;
    if (tem_texto(k)) return t(k);
    static const std::map<std::string, std::string> proprios = {  // nomes próprios e idiomas do jogo: iguais em todos os idiomas
        {"dx12", "DirectX 12"}, {"vulkan", "Vulkan"}, {"fxaa", "FXAA"}, {"smaa", "SMAA 1x"}, {"english", "English"},
        {"french", "Français"}, {"spanish", "Español"}, {"german", "Deutsch"}, {"italian", "Italiano"}, {"portuguese", "Português (Brasil)"}};
    static const std::map<std::string, std::string> botoes = {{"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "Y"}, {"back", "Back / Share"}, {"start", "Start / Options"},
        {"leftstick", "L3"}, {"rightstick", "R3"}, {"leftshoulder", "LB / L1"}, {"rightshoulder", "RB / R1"}, {"lefttrigger", "LT / L2"},
        {"righttrigger", "RT / R2"}, {"dpup", "D-pad ↑"}, {"dpdown", "D-pad ↓"}, {"dpleft", "D-pad ←"}, {"dpright", "D-pad →"}, {"misc1", "Misc"},
        {"paddle1", "Paddle 1"}, {"paddle2", "Paddle 2"}, {"paddle3", "Paddle 3"}, {"paddle4", "Paddle 4"}, {"touchpad", "Touchpad"},
        {"15", "Misc"}, {"16", "Paddle 1"}, {"17", "Paddle 2"}, {"18", "Paddle 3"}, {"19", "Paddle 4"}, {"20", "Touchpad"}};
    if (chave == "scale") {
        const int n = std::atoi(valor.c_str());
        return std::to_string(640 * n) + " x " + std::to_string(448 * n);
    }
    if (chave == "anisotropic") return valor + "x";
    for (const char* c : {"hud_size", "cas_strength", "bloom_strength", "color_grade_strength", "fog", "particles", "effect_light", "depth_of_field", "bounce_light", "water_reflection", "ao_intensity", "ao_radius", "mouse_sensitivity", "pad.deadzone", "pad.sensitivity"})
        if (chave == c) return valor + "%";
    if (chave.rfind("pad.", 0) == 0)
        if (auto b = botoes.find(valor); b != botoes.end()) return b->second;
    auto it = proprios.find(valor);
    return it == proprios.end() ? valor : it->second;
}

std::string situacao_texto(const std::string& s) {
    for (const char* k : {"nao_instalado", "em_andamento", "instalada", "interrompida", "falhou", "desconhecida"})
        if (s == k) return t("sit." + s);
    return "";
}

void render_jogar();
void render_config();
void fechar_lista(bool aplicar);
extern std::map<std::string, std::string> g_config_pendente;
void sincronizar_pads();
void aplicar_idioma(const std::string& novo);
bool g_musica = false;  // preferência do jogador (launcher.musica do backend)
int g_musica_pedidos = 0;

void render() {
    if (!g_estado || !g.doc) return;
    const json::Valor &E = g_E, &ins = E["instalacao"], &inst = ins["instalacao"], &jogo = E["jogo"];
    // idioma do launcher gravado no backend (ex.: escolhido numa sessão anterior): aplica antes de montar os textos
    const std::string idioma_backend = E["launcher"]["idioma"].str();
    if (g_idioma_pedidos == 0 && idioma_valido(idioma_backend) && idioma_backend != g_idioma) aplicar_idioma(idioma_backend);
    if (g_musica_pedidos == 0) g_musica = E["launcher"]["musica"].verdade();
    texto("rod-musica", t(musica::listar().empty() ? "rod.musica_vazia" : g_musica ? "rod.musica_on" : "rod.musica_off"));
    const bool pronto = ins["pronto"].verdade(), rodando = jogo["rodando"].verdade();
    if (auto* est = el("estado-jogar")) {
        est->SetClass("ok", rodando || pronto);
        est->SetClass("alerta", !rodando && !pronto);
        est->SetInnerRML(esc(rodando ? t("ini.jogo_rodando")
                             : pronto ? tv("ini.pronto", {{"base", nome_base(inst["base"].str())}})
                                      : tv("ini.pendente", {{"pendencia", ins["pendencias"][0].str()}})));
    }
    if (auto* b = el("btn-jogar")) b->SetClass("desabilitado", !pronto || rodando);
    const bool ok = inst["situacao"].str() == "instalada";
    texto("cv-titulo", ok ? nome_base(inst["base"].str()) : "Maximo ReX");
    const std::string commit = inst["commit"].str();
    texto("cv-desc", ok ? tv("ini.instalado_em", {{"data", data_br(inst["fim"].str())}}) + (commit.empty() ? "" : " · " + commit.substr(0, 7))
                        : situacao_texto(inst["situacao"].str()));
    const std::string pasta = E["saves"]["pasta"].str();
    texto("h-saves", pasta.empty() ? t("ini.saves_vazio") : pasta);
    const std::string base = inst["base"].str();
    texto("rodape-versao", "Launcher v" + E["launcher"]["versao"].str() + " (" + E["launcher"]["canal"].str() + ")" +
                               (base.empty() ? "" : " · " + base));
    render_config();  // painel do Início e abas Gráficos, Controles e Mods (B3)
    render_jogar();
    sincronizar_pads();  // com o jogo aberto, o launcher solta o controle
}

// O backend atende cada pedido numa thread: duas respostas de /api/estado podem chegar fora de ordem (o estado inclui um
// tasklist). Uma resposta pedida antes da última aplicada é velha e é descartada; senão a tela regredia, por exemplo, para
// "ISO verificando" logo depois da conferência, com o JOGAR desabilitado (REX-NATIVE-04). As mudanças locais do estado
// (configuração gravada, jogo iniciado) também valem como "aplicadas".
Uint64 g_estado_pedido = 0, g_estado_aplicado = 0;
void atualizar_estado() {
    g_prox_estado = ~Uint64(0);  // nenhum novo pedido até esta resposta chegar
    const Uint64 seq = ++g_estado_pedido;
    g_back.pedir("/api/estado", "{}", [seq](bool ok, const json::Valor& d, const std::string& erro) {
        if (ok && seq > g_estado_aplicado) g_estado_aplicado = seq, g_E = d, g_estado = true, render();
        else if (!ok) aviso(erro);
        const bool ocupado = g_estado && (g_E["instalacao"]["iso"]["estado"].str() == "verificando" || g_E["jogo"]["rodando"].verdade() ||
                                          g_E["instalacao"]["instalacao"]["situacao"].str() == "em_andamento");
        g_prox_estado = SDL_GetTicks() + (ocupado ? 1500 : 15000);  // como a v0.3.2: frequente só com algo acontecendo
    });
}

// O RmlUi 6.3 dispara o change de um seletor duas vezes por mudança (WidgetDropDown::OnValueChange chama SetSelection, que
// regrava o atributo value). Sem filtro, saíam dois /api/config simultâneos: o backup "original" podia ser feito do arquivo já
// alterado. Um pedido por chave e valor; enquanto ele não volta, a tela mostra o valor pedido (um /api/estado mais antigo
// não o desfaz).
std::map<std::string, std::string> g_config_pendente;
int g_config_pedidos = 0;
// REX-NATIVE-09: com o rex-settings.ini ilegível (legivel=false do backend) nada é gravado; volta ao normal quando ele fica legível
bool config_ilegivel() { const json::Valor& l = g_E["config"]["legivel"]; return !l.nulo() && !l.verdade(); }
const char* const DESCONHECIDO = "?";  // valor da opção "Valor desconhecido", nunca gravado
void gravar_config(const std::string& chave, const std::string& valor) {
    if (config_ilegivel() || valor == DESCONHECIDO) return;
    auto it = g_config_pendente.find(chave);
    if (it != g_config_pendente.end() && it->second == valor) return;
    g_config_pendente[chave] = valor;
    ++g_config_pedidos;
    g_back.pedir("/api/config", "{\"chave\":" + json::aspas(chave) + ",\"valor\":" + json::aspas(valor) + "}",
                 [chave, valor](bool ok, const json::Valor& d, const std::string& erro) {
                     auto p = g_config_pendente.find(chave);
                     if (p != g_config_pendente.end() && p->second == valor) g_config_pendente.erase(p);
                     if (ok) g_E.o["config"] = d, g_estado_aplicado = g_estado_pedido;  // estados pedidos antes são velhos
                     else aviso(erro);
                     render();  // em erro, volta ao valor real do arquivo
                 });
}

void jogar() {
    if (!g_estado) return;
    const json::Valor& ins = g_E["instalacao"];
    if (g_E["jogo"]["rodando"].verdade()) return aviso(t("msg.jogo_aberto"));
    if (!ins["pronto"].verdade()) {
        std::string p;
        for (const auto& x : ins["pendencias"].l) p += (p.empty() ? "" : " ") + x.str();
        selecionar_aba("jogar");
        return aviso(p);
    }
    g_back.pedir("/api/jogo/iniciar", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        aviso(ok ? tv("msg.jogo_iniciado", {{"pid", d["pid"].str()}}) : erro);
        if (ok) {
            json::Valor v;
            v.tipo = json::Valor::Tipo::booleano, v.b = true;
            g_E.o["jogo"].o["rodando"] = v;
            g_estado_aplicado = g_estado_pedido;
            sincronizar_pads();
        }
        atualizar_estado();
    });
}

void pedir_simples(const char* rota) {
    g_back.pedir(rota, "{}", [](bool ok, const json::Valor&, const std::string& erro) { if (!ok) aviso(erro); });
}

// ---------- aba Jogar, modal e diálogo de confirmação (REX-NATIVE-03, B2; app.js da v0.3.2) ----------
bool g_destino_editado = false, g_cancelando = false;
bool g_traduzindo = false;  // instalando ou removendo a tradução
bool g_importando = false;  // lendo o disco do primeiro Maximo
Uint32 g_evt_teste = 0;  // canal de teste (--teste): evento dos comandos do stdin
bool g_teste_mouse = false;  // o teste assumiu o mouse: só valem os eventos injetados (marca kMouseTeste)
constexpr SDL_MouseID kMouseTeste = 0x52455854;  // "REXT"
std::string g_teste_resposta;          // canal de teste (--teste)
Rml::Element* g_teste_alvo = nullptr;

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
    return "<strong>" + esc(f["titulo"].str()) + "<span class=\"selo\">" + esc(t("selo.dev")) + "</span></strong>" + esc(f["motivo"].str());
}

// Diálogo de confirmação: textos do catálogo (dlg.<chave>.titulo|texto|sim|nao), resposta por callback na thread gráfica.
struct {
    bool aberto = false;
    std::string chave;
    std::function<void(bool)> resposta;
    Rml::Element* anterior = nullptr;
} g_dlg;

void texto_dialogo() {
    texto("dialogo-titulo", t("dlg." + g_dlg.chave + ".titulo"));
    texto("dialogo-texto", t("dlg." + g_dlg.chave + ".texto"));
    texto("dialogo-sim-texto", t("dlg." + g_dlg.chave + ".sim"));
    texto("dialogo-nao-texto", t("dlg." + g_dlg.chave + ".nao"));
}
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
    texto_dialogo();
    classe("dialogo-caixa", "perigo", perigo);
    classe("dialogo", "visivel", true);
    if (auto* n = el("dialogo-nao")) n->Focus();
}
void modal(const std::string& titulo, const std::string& corpo_rml) {
    texto("modal-titulo", titulo);
    if (auto* c = el("modal-corpo")) c->SetInnerRML(corpo_rml), c->SetScrollTop(0);
    classe("modal", "visivel", true);
    if (auto* f = el("modal-fechar")) f->Focus();
}
bool modal_aberto() { return el("modal") && el("modal")->IsClassSet("visivel"); }

// Suporte (REX-NATIVE-14): constantes do código; nada disto vem de dado externo.
constexpr const char* kUrlKofi = "https://ko-fi.com/jubiyatogami";
constexpr const char* kUrlLivepix = "https://livepix.gg/jyjubileu";
std::string corpo_suporte() {
    return "<p>" + esc(t("suporte.texto")) + "</p>"
           "<div class=\"btn btn-primario\" id=\"btn-kofi\"><span>" + esc(t("suporte.kofi")) + "</span></div>"
           "<div class=\"btn btn-primario\" id=\"btn-livepix\"><span>" + esc(t("suporte.livepix")) + "</span></div>";
}
void abrir_url(const char* url) {
    if (!g_evt_teste) {
        SDL_OpenURL(url);
        return;
    }
    std::printf("[url] %s\n", url);  // --teste: nunca abre o navegador
    std::fflush(stdout);
}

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
    std::string itxt = ie == "ausente" ? t("jogar.iso_ausente") : ie == "verificando" ? t("jogar.iso_verificando") : iso["motivo"].str();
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
    // instalação portátil: a pasta é fixa (jogo\ ao lado do exe) e só é mostrada
    texto("j-destino", inst["destino"].str().empty() ? inst["destino_padrao"].str() : inst["destino"].str());
    const bool gravavel = !inst["gravavel"].nulo() ? inst["gravavel"].verdade() : true;
    texto("j-espaco", (inst["portatil"].verdade() ? t("jogar.portatil") + " " : std::string()) +
                          (inst["livre_mb"].nulo() ? std::string() : tv("jogar.espaco", {{"livre", num(inst["livre_mb"].num() / 1024, 1)},
                                                                                          {"necessario", inst["necessario_mb"].str()}}))
                          // variante leve (REX-NATIVE-14): avisa do que a instalação ainda vai baixar
                          + (inst["download_mb"].num() > 0 ? " · " + tv("jogar.download", {{"mb", inst["download_mb"].str()}}) : std::string()));
    // situação da instalação
    std::string msg = situacao_texto(sit);
    if (msg.empty()) msg = sit;
    if (ok) msg += " · " + nome_base(inst["base"].str()) + " · " + data_br(inst["fim"].str());
    if ((sit == "interrompida" || sit == "falhou") && !inst["rotulo"].str().empty()) msg += " " + tv("sit.etapa", {{"etapa", inst["rotulo"].str()}});
    if (!inst["erro"].str().empty() && !ok) msg += " " + inst["erro"].str();
    if (!inst["aviso"].str().empty()) msg += " " + inst["aviso"].str();
    if (!disponivel) msg = t("jogar.so_distribuicao");
    if (g_cancelando && andando) msg = t("jogar.cancelando");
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
    texto("j-inst-log", inst["log"].str().empty() ? "" : tv("jogar.log_completo", {{"log", inst["log"].str()}}));
    // botões conforme a situação (mesma tabela da v0.3.2)
    const std::pair<const char*, std::vector<std::string>> mostra[] = {
        {"btn-instalar", {"nao_instalado"}}, {"btn-retomar", {"interrompida", "falhou"}},
        {"btn-reparar", {"instalada", "interrompida", "falhou"}}, {"btn-reinstalar", {"instalada", "desconhecida", "falhou", "interrompida"}}};
    for (const auto& [id, sits] : mostra) {
        bool vis = false;
        for (const auto& x : sits) vis |= x == sit;
        classe(id, "oculto", !vis);
        classe(id, "desabilitado", !disponivel || rodando || !gravavel);
    }
    classe("btn-cancelar", "oculto", !andando);
    classe("btn-cancelar", "desabilitado", g_cancelando);
    // tradução (.xdelta)
    const std::string trad = E["traducao"]["nome"].str();
    texto("j-trad-estado", g_traduzindo ? t("trad.instalando") : trad.empty() ? t("trad.nenhuma") : "✔ " + trad);
    classe("j-trad-estado", "ok", !g_traduzindo && !trad.empty());
    classe("btn-traducao", "desabilitado", !ok || rodando || g_traduzindo);
    classe("btn-traducao-remover", "oculto", trad.empty());
    classe("btn-traducao-remover", "desabilitado", rodando || g_traduzindo);
    // Memory Card e execução
    texto("j-cartao", sv["cartao"].str().empty() ? "—" : sv["cartao"].str());
    texto("j-cartao-info", sv["cartao_existe"].verdade() ? tv("jogar.cartao_info", {{"mb", num(sv["tamanho"].num() / 1048576, 1)},
                                                                                     {"quando", sv["modificado"].str()}})
                                                         : t("jogar.cartao_vazio"));
    if (auto* f = el("futuro-saves_backup")) f->SetInnerRML(E["futuros"]["saves_backup"].nulo() ? "" : corpo_futuro(E["futuros"]["saves_backup"]));
    std::string pend;
    for (const auto& x : ins["pendencias"].l) pend += "<div>• " + esc(x.str()) + "</div>";
    if (auto* e = el("j-pendencias")) e->SetInnerRML(pend);
    classe("btn-jogar-2", "desabilitado", !pronto || rodando);
    texto("j-log", jogo["log"].str().empty() ? "" : tv("jogar.log_execucao", {{"log", jogo["log"].str()}}) +
                       (jogo["codigo_saida"].nulo() ? "" : " " + tv("jogar.saiu_codigo", {{"codigo", jogo["codigo_saida"].str()}})));
}

void verificar() {
    const std::string caminho = valor_input("j-iso");
    if (caminho.empty()) return aviso(t("msg.selecione_iso"));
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
void escolher_menu_arte() {  // caixa de arquivo do backend; a conversão para saves\menu-arte.png também é dele
    g_back.pedir("/api/menu_arte/escolher", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (!ok) return aviso(erro);
        if (!d["ok"].verdade() && !d["cancelado"].verdade()) aviso(d["erro"].str());
    });
}
void pedir_traducao(const char* rota, const std::string& corpo) {
    g_traduzindo = true;
    render_jogar();
    g_back.pedir(rota, corpo, [](bool ok, const json::Valor&, const std::string& erro) {
        g_traduzindo = false;
        if (!ok) aviso(erro);
        atualizar_estado();
    });
}
void escolher_traducao() {
    g_back.pedir("/api/traducao/escolher", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (!ok) return aviso(erro);
        if (!d["caminho"].str().empty()) pedir_traducao("/api/traducao/instalar", "{\"caminho\":" + json::aspas(d["caminho"].str()) + "}");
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
        g_cancelando = true;
        render_jogar();
        g_back.pedir("/api/instalacao/cancelar", "{}", [](bool ok, const json::Valor&, const std::string& erro) {
            g_cancelando = false;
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
// ---------- abas Gráficos, Controles e Mods (REX-NATIVE-03, B3; renderConfig do app.js da v0.3.2) ----------
// Rótulos e opções vêm do catálogo: rot.<chave>, opt.<chave>.<valor> (ver rotulo_opcao), pad.<id> (direcionais e ajustes).
const std::vector<const char*> GRAFICOS = {"aspect", "fmv_aspect", "menu_aspect", "scale", "fullscreen", "texture_pack", "sync", "renderer", "anisotropic",
    "anti_aliasing", "cas", "cas_strength", "fps", "hud_size", "scene_bars"};
const std::vector<const char*> ILUMINACAO = {"dyn_light", "bounce_light", "effect_light", "bloom_strength", "color_grade_strength", "fog", "particles", "water_reflection", "depth_of_field", "ao_mode", "ao_quality", "ao_intensity", "ao_radius", "ao_temporal"};
const std::vector<const char*> CAMERA = {"camera_mode"};
const std::vector<const char*> MODS = {"debug_menu", "sword_hud", "random_enemies", "sword_drops"};
const std::vector<const char*> CONTROLE = {"pad.deadzone", "pad.sensitivity", "pad.weapon_switch", "pad.invert_lx", "pad.invert_ly",
    "pad.invert_rx", "pad.invert_ry", "pad.invert_first_x", "pad.invert_first_y", "pad.rumble", "pad.icons", "pad.cross", "pad.circle", "pad.square", "pad.triangle", "pad.l1", "pad.r1", "pad.l2", "pad.r2",
    "pad.l3", "pad.r3", "pad.start", "pad.select", "pad.up", "pad.down", "pad.left", "pad.right"};
const std::vector<const char*> TECLADO = {"mouse_sensitivity", "mouse_invert_x", "mouse_invert_y", "mouse_invert_first_x", "mouse_invert_first_y"};
const std::vector<const char*> TECLAS = {  // na ordem do menu do jogo
    "left_up", "left_down", "left_left", "left_right", "walk", "cross", "interact", "square", "triangle", "r2", "circle", "r1",
    "l2", "weapon_1", "weapon_2", "weapon_3", "weapon_4", "weapon_next", "weapon_previous", "l1", "r3", "right_up", "right_down",
    "right_left", "right_right", "select", "start", "confirm", "back", "skip", "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    "l3"};
std::string g_captura;  // ação do teclado que espera a tecla nova ("" = nenhuma)

std::string nome_botao_ps2(const std::string& b) {  // vazio: o nome vem do catálogo
    static const std::map<std::string, std::string> nomes = {{"cross", "✕ Cross"}, {"circle", "○ Circle"}, {"square", "□ Square"},
        {"triangle", "△ Triangle"}, {"l1", "L1"}, {"r1", "R1"}, {"l2", "L2"}, {"r2", "R2"}, {"l3", "L3"}, {"r3", "R3"}, {"start", "Start"}, {"select", "Select"}};
    auto it = nomes.find(b);
    return it == nomes.end() ? "" : it->second;
}
std::string rotulo_config(const std::string& k) {
    if (k.rfind("pad.", 0) != 0) return t("rot." + k);
    const std::string nome = nome_botao_ps2(k.substr(4));
    return nome.empty() ? t(k) : nome;
}
std::string rotulo_tecla(const std::string& acao) {
    return acao.rfind("dpad_", 0) == 0 ? t("pad." + acao.substr(5)) : t("tecla." + acao);
}
std::string nome_tecla(int n) {
    if (n >= 1000) return t("mouse." + std::to_string(n));
    if (n == SDL_SCANCODE_ESCAPE) return "Esc";
    if (n == SDL_SCANCODE_RETURN) return "Enter";
    const char* nome = SDL_GetScancodeName(SDL_Scancode(n));
    return nome && *nome ? nome : std::to_string(n);
}

bool g_config_montada = false;

// ---------- aplicação do idioma do launcher (REX-NATIVE-13) ----------
// Cada elemento com data-t recebe o texto do catálogo; chave terminada em ".rml" tem marcação interna (sem escape).
void aplicar_textos() {
    if (!g.doc) return;
    Rml::ElementList l;
    g.doc->QuerySelectorAll(l, "[data-t]");
    for (auto* e : l) {
        const std::string k = e->GetAttribute<Rml::String>("data-t", ""), x = t(k);
        const bool rml = k.size() > 4 && k.compare(k.size() - 4, 4, ".rml") == 0;
        e->SetInnerRML(rml ? x : esc(x));
    }
    g_render = true;  // as mudanças programáticas dos seletores não gravam nada
    if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(el("sel-aspect"))) {  // opções do painel do Início
        const std::string atual = s->GetValue();
        s->RemoveAll();
        for (const char* v : {"16:9", "4:3"}) s->Add(rotulo_opcao("aspect", v), v);
        if (!atual.empty()) s->SetValue(atual);
    }
    if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(el("sel-idioma-launcher")))
        if (s->GetValue() != g_idioma) s->SetValue(g_idioma);
    g_render = false;
}
// Troca o idioma ativo e refaz o que depende dele; quem chama refaz o render() do estado (aqui ele pode estar em andamento).
void aplicar_idioma(const std::string& novo) {
    g_idioma = novo;
    if (!g.doc) return;
    fechar_lista(false);
    g_render = true;
    Rml::ElementList cs;
    g.doc->QuerySelectorAll(cs, "[data-chave]");
    for (auto* e : cs)  // a opção "Valor desconhecido" é refeita no idioma novo pelo render_config
        if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(e))
            for (int i = 0; i < s->GetNumOptions(); ++i)
                if (s->GetOption(i)->GetAttribute<Rml::String>("value", "") == DESCONHECIDO) {
                    s->Remove(i);
                    break;
                }
    g_render = false;
    g_config_montada = false;  // linhas de Gráficos são montadas uma vez: refaz com os rótulos novos
    aplicar_textos();
    if (g_dlg.aberto) texto_dialogo();
}
// Escolha no seletor do rodapé: aplica na hora, grava no backend (launcher-settings.json) e pede o estado já traduzido.
void mudar_idioma(const std::string& novo) {
    aplicar_idioma(novo);
    if (g_estado) render();
    if (g.sem_backend) return;
    ++g_idioma_pedidos;
    g_back.pedir("/api/idioma", "{\"idioma\":" + json::aspas(novo) + "}", [](bool ok, const json::Valor&, const std::string& erro) {
        --g_idioma_pedidos;
        if (!ok) aviso(erro);
        g_estado_aplicado = g_estado_pedido;  // estados pedidos antes da troca ainda trazem as mensagens do idioma antigo
        atualizar_estado();
    });
}

void html_se_mudou(const char* id, const std::string& rml) {  // não refaz o layout (nem perde o foco) sem mudança
    if (auto* e = el(id)) if (e->GetInnerRML() != rml) e->SetInnerRML(rml);
}
void render_config() {
    const json::Valor &c = g_E["config"], &v = c["valores"], &esq = c["esquema"];
    const bool rodando = g_E["jogo"]["rodando"].verdade(), ilegivel = config_ilegivel(), sem_jogo = c["sem_jogo"].verdade(),
               travado = rodando || ilegivel || sem_jogo, importado = g_E["encantamentos"]["pronto"].verdade();
    for (const char* pg : {"g", "c", "m"}) {  // sem o jogo, o aviso ocupa o lugar da introdução
        if (auto* e = el((std::string(pg) + "-instale").c_str())) e->SetProperty("display", sem_jogo ? "block" : "none");
        if (auto* e = el((std::string(pg) + "-intro").c_str())) e->SetProperty("display", sem_jogo ? "none" : "block");
    }
    g_render = true;  // as mudanças feitas aqui não gravam nada
    const auto valor = [&](const std::string& k) {  // o do arquivo ou, sem a linha, o padrão do jogo
        const std::string x = k.rfind("pad.", 0) == 0 ? c["controle"][k.substr(4)].str() : v[k].str();
        return x.empty() ? esq[k]["padrao"].str() : x;
    };
    if (!g_config_montada && !esq.nulo()) {  // linhas editáveis montadas uma vez: o seletor aberto sobrevive às atualizações
        const auto linhas = [&](const std::vector<const char*>& chaves) {
            std::string r;
            for (const std::string k : chaves) {
                const std::string ajuda = tem_texto("ajuda." + k) ? "<div class=\"nota\">" + esc(t("ajuda." + k)) + "</div>" : "";
                r += "<div class=\"linha\"><div class=\"rotulo\">" + esc(rotulo_config(k)) + "</div>";
                if (esq[k]["tipo"].str() == "flag") {
                    r += "<div class=\"chave\" data-chave=\"" + k + "\" data-on=\"on\" data-off=\"off\"/>";
                    if (k == "sword_drops") r += "<div class=\"btn\" id=\"btn-encantamentos\"/>";  // no lugar da chave, até importar
                    r += "</div>" + ajuda;
                    continue;
                }
                r += "<select data-chave=\"" + k + "\">";
                for (const auto& o : esq[k]["valores"].l)
                    r += "<option value=\"" + esc(o.str()) + "\">" + esc(rotulo_opcao(k, o.str())) + "</option>";
                r += "</select>";
                if (k == "menu_aspect") r += "<div class=\"btn\" id=\"btn-menu-arte\"><span>" + esc(t("cfg.menu_arte.escolher")) + "</span></div>";
                r += "</div>" + ajuda;
            }
            return r;
        };
        std::string teclas = linhas(TECLADO);
        for (const std::string a : TECLAS)
            teclas += "<div class=\"linha\"><div class=\"rotulo\">" + esc(rotulo_tecla(a)) + "</div><div class=\"btn tecla\" id=\"tecla-" + a + "\" data-tecla=\"" + a + "\"/></div>";
        const auto restaurar = [](const char* grupo) {
            return "<div class=\"linha\"><div class=\"rotulo\">" + esc(t(std::string("cfg.restaurar_") + grupo)) + "</div><div class=\"btn tecla\" data-restaurar=\"" +
                   grupo + "\"><span>" + esc(t("dlg.restaurar.sim")) + "</span></div></div>";
        };
        const std::pair<const char*, std::string> grades[] = {{"g-editaveis", linhas(GRAFICOS)}, {"g-iluminacao", linhas(ILUMINACAO) + restaurar("iluminacao") + restaurar("tudo")},
            {"m-mods", linhas(MODS)}, {"c-camera", linhas(CAMERA)}, {"c-controle", linhas(CONTROLE) + restaurar("controle")}, {"c-teclado", teclas + restaurar("teclado")}};
        for (const auto& [id, rml] : grades)
            if (auto* e = el(id)) e->SetInnerRML(rml), g_config_montada = true;
    }
    // valores de todos os controles (painel do Início e Gráficos), como o renderConfig da v0.3.2; travados com o jogo aberto
    Rml::ElementList cs;
    g.doc->QuerySelectorAll(cs, "[data-chave]");
    for (auto* e : cs) {
        const std::string k = e->GetAttribute<Rml::String>("data-chave", "");
        const auto pend = g_config_pendente.find(k);
        const std::string val = pend != g_config_pendente.end() ? pend->second : valor(k);
        if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(e)) {
            // .ini ilegível: "Valor desconhecido" em vez da primeira opção (que parecia o valor real); some quando volta a ler
            int desc = -1;
            for (int i = 0; i < s->GetNumOptions(); ++i)
                if (s->GetOption(i)->GetAttribute<Rml::String>("value", "") == DESCONHECIDO) desc = i;
            if (ilegivel && desc < 0) s->Add(t("msg.valor_desconhecido"), DESCONHECIDO);
            if (!ilegivel && desc >= 0) s->Remove(desc);
            std::string x = ilegivel ? std::string(DESCONHECIDO) : val;
            const auto& aceitos = esq[k]["valores"].l;
            if (!ilegivel && std::none_of(aceitos.begin(), aceitos.end(), [&](const json::Valor& o) { return o.str() == x; })) {
                const bool numero = !x.empty() && x.find_first_not_of("0123456789") == std::string::npos && !aceitos.empty() &&
                                    aceitos.back().str().find_first_not_of("0123456789") == std::string::npos;
                if (!numero) x = esq[k]["padrao"].str();  // desconhecido: o jogo usa o padrão
                else {  // número entre dois passos (o arquivo aceita): entra na lista como está
                    bool tem = false;
                    for (int i = 0; i < s->GetNumOptions(); ++i) tem = tem || s->GetOption(i)->GetAttribute<Rml::String>("value", "") == x;
                    if (!tem) s->Add(esc(rotulo_opcao(k, x)), x);
                }
            }
            if (ilegivel && s->IsSelectBoxVisible()) s->CancelSelectBox();
            if (!s->IsSelectBoxVisible() && s->GetValue() != x) s->SetValue(x);
            s->SetClass("desabilitado", travado);
            if (travado) s->SetAttribute("disabled", "");
            else s->RemoveAttribute("disabled");
        } else if (e->IsClassSet("chave")) {
            e->SetClass("ligada", !ilegivel && (k == "sync" ? val != "immediate" : val == e->GetAttribute<Rml::String>("data-on", "")));
            e->SetClass("desabilitada", travado);
            if (k == "sword_drops") e->SetProperty("display", importado ? "block" : "none");
        }
    }
    if (auto* b = el("btn-encantamentos")) {
        b->SetProperty("display", importado ? "none" : "inline-flex");
        const std::string x = "<span>" + esc(t(g_importando ? "enc.importando" : "enc.importar")) + "</span>";
        if (b->GetInnerRML() != x) b->SetInnerRML(x);
        b->SetClass("desabilitado", travado || g_importando);
    }
    if (auto* b = el("btn-menu-arte")) b->SetProperty("display", v["menu_aspect"].str() == "art" ? "inline-flex" : "none");  // só com "4:3 com arte"
    g_render = false;
    // REX-NATIVE-05: um rex-settings.ini ilegível (ACL) não derruba o estado; o caminho vem com o aviso do backend
    texto("g-ini", (c["arquivo"].str().empty() ? "rex-settings.ini" : c["arquivo"].str()) + (c["aviso"].str().empty() ? "" : " — " + c["aviso"].str()));
    Rml::ElementList ts;
    g.doc->QuerySelectorAll(ts, "[data-tecla]");
    for (auto* e : ts) {
        const std::string a = e->GetAttribute<Rml::String>("data-tecla", "");
        std::string x;
        for (const auto& n : c["teclas"][a].l) x += (x.empty() ? "" : ", ") + nome_tecla(int(n.num()));
        x = "<span>" + esc(a == g_captura ? t("ctrl.aperte") : ilegivel ? t("msg.valor_desconhecido") : x.empty() ? "—" : x) + "</span>";
        if (e->GetInnerRML() != x) e->SetInnerRML(x);
        e->SetClass("capturando", a == g_captura);
        e->SetClass("desabilitado", travado);
    }
    g.doc->QuerySelectorAll(ts, "[data-restaurar]");
    for (auto* e : ts)
        if (e->HasAttribute("data-restaurar")) e->SetClass("desabilitado", travado);
}

void importar_encantamentos() {
    g_back.pedir("/api/encantamentos/escolher", "{}", [](bool ok, const json::Valor& d, const std::string& erro) {
        if (!ok) return aviso(erro);
        if (d["caminho"].str().empty()) return;
        g_importando = true;
        render_config();
        g_back.pedir("/api/encantamentos/importar", "{\"caminho\":" + json::aspas(d["caminho"].str()) + "}", [](bool ok, const json::Valor&, const std::string& erro) {
            g_importando = false;
            aviso(ok ? t("enc.pronto") : erro);
            atualizar_estado();
        });
    });
}

// ---------- navegação por controle (SDL3 gamepad) e pelas setas (B3) ----------
// Navegação espacial própria: o nav: auto do RmlUi não entra nas páginas com rolagem. O destaque só aparece com
// body.navegando, que o mouse desliga. Com o jogo aberto, o launcher fecha os controles e ignora os eventos deles.
std::vector<SDL_Gamepad*> g_pads;
bool g_pad_iniciado = false, g_forcar_jogo = false;
Uint64 g_pad_t0 = 0;
struct { int dir = -1; Uint64 prox = 0; } g_rep;  // direção mantida (0 cima, 1 baixo, 2 esquerda, 3 direita)
int g_eixo = -1;
struct { Rml::ElementFormControlSelect* sel = nullptr; int realce = -1; } g_lista;  // seletor aberto pelo controle

void trocar_musica() {
    if (musica::listar().empty()) {  // nada para tocar: abre a pasta onde o jogador põe as músicas
        std::string p = "file:///" + g.musicas;
        std::replace(p.begin(), p.end(), '\\', '/');
        return abrir_url(p.c_str());
    }
    g_musica = !g_musica;
    ++g_musica_pedidos;
    g_back.pedir("/api/musica", std::string("{\"ligada\":") + (g_musica ? "true" : "false") + "}", [](bool ok, const json::Valor&, const std::string& erro) {
        --g_musica_pedidos;
        g_estado_aplicado = g_estado_pedido;  // um estado pedido antes ainda traz a escolha antiga
        if (!ok) aviso(erro);
        atualizar_estado();
    });
    render();
}

bool jogo_rodando() { return g_forcar_jogo || (g_estado && g_E["jogo"]["rodando"].verdade()); }
void navegando(bool on) {
    if (g.doc && g.doc->IsClassSet("navegando") != on) g.doc->SetClass("navegando", on);
}
void marcar_realce() {
    for (int i = 0; g_lista.sel && i < g_lista.sel->GetNumOptions(); ++i)
        if (auto* o = g_lista.sel->GetOption(i)) o->SetClass("realce", i == g_lista.realce);
}
void fechar_lista(bool aplicar) {
    auto* s = g_lista.sel;
    if (!s) return;
    const int i = g_lista.realce;
    g_lista.realce = -1;
    marcar_realce();
    g_lista = {};
    if (aplicar && i >= 0 && i != s->GetSelection()) {
        s->SetSelection(i);  // dispara o change: grava no rex-settings.ini como o mouse
        s->HideSelectBox();
    } else {
        s->CancelSelectBox();
    }
}
void sincronizar_pads() {
    if (!g_pad_iniciado) return;
    if (jogo_rodando()) {
        for (auto* p : g_pads) SDL_CloseGamepad(p);
        g_pads.clear(), g_rep.dir = -1, g_eixo = -1;
        fechar_lista(false);
        return;
    }
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n; ++i)
        if (!SDL_GetGamepadFromID(ids[i]))
            if (auto* p = SDL_OpenGamepad(ids[i])) {
                g_pads.push_back(p);
                // analógico já inclinado ao abrir (ex.: ao fechar o jogo) só conta depois de voltar ao centro
                const float x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.f, y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.f;
                if (std::max(std::fabs(x), std::fabs(y)) > 0.6f) g_eixo = std::fabs(x) > std::fabs(y) ? (x < 0 ? 2 : 3) : (y < 0 ? 0 : 1);
            }
    SDL_free(ids);
}
void pad_conectado(SDL_JoystickID id) {
    if (jogo_rodando()) return;
    const bool ja = SDL_GetGamepadFromID(id) != nullptr;
    sincronizar_pads();
    SDL_Gamepad* p = SDL_GetGamepadFromID(id);
    if (!ja && p && SDL_GetTicks() - g_pad_t0 > 1500) aviso(tv("msg.controle_on", {{"nome", SDL_GetGamepadName(p) ? SDL_GetGamepadName(p) : "?"}}));
}
void pad_removido(SDL_JoystickID id) {
    SDL_Gamepad* p = SDL_GetGamepadFromID(id);
    if (!p) return;
    g_pads.erase(std::remove(g_pads.begin(), g_pads.end(), p), g_pads.end());
    SDL_CloseGamepad(p);
    g_rep.dir = -1, g_eixo = -1;
    fechar_lista(false);
    aviso(t("msg.controle_off"));
}

Rml::Element* foco_atual() {
    auto* f = g.ctx->GetFocusElement();
    return f && f != g.doc ? f : nullptr;
}
Rml::Element* aba_atual() {
    Rml::ElementList abas;
    g.doc->GetElementsByClassName(abas, "aba");
    for (auto* a : abas) if (a->IsClassSet("atual")) return a;
    return abas.empty() ? nullptr : abas[0];
}
Rml::Element* foco_padrao() { return g_dlg.aberto ? el("dialogo-nao") : modal_aberto() ? el("modal-fechar") : aba_atual(); }
void candidatos(Rml::ElementList& out) {  // só a camada de cima: diálogo, modal ou a tela
    Rml::Element* raiz = el(g_dlg.aberto ? "dialogo" : modal_aberto() ? "modal" : "tela");
    if (!raiz) return;
    Rml::ElementList todos;
    raiz->QuerySelectorAll(todos, ".aba, .btn, select, .chave, input, .link, .link-vermelho, .abrir, .botao-jogar");
    for (auto* e : todos) {
        if (!e->IsVisible(true) || e->IsClassSet("desabilitado") || e->IsClassSet("desabilitada") || e->HasAttribute("disabled")) continue;
        const auto t = e->GetBox().GetSize(Rml::BoxArea::Border);
        if (t.x > 0 && t.y > 0) out.push_back(e);
    }
}
void focar(Rml::Element* e) {
    if (!e) return;
    e->Focus();
    e->ScrollIntoView(false);
    if (e->IsClassSet("aba")) selecionar_aba(e->GetAttribute<Rml::String>("data-pagina", "inicio"));  // como as setas da v0.3.2
}
void mover(int dir) {
    navegando(true);
    if (g_lista.sel && !g_lista.sel->IsSelectBoxVisible()) g_lista = {};  // o mouse fechou a lista
    if (g_lista.sel) {
        if (dir > 1) return;
        g_lista.realce = std::clamp(g_lista.realce + (dir == 0 ? -1 : 1), 0, g_lista.sel->GetNumOptions() - 1);
        marcar_realce();
        if (auto* o = g_lista.sel->GetOption(g_lista.realce)) o->ScrollIntoView(false);
        return;
    }
    if (auto* t = el("modal-corpo"); t && dir < 2 && !g_dlg.aberto && modal_aberto() && t->GetScrollHeight() > t->GetClientHeight() + 1)
        return t->SetScrollTop(t->GetScrollTop() + (dir == 0 ? -60.f : 60.f) * g.escala);  // setas e controle rolam o texto
    Rml::ElementList c;
    candidatos(c);
    Rml::Element* f = foco_atual();
    if (!f || std::find(c.begin(), c.end(), f) == c.end()) return focar(foco_padrao());
    if (f->IsClassSet("aba") && dir >= 2) {  // na barra de abas, esquerda e direita só andam entre as abas
        Rml::ElementList abas;
        g.doc->GetElementsByClassName(abas, "aba");
        const int i = int(std::find(abas.begin(), abas.end(), f) - abas.begin()) + (dir == 2 ? -1 : 1);
        if (i >= 0 && i < int(abas.size())) focar(abas[i]);
        return;
    }
    const auto pf = f->GetAbsoluteOffset(Rml::BoxArea::Border), tf = f->GetBox().GetSize(Rml::BoxArea::Border);
    const bool vert = dir < 2;
    const float sinal = dir == 0 || dir == 2 ? -1.f : 1.f, minimo = 4.f * g.escala;
    Rml::Element* melhor = nullptr;
    float nota = 1e30f;
    for (auto* e : c) {
        if (e == f) continue;
        const auto pe = e->GetAbsoluteOffset(Rml::BoxArea::Border), te = e->GetBox().GetSize(Rml::BoxArea::Border);
        const float dx = (pe.x + te.x / 2) - (pf.x + tf.x / 2), dy = (pe.y + te.y / 2) - (pf.y + tf.y / 2);
        const float prim = sinal * (vert ? dy : dx);
        if (prim <= minimo) continue;
        // o alvo tem de começar além da borda do atual (sem isso, a chave da linha de baixo ganhava do vizinho da direita)
        const float borda = dir == 0 ? pf.y - (pe.y + te.y) : dir == 1 ? pe.y - (pf.y + tf.y) : dir == 2 ? pf.x - (pe.x + te.x)
                                                                                                    : pe.x - (pf.x + tf.x);
        if (borda < -minimo) continue;
        // distância lateral: zero quando as faixas se sobrepõem (mesma linha ou coluna)
        const float a0 = vert ? pf.x : pf.y, a1 = a0 + (vert ? tf.x : tf.y), b0 = vert ? pe.x : pe.y, b1 = b0 + (vert ? te.x : te.y);
        const float lat = std::max(0.f, std::max(a0 - b1, b0 - a1));
        const float n = f->IsClassSet("aba") ? prim + .1f * lat  // da aba para a página: a primeira linha
                                             : prim + 3.f * lat + (lat > 0 ? 400.f * g.escala : 0.f);  // mesma linha ou coluna primeiro
        if (n < nota) nota = n, melhor = e;
    }
    if (melhor) focar(melhor);
}
void abrir_lista(Rml::ElementFormControlSelect* s) {
    s->ShowSelectBox();
    g_lista.sel = s, g_lista.realce = std::max(0, s->GetSelection());
    marcar_realce();
}
void pad_confirmar() {
    navegando(true);
    if (g_lista.sel && !g_lista.sel->IsSelectBoxVisible()) g_lista = {};
    if (g_lista.sel) return fechar_lista(true);
    Rml::Element* f = foco_atual();
    Rml::ElementList c;
    candidatos(c);
    if (!f || std::find(c.begin(), c.end(), f) == c.end()) return focar(foco_padrao());
    if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(f)) return abrir_lista(s);
    if (f->GetId() == "j-iso") return procurar_iso();  // sem teclado: o seletor nativo
    f->Click();  // mesmo caminho do mouse (diálogo, modal, abas, botões, chaves)
}
void pad_voltar() {
    navegando(true);
    if (g_lista.sel && !g_lista.sel->IsSelectBoxVisible()) g_lista = {};
    if (g_lista.sel) return fechar_lista(false);
    if (g_dlg.aberto) return fechar_dialogo(false);
    if (modal_aberto()) {
        classe("modal", "visivel", false);
        return focar(aba_atual());
    }
    Rml::Element* f = foco_atual();
    if (f && !f->IsClassSet("aba")) return focar(aba_atual());
    if (g.pagina != "inicio") {
        selecionar_aba("inicio");
        focar(aba_atual());
    }
}
void pad_trocar_aba(int passo) {
    if (g_lista.sel || g_dlg.aberto || modal_aberto()) return;
    navegando(true);
    Rml::ElementList abas;
    g.doc->GetElementsByClassName(abas, "aba");
    const auto it = std::find(abas.begin(), abas.end(), aba_atual());
    if (abas.empty() || it == abas.end()) return;
    const int n = int(abas.size());
    focar(abas[(int(it - abas.begin()) + passo + n) % n]);
}
void pad_botao(Uint8 b, bool baixo) {
    int dir = b == SDL_GAMEPAD_BUTTON_DPAD_UP ? 0 : b == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : b == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? 2
            : b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? 3 : -1;
    if (!baixo) {
        if (dir >= 0 && g_rep.dir == dir) g_rep.dir = -1;
        return;
    }
    if (dir >= 0) {
        mover(dir);
        g_rep.dir = dir, g_rep.prox = SDL_GetTicks() + 400;
    } else if (b == SDL_GAMEPAD_BUTTON_SOUTH) pad_confirmar();
    else if (b == SDL_GAMEPAD_BUTTON_EAST) pad_voltar();
    else if (b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) pad_trocar_aba(-1);
    else if (b == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) pad_trocar_aba(1);
}
void pad_eixo(const SDL_GamepadAxisEvent& a) {  // analógico esquerdo como direcional, com histerese
    if (a.axis != SDL_GAMEPAD_AXIS_LEFTX && a.axis != SDL_GAMEPAD_AXIS_LEFTY) return;
    SDL_Gamepad* p = SDL_GetGamepadFromID(a.which);
    if (!p) return;
    const float x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.f, y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.f;
    const float m = std::max(std::fabs(x), std::fabs(y));
    int d = m > 0.6f ? (std::fabs(x) > std::fabs(y) ? (x < 0 ? 2 : 3) : (y < 0 ? 0 : 1)) : -1;
    if (d == g_eixo || (d < 0 && m > 0.35f)) return;
    if (g_eixo >= 0 && g_rep.dir == g_eixo) g_rep.dir = -1;
    g_eixo = d;
    if (d >= 0) mover(d), g_rep.dir = d, g_rep.prox = SDL_GetTicks() + 400;
}
void pad_repetir() {
    if (g_rep.dir < 0 || SDL_GetTicks() < g_rep.prox) return;
    if (jogo_rodando()) return void(g_rep.dir = -1);
    mover(g_rep.dir);
    g_rep.prox = SDL_GetTicks() + 110;
}

// Roteiro de teste (--roteiro-controle): joystick virtual do SDL com o layout de gamepad (botões na ordem do SDL_GamepadButton).
struct {
    std::vector<std::string> passos;
    size_t i = 0;
    int fase = 0, espera = 0;
    SDL_JoystickID id = 0;
    SDL_Joystick* j = nullptr;
    int botao = -1, eixo = -1;
    bool fim = false;
} g_rot;
std::string descrever(Rml::Element* e) {
    if (!e) return "-";
    if (e->IsClassSet("aba")) return "aba:" + e->GetAttribute<Rml::String>("data-pagina", "");
    if (!e->GetId().empty()) return "#" + e->GetId();
    if (e->HasAttribute("data-chave")) return e->GetTagName() + ":" + e->GetAttribute<Rml::String>("data-chave", "");
    return e->GetTagName() + "." + e->GetClassNames();
}
void roteiro_passo() {
    if (g_rot.i >= g_rot.passos.size() || !g_estado) return;
    if (g_rot.espera > 0) return void(--g_rot.espera);
    const std::string& p = g_rot.passos[g_rot.i];
    if (g_rot.fase == 0) {
        g_rot.botao = -1, g_rot.eixo = -1;
        const std::pair<const char*, int> nomes[] = {{"cima", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"baixo", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
            {"esq", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dir", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}, {"a", SDL_GAMEPAD_BUTTON_SOUTH},
            {"b", SDL_GAMEPAD_BUTTON_EAST}, {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}};
        for (const auto& [n, b] : nomes) if (p == n) g_rot.botao = b;
        if (p == "conectar" && !g_rot.j) {
            SDL_VirtualJoystickDesc d;
            SDL_INIT_INTERFACE(&d);
            d.type = SDL_JOYSTICK_TYPE_GAMEPAD, d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
            d.name = "Controle virtual ReX";
            g_rot.id = SDL_AttachVirtualJoystick(&d);
            g_rot.j = g_rot.id ? SDL_OpenJoystick(g_rot.id) : nullptr;
            // 1ª leitura neutra: o SDL guarda o primeiro valor do eixo como repouso e o reenvia na remoção
            if (g_rot.j) SDL_SetJoystickVirtualAxis(g_rot.j, SDL_GAMEPAD_AXIS_LEFTX, 1), SDL_SetJoystickVirtualAxis(g_rot.j, SDL_GAMEPAD_AXIS_LEFTY, 1);
            if (!g_rot.j) std::printf("[controle] erro: %s\n", SDL_GetError());
        } else if (p == "desconectar" && g_rot.j) {
            SDL_CloseJoystick(g_rot.j), g_rot.j = nullptr;
            SDL_DetachVirtualJoystick(g_rot.id);
        } else if (p == "jogo1" || p == "jogo0") {
            g_forcar_jogo = p == "jogo1";
            sincronizar_pads();
        } else if (p.rfind("tecla-", 0) == 0 || p == "mouse") {  // teclado e mouse empurrados na fila do SDL
            SDL_Event e{};
            if (p == "mouse") {
                e.type = SDL_EVENT_MOUSE_MOTION, e.motion.windowID = SDL_GetWindowID(g.janela), e.motion.x = 5, e.motion.y = 300;
            } else {
                const std::string k = p.substr(6);
                e.type = SDL_EVENT_KEY_DOWN, e.key.windowID = SDL_GetWindowID(g.janela), e.key.down = true;
                e.key.key = k == "cima" ? SDLK_UP : k == "baixo" ? SDLK_DOWN : k == "esq" ? SDLK_LEFT : k == "dir" ? SDLK_RIGHT
                          : k == "enter" ? SDLK_RETURN : k == "esc" ? SDLK_ESCAPE : SDLK_TAB;
            }
            SDL_PushEvent(&e);
        } else if (p == "dialogo") {
            confirmar("reinstalar", false, [](bool sim) { std::printf("[controle] resposta=%d\n", int(sim)); });
        } else if (p == "modal") {
            modal(t("notas.titulo"), t("notas.corpo.rml"));
        } else if (p == "eixo-dir" && g_rot.j) {
            SDL_SetJoystickVirtualAxis(g_rot.j, SDL_GAMEPAD_AXIS_LEFTX, 32767), g_rot.eixo = SDL_GAMEPAD_AXIS_LEFTX;
        }
        if (g_rot.botao >= 0 && g_rot.j) SDL_SetJoystickVirtualButton(g_rot.j, g_rot.botao, true);
        g_rot.fase = 1, g_rot.espera = 3;
    } else if (g_rot.fase == 1) {
        if (g_rot.botao >= 0 && g_rot.j) SDL_SetJoystickVirtualButton(g_rot.j, g_rot.botao, false);
        if (g_rot.eixo >= 0 && g_rot.j) SDL_SetJoystickVirtualAxis(g_rot.j, g_rot.eixo, 0);
        g_rot.fase = 2, g_rot.espera = 6;
    } else {
        std::string lista = "-";
        if (g_lista.sel) lista = descrever(g_lista.sel) + "@" + std::to_string(g_lista.realce);
        auto* s1 = dynamic_cast<Rml::ElementFormControlSelect*>(foco_atual());
        std::printf("[controle] %s foco=%s aba=%s lista=%s valor=%s dialogo=%d modal=%d pads=%d navegando=%d\n", p.c_str(),
                    descrever(foco_atual()).c_str(), g.pagina.c_str(), lista.c_str(), s1 ? s1->GetValue().c_str() : "-", int(g_dlg.aberto),
                    int(modal_aberto()), int(g_pads.size()), int(g.doc->IsClassSet("navegando")));
        std::fflush(stdout);
        g_rot.fase = 0, ++g_rot.i, g_rot.espera = 2;
        if (g_rot.i == g_rot.passos.size()) g_rot.fim = true;
    }
}

// Teclado da camada de cima: diálogo (Esc = não, Tab entre os botões, Enter/Espaço ativa) e modal (Esc fecha).
bool tecla_camada(SDL_Keycode k) {
    const int seta = k == SDLK_UP ? 0 : k == SDLK_DOWN ? 1 : k == SDLK_LEFT ? 2 : k == SDLK_RIGHT ? 3 : -1;
    if (seta >= 0 || k == SDLK_TAB) navegando(true);
    if (seta >= 0) {
        auto* f = g.ctx->GetFocusElement();
        const bool campo = f && (f->GetTagName() == "input" || f->GetTagName() == "select");
        if (g_dlg.aberto || g_lista.sel || !campo) return mover(seta), true;
    }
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

// Tecla nova de uma ação do jogo: a próxima tecla, botão ou giro do mouse, como no menu do jogo. Esc ou o controle desistem.
bool capturar_tecla(const SDL_Event& ev) {
    if (g_captura.empty()) return false;
    if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.repeat) return true;  // o Enter segurado que abriu a captura
    int n = 0;
    if (ev.type == SDL_EVENT_KEY_DOWN) n = ev.key.scancode == SDL_SCANCODE_ESCAPE ? -1 : int(ev.key.scancode);
    else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) n = 999 + ev.button.button;  // esquerdo 1000, meio, direito, X1, X2
    else if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0) n = ev.wheel.y > 0 ? 1010 : 1011;
    else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) n = -1;
    if (!n) return false;
    const std::string acao = g_captura;
    g_captura.clear();
    if (n > 0) gravar_config("key." + acao, std::to_string(n));
    render();
    return true;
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
            if (id == "dialogo-sim") return fechar_dialogo(true);
            if (id == "dialogo-nao") return fechar_dialogo(false);
            if (g_dlg.aberto) continue;  // sobe até #dialogo-sim/#dialogo-nao: o alvo pode ser o <span> do rótulo
            if (id == "modal-fechar") return classe("modal", "visivel", false);
            if (id == "btn-kofi") return abrir_url(kUrlKofi);
            if (id == "btn-livepix") return abrir_url(kUrlLivepix);
            if (modal_aberto()) continue;
            if (e->IsClassSet("aba")) return selecionar_aba(e->GetAttribute<Rml::String>("data-pagina", "inicio"));  // nunca sob diálogo ou modal
            if (g_E["config"]["sem_jogo"].verdade() && (e->HasAttribute("data-chave") || e->HasAttribute("data-tecla") || e->HasAttribute("data-restaurar")))
                return aviso(t("cfg.instale_primeiro"));
            if (e->IsClassSet("desabilitado") && (e->IsClassSet("btn") || e->IsClassSet("botao-jogar"))) return;
            if (id == "btn-jogar" || id == "btn-jogar-2") return jogar();
            if (id == "btn-abrir-saves-2") return pedir_simples("/api/saves/abrir");
            if (id == "btn-procurar") return procurar_iso();
            if (id == "btn-menu-arte") return escolher_menu_arte();
            if (id == "btn-traducao") return escolher_traducao();
            if (id == "btn-encantamentos") return importar_encantamentos();
            if (id == "btn-traducao-remover") return pedir_traducao("/api/traducao/remover", "{}");
            if (id == "btn-verificar") return verificar();
            if (id == "btn-cancelar") return cancelar_instalacao();
            if (e->HasAttribute("data-tecla")) {
                if (!g_estado || e->IsClassSet("desabilitado")) return;
                g_captura = e->GetAttribute<Rml::String>("data-tecla", "");
                return render();
            }
            if (e->HasAttribute("data-restaurar")) {
                const std::string grupo = e->GetAttribute<Rml::String>("data-restaurar", "");
                return confirmar("restaurar", false, [grupo](bool sim) { if (sim) gravar_config("restaurar", grupo); });
            }
            if (e->HasAttribute("data-modo")) return iniciar_instalacao(e->GetAttribute<Rml::String>("data-modo", ""));
            if (id == "btn-notas") return modal(t("notas.titulo"), t("notas.corpo.rml"));
            if (id == "btn-suporte") return modal(t("suporte.titulo"), corpo_suporte());
            if (id == "btn-abrir-saves") return pedir_simples("/api/saves/abrir");
            if (id == "btn-musica") return trocar_musica();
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
        if (e && e->GetId() == "sel-idioma-launcher") {  // idioma do launcher: nunca vai para o rex-settings.ini; o change vem duplicado
            const std::string novo = ev.GetParameter<Rml::String>("value", "");
            if (!g_render && idioma_valido(novo) && novo != g_idioma) mudar_idioma(novo);
            return;
        }
        if (e && e->GetId() == "j-destino" && !g_render) g_destino_editado = true;
        if (g_evt_teste && e && e->HasAttribute("data-chave"))  // diagnóstico (--teste): cada change de um seletor
            std::printf("[change] %s=%s render=%d estado=%d t=%llu\n", e->GetAttribute<Rml::String>("data-chave", "").c_str(),
                        ev.GetParameter<Rml::String>("value", "").c_str(), int(g_render), int(g_estado), (unsigned long long)SDL_GetTicks()),
                std::fflush(stdout);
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
    g_config_montada = false, g_captura.clear(), g_lista = {}, g_dlg.anterior = nullptr, g_teste_alvo = nullptr;  // F5: elementos novos
    carregar_catalogos();  // F5 também relê os catálogos (editar ui-rml\idiomas sem recompilar)
    aplicar_textos();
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


// ---------- canal de teste (--teste, REX-NATIVE-03 B4): o lugar do CDP do WebView2 nos testes de janela ----------
// Cada linha do stdin é um comando; cada resposta é uma linha "[teste] {json}" no stdout. Sem rede: só os pipes do teste.
//   estado | clicar <id> | aba <pagina> | focar <id> | valor <id> <texto> | tecla tab|esc|enter|espaco | atualizar
std::mutex g_teste_mx;
std::deque<std::string> g_teste_fila;

void teste_leitor() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    std::string buf;
    char b[4096];
    DWORD n = 0;
    while (ReadFile(in, b, sizeof b, &n, nullptr) && n) {
        buf.append(b, n);
        for (size_t i; (i = buf.find('\n')) != std::string::npos; buf.erase(0, i + 1)) {
            std::string l = buf.substr(0, i);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            {
                std::lock_guard<std::mutex> trava(g_teste_mx);
                g_teste_fila.push_back(l);
            }
            SDL_Event e{};
            e.type = g_evt_teste;
            SDL_PushEvent(&e);
        }
    }
}
void teste_responder(const std::string& corpo) {
    std::printf("[teste] %s\n", corpo.c_str());
    std::fflush(stdout);
}
std::string teste_caixa(const char* id) {
    auto* e = el(id);
    if (!e) return "null";
    const auto p = e->GetAbsoluteOffset(Rml::BoxArea::Border), t = e->GetBox().GetSize(Rml::BoxArea::Border);
    return "[" + num(p.x, 1) + "," + num(p.y, 1) + "," + num(t.x, 1) + "," + num(t.y, 1) + "]";
}
std::string teste_html(const char* id) { return json::aspas(el(id) ? el(id)->GetInnerRML() : ""); }
std::string teste_config() {  // REX-NATIVE-09: valor mostrado e trava de cada controle de configuração
    Rml::ElementList cs;
    g.doc->QuerySelectorAll(cs, "[data-chave]");
    std::string r;
    for (auto* e : cs) {
        auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(e);
        auto* o = s && s->GetSelection() >= 0 ? s->GetOption(s->GetSelection()) : nullptr;
        r += (r.empty() ? "{" : ",{") + std::string("\"chave\":") + json::aspas(e->GetAttribute<Rml::String>("data-chave", "")) +
             ",\"valor\":" + json::aspas(s ? s->GetValue() : e->IsClassSet("ligada") ? "on" : "off") +
             ",\"texto\":" + json::aspas(o ? o->GetInnerRML() : "") +
             ",\"travado\":" + (e->HasAttribute("disabled") || e->IsClassSet("desabilitada") ? "true" : "false") + "}";
    }
    return "[" + r + "]";
}
std::string teste_estado() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g.janela, &w, &h);
    std::string visivel;
    for (const char* p : {"pg-inicio", "pg-jogar", "pg-graficos", "pg-controles", "pg-mods"})
        if (el(p) && el(p)->IsVisible(true)) visivel += (visivel.empty() ? "" : ",") + std::string(p);
    auto sn = [](bool b) { return std::string(b ? "true" : "false"); };
    return std::string("{\"musica\":") + (musica::tocando() ? "true" : "false") + ",\"idioma\":" + json::aspas(g_idioma) + ",\"pagina\":" + json::aspas(g.pagina) + ",\"pagina_visivel\":" + json::aspas(visivel) +
           ",\"foco\":" + json::aspas(foco_atual() ? descrever(foco_atual()) : "") + ",\"dialogo\":" + sn(g_dlg.aberto) +
           ",\"dialogo_chave\":" + json::aspas(g_dlg.chave) + ",\"dialogo_titulo\":" + teste_html("dialogo-titulo") +
           ",\"dialogo_texto\":" + teste_html("dialogo-texto") + ",\"modal\":" + sn(modal_aberto()) +
           ",\"maximizada\":" + sn(el("jan-maximizar") && el("jan-maximizar")->IsClassSet("restaurar")) +
           ",\"escala\":" + num(g.escala, 4) + ",\"janela\":[" + std::to_string(w) + "," + std::to_string(h) + "]" +
           ",\"tela\":" + teste_caixa("tela") + ",\"barra\":" + teste_caixa("barra-titulo") +
           ",\"barra_visivel\":" + sn(el("barra-titulo") && el("barra-titulo")->IsVisible(true)) +
           ",\"rodape\":" + teste_html("rodape-versao") + ",\"aviso\":" + teste_html("aviso") +
           ",\"resposta\":" + json::aspas(g_teste_resposta) + ",\"hover\":" + json::aspas(descrever(g.ctx->GetHoverElement())) +
           ",\"hover_no_alvo\":" + sn(g_teste_alvo && g.ctx->GetHoverElement() && g.doc->Contains(g_teste_alvo) &&
                                      (g_teste_alvo == g.ctx->GetHoverElement() || g_teste_alvo->Contains(g.ctx->GetHoverElement()))) +
           ",\"config_pedidos\":" + std::to_string(g_config_pedidos) + ",\"cancelando\":" + sn(g_cancelando) + ",\"inst_estado\":" + teste_html("j-inst-estado") +
           ",\"g_ini\":" + teste_html("g-ini") + ",\"config\":" + teste_config() +
           ",\"E\":" + (g_estado ? json::escrever(g_E) : std::string("null")) + "}";
}
void teste_visiveis(const std::string& sel, Rml::ElementList& out) {
    Rml::ElementList todos;
    g.doc->QuerySelectorAll(todos, sel);
    for (auto* e : todos) {
        const auto t = e->GetBox().GetSize(Rml::BoxArea::Border);
        if (!e->IsVisible(true) || t.x <= 0 || t.y <= 0) continue;
        if (auto* r = e->Closest(".rolagem")) {  // rolado para fora da lista: não está na tela
            const float y = e->GetAbsoluteOffset(Rml::BoxArea::Border).y, topo = r->GetAbsoluteOffset(Rml::BoxArea::Border).y;
            if (y < topo || y + t.y > topo + r->GetBox().GetSize(Rml::BoxArea::Border).y) continue;
        }
        out.push_back(e);
    }
}
void teste_mouse(SDL_EventType tipo, float px, float py) {  // px em pixels da janela; o SDL usa coordenadas lógicas
    const float d = SDL_GetWindowPixelDensity(g.janela);
    SDL_Event e{};
    e.type = tipo;
    if (tipo == SDL_EVENT_MOUSE_MOTION) e.motion.windowID = SDL_GetWindowID(g.janela), e.motion.which = kMouseTeste, e.motion.x = px / d, e.motion.y = py / d;
    else e.button.windowID = SDL_GetWindowID(g.janela), e.button.which = kMouseTeste, e.button.button = SDL_BUTTON_LEFT, e.button.down = tipo == SDL_EVENT_MOUSE_BUTTON_DOWN,
         e.button.clicks = 1, e.button.x = px / d, e.button.y = py / d;
    SDL_PushEvent(&e);
}
void teste_comando(const std::string& l) {
    const size_t s1 = l.find(' ');
    const std::string c = l.substr(0, s1), arg = s1 == std::string::npos ? "" : l.substr(s1 + 1);
    const size_t s2 = arg.find(' ');
    const std::string a1 = arg.substr(0, s2), resto = s2 == std::string::npos ? "" : arg.substr(s2 + 1);
    if (c == "estado") return teste_responder(teste_estado());
    if (c == "caixas") {  // caixas (px da janela) dos elementos visíveis de um seletor
        Rml::ElementList v;
        teste_visiveis(a1, v);
        std::string r = "[";
        for (size_t i = 0; i < v.size(); ++i) {
            const auto p = v[i]->GetAbsoluteOffset(Rml::BoxArea::Border), t = v[i]->GetBox().GetSize(Rml::BoxArea::Border);
            r += (i ? ",[" : "[") + num(p.x, 1) + "," + num(p.y, 1) + "," + num(t.x, 1) + "," + num(t.y, 1) + "," + json::aspas(descrever(v[i])) + "]";
        }
        return teste_responder("{\"caixas\":" + r + "]}");
    }
    if (c == "opcao") {  // opcao <id do select> <índice>: clica no meio do texto da opção da lista aberta (fora do DOM)
        auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(el(a1.c_str()));
        Rml::Element* o = sel ? sel->GetOption(std::atoi(resto.c_str())) : nullptr;
        if (!o || !sel->IsSelectBoxVisible()) return teste_responder("{\"ok\":false}");
        g_teste_mouse = true;
        g_teste_alvo = o;
        const auto p = o->GetAbsoluteOffset(Rml::BoxArea::Border), t = o->GetBox().GetSize(Rml::BoxArea::Border);
        const float x = p.x + t.x * 0.3f, y = p.y + t.y * 0.5f;
        teste_mouse(SDL_EVENT_MOUSE_MOTION, x, y), teste_mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y), teste_mouse(SDL_EVENT_MOUSE_BUTTON_UP, x, y);
        return teste_responder("{\"ok\":true}");
    }
    if (c == "mouse" || c == "mover") {  // mouse <seletor> <índice> <fx> <fy>: aponta (e clica) numa fração da caixa
        Rml::ElementList v;
        teste_visiveis(a1, v);
        int i = 0;
        float fx = 0.5f, fy = 0.5f;
        std::sscanf(resto.c_str(), "%d %f %f", &i, &fx, &fy);
        if (i < 0 || i >= int(v.size())) return teste_responder("{\"ok\":false}");
        g_teste_mouse = true;
        g_teste_alvo = v[i];
        const auto p = v[i]->GetAbsoluteOffset(Rml::BoxArea::Border), t = v[i]->GetBox().GetSize(Rml::BoxArea::Border);
        const float x = p.x + t.x * fx, y = p.y + t.y * fy;
        teste_mouse(SDL_EVENT_MOUSE_MOTION, x, y);
        if (c == "mouse") teste_mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y), teste_mouse(SDL_EVENT_MOUSE_BUTTON_UP, x, y);
        return teste_responder("{\"ok\":true,\"x\":" + num(x, 1) + ",\"y\":" + num(y, 1) + "}");
    }
    if (c == "hover") {  // elemento sob o ponteiro e se ele é o alvo do último mouse/mover (ou está dentro dele)
        Rml::Element* h = g.ctx->GetHoverElement();
        const bool dentro = g_teste_alvo && h && g.doc->Contains(g_teste_alvo) && (h == g_teste_alvo || g_teste_alvo->Contains(h));
        return teste_responder("{\"hover\":" + json::aspas(descrever(h)) + ",\"no_alvo\":" + (dentro ? "true" : "false") + "}");
    }
    if (c == "confirmar") {  // abre um diálogo do Maximo ReX; a resposta aparece em "resposta"
        g_teste_resposta.clear();
        confirmar(a1, false, [](bool sim) { g_teste_resposta = sim ? "sim" : "nao"; });
        return teste_responder("{\"ok\":true}");
    }
    bool ok = true;
    if (c == "clicar") {
        if (auto* e = el(a1.c_str())) e->Click();
        else ok = false;
    } else if (c == "aba") {
        ok = false;
        Rml::ElementList abas;
        g.doc->GetElementsByClassName(abas, "aba");
        for (auto* a : abas)
            if (a->GetAttribute<Rml::String>("data-pagina", "") == a1) a->Click(), ok = true;
    } else if (c == "focar") {
        if (auto* e = el(a1.c_str())) e->Focus();
        else ok = false;
    } else if (c == "valor") {
        if (auto* f = dynamic_cast<Rml::ElementFormControl*>(el(a1.c_str()))) {
            f->SetValue(resto);  // o change grava como o jogador (seletores) ou marca o campo como editado
            if (a1 == "j-destino") g_destino_editado = true;
        } else ok = false;
    } else if (c == "tecla") {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN, e.key.windowID = SDL_GetWindowID(g.janela), e.key.down = true;
        e.key.key = a1 == "tab" ? SDLK_TAB : a1 == "esc" ? SDLK_ESCAPE : a1 == "enter" ? SDLK_RETURN : SDLK_SPACE;
        e.key.scancode = SDL_GetScancodeFromKey(e.key.key, nullptr);
        SDL_PushEvent(&e);
    } else if (c == "atualizar") {
        atualizar_estado();
    } else ok = false;
    teste_responder(std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
}

// Instância única (como a v0.3.2): a segunda abertura traz a janela existente para a frente e sai.
BOOL CALLBACK trazer_janela(HWND h, LPARAM) {
    wchar_t t[64] = {};
    GetWindowTextW(h, t, 64);
    if (wcscmp(t, L"Maximo ReX Launcher") != 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    wchar_t img[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    const bool nosso = p && QueryFullProcessImageNameW(p, 0, img, &n) && wcsstr(img, L"MaximoReX-Native.exe");
    if (p) CloseHandle(p);
    if (!nosso) return TRUE;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
    return FALSE;
}

}  // namespace

// Um argumento na linha de comando do Windows (regras do CommandLineToArgvW: barras antes de aspas são dobradas).
std::wstring citar(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring r = L"\"";
    size_t barras = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++barras; continue; }
        r.append(c == L'"' ? barras * 2 + 1 : barras, L'\\');
        barras = 0;
        r += c;
    }
    r.append(barras * 2, L'\\');
    return r + L"\"";
}

// RecompLauncher (recomplauncher.json): --prepare e --play rodam o backend sem janela, com os argumentos e o stdin/stdout/stderr
// deste processo (as linhas "progress" do --prepare chegam ao RecompLauncher), e devolvem o código de saída dele.
int sem_janela() {
    const std::wstring raiz = largo(pasta_do_exe());
    std::wstring cmd = citar(raiz + L"ferramentas\\python\\python.exe") + L" -X utf8 -I -B " + citar(raiz + L"launcher\\launcher.py");
    int n = 0;
    if (LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &n)) {
        for (int i = 1; i < n; ++i) cmd += L" " + citar(av[i]);
        LocalFree(av);
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    HANDLE* destino[] = {&si.hStdInput, &si.hStdOutput, &si.hStdError};
    const DWORD qual[] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    for (int k = 0; k < 3; ++k) {
        *destino[k] = GetStdHandle(qual[k]);
        if (*destino[k] && *destino[k] != INVALID_HANDLE_VALUE) SetHandleInformation(*destino[k], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    }
    // Encerrar este processo encerra também o Python, a compilação e o jogo que ele abriu.
    HANDLE grupo = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limite{};
    limite.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(grupo, JobObjectExtendedLimitInformation, &limite, sizeof limite);
    AssignProcessToJobObject(grupo, GetCurrentProcess());
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "Could not start the launcher's Python (ferramentas\\python\\python.exe): error %lu\n", GetLastError());
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD codigo = 1;
    GetExitCodeProcess(pi.hProcess, &codigo);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return int(codigo);
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--prepare" || std::string(argv[i]) == "--play") return sem_janela();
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
        else if (a == "--musicas" && i + 1 < argc) g.musicas = argv[++i];
        else if (a == "--sem-backend") g.sem_backend = true;
        else if (a == "--clicar" && i + 1 < argc) g.clicar = argv[++i];  // teste: clica no elemento quando o estado chega
        else if (a == "--teste") g_evt_teste = 1;  // marcado aqui; o evento é registrado depois do SDL_Init
        else if (a == "--roteiro-controle" && i + 1 < argc) {  // teste (B3)
            std::string r = argv[++i];
            for (size_t p = 0, q; p <= r.size(); p = q + 1) {
                q = r.find(',', p);
                if (q == std::string::npos) q = r.size();
                if (q > p) g_rot.passos.push_back(r.substr(p, q - p));
            }
        }
    }
    // Os pipes/consoles herdados não passam para o backend nem para o jogo (CreateProcess herda todo handle herdável).
    for (DWORD k : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        HANDLE hh = GetStdHandle(k);
        if (hh && hh != INVALID_HANDLE_VALUE) SetHandleInformation(hh, HANDLE_FLAG_INHERIT, 0);
    }
    // Instância única, menos nos modos de captura e de roteiro (várias execuções de teste seguidas).
    if (!captura && g_rot.passos.empty() && g.hover.empty() && g.abrir.empty()) {
        CreateMutexW(nullptr, TRUE, L"Local\\MaximoReX-Native-Launcher");
        if (GetLastError() == ERROR_ALREADY_EXISTS && !g_evt_teste) {  // --teste roda mesmo com o launcher do jogador aberto
            EnumWindows(trazer_janela, 0);
            return 0;
        }
    }
    if (g_evt_teste) SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");  // os testes não fazem barulho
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
    static Arquivos arquivos;
    Rml::SetFileInterface(&arquivos);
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
    if (g.musicas.empty()) g.musicas = raiz + "Musica";
    SDL_CreateDirectory(g.musicas.c_str());  // já existe ou pasta protegida: segue sem ela
    musica::g_pasta = largo(g.musicas);
    if (g.launcher.empty()) g.launcher = SDL_GetPathInfo((raiz + "launcher/ui-rml").c_str(), nullptr) ? raiz + "launcher" : raiz;
    g.pasta_ui = g.launcher + "/ui-rml/";
    for (char& c : g.pasta_ui) if (c == '\\') c = '/';  // o RmlUi resolve os caminhos relativos (../ui/assets) pela URL do documento
    g_idioma = idioma_do_windows();  // até o backend informar a escolha gravada (launcher.idioma)
    carregar_documento();
    g_evt_backend = SDL_RegisterEvents(1);
    if (g_evt_teste) {
        g_evt_teste = SDL_RegisterEvents(1);
        std::thread(teste_leitor).detach();
    }
    if (!g.sem_backend) {
        if (g.python.empty()) g.python = raiz + "ferramentas\\python\\python.exe";
        auto largo_b = [](const std::string& s) {  // caminho para o CreateProcessW, com barras invertidas
            std::wstring w = largo(s);
            for (auto& c : w) if (c == L'/') c = L'\\';
            return w;
        };
        if (g_back.iniciar(largo_b(g.python), largo_b(g.launcher + "/launcher.py"), largo_b(g.launcher), g_evt_backend)) atualizar_estado();
        else aviso(tv("msg.backend", {{"python", g.python}}));
    }

    bool mostrada = false;
    int quadro = 0;
    while (g.rodando) {
        SDL_Event ev;
        // Ocioso: só redesenha com um evento ou uma animação/transição do RmlUi em andamento. Sem nada a animar
        // (GetNextUpdateDelay infinito), dorme até o próximo evento: CPU e GPU paradas com a tela estática.
        bool tem;
        if (!mostrada || captura || !g.hover.empty() || !g_rot.passos.empty()) {
            tem = SDL_PollEvent(&ev);
        } else {
            // Próximo compromisso: animação do RmlUi, atualização do estado do backend ou fim do aviso.
            const Uint64 agora = SDL_GetTicks();
            double espera = g.ctx->GetNextUpdateDelay();
            for (Uint64 t : {g_prox_estado, g_aviso_fim ? g_aviso_fim : ~Uint64(0), g_rep.dir >= 0 ? g_rep.prox : ~Uint64(0)})
                if (t != ~Uint64(0)) espera = std::min(espera, t > agora ? (t - agora) / 1000.0 : 0.0);
            if (espera <= 0.0) tem = SDL_PollEvent(&ev);
            else if (espera > 3600.0) tem = SDL_WaitEvent(&ev);
            else tem = SDL_WaitEventTimeout(&ev, std::max(1, int(espera * 1000)));  // falso = hora do próximo compromisso
        }
        while (tem) {
            if (g_evt_teste && ev.type == g_evt_teste) {  // comandos do teste, na thread gráfica
                std::deque<std::string> fila;
                {
                    std::lock_guard<std::mutex> trava(g_teste_mx);
                    fila.swap(g_teste_fila);
                }
                for (const auto& l : fila)
                    if (g.doc) teste_comando(l);
                tem = SDL_PollEvent(&ev);
                continue;
            }
            if (ev.type == g_evt_backend) {  // respostas do backend: entregues aqui, na thread gráfica
                g_back.processar();
                tem = SDL_PollEvent(&ev);
                continue;
            }
            // Teste com o mouse injetado: o mouse real de quem usa o computador não interfere (só no --teste).
            if (g_teste_mouse && ((ev.type == SDL_EVENT_MOUSE_MOTION && ev.motion.which != kMouseTeste) ||
                                  ((ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) && ev.button.which != kMouseTeste))) {
                tem = SDL_PollEvent(&ev);
                continue;
            }
            if (capturar_tecla(ev)) {
                tem = SDL_PollEvent(&ev);
                continue;
            }
            switch (ev.type) {
            case SDL_EVENT_QUIT: pedir_fechar(); break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                render.SetViewport(ev.window.data1, ev.window.data2);
                ajustar_layout();
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED: if (g_estado) atualizar_estado(); break;  // pode ter posto músicas na pasta
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_RESTORED: ajustar_layout(); break;
            case SDL_EVENT_GAMEPAD_ADDED: pad_conectado(ev.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: pad_removido(ev.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:  // com o jogo aberto, nada do controle chega à interface
                if (!g_rot.passos.empty()) std::printf("[evento] botao %d %d\n", ev.gbutton.button, int(ev.gbutton.down));
                if (!jogo_rodando() && g.doc) pad_botao(ev.gbutton.button, ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (!g_rot.passos.empty()) std::printf("[evento] eixo %d %d\n", ev.gaxis.axis, ev.gaxis.value);
                if (!jogo_rodando() && g.doc) pad_eixo(ev.gaxis);
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                navegando(false);
                RmlSDL::InputEventHandler(g.ctx, g.janela, ev);
                break;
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
            pad_repetir();
            musica::tocar(g_estado && g_musica && !captura && g_rot.passos.empty() && !jogo_rodando() && !(SDL_GetWindowFlags(g.janela) & SDL_WINDOW_MINIMIZED));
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
        if (g_pad_iniciado && !g_rot.passos.empty() && g.doc) roteiro_passo();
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
        if (g_rot.fim && !captura) break;  // roteiro sem captura: sai ao terminar
        if (captura && (g.sem_backend || g_estado || g_back.terminou()) && (g_rot.passos.empty() || g_rot.fim) && ++quadro >= quadros_captura) {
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
            if (!g_rot.passos.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");  // teste sem foco
            g_pad_iniciado = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
            g_pad_t0 = SDL_GetTicks();
            sincronizar_pads();
        }
    }

    // Fechar: a janela some na hora; o backend recebe o fim do stdin e sai (cancela de forma limpa uma instalação).
    SDL_HideWindow(g.janela);
    musica::encerrar();
    for (auto* p : g_pads) SDL_CloseGamepad(p);
    g_back.encerrar(20000);
    Rml::Shutdown();
    RmlGL3::Shutdown();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(g.janela);
    SDL_Quit();
    return 0;
}
