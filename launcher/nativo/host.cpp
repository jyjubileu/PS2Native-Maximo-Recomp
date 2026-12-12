// Maximo ReX Launcher: janela própria (Win32 + WebView2) para a interface aprovada (ui\).
//
// - Sobe o backend Python que já existe (launcher\launcher.py --nativo) com stdin/stdout em pipe: lê dele a URL local
//   (127.0.0.1 + token) e, ao fechar, fecha o stdin. O backend cancela de forma limpa uma instalação em andamento e sai.
//   O jogo, se estiver aberto, continua: ele não fica preso a esta janela.
// - Janela sem a moldura padrão, com bordas de redimensionamento, sombra, snap e DPI por monitor. A barra de título é a do
//   HTML: a região "app-region: drag" arrasta a janela (WebView2 non-client region support).
// - Só navega na origem local. Links externos abrem no navegador padrão; janelas novas não são abertas aqui.
// - Sem o WebView2 Runtime: oferece a página oficial de download ou o modo compatível (janela do Edge da v0.2.1).
#define _WIN32_WINNT 0x0A00  // Windows 10: GetDpiForWindow, GetSystemMetricsForDpi
#define WINVER 0x0A00
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>

#include <algorithm>
#include <functional>
#include <string>
#include <thread>

#include "WebView2.h"
#include "webview2_uuids.h"  // gerado pelo build_nativo.py a partir do WebView2.h (o mingw não tem __uuidof sem isso)

namespace {

constexpr wchar_t kClasse[] = L"MaximoReXLauncher";
constexpr wchar_t kTitulo[] = L"Maximo ReX Launcher";
constexpr int kLarguraBase = 1670, kAlturaBase = 942;  // canvas do kit (com a barra de título)
constexpr COLORREF kFundo = RGB(11, 12, 18);
constexpr UINT_PTR kTimerFechar = 1;
constexpr UINT kMsgUrl = WM_APP + 1;

HWND g_janela = nullptr;
ICoreWebView2Controller *g_ctrl = nullptr;
ICoreWebView2 *g_web = nullptr;
std::wstring g_url, g_origem, g_pasta;
PROCESS_INFORMATION g_backend{};
HANDLE g_stdin = nullptr, g_stdout = nullptr;
bool g_fechar = false;
HMODULE g_loader = nullptr;

// ---------- utilidades ----------
std::wstring pasta_do_exe() {
    wchar_t p[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, p, static_cast<DWORD>(std::size(p)));
    std::wstring s(p, n);
    return s.substr(0, s.find_last_of(L"\\/"));
}

std::wstring env(const wchar_t *nome) {
    wchar_t b[32768];
    DWORD n = GetEnvironmentVariableW(nome, b, static_cast<DWORD>(std::size(b)));
    return n && n < std::size(b) ? std::wstring(b, n) : std::wstring();
}

std::wstring de_utf8(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void erro(const std::wstring &msg) {
    MessageBoxW(g_janela, msg.c_str(), kTitulo, MB_OK | MB_ICONERROR);
}

bool externo_permitido(const std::wstring &u) {
    return u.rfind(L"https://", 0) == 0 || u.rfind(L"http://", 0) == 0;
}

void abrir_no_navegador(const std::wstring &u) {
    if (externo_permitido(u)) ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

int dpi_de(HWND h) { return h ? static_cast<int>(GetDpiForWindow(h)) : 96; }

// ---------- callbacks COM genéricos ----------
template <typename I, typename... A>
class Callback final : public I {
    LONG ref_ = 1;
    std::function<HRESULT(A...)> f_;

public:
    explicit Callback(std::function<HRESULT(A...)> f) : f_(std::move(f)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return static_cast<ULONG>(r);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **p) override {
        if (riid == IID_IUnknown || riid == __uuidof(I)) {
            *p = static_cast<I *>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return f_(a...); }
};

template <typename T>
void soltar(T *&p) {
    if (p) p->Release();
    p = nullptr;
}

// ---------- backend Python ----------
bool iniciar_backend(std::wstring &falha) {
    const std::wstring py = g_pasta + L"\\ferramentas\\python\\python.exe";
    const std::wstring script = g_pasta + L"\\launcher\\launcher.py";
    if (GetFileAttributesW(py.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        falha = L"Arquivos do launcher não encontrados ao lado do executável:\n" + py + L"\n" + script +
                L"\n\nExtraia a distribuição completa de novo.";
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_r, in_w, out_r, out_w;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 0)) {
        falha = L"Não foi possível criar os canais de comunicação com o backend.";
        return false;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = out_w;
    std::wstring cmd = L"\"" + py + L"\" -X utf8 -I \"" + script + L"\" --nativo";
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, g_pasta.c_str(), &si,
                             &g_backend);
    CloseHandle(in_r);
    CloseHandle(out_w);
    if (!ok) {
        CloseHandle(in_w);
        CloseHandle(out_r);
        falha = L"Não foi possível iniciar o backend (Python da distribuição).";
        return false;
    }
    g_stdin = in_w;
    g_stdout = out_r;
    // Uma thread lê a 1ª linha (a URL) e depois continua drenando a saída, para o backend nunca travar num pipe cheio.
    std::thread([] {
        std::string linha, resto;
        char b[4096];
        DWORD n;
        bool enviada = false;
        while (ReadFile(g_stdout, b, sizeof(b), &n, nullptr) && n) {
            if (enviada) continue;
            linha.append(b, n);
            size_t p = linha.find('\n');
            if (p != std::string::npos) {
                std::string url = linha.substr(0, p);
                while (!url.empty() && (url.back() == '\r' || url.back() == ' ')) url.pop_back();
                auto *w = new std::wstring(de_utf8(url));
                PostMessageW(g_janela, kMsgUrl, 0, reinterpret_cast<LPARAM>(w));
                enviada = true;
            }
        }
        if (!enviada) PostMessageW(g_janela, kMsgUrl, 0, 0);
    }).detach();
    return true;
}

void encerrar_backend() {
    if (g_stdin) {
        CloseHandle(g_stdin);  // EOF no stdin: o backend cancela a instalação em andamento (se houver) e sai
        g_stdin = nullptr;
    }
    if (g_backend.hProcess) {
        if (WaitForSingleObject(g_backend.hProcess, 20000) == WAIT_TIMEOUT) TerminateProcess(g_backend.hProcess, 1);
        CloseHandle(g_backend.hProcess);
        CloseHandle(g_backend.hThread);
        g_backend = {};
    }
}

// ---------- WebView2 ----------
using FnCriarAmbiente = HRESULT(STDAPICALLTYPE *)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *,
                                                   ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
using FnVersao = HRESULT(STDAPICALLTYPE *)(PCWSTR, LPWSTR *);

void ajustar_bounds() {
    if (!g_ctrl) return;
    RECT r;
    GetClientRect(g_janela, &r);
    // Faixa de 4 px no topo (janela normal) fica com a janela: é a borda de redimensionamento superior.
    if (!IsZoomed(g_janela)) r.top += MulDiv(4, dpi_de(g_janela), 96);
    g_ctrl->put_Bounds(r);
}

void avisar_estado_janela() {
    if (g_web) g_web->PostWebMessageAsString(IsZoomed(g_janela) ? L"janela:maximizada" : L"janela:normal");
}

void configurar(ICoreWebView2 *web) {
    ICoreWebView2Settings *s = nullptr;
    if (SUCCEEDED(web->get_Settings(&s))) {
        const bool depurar = !env(L"REX_LAUNCHER_DEPURACAO").empty();
        s->put_AreDevToolsEnabled(depurar);
        s->put_AreDefaultContextMenusEnabled(depurar);
        s->put_IsStatusBarEnabled(FALSE);
        s->put_IsZoomControlEnabled(FALSE);
        s->put_IsBuiltInErrorPageEnabled(TRUE);
        ICoreWebView2Settings3 *s3 = nullptr;
        if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings3), reinterpret_cast<void **>(&s3)))) {
            s3->put_AreBrowserAcceleratorKeysEnabled(depurar);  // sem F5, Ctrl+P, Ctrl+F, Ctrl+R...
            soltar(s3);
        }
        ICoreWebView2Settings5 *s5 = nullptr;
        if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings5), reinterpret_cast<void **>(&s5)))) {
            s5->put_IsPinchZoomEnabled(FALSE);
            soltar(s5);
        }
        ICoreWebView2Settings6 *s6 = nullptr;
        if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings6), reinterpret_cast<void **>(&s6)))) {
            s6->put_IsSwipeNavigationEnabled(FALSE);
            soltar(s6);
        }
        ICoreWebView2Settings8 *s8 = nullptr;
        if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings8), reinterpret_cast<void **>(&s8)))) {
            s8->put_IsReputationCheckingRequired(FALSE);  // sem consulta ao SmartScreen: funciona offline
            soltar(s8);
        }
        ICoreWebView2Settings9 *s9 = nullptr;
        if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings9), reinterpret_cast<void **>(&s9)))) {
            s9->put_IsNonClientRegionSupportEnabled(TRUE);  // "app-region: drag" na barra de título
            soltar(s9);
        }
        soltar(s);
    }

    EventRegistrationToken t;
    web->add_NavigationStarting(
        new Callback<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *>(
            [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *a) {
                LPWSTR u = nullptr;
                a->get_Uri(&u);
                std::wstring uri = u ? u : L"";
                CoTaskMemFree(u);
                if (uri.rfind(g_origem, 0) != 0) {  // fora da origem local: nunca dentro desta janela
                    a->put_Cancel(TRUE);
                    abrir_no_navegador(uri);
                }
                return S_OK;
            }),
        &t);
    web->add_NewWindowRequested(
        new Callback<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *>(
            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *a) {
                LPWSTR u = nullptr;
                a->get_Uri(&u);
                std::wstring uri = u ? u : L"";
                CoTaskMemFree(u);
                a->put_Handled(TRUE);
                abrir_no_navegador(uri);
                return S_OK;
            }),
        &t);
    web->add_WebMessageReceived(
        new Callback<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *>(
            [](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *a) {
                LPWSTR m = nullptr;
                if (FAILED(a->TryGetWebMessageAsString(&m)) || !m) return S_OK;
                std::wstring msg = m;
                CoTaskMemFree(m);
                if (msg == L"minimizar") ShowWindow(g_janela, SW_MINIMIZE);
                else if (msg == L"maximizar") ShowWindow(g_janela, IsZoomed(g_janela) ? SW_RESTORE : SW_MAXIMIZE);
                else if (msg == L"fechar") {
                    g_fechar = true;
                    PostMessageW(g_janela, WM_CLOSE, 0, 0);
                } else if (msg == L"fechar-aguardando" || msg == L"fechar-cancelado") KillTimer(g_janela, kTimerFechar);
                else if (msg == L"pronto") avisar_estado_janela();
                else if (msg.rfind(L"abrir:", 0) == 0) abrir_no_navegador(msg.substr(6));
                return S_OK;
            }),
        &t);
    web->add_ProcessFailed(
        new Callback<ICoreWebView2ProcessFailedEventHandler, ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *>(
            [](ICoreWebView2 *w, ICoreWebView2ProcessFailedEventArgs *a) {
                COREWEBVIEW2_PROCESS_FAILED_KIND k;
                a->get_ProcessFailedKind(&k);
                if (k == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                    erro(L"O componente de interface (WebView2) foi encerrado. O launcher será fechado; instalações em "
                         L"andamento podem ser retomadas ao abrir de novo.");
                    g_fechar = true;
                    PostMessageW(g_janela, WM_CLOSE, 0, 0);
                } else if (k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                           k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
                    w->Reload();
                }
                return S_OK;
            }),
        &t);
}

void criar_webview() {
    const std::wstring base = env(L"REX_LAUNCHER_DATA").empty() ? env(L"LOCALAPPDATA") + L"\\MaximoReX\\Launcher"
                                                                : env(L"REX_LAUNCHER_DATA");
    const std::wstring dados = base + L"\\webview2";
    auto criar = reinterpret_cast<FnCriarAmbiente>(GetProcAddress(g_loader, "CreateCoreWebView2EnvironmentWithOptions"));
    auto *ao_criar_ambiente = new Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT,
                                           ICoreWebView2Environment *>([](HRESULT hr, ICoreWebView2Environment *amb) {
        if (FAILED(hr) || !amb) {
            erro(L"Não foi possível iniciar o WebView2 (código " + std::to_wstring(static_cast<unsigned>(hr)) + L").");
            g_fechar = true;
            PostMessageW(g_janela, WM_CLOSE, 0, 0);
            return S_OK;
        }
        auto *ao_criar_ctrl = new Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT,
                                           ICoreWebView2Controller *>([](HRESULT hr2, ICoreWebView2Controller *c) {
            if (FAILED(hr2) || !c) {
                erro(L"Não foi possível criar a área da interface (WebView2).");
                g_fechar = true;
                PostMessageW(g_janela, WM_CLOSE, 0, 0);
                return S_OK;
            }
            g_ctrl = c;
            g_ctrl->AddRef();
            g_ctrl->get_CoreWebView2(&g_web);
            ICoreWebView2Controller2 *c2 = nullptr;
            if (SUCCEEDED(c->QueryInterface(__uuidof(ICoreWebView2Controller2), reinterpret_cast<void **>(&c2)))) {
                c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, 8, 8, 13});  // sem clarão branco ao abrir
                soltar(c2);
            }
            configurar(g_web);
            ajustar_bounds();
            g_web->Navigate(g_url.c_str());
            return S_OK;
        });
        amb->CreateCoreWebView2Controller(g_janela, ao_criar_ctrl);
        ao_criar_ctrl->Release();
        return S_OK;
    });
    HRESULT hr = criar(nullptr, dados.c_str(), nullptr, ao_criar_ambiente);
    ao_criar_ambiente->Release();
    if (FAILED(hr)) {
        erro(L"Não foi possível iniciar o WebView2 (código " + std::to_wstring(static_cast<unsigned>(hr)) + L").");
        g_fechar = true;
        PostMessageW(g_janela, WM_CLOSE, 0, 0);
    }
}

// ---------- janela ----------
LRESULT CALLBACK proc_janela(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCCALCSIZE:
        if (w) {  // tira a barra de título padrão; mantém as bordas (invisíveis no Windows 10/11) para redimensionar
            auto *p = reinterpret_cast<NCCALCSIZE_PARAMS *>(l);
            const LONG topo = p->rgrc[0].top;
            DefWindowProcW(h, m, w, l);
            p->rgrc[0].top = topo;
            if (IsZoomed(h)) {
                const int dpi = dpi_de(h);
                p->rgrc[0].top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        LRESULT r = DefWindowProcW(h, m, w, l);
        if (r == HTCLIENT && !IsZoomed(h)) {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(h, &pt);
            if (pt.y < MulDiv(4, dpi_de(h), 96)) return HTTOP;
        }
        return r;
    }
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        HBRUSH b = CreateSolidBrush(kFundo);
        FillRect(reinterpret_cast<HDC>(w), &r, b);
        DeleteObject(b);
        return 1;
    }
    case WM_GETMINMAXINFO: {
        auto *mm = reinterpret_cast<MINMAXINFO *>(l);
        const int dpi = dpi_de(h);
        mm->ptMinTrackSize = {MulDiv(960, dpi, 96), MulDiv(960 * kAlturaBase / kLarguraBase, dpi, 96)};
        return 0;
    }
    case WM_SIZE:
        ajustar_bounds();
        avisar_estado_janela();
        return 0;
    case WM_MOVE:
    case WM_MOVING:
        if (g_ctrl) g_ctrl->NotifyParentWindowPositionChanged();
        break;
    case WM_DPICHANGED: {
        auto *r = reinterpret_cast<RECT *>(l);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case kMsgUrl: {
        auto *u = reinterpret_cast<std::wstring *>(l);
        if (!u || u->rfind(L"http://127.0.0.1:", 0) != 0) {
            erro(L"O backend do launcher não iniciou. Veja os logs em %LOCALAPPDATA%\\MaximoReX\\Launcher\\logs.");
            delete u;
            g_fechar = true;
            PostMessageW(h, WM_CLOSE, 0, 0);
            return 0;
        }
        g_url = *u;
        delete u;
        g_origem = g_url.substr(0, g_url.find(L'/', 7) + 1);  // http://127.0.0.1:PORTA/
        criar_webview();
        return 0;
    }
    case WM_CLOSE:
        if (!g_fechar && g_web) {
            // A interface decide (confirma se há instalação em andamento) e responde "fechar". Se não responder, pergunta.
            g_web->PostWebMessageAsString(L"pedido-fechar");
            SetTimer(h, kTimerFechar, 8000, nullptr);
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_TIMER:
        if (w == kTimerFechar) {
            KillTimer(h, kTimerFechar);
            if (MessageBoxW(h, L"A interface não respondeu. Fechar o launcher mesmo assim?\n(Uma instalação em andamento será "
                               L"interrompida e poderá ser retomada.)",
                            kTitulo, MB_YESNO | MB_ICONWARNING) == IDYES) {
                g_fechar = true;
                DestroyWindow(h);
            }
            return 0;
        }
        break;
    case WM_DESTROY:
        if (g_ctrl) g_ctrl->Close();
        soltar(g_web);
        soltar(g_ctrl);
        encerrar_backend();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

bool modo_compativel() {
    // A janela do Edge em modo app (v0.2.1): o próprio launcher.py sem --nativo.
    const std::wstring py = g_pasta + L"\\ferramentas\\python\\pythonw.exe";
    std::wstring cmd = L"\"" + py + L"\" -X utf8 -I \"" + g_pasta + L"\\launcher\\launcher.py\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, g_pasta.c_str(), &si, &pi)) return false;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

bool runtime_disponivel() {
    auto versao = reinterpret_cast<FnVersao>(GetProcAddress(g_loader, "GetAvailableCoreWebView2BrowserVersionString"));
    LPWSTR v = nullptr;
    const bool ok = versao && SUCCEEDED(versao(nullptr, &v)) && v;
    CoTaskMemFree(v);
    return ok;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int mostrar) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\MaximoReXLauncher.instancia");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {  // uma instância só: traz a janela aberta para a frente
        if (HWND outra = FindWindowW(kClasse, nullptr)) {
            if (IsIconic(outra)) ShowWindow(outra, SW_RESTORE);
            SetForegroundWindow(outra);
        }
        return 0;
    }
    g_pasta = pasta_do_exe();

    g_loader = LoadLibraryW((g_pasta + L"\\WebView2Loader.dll").c_str());
    if (!g_loader) {
        erro(L"WebView2Loader.dll não foi encontrado ao lado do executável. Extraia a distribuição completa de novo.");
        return 1;
    }
    if (!runtime_disponivel()) {
        const int r = MessageBoxW(nullptr,
                                  L"O Microsoft Edge WebView2 Runtime não está instalado neste Windows.\n\n"
                                  L"Sim: abrir a página oficial de download da Microsoft (gratuito; depois abra o launcher de "
                                  L"novo).\nNão: abrir agora no modo compatível (janela do Microsoft Edge).\nCancelar: sair.",
                                  kTitulo, MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (r == IDYES) abrir_no_navegador(L"https://developer.microsoft.com/microsoft-edge/webview2/");
        else if (r == IDNO && !modo_compativel()) erro(L"Não foi possível abrir o modo compatível.");
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc_janela;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClasse;
    RegisterClassExW(&wc);

    g_janela = CreateWindowExW(0, kClasse, kTitulo, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                               CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, inst, nullptr);
    // Tamanho inicial: 1440 px lógicos de largura (ou 85% da área de trabalho), na proporção do kit, centralizado.
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(g_janela, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT &t = mi.rcWork;
    const int dpi = dpi_de(g_janela);
    int lw = std::min<int>(MulDiv(1440, dpi, 96), (t.right - t.left) * 85 / 100);
    int lh = lw * kAlturaBase / kLarguraBase;
    if (lh > (t.bottom - t.top) * 90 / 100) {
        lh = (t.bottom - t.top) * 90 / 100;
        lw = lh * kLarguraBase / kAlturaBase;
    }
    SetWindowPos(g_janela, nullptr, t.left + ((t.right - t.left) - lw) / 2, t.top + ((t.bottom - t.top) - lh) / 2, lw, lh,
                 SWP_NOZORDER | SWP_FRAMECHANGED);
    ShowWindow(g_janela, mostrar);
    UpdateWindow(g_janela);

    std::wstring falha;
    if (!iniciar_backend(falha)) {
        erro(falha);
        DestroyWindow(g_janela);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return 0;
}
