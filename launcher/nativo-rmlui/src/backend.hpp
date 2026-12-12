// Cliente do backend Python por IPC (REX-NATIVE-03): launcher.py --ipc com stdin/stdout em pipes anônimos, sem HTTP.
// Pedidos e respostas são JSON por linha. A leitura fica numa thread; as respostas são entregues na thread gráfica por
// processar(), chamada no laço principal quando o evento SDL `evento` chega. Fechar o stdin encerra o backend (ele cancela
// de forma limpa uma instalação em andamento).
#pragma once
#include <windows.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "json.hpp"

class Backend {
public:
    using Resposta = std::function<void(bool ok, const json::Valor& dados, const std::string& erro)>;

    ~Backend() { encerrar(3000); }

    bool iniciar(const std::wstring& python, const std::wstring& launcher_py, const std::wstring& pasta, Uint32 evento) {
        evento_ = evento;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE filho_in = nullptr, filho_out = nullptr;
        if (!CreatePipe(&filho_in, &entrada_, &sa, 0) || !CreatePipe(&saida_, &filho_out, &sa, 0)) return false;
        SetHandleInformation(entrada_, HANDLE_FLAG_INHERIT, 0);  // as pontas do launcher não vão para o filho
        SetHandleInformation(saida_, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = filho_in, si.hStdOutput = filho_out, si.hStdError = nul;
        // -B: sem __pycache__ na distribuição; -I: isolado do ambiente; -X utf8: pipes em UTF-8.
        std::wstring cmd = L"\"" + python + L"\" -X utf8 -I -B \"" + launcher_py + L"\" --ipc";
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, pasta.c_str(), &si, &pi);
        CloseHandle(filho_in), CloseHandle(filho_out), CloseHandle(nul);
        if (!ok) return false;
        processo_ = pi.hProcess, pid_ = pi.dwProcessId;
        CloseHandle(pi.hThread);
        leitor_ = std::thread([this] { ler(); });
        return true;
    }

    // Pede uma rota (as de servidor.ROTAS_*); `corpo` é JSON de objeto ("{}" se vazio). A resposta chega em processar().
    void pedir(const std::string& rota, const std::string& corpo, Resposta r) {
        if (!entrada_ || terminou_) {
            if (r) r(false, json::Valor{}, "O backend do launcher não está em execução.");
            return;
        }
        const int id = proximo_++;
        if (r) pendentes_[id] = std::move(r);
        const std::string linha = "{\"id\":" + std::to_string(id) + ",\"rota\":" + json::aspas(rota) + ",\"corpo\":" + corpo + "}\n";
        DWORD n = 0;
        WriteFile(entrada_, linha.data(), DWORD(linha.size()), &n, nullptr);
    }

    // Thread gráfica: entrega as respostas que chegaram.
    void processar() {
        std::deque<std::string> linhas;
        {
            std::lock_guard<std::mutex> t(trava_);
            linhas.swap(fila_);
        }
        for (const auto& l : linhas) {
            json::Valor v;
            if (!json::ler(l, v)) continue;
            const int id = int(v["id"].num(-1));
            if (id == 0) {
                pronto_ = true;
                continue;
            }
            auto it = pendentes_.find(id);
            if (it == pendentes_.end()) continue;
            Resposta r = std::move(it->second);
            pendentes_.erase(it);
            r(v["ok"].verdade(), v["dados"], v["erro"].str());
        }
        if (terminou_ && !pendentes_.empty()) {  // o backend caiu: ninguém fica esperando
            auto p = std::move(pendentes_);
            pendentes_.clear();
            for (auto& [id, r] : p) r(false, json::Valor{}, "O backend do launcher encerrou.");
        }
    }

    // Fecha o stdin (sinal de saída) e espera o backend terminar (cancela a instalação em andamento, se houver).
    void encerrar(DWORD espera_ms) {
        if (entrada_) CloseHandle(entrada_), entrada_ = nullptr;
        if (processo_) {
            if (WaitForSingleObject(processo_, espera_ms) == WAIT_TIMEOUT) TerminateProcess(processo_, 1);
            CloseHandle(processo_), processo_ = nullptr;
        }
        if (leitor_.joinable()) leitor_.join();
        if (saida_) CloseHandle(saida_), saida_ = nullptr;
    }

    bool pronto() const { return pronto_; }
    bool terminou() const { return terminou_; }
    DWORD pid() const { return pid_; }

private:
    void ler() {
        std::string acumulado;
        char buf[16384];
        DWORD n = 0;
        while (ReadFile(saida_, buf, sizeof buf, &n, nullptr) && n) {
            acumulado.append(buf, n);
            size_t fim;
            bool novas = false;
            while ((fim = acumulado.find('\n')) != std::string::npos) {
                std::lock_guard<std::mutex> t(trava_);
                fila_.push_back(acumulado.substr(0, fim));
                acumulado.erase(0, fim + 1);
                novas = true;
            }
            if (novas) acordar();
        }
        terminou_ = true;
        acordar();
    }
    void acordar() {
        SDL_Event e{};
        e.type = evento_;
        SDL_PushEvent(&e);
    }

    HANDLE processo_ = nullptr, entrada_ = nullptr, saida_ = nullptr;
    DWORD pid_ = 0;
    Uint32 evento_ = 0;
    std::thread leitor_;
    std::mutex trava_;
    std::deque<std::string> fila_;
    std::map<int, Resposta> pendentes_;
    int proximo_ = 1;
    std::atomic<bool> terminou_{false};
    bool pronto_ = false;
};
