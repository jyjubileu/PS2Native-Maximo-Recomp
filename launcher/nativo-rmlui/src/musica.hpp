// Músicas do jogador no launcher: toca, em ordem alfabética e em repetição, o que estiver na pasta Musica ao lado do exe.
// Quem decodifica é o Windows (Media Foundation): mp3, m4a, wma, flac e wav, sem biblioteca a mais na distribuição.
#pragma once
#include <SDL3/SDL.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace musica {

constexpr float kVolume = 0.5f;
constexpr int kFila = 48000 * 4 * 2;  // 2 s prontos na fila, para o som não falhar com o computador ocupado

inline std::filesystem::path g_pasta;  // definida antes do primeiro uso
inline SDL_AudioStream* g_saida = nullptr;
inline std::atomic<bool> g_fim{false};
inline std::thread g_leitor;
inline bool g_tentou = false;

inline std::vector<std::filesystem::path> listar() {
    std::vector<std::filesystem::path> v;
    std::error_code erro;
    for (std::filesystem::directory_iterator i(g_pasta, erro), fim; !erro && i != fim; i.increment(erro)) {
        std::wstring ext = i->path().extension().wstring();
        for (auto& c : ext) c = std::towlower(c);
        std::error_code e;
        if ((ext == L".mp3" || ext == L".m4a" || ext == L".wma" || ext == L".flac" || ext == L".wav") && i->is_regular_file(e)) v.push_back(i->path());
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return v;
}

// Uma música inteira para a fila do som; falso se o Windows não souber ler o arquivo.
inline bool tocar_arquivo(const std::filesystem::path& arquivo) {
    IMFSourceReader* leitor = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(arquivo.c_str(), nullptr, &leitor))) return false;
    const DWORD faixa = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    leitor->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);  // a capa do disco não interessa
    leitor->SetStreamSelection(faixa, TRUE);
    IMFMediaType *pcm = nullptr, *real = nullptr;
    UINT32 canais = 0, taxa = 0;
    bool ok = SUCCEEDED(MFCreateMediaType(&pcm)) && SUCCEEDED(pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
              SUCCEEDED(pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) && SUCCEEDED(pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) &&
              SUCCEEDED(leitor->SetCurrentMediaType(faixa, nullptr, pcm)) && SUCCEEDED(leitor->GetCurrentMediaType(faixa, &real)) &&
              SUCCEEDED(real->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &canais)) && SUCCEEDED(real->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &taxa));
    if (pcm) pcm->Release();
    if (real) real->Release();
    const SDL_AudioSpec som{SDL_AUDIO_S16LE, int(canais), int(taxa)};
    ok = ok && SDL_SetAudioStreamFormat(g_saida, &som, nullptr);  // o SDL converte para o aparelho de som
    bool tocou = false;
    while (ok && !g_fim) {
        if (SDL_GetAudioStreamQueued(g_saida) > kFila) {
            SDL_Delay(50);
            continue;
        }
        DWORD sinais = 0;
        IMFSample* trecho = nullptr;
        if (FAILED(leitor->ReadSample(faixa, 0, nullptr, &sinais, nullptr, &trecho))) break;
        if (trecho) {
            IMFMediaBuffer* b = nullptr;
            BYTE* dados = nullptr;
            DWORD n = 0;
            if (SUCCEEDED(trecho->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&dados, nullptr, &n))) {
                tocou = SDL_PutAudioStreamData(g_saida, dados, int(n)) || tocou;
                b->Unlock();
            }
            if (b) b->Release();
            trecho->Release();
        }
        if (sinais & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) break;
    }
    leitor->Release();
    return tocou;
}

inline void ler_pasta() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        std::fprintf(stderr, "[native] música: o Windows não tem o Media Foundation\n");
        return;
    }
    std::filesystem::path ultima;
    int falhas = 0;
    while (!g_fim) {
        const auto lista = listar();  // relida a cada música: vale o que o jogador puser ou tirar com o launcher aberto
        if (lista.empty() || falhas >= int(lista.size())) {
            falhas = 0;
            for (int i = 0; i < 20 && !g_fim; ++i) SDL_Delay(50);
            if (lista.empty()) continue;
        }
        auto prox = std::find_if(lista.begin(), lista.end(), [&](const auto& p) { return _wcsicmp(p.c_str(), ultima.c_str()) > 0; });
        ultima = prox == lista.end() ? lista.front() : *prox;
        if (tocar_arquivo(ultima)) falhas = 0;
        else ++falhas;
    }
    MFShutdown();
    CoUninitialize();
}

// Chamada a cada volta do laço da janela; só age quando a resposta muda.
inline void tocar(bool deve) {
    if (deve && !g_tentou) {
        g_tentou = true;
        if (!SDL_GetHint(SDL_HINT_AUDIO_DRIVER)) SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "directsound,wasapi");  // o buffer do WASAPI é de 10 ms; o do DirectSound obedece à linha de baixo
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "2048");
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)) g_saida = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr, nullptr, nullptr);
        if (!g_saida) std::fprintf(stderr, "[native] sem som: %s\n", SDL_GetError());
        else SDL_SetAudioStreamGain(g_saida, kVolume), g_leitor = std::thread(ler_pasta);
    }
    if (!g_saida || deve != SDL_AudioStreamDevicePaused(g_saida)) return;
    if (deve) SDL_ResumeAudioStreamDevice(g_saida);
    else SDL_PauseAudioStreamDevice(g_saida);
}
inline bool tocando() { return g_saida && !SDL_AudioStreamDevicePaused(g_saida) && SDL_GetAudioStreamQueued(g_saida) > 0; }

inline void encerrar() {
    tocar(false);
    g_fim = true;
    if (g_leitor.joinable()) g_leitor.join();
}

}  // namespace musica
