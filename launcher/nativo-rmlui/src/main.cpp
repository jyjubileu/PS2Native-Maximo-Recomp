// Maximo ReX Launcher — protótipo ReX Native (REX-NATIVE-01, Etapa A): C++17 + SDL3 + RmlUi 6.3 (renderer OpenGL 3.3) + FreeType.
// Só a parte gráfica: a tela principal do launcher v0.3.2 em RML/RCSS (ui-rml\, lido na abertura; F5 recarrega). Sem backend.
//
// Opções (para medir e conferir):
//   --tamanho LxA      tamanho inicial da janela em pixels (padrão: 1670x942, reduzido para caber na tela)
//   --captura arq.png  depois de N quadros (--quadros, padrão 30) grava o quadro renderizado em PNG e sai
//   --pagina id        abre com a aba indicada (inicio, jogar, graficos, controles, mods)
//   --hover id         simula o mouse sobre o elemento (para capturar o estado de hover)
//   --abrir id         abre o seletor (select) indicado (para capturar a lista aberta)
// A linha "[native] primeira imagem em N ms" vai para o stdout (tempo de abertura).
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "RmlUi_Include_GL3.h"
#include "RmlUi_Platform_SDL.h"
#include "RmlUi_Renderer_GL3.h"

#include <algorithm>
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
    std::string pasta_ui, pagina = "inicio", hover, abrir;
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
        for (Rml::Element* e = ev.GetTargetElement(); e; e = e->GetParentNode()) {
            const Rml::String id = e->GetId();
            if (id == "jan-minimizar") return void(SDL_MinimizeWindow(g.janela));
            if (id == "jan-maximizar") {
                (SDL_GetWindowFlags(g.janela) & SDL_WINDOW_MAXIMIZED) ? SDL_RestoreWindow(g.janela) : SDL_MaximizeWindow(g.janela);
                return;
            }
            if (id == "jan-fechar") return void(g.rodando = false);
            if (e->IsClassSet("aba")) return selecionar_aba(e->GetAttribute<Rml::String>("data-pagina", "inicio"));
            if (e->IsClassSet("chave")) return void(e->SetClass("ligada", !e->IsClassSet("ligada")));
        }
    }
} g_ouvinte;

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
    g.doc->Show();
    selecionar_aba(g.pagina);
    ajustar_layout();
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

    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g.janela, &w, &h);
    render.SetViewport(w, h);
    g.ctx = Rml::CreateContext("principal", {w, h});
    g.pasta_ui = pasta_do_exe() + "ui-rml/";
    for (char& c : g.pasta_ui) if (c == '\\') c = '/';  // o RmlUi resolve os caminhos relativos (../ui/assets) pela URL do documento
    carregar_documento();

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
            const double espera = g.ctx->GetNextUpdateDelay();
            if (espera <= 0.0) tem = SDL_PollEvent(&ev);
            else if (espera > 3600.0) tem = SDL_WaitEvent(&ev);
            else tem = SDL_WaitEventTimeout(&ev, std::max(1, int(espera * 1000)));  // falso = hora do próximo passo da animação
        }
        while (tem) {
            switch (ev.type) {
            case SDL_EVENT_QUIT: g.rodando = false; break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                render.SetViewport(ev.window.data1, ev.window.data2);
                ajustar_layout();
                break;
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_RESTORED: ajustar_layout(); break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.key == SDLK_F5) { carregar_documento(); break; }  // editar ui-rml\ sem recompilar
                RmlSDL::InputEventHandler(g.ctx, g.janela, ev);
                break;
            default: RmlSDL::InputEventHandler(g.ctx, g.janela, ev); break;
            }
            tem = SDL_PollEvent(&ev);
        }
        if (!g.hover.empty() && g.doc)
            if (auto* e = g.doc->GetElementById(g.hover)) {  // posiciona o mouse virtual no centro do elemento
                const auto c = e->GetAbsoluteOffset(Rml::BoxArea::Border) + e->GetBox().GetSize(Rml::BoxArea::Border) / 2.f;
                g.ctx->ProcessMouseMove(int(c.x), int(c.y), 0);
            }
        if (!g.abrir.empty() && g.doc && quadro == 2)  // depois do 1º layout: a posição da lista depende dele
            if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(g.doc->GetElementById(g.abrir))) s->ShowSelectBox();
        g.ctx->Update();
        render.Clear();
        render.BeginFrame();
        g.ctx->Render();
        render.EndFrame();
        if (captura && ++quadro >= quadros_captura) {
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

    Rml::Shutdown();
    RmlGL3::Shutdown();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(g.janela);
    SDL_Quit();
    return 0;
}
