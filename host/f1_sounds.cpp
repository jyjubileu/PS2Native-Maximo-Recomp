#include "f1_sounds.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <utility>
#include <vector>

namespace f1sound {
namespace {

constexpr std::uint32_t kIds[] = {0x40, 0x41, 0x1C5, 0x1C7};  // what MaximoMain::Options (0x00137350) gives to PSound::PlaySound
constexpr std::size_t kCount = std::size(kIds), kPreview = static_cast<std::size_t>(Sound::preview);
constexpr float kLevel = 0.0049f;  // measured in the game: a sound of volume 75 comes out at 0.37 of its file

struct Sample {
    std::vector<std::int16_t> pcm;
    double step = 1.0;     // samples of it for each one of 48000 Hz
    float gain = 0.0f;
    std::size_t loop = 0;  // where a sound that goes on starts again
};
std::array<Sample, kCount> g_samples;
std::array<std::atomic<bool>, kCount> g_wanted{};
std::atomic<bool> g_ready{false}, g_preview{false};
std::atomic<int> g_volume{100};

std::uint32_t word(const std::vector<std::uint8_t> &file, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, file.data() + at, 4);
    return v;
}

// PS2 ADPCM: 16 bytes make 28 samples; the second byte says where a loop starts (4) and that the sound ends here (1).
bool decode(const std::vector<std::uint8_t> &file, std::size_t at, Sample &out) {
    static constexpr int kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    int a = 0, b = 0;
    for (; at + 16 <= file.size(); at += 16) {
        const std::uint8_t *block = file.data() + at;
        const int shift = block[0] & 15, *filter = kFilter[std::min(block[0] >> 4, 4)];
        if (block[1] & 4) out.loop = out.pcm.size();
        for (int i = 0; i < 28; ++i) {
            const int nibble = block[2 + i / 2] >> i % 2 * 4 & 15;
            const int v = std::clamp((static_cast<std::int16_t>(nibble << 12) >> shift) + ((a * filter[0] + b * filter[1] + 32) >> 6), -32768, 32767);
            b = std::exchange(a, v);
            out.pcm.push_back(static_cast<std::int16_t>(v));
        }
        if (block[1] & 1) return true;
    }
    return false;
}

}  // namespace

// INTFACE.BD: the number of sounds at 4, records of 24 bytes at 32 (id, position, the two ends of the
// pitch, where 4096 is 48000 Hz, flags, the volume in a byte), 16 bytes, the sounds.
bool load(const f1art::ReadFile &read) {
    std::vector<std::uint8_t> bank;
    if (!read("PSXDATA\\SOUND\\ENGLISH\\INTFACE.BD", bank) || bank.size() < 48) return false;
    const std::size_t count = word(bank, 4), data = 32 + count * 24 + 16;
    if (count > 1000 || data > bank.size()) return false;
    std::array<Sample, kCount> samples;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = 32 + i * 24;
        const auto id = std::find(std::begin(kIds), std::end(kIds), word(bank, at));
        const std::uint32_t pitches = word(bank, at + 8), pitch = ((pitches & 0xFFFF) + (pitches >> 16)) / 2;  // the game picks one between them
        if (id == std::end(kIds)) continue;
        Sample &sample = samples[id - std::begin(kIds)];
        sample.step = pitch / 4096.0;
        sample.gain = kLevel * static_cast<float>(bank[at + 16]);
        if (!pitch || !decode(bank, data + word(bank, at + 4), sample)) return false;
    }
    for (const Sample &sample : samples)
        if (sample.pcm.empty()) return false;
    g_samples = std::move(samples);
    g_ready.store(true, std::memory_order_release);
    return true;
}
bool load() { return load(f1art::read_disc); }

void play(Sound sound) { g_wanted[static_cast<std::size_t>(sound)] = true; }
void preview(bool on) { g_preview = on; }
void volume(int percent) { g_volume = percent; }

void mix(std::int16_t *samples, std::size_t frames) {
    if (!g_ready.load(std::memory_order_acquire)) return;
    static std::array<double, kCount> at = [] { std::array<double, kCount> none; none.fill(-1.0); return none; }();  // -1: not playing
    const float volume = static_cast<float>(g_volume) / 100.0f;
    for (std::size_t s = 0; s < kCount; ++s) {
        const Sample &sample = g_samples[s];
        const float gain = sample.gain * volume;
        if (s == kPreview) {
            if (!g_preview) at[s] = -1.0;
            else if (at[s] < 0.0) at[s] = 0.0;
        } else if (g_wanted[s].exchange(false)) at[s] = 0.0;
        for (std::size_t i = 0; at[s] >= 0.0 && i < frames; ++i) {
            const auto n = static_cast<std::size_t>(at[s]);
            const float next = n + 1 < sample.pcm.size() ? sample.pcm[n + 1] : 0.0f;
            const int v = static_cast<int>((sample.pcm[n] + (next - sample.pcm[n]) * static_cast<float>(at[s] - static_cast<double>(n))) * gain);
            for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
            at[s] += sample.step;
            if (at[s] >= static_cast<double>(sample.pcm.size())) at[s] = s == kPreview ? static_cast<double>(sample.loop) : -1.0;
        }
    }
}

}  // namespace f1sound
