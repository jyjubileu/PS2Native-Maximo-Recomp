#include "maximo_sword_hud.hpp"

#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <iterator>
#include <memory>
#include <numbers>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <filesystem>
#include <string_view>
#endif

namespace maximo::swordhud {
namespace {

// The pictures: assets/ui/hud_espada, one for each element, made by hud-moderna/gerar-jogo.ps1. Each has drawings of the whole HUD, two in
// each row, at twice its size on a screen of 1080 lines: the sword in its three lengths, the lights of the emblem, the plate of the power in its six
// lengths, and what burns behind them, its frames for the shortest sword first. The lengths are CRESCE and PLACA in hud.html.
constexpr int kWidth = 624, kHeight = 216, kSheet = 2, kElements = 5;
constexpr int kLonger[] = {0, 58, 145}, kPlates[] = {68, 136, 180, 208, 240, 288};
constexpr int kLights = std::size(kLonger), kFirstPlate = kLights + 1, kFixed = kFirstPlate + std::size(kPlates);
int length_for(int blocks) { return blocks <= 3 ? 0 : blocks <= 5 ? 1 : 2; }
int plate_for(int parts) { return parts <= 4 ? parts - 1 : parts <= 6 ? 4 : 5; }
constexpr int kLeft = 10, kTop = 12;  // where it is on that screen
constexpr double kBehind = 17;        // PERTO in hud.html: the sword's x are 17 less than drawn there
constexpr const wchar_t *kFiles[kElements] = {L"normal.png", L"fogo.png", L"gelo.png", L"pura.png", L"armageddon.png"};

struct Image { int x = 0, y = 0, w = 0, h = 0; std::vector<std::uint32_t> pixels; };  // premultiplied, without its empty borders
struct Set { std::vector<Image> images; int frames = 0; };
struct Library { double scale = 0; std::array<Set, kElements> sets; bool good = false; };

unsigned part(std::uint32_t p, int shift) { return p >> shift & 255; }
void over(std::uint32_t &under, std::uint32_t p) {  // both premultiplied
    const unsigned rest = 255 - (p >> 24);
    if (rest == 255 && !p) return;
    std::uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) out |= std::min(255u, part(p, s) + (part(under, s) * rest + 127) / 255) << s;
    under = out;
}
std::uint32_t paint_of(double r, double g, double b, double a) {
    const auto v = [&](double c) { return static_cast<std::uint32_t>(std::clamp(c * a, 0.0, 255.0) + .5); };
    return v(r) | v(g) << 8 | v(b) << 16 | v(255) << 24;
}

// One drawing of the sheet at `scale` times its size on a screen of 1080 lines: each pixel is the mean of what it covers.
Image resized(const std::uint32_t *sheet, double scale) {
    const int w = static_cast<int>(std::lround(kWidth * scale)), h = static_cast<int>(std::lround(kHeight * scale)), from_w = kWidth * kSheet, from_h = kHeight * kSheet;
    struct Span { int first; std::vector<float> weight; };
    const auto spans = [](int to, int from) {
        std::vector<Span> out(to);
        const double step = static_cast<double>(from) / to, wide = std::max(step, 1.0);
        for (int i = 0; i < to; ++i) {
            const double middle = (i + .5) * step, a = middle - wide / 2, b = middle + wide / 2;
            out[i].first = static_cast<int>(std::floor(a));
            for (int k = out[i].first; k < b; ++k) out[i].weight.push_back(static_cast<float>((std::min(b, k + 1.0) - std::max<double>(a, k)) / wide));
        }
        return out;
    };
    const auto across = spans(w, from_w), down = spans(h, from_h);
    std::vector<std::array<float, 4>> rows(static_cast<std::size_t>(w) * from_h);
    for (int y = 0; y < from_h; ++y)
        for (int x = 0; x < w; ++x) {
            auto &to = rows[static_cast<std::size_t>(y) * w + x];
            for (std::size_t k = 0; k < across[x].weight.size(); ++k) {
                const auto p = sheet[static_cast<std::size_t>(y) * from_w * 2 + std::clamp(across[x].first + static_cast<int>(k), 0, from_w - 1)];
                if (!p) continue;
                const float a = static_cast<float>(p >> 24) / 255 * across[x].weight[k];  // the file is not premultiplied
                to[0] += part(p, 0) * a, to[1] += part(p, 8) * a, to[2] += part(p, 16) * a, to[3] += 255 * a;
            }
        }
    std::vector<std::uint32_t> whole(static_cast<std::size_t>(w) * h);
    int x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::array<float, 4> sum{};
            for (std::size_t k = 0; k < down[y].weight.size(); ++k) {
                const auto &p = rows[static_cast<std::size_t>(std::clamp(down[y].first + static_cast<int>(k), 0, from_h - 1)) * w + x];
                for (int c = 0; c < 4; ++c) sum[c] += p[c] * down[y].weight[k];
            }
            std::uint32_t p = 0;
            for (int c = 0; c < 4; ++c) p |= static_cast<std::uint32_t>(std::clamp(sum[c] + .5f, 0.f, 255.f)) << 8 * c;
            if (!p) continue;
            whole[static_cast<std::size_t>(y) * w + x] = p;
            x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
        }
    Image out;
    if (x0 >= x1) return out;
    out.x = x0, out.y = y0, out.w = x1 - x0, out.h = y1 - y0;
    for (int y = y0; y < y1; ++y) out.pixels.insert(out.pixels.end(), whole.begin() + static_cast<std::ptrdiff_t>(y) * w + x0, whole.begin() + static_cast<std::ptrdiff_t>(y) * w + x1);
    return out;
}

std::unique_ptr<Library> read_library(double scale) {
    auto library = std::make_unique<Library>();
    library->scale = scale;
#ifdef _WIN32
    const auto began = std::chrono::steady_clock::now();
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::array<wchar_t, 32768> exe{};
    const DWORD size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    const auto folder = std::filesystem::path(std::wstring_view(exe.data(), size)).parent_path() / L"assets" / L"ui" / L"hud_espada";
    IWICImagingFactory *factory = nullptr;
    library->good = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, reinterpret_cast<void **>(&factory)));
    for (int e = 0; e < kElements && library->good; ++e) {
        IWICBitmapDecoder *decoder = nullptr;
        IWICBitmapFrameDecode *frame = nullptr;
        IWICFormatConverter *converter = nullptr;
        UINT w = 0, h = 0;
        std::vector<std::uint32_t> sheet;
        bool good = SUCCEEDED(factory->CreateDecoderFromFilename((folder / kFiles[e]).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) &&
                    SUCCEEDED(frame->GetSize(&w, &h)) && w == 2 * kWidth * kSheet && h % (kHeight * kSheet) == 0 && 2 * h / (kHeight * kSheet) >= kFixed + kLights && h <= 32 * kHeight * kSheet && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                    SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom));
        if (good) sheet.resize(static_cast<std::size_t>(w) * h), good = SUCCEEDED(converter->CopyPixels(nullptr, 4 * w, 4 * w * h, reinterpret_cast<BYTE *>(sheet.data())));
        if (converter) converter->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
        const int frames = (2 * static_cast<int>(h) / (kHeight * kSheet) - kFixed) / kLights, drawings = kFixed + kLights * frames;
        for (int i = 0; good && i < drawings; ++i) library->sets[e].images.push_back(resized(sheet.data() + static_cast<std::size_t>(i / 2) * w * kHeight * kSheet + i % 2 * kWidth * kSheet, scale));
        library->sets[e].frames = frames;
        library->good = good;
    }
    if (factory) factory->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    std::fprintf(stderr, library->good ? "[hud] the sword's pictures are ready, x%.2f, %lld ms\n" : "[hud] the sword's pictures cannot be read: the game keeps its own HUD (x%.2f, %lld ms)\n", scale,
                 static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()));
#endif
    return library;
}

std::unique_ptr<Library> g_library;
std::future<std::unique_ptr<Library>> g_reading;
bool g_failed = false, g_arrived = false;
Now g_painted;

Now read() {
    const std::scoped_lock lock(g_mutex);
    Now now = g_now;
    if (!replaces() || ps2::frames_run() - g_frame > 8) now.shown = false;  // the game draws no HUD now
    if (!now.shown) return {};
    now.step %= g_library->sets[now.element].frames;
    return now;
}
struct Canvas {
    int w, h;
    double scale;
    std::vector<std::uint32_t> pixels;
    std::uint32_t &at(int x, int y) { return pixels[static_cast<std::size_t>(y) * w + x]; }

    template <typename Keep> void put(const Image &image, Keep &&keep) {
        for (int y = 0; y < std::min(image.h, h - image.y); ++y)
            for (int x = 0; x < std::min(image.w, w - image.x); ++x)
                if (const auto p = image.pixels[static_cast<std::size_t>(y) * image.w + x]; p && keep(image.x + x, image.y + y)) over(at(image.x + x, image.y + y), p);
    }
    void put(const Image &image) { put(image, [](int, int) { return true; }); }

    // A part of a bar, leaning 4 to the right: `colour` gets how far down it is, 0 to 1.
    template <typename Colour> void lean(double x, double y, double wide, double high, double grow, Colour &&colour) {
        const double top = (y - grow) * scale, bottom = (y + high + grow) * scale;
        for (int row = std::max(0, static_cast<int>(top)); row < std::min<double>(h, bottom); ++row) {
            const double tall = std::min(row + 1.0, bottom) - std::max<double>(row, top), down = std::clamp((row + .5 - y * scale) / (high * scale), 0.0, 1.0);
            const double left = (x + 4 * (1 - down) - grow) * scale, right = (x + 4 * (1 - down) + wide + grow) * scale;
            for (int column = std::max(0, static_cast<int>(left)); column < std::min<double>(w, right); ++column)
                over(at(column, row), colour(down, std::clamp(tall, 0.0, 1.0) * std::clamp(std::min(column + 1.0, right) - std::max<double>(column, left), 0.0, 1.0)));
        }
    }
    void bar(double x, double y, double wide, double high, double full, const std::array<std::array<int, 3>, 3> &colours) {
        lean(x, y, wide, high, .4, [](double, double a) { return paint_of(255, 255, 255, .16 * a); });
        lean(x, y, wide, high, 0, [](double, double a) { return paint_of(8, 10, 13, a); });
        if (full <= 0) return;
        lean(x, y, wide * std::min(full, 1.0), high, 0, [&](double down, double a) {
            const int i = down < .5 ? 0 : 1;
            const double f = down * 2 - i, light = down * high < 1.4 ? .5 : 0;
            const auto mix = [&](int c) { const double v = colours[i][c] + (colours[i + 1][c] - colours[i][c]) * f; return v + (255 - v) * light; };
            return paint_of(mix(0), mix(1), mix(2), a);
        });
    }
};

void draw(const Now &now, Canvas &c) {
    const Set &set = g_library->sets[now.element];
    const int length = length_for(now.blocks);
    c.put(set.images[kFixed + length * set.frames + now.step]);
    if (now.parts) c.put(set.images[kFirstPlate + plate_for(now.parts)]);
    c.put(set.images[length]);
    c.put(set.images[kLights], [&](int x, int y) {  // the ring by the charge, the marks inside it by the units left, both from the top and clockwise
        const double dx = (x + .5) / c.scale - 100, dy = (y + .5) / c.scale - 100, turn = std::fmod(std::atan2(dx, -dy) * 180 / std::numbers::pi + 360, 360);
        if (dx * dx + dy * dy < 40 * 40) return now.element && static_cast<int>(turn / 18 + .5) % 20 < now.units;
        const int quarter = std::min(3, static_cast<int>(turn / 90));
        const double lit = now.charge / 10.0 - quarter;
        return lit > 0 && (turn - 90 * quarter - 7) / 76 <= (lit >= 1 ? 2 : lit);
    });
    // `count` equal parts in `room`, with 4 between them
    const auto parts = [&](double x, double y, double room, double high, int count, double full, const std::array<std::array<int, 3>, 3> &colours) {
        const double step = (room + 4) / count;
        for (int i = 0; i < count; ++i) c.bar(x - kBehind + step * i, y, step - 4, high, full - i, colours);
    };
    parts(208, 92, 170 + kLonger[length], 16, now.blocks, now.life / 200.0, {{{184, 255, 138}, {63, 206, 58}, {12, 122, 36}}});
    if (now.parts) parts(212, 133, kPlates[plate_for(now.parts)] - 5, 7, now.parts, now.power / 640.0, {{{255, 154, 134}, {224, 42, 42}, {125, 10, 20}}});
    if (now.fade)  // with the game's picture, which is under this one
        for (auto &p : c.pixels) {
            std::uint32_t out = p & 0xff000000;
            for (int s = 0; s < 24; s += 8) out |= (part(p, s) * (255 - now.fade) + part(now.fade_colour, s) * (p >> 24) / 255 * now.fade + 127) / 255 << s;
            p = out;
        }
}

std::uint32_t premultiplied(std::uint32_t p) { return paint_of(part(p, 0), part(p, 8), part(p, 16), (p >> 24) / 255.0); }
std::uint32_t straight(std::uint32_t p) {
    const unsigned a = p >> 24;
    if (!a || a == 255) return p;
    std::uint32_t out = a << 24;
    for (int s = 0; s < 24; s += 8) out |= std::min(255u, (part(p, s) * 255 + a / 2) / a) << s;
    return out;
}

}  // namespace

// The part of the window that the game's picture has.
double height_of(int window_width, int window_height, double shape) { return std::min<double>(window_height, window_width / shape); }
double shape_of(bool wide) { return wide ? 16.0 / 9 : 4.0 / 3; }

bool showing() { return read().shown; }

bool due(int window_width, int window_height, bool wide, int percent) {
    if (g_reading.valid() && g_reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        g_library = g_reading.get(), g_arrived = true;
        g_failed = !g_library->good;
        g_ready = g_library->good;
    }
    if (!g_on.load(std::memory_order_relaxed)) return g_painted.shown;
    if (window_width <= 0 || window_height <= 0) return false;
    const double scale = height_of(window_width, window_height, shape_of(wide)) / 1080 * percent / 100;
    if (!g_reading.valid() && !g_failed && (!g_library || std::abs(g_library->scale - scale) > 1e-6)) g_reading = std::async(std::launch::async, read_library, scale);
    const Now now = read();
    return !(now == g_painted) || (now.shown && g_arrived);
}

void paint(int window_width, int window_height, bool wide, int percent, quickmenu::Picture &panel) {
    const Now now = read();
    g_painted = now, g_arrived = false;
    if (!now.shown || window_width <= 0 || window_height <= 0) return;
    const double shape = shape_of(wide), high = height_of(window_width, window_height, shape), scale = high / 1080 * percent / 100;
    // Until the pictures of a new size are there, the old ones.
    Canvas c{static_cast<int>(std::lround(kWidth * g_library->scale)), static_cast<int>(std::lround(kHeight * g_library->scale)), g_library->scale, {}};
    c.pixels.resize(static_cast<std::size_t>(c.w) * c.h);
    draw(now, c);
    const int x = static_cast<int>((window_width - high * shape) / 2 + kLeft * scale), y = static_cast<int>((window_height - high) / 2 + kTop * scale);
    quickmenu::Picture out;
    const bool alone = panel.rgba.empty();
    out.x = alone ? x : std::min(x, panel.x), out.y = alone ? y : std::min(y, panel.y);
    out.width = std::min(window_width, alone ? x + c.w : std::max(x + c.w, panel.x + panel.width)) - out.x;
    out.height = std::min(window_height, alone ? y + c.h : std::max(y + c.h, panel.y + panel.height)) - out.y;
    if (out.width <= 0 || out.height <= 0) return;
    out.rgba.resize(static_cast<std::size_t>(out.width) * out.height);
    const auto lay = [&](int left, int top, int w, int h, auto &&pixel) {
        for (int row = 0; row < h && top + row < out.height; ++row)
            for (int column = 0; column < w && left + column < out.width; ++column)
                if (const auto p = pixel(static_cast<std::size_t>(row) * w + column)) over(out.rgba[static_cast<std::size_t>(top + row) * out.width + left + column], p);
    };
    lay(x - out.x, y - out.y, c.w, c.h, [&](std::size_t i) { return c.pixels[i]; });
    if (!alone) lay(panel.x - out.x, panel.y - out.y, panel.width, panel.height, [&](std::size_t i) { const auto p = panel.rgba[i]; return p >> 24 ? premultiplied(p) : 0; });
    for (auto &p : out.rgba) p = straight(p);
    panel = std::move(out);
}

}  // namespace maximo::swordhud
