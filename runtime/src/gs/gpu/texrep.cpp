#include "texrep.hpp"

#define XXH_INLINE_ALL
// memcpy reads: xxHash's GCC/clang default (1) reads the input through a plain aligned(1) u64, which breaks strict aliasing on the uint32_t
// palette words of identify_now; at -O2/-O3 the reads moved above the stores and 4-bit CLUT hashes were wrong (EVOLUTION-E4A-CLUT-T4.md)
#define XXH_FORCE_MEMORY_ACCESS 0
#include "../../../vendor/xxhash/xxhash.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace ps2::gs::texrep {

namespace {

constexpr std::uint32_t kBlocks = kMemory / 256, kPages = kMemory / 8192;  // 16384 blocks, 512 pages
constexpr std::uint32_t kPsmCT32 = 0x00, kPsmT8 = 0x13, kPsmT4 = 0x14;

// ---- state (drawing thread only) ----
struct Key {
    std::uint64_t h0, h1;
    std::uint32_t bits;
    bool pal;
    bool operator==(const Key &o) const { return h0 == o.h0 && h1 == o.h1 && bits == o.bits && pal == o.pal; }
};
struct KeyHash {
    std::size_t operator()(const Key &k) const {
        const std::uint64_t x = k.h0 ^ (k.h1 * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(k.bits) << 17) ^ (k.pal ? 1ull : 0ull);
        return static_cast<std::size_t>(x ^ (x >> 29));
    }
};
struct Slot {
    std::uint32_t id;
    bool ambiguous;
};
struct Entry {
    std::filesystem::path path;
    std::uint32_t bits;
    bool paletted;
    std::uint64_t h0, h1;
};
std::vector<Entry> g_entries;
std::unordered_map<Key, Slot, KeyHash> g_index;
IndexStats g_stats;
bool g_enabled = false, g_log = false;
const std::uint32_t *g_tab = nullptr;

// Shadow bookkeeping. g_clock numbers the writes: a page's epoch is the clock value of its last write, so a texture's hash is still good
// while the largest epoch of its pages is the one it was made under. g_gen changes whenever anything that identify depends on changes.
std::uint64_t g_page_epoch[kPages];
std::uint64_t g_clock = 1, g_gen = 1;
std::uint64_t g_stale[kBlocks / 64];  // one bit per 256-byte block: the GPU wrote it and the shadow has not been made exact since
bool g_clut_stale[32];                 // per group of 16 palette slots: the memory it was loaded from was stale at the load
// diag (PS2_TEX_NAMES_LOG=1): the write that last made each page stale, to say why a texture was "stale"
Marker g_marker{~0u, 0, 0, 0, 0, 0, 0, 0}, g_page_marker[kPages];
// the span a stale answer asks to be read back (refresh_wanted); lo >= hi = nothing asked
std::uint64_t g_want_lo = ~0ull, g_want_hi = 0;
// frames (refresh_wanted calls) and the frame a draw last touched each page: a page drawn in the last 2 frames is a surface the game keeps
// redrawing (an effect), never a pack texture, and is not read back. g_results counts identify answers for the PS2_TEX_NAMES_LOG summary.
std::uint32_t g_frame = 0, g_page_drawn[kPages];
std::uint64_t g_results[5], g_refreshes = 0, g_refresh_bytes = 0;
// diag: stale answers by cause (0 texture drawn in the last 2 frames, 1 texture settled, 2 palette only) and whether the shadow's bytes would have hit
std::uint64_t g_stale_kind[3][2];
bool settled_page(std::uint32_t page) { return g_frame - g_page_drawn[page] >= 2; }
void want(std::uint64_t lo, std::uint64_t hi) { g_want_lo = std::min(g_want_lo, lo), g_want_hi = std::max(g_want_hi, hi); }

struct TexHash {
    std::uint64_t hash = 0, epoch = ~0ull;
    std::vector<std::uint32_t> blocks;  // byte addresses, 256 aligned, Y outer X inner
    std::vector<std::uint16_t> pages;
};
std::unordered_map<std::uint64_t, TexHash> g_hashes;
std::size_t g_hash_blocks = 0;

struct Memo {
    bool valid = false;
    std::uint64_t tex0 = 0, texa = 0, gen = 0;
    const std::uint32_t *clut = nullptr;
    const std::uint8_t *memory = nullptr;
    Result result = Result::miss;
    std::uint32_t id = kNone;
} g_memo[64];  // direct mapped: the textures a frame alternates between each keep their answer while nothing it depends on changes (g_gen)
std::unordered_set<std::string> g_logged;

// ---- formats ----
struct Fmt {
    std::uint32_t pw, ph, bw, bh, table, shift;
    bool full;  // a write of whole blocks replaces every bit of them (false: CT24, Z24 and the 8H/4H formats keep some bits)
};
bool fmt_of(std::uint32_t psm, Fmt &f) {
    switch (psm) {
    case 0x00: f = {64, 32, 8, 8, 0, 0, true}; return true;
    case 0x01: f = {64, 32, 8, 8, 0, 0, false}; return true;
    case 0x02: f = {64, 64, 16, 8, 4096, 0, true}; return true;
    case 0x0A: f = {64, 64, 16, 8, 8192, 0, true}; return true;
    case 0x30: f = {64, 32, 8, 8, 2048, 0, true}; return true;
    case 0x31: f = {64, 32, 8, 8, 2048, 0, false}; return true;
    case 0x32: f = {64, 64, 16, 8, 12288, 0, true}; return true;
    case 0x3A: f = {64, 64, 16, 8, 16384, 0, true}; return true;
    case 0x13: f = {128, 64, 16, 16, 20480, 0, true}; return true;
    case 0x14: f = {128, 128, 32, 16, 28672, 1, true}; return true;
    case 0x1B: case 0x24: case 0x2C: f = {64, 32, 8, 8, 0, 0, false}; return true;
    default: return false;
    }
}
bool supported(std::uint32_t psm) { return psm == kPsmCT32 || psm == kPsmT8 || psm == kPsmT4; }

std::string utf8(const std::filesystem::path &p) {
    std::string s;
    for (auto c : p.u8string()) s.push_back(static_cast<char>(c));
    return s;
}

// ---- spans, epochs and stale bits ----
void span_of(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, std::uint64_t &lo, std::uint64_t &hi) {
    Fmt f;
    if (!fmt_of(psm, f)) f = {64, 32, 8, 8, 0, 0, false};
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / f.pw);
    const auto page = [&](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint64_t>(bp) * 256 + (x / f.pw + static_cast<std::uint64_t>(y / f.ph) * per_row) * 8192; };
    lo = std::min<std::uint64_t>(page(x0, y0), static_cast<std::uint64_t>(bp) * 256);
    hi = page(x1, y1) + 8192;
}

// calls f(word, mask) for the blocks first..last (inclusive, no wrap)
template <class F>
void each_word(std::uint32_t first, std::uint32_t last, F f) {
    for (std::uint32_t w = first >> 6; w <= last >> 6; ++w) {
        std::uint64_t m = ~0ull;
        if (w == first >> 6) m &= ~0ull << (first & 63);
        if (w == last >> 6) m &= ~0ull >> (63 - (last & 63));
        f(w, m);
    }
}
// the same for the blocks that the bytes lo..hi touch (even in part), wrapping at 4 MiB
template <class F>
void each_span(std::uint64_t lo, std::uint64_t hi, F f) {
    if (hi <= lo) return;
    if (hi - lo >= kMemory) {
        each_word(0, kBlocks - 1, f);
        return;
    }
    const std::uint32_t first = static_cast<std::uint32_t>((lo >> 8) & (kBlocks - 1));
    const std::uint32_t count = static_cast<std::uint32_t>(((hi - 1) >> 8) - (lo >> 8) + 1);
    const std::uint32_t last = first + count - 1;
    if (last < kBlocks) {
        each_word(first, last, f);
    } else {
        each_word(first, kBlocks - 1, f);
        each_word(0, last - kBlocks, f);
    }
}
bool settled(std::uint64_t lo, std::uint64_t hi) {
    bool ok = true;
    each_span(lo, hi, [&](std::uint32_t w, std::uint64_t m) {
        const std::uint64_t s = g_stale[w] & m;
        if ((s & 0xFFFFFFFFull) && !settled_page(w * 2)) ok = false;
        if ((s >> 32) && !settled_page(w * 2 + 1)) ok = false;
    });
    return ok;
}

bool any_stale(std::uint64_t lo, std::uint64_t hi) {
    bool any = false;
    each_span(lo, hi, [&](std::uint32_t w, std::uint64_t m) { any = any || (g_stale[w] & m) != 0; });
    return any;
}
void bump(std::uint64_t lo, std::uint64_t hi) {
    ++g_gen;
    ++g_clock;
    if (hi <= lo) return;
    if (hi - lo >= kMemory) {
        for (auto &e : g_page_epoch) e = g_clock;
        return;
    }
    const std::uint64_t first = lo >> 13, count = ((hi - 1) >> 13) - first + 1;
    for (std::uint64_t i = 0; i < count; ++i) g_page_epoch[(first + i) & (kPages - 1)] = g_clock;
}
bool stale_bit(std::uint32_t block) { return (g_stale[block >> 6] >> (block & 63)) & 1u; }
bool page_has_stale(std::uint32_t page) { return ((g_stale[page >> 1] >> ((page & 1u) * 32)) & 0xFFFFFFFFull) != 0; }  // a page is 32 blocks

// ---- names ----
bool hex_digits(const std::string &s, std::size_t b, std::size_t e, std::size_t min_digits, std::size_t max_digits, std::uint64_t &v) {
    if (e <= b || e - b < min_digits || e - b > max_digits) return false;
    v = 0;
    for (std::size_t i = b; i < e; ++i) {
        const char c = s[i];
        std::uint32_t d;
        if (c >= '0' && c <= '9') d = static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<std::uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<std::uint32_t>(c - 'A' + 10);
        else return false;
        v = (v << 4) | d;
    }
    return true;
}

std::uint32_t normalise(std::uint32_t bits) { return supported(bits & 0x3Fu) ? bits & ~0x4000u : bits; }  // bit 14 was the TCC of old packs; current PCSX2 ignores it

std::string stem_text(std::uint64_t h0, std::uint64_t h1, std::uint32_t bits, bool pal) {
    char buf[64];
    if (pal) std::snprintf(buf, sizeof buf, "%llx-%llx-%08x", static_cast<unsigned long long>(h0), static_cast<unsigned long long>(h1), bits);
    else std::snprintf(buf, sizeof buf, "%llx-%08x", static_cast<unsigned long long>(h0), bits);
    return buf;
}

// ---- hashing ----
std::uint64_t hash_words(const void *data, std::size_t bytes) { return XXH3_64bits(data, bytes); }

std::uint32_t expand_palette_entry(std::uint32_t c, std::uint32_t cpsm, std::uint64_t texa) {
    if (cpsm == 0) return c;  // CT32: the raw word, alpha 0..0x80 as the GS keeps it
    const std::uint32_t ta0 = static_cast<std::uint32_t>(texa) & 0xFFu, ta1 = static_cast<std::uint32_t>(texa >> 32) & 0xFFu, aem = static_cast<std::uint32_t>(texa >> 15) & 1u;
    const std::uint32_t r = (c & 31u) << 3, g = ((c >> 5) & 31u) << 3, b = ((c >> 10) & 31u) << 3;
    const std::uint32_t a = (c & 0x8000u) ? ta1 : ((aem && (c & 0x7FFFu) == 0) ? 0u : ta0);
    return r | (g << 8) | (b << 16) | (a << 24);
}

TexHash &texture_hash(const std::uint8_t *memory, std::uint32_t psm, std::uint32_t tbp, std::uint32_t tbw, std::uint32_t tw, std::uint32_t th, bool &ok) {
    const std::uint64_t key = static_cast<std::uint64_t>(tbp) | (static_cast<std::uint64_t>(tbw) << 14) | (static_cast<std::uint64_t>(psm) << 20) | (static_cast<std::uint64_t>(tw) << 26) |
                              (static_cast<std::uint64_t>(th) << 30);
    if (g_hash_blocks > (1u << 16) || g_hashes.size() > 2048) {  // not a pack's worth of textures: start over rather than grow
        g_hashes.clear();
        g_hash_blocks = 0;
    }
    TexHash &h = g_hashes[key];
    if (h.blocks.empty()) {
        ok = block_addresses(psm, tbp, tbw, tw, th, h.blocks);
        if (!ok) return h;
        g_hash_blocks += h.blocks.size();
        bool seen[kPages] = {};
        for (std::uint32_t a : h.blocks) {
            const std::uint32_t p = a >> 13;
            if (!seen[p]) {
                seen[p] = true;
                h.pages.push_back(static_cast<std::uint16_t>(p));
            }
        }
        h.epoch = ~0ull;
    }
    ok = true;
    std::uint64_t epoch = 0;
    for (std::uint16_t p : h.pages) epoch = std::max(epoch, g_page_epoch[p]);
    if (epoch != h.epoch) {
        h.hash = hash_blocks(memory, h.blocks);
        h.epoch = epoch;
    }
    return h;
}

struct Why {
    std::uint64_t h0 = 0, h1 = 0;
    bool have = false;
    int stale_page = -2;  // diag: first stale page of the texture, -1 = only its palette was stale
};

Result identify_now(const Query &q, std::uint32_t &id, Why &why) {
    id = kNone;
    const std::uint64_t tex0 = q.tex0;
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(tex0 >> 14) & 0x3Fu, psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = std::min<std::uint32_t>(static_cast<std::uint32_t>(tex0 >> 26) & 0xFu, 10u), th = std::min<std::uint32_t>(static_cast<std::uint32_t>(tex0 >> 30) & 0xFu, 10u);
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u, csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    if (!supported(psm)) return Result::unidentifiable;
    const bool pal = psm != kPsmCT32;

    bool ok = false;
    TexHash &t = texture_hash(q.memory, psm, tbp, tbw, tw, th, ok);
    if (!ok) return Result::unidentifiable;
    why.h0 = t.hash;
    why.have = true;

    // stale: the texture's own blocks (a page filter first, most pages are clean)
    bool stale = false;
    for (std::uint16_t p : t.pages) stale = stale || page_has_stale(p);
    if (stale) {
        stale = false;
        for (std::uint32_t a : t.blocks)
            if (!stale && stale_bit(a >> 8)) stale = true, why.stale_page = static_cast<int>(a >> 13);
    }
    const bool tex_stale = stale;
    bool settled_all = true;
    if (stale) {
        std::uint16_t p0 = 0xFFFF, p1 = 0;
        for (std::uint16_t p : t.pages) {
            p0 = std::min(p0, p), p1 = std::max(p1, p);
            if (page_has_stale(p) && !settled_page(p)) settled_all = false;
        }
        if (settled_all) want(static_cast<std::uint64_t>(p0) * 8192, (static_cast<std::uint64_t>(p1) + 1) * 8192);
    } else {
        why.stale_page = -1;
    }

    std::uint64_t clut_hash = 0;
    if (pal) {
        if (cpsm != 0 && cpsm != 2 && cpsm != 0xA) return Result::unidentifiable;  // CT24 palette: not described, use the original
        const std::uint32_t count = psm == kPsmT8 ? 256u : 16u;
        std::uint32_t words[256];
        for (std::uint32_t i = 0; i < count; ++i) {
            // where load_clut (gs.cpp) puts entry i: T8 the 256 from slot 0 (the CSA rotation is the identity for the CSA 0 of real 8-bit palettes), T4 CSA * 16
            const std::uint32_t slot = psm == kPsmT8 ? (((csa & 15u) * 16u + i) & 255u) : (csm ? (csa * 16u + i) & 511u : ((csa & 15u) * 16u + i) & 255u);
            words[i] = expand_palette_entry(q.clut[slot], cpsm, q.texa);
            stale = stale || g_clut_stale[slot >> 4];
        }
        clut_hash = hash_words(words, count * 4u);
        why.h1 = clut_hash;
    }
    if (stale) {
        std::uint32_t probe = kNone;
        const bool would = lookup(t.hash, clut_hash, psm | (tw << 6) | (th << 10), pal, probe) == Result::hit;
        ++g_stale_kind[tex_stale ? (settled_all ? 1 : 0) : 2][would ? 1 : 0];
        // TEXTURAS-01: only the palette is stale (Maximo redraws its palette strips on the GPU, with the values the shadow already has: 99% of
        // these named a pack entry). The texture's own blocks are exact, so a 64-bit hit on the shadow's palette is that texture: use it.
        if (!tex_stale && would) {
            id = probe;
            return Result::hit;
        }
        return Result::stale;
    }
    return lookup(t.hash, clut_hash, psm | (tw << 6) | (th << 10), pal, id);
}

}  // namespace

const char *name(Result r) {
    switch (r) {
    case Result::hit: return "hit";
    case Result::miss: return "miss";
    case Result::ambiguous: return "ambiguous";
    case Result::stale: return "stale";
    default: return "unidentifiable";
    }
}

bool parse_name(const std::string &filename, ParsedName &out) {
    if (filename.size() < 5) return false;
    std::string ext = filename.substr(filename.size() - 4);
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".png") return false;
    const std::string stem = filename.substr(0, filename.size() - 4);
    std::size_t cut[2], parts = 1;
    for (std::size_t i = 0; i < stem.size(); ++i)
        if (stem[i] == '-') {
            if (parts > 2) return false;
            cut[parts - 1] = i;
            ++parts;
        }
    if (parts < 2 || parts > 3) return false;
    std::uint64_t h0 = 0, h1 = 0, bits = 0;
    if (!hex_digits(stem, 0, cut[0], 1, 16, h0)) return false;
    if (parts == 2) {
        if (!hex_digits(stem, cut[0] + 1, stem.size(), 8, 8, bits)) return false;
    } else {
        if (!hex_digits(stem, cut[0] + 1, cut[1], 1, 16, h1) || !hex_digits(stem, cut[1] + 1, stem.size(), 8, 8, bits)) return false;
    }
    out.tex0_hash = h0;
    out.clut_hash = h1;
    out.bits = static_cast<std::uint32_t>(bits);
    out.paletted = parts == 3;
    return true;
}

bool init(const std::vector<std::filesystem::path> &roots, const std::uint32_t *swizzle) {
    g_tab = swizzle;
    g_entries.clear();
    g_index.clear();
    g_hashes.clear();
    g_hash_blocks = 0;
    g_logged.clear();
    g_stats = IndexStats{};
    g_enabled = false;
    for (Memo &m : g_memo) m = Memo{};
    const char *log = std::getenv("PS2_TEX_NAMES_LOG");
    g_log = log && log[0] == '1';
    memory_loaded();
    if (roots.empty()) return false;

    std::string where;
    for (const std::filesystem::path &root : roots) {
        std::vector<std::filesystem::path> files;
        std::error_code ec;
        std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code fe;
            if (it->is_regular_file(fe)) files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());  // the same pack always gives the same first path of an ambiguous pair
        for (const std::filesystem::path &p : files) {
            std::string file;
            for (auto c : p.filename().u8string()) file.push_back(static_cast<char>(c));
            std::string lower = file;
            for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".png") != 0) continue;  // not a texture file at all: not counted
            ParsedName n;
            if (!parse_name(file, n)) {
                ++g_stats.ignored;  // the PCSX2 also leaves these (copies with a suffix, region and mip names) alone
                continue;
            }
            ++g_stats.names;
            ++(n.paletted ? g_stats.paletted : g_stats.direct);
            if (!supported(n.bits & 0x3Fu)) ++g_stats.unsupported;
            const Key k{n.tex0_hash, n.paletted ? n.clut_hash : 0, normalise(n.bits), n.paletted};
            const auto found = g_index.find(k);
            if (found == g_index.end()) {
                g_index[k] = Slot{static_cast<std::uint32_t>(g_entries.size()), false};
                g_entries.push_back({p, n.bits, n.paletted, n.tex0_hash, n.clut_hash});
            } else {
                if (!found->second.ambiguous) ++g_stats.ambiguous;
                found->second.ambiguous = true;
                std::fprintf(stderr, "[texrep] ambiguous name, never replaced: %s and %s\n", utf8(g_entries[found->second.id].path).c_str(), utf8(p).c_str());
            }
        }
        if (!where.empty()) where += ", ";
        where += utf8(root);
    }
    g_enabled = !g_entries.empty();
    std::fprintf(stderr, "[texrep] indexed %u names (%u paletted, %u direct, %u unsupported formats, %u ignored, %u ambiguous) from %s\n", g_stats.names, g_stats.paletted, g_stats.direct,
                 g_stats.unsupported, g_stats.ignored, g_stats.ambiguous, where.c_str());
    if (g_enabled && g_tab) {
        std::uint32_t failures = 0;
        if (self_check(failures)) std::fprintf(stderr, "[texrep] block-stream self-check ok\n");
        else std::fprintf(stderr, "[texrep] block-stream self-check FAILED in %u configurations: replacement is unreliable\n", failures);
    }
    return g_enabled;
}

bool enabled() { return g_enabled; }
const IndexStats &stats() { return g_stats; }
std::uint32_t entry_count() { return static_cast<std::uint32_t>(g_entries.size()); }
const std::filesystem::path &entry_path(std::uint32_t id) { return g_entries[id].path; }
std::string entry_stem(std::uint32_t id) {
    const Entry &e = g_entries[id];
    return stem_text(e.h0, e.h1, e.bits, e.paletted);
}
void entry_size(std::uint32_t id, std::uint32_t &tw, std::uint32_t &th) {
    tw = (g_entries[id].bits >> 6) & 0xFu;
    th = (g_entries[id].bits >> 10) & 0xFu;
}

Result lookup(std::uint64_t tex0_hash, std::uint64_t clut_hash, std::uint32_t bits, bool paletted, std::uint32_t &id) {
    id = kNone;
    const auto it = g_index.find(Key{tex0_hash, paletted ? clut_hash : 0, normalise(bits), paletted});
    if (it == g_index.end()) return Result::miss;
    if (it->second.ambiguous) return Result::ambiguous;
    id = it->second.id;
    return Result::hit;
}

Result identify(const Query &q, std::uint32_t &id) {
    id = kNone;
    if (!g_enabled || !g_tab) return Result::unidentifiable;
    const std::uint64_t mk = q.tex0 & ~((7ull << 34) | (7ull << 61));  // TCC, TFX and CLD do not change which texture this is
    Memo &memo = g_memo[(mk * 0x9E3779B97F4A7C15ull) >> 58];
    if (memo.valid && memo.tex0 == mk && memo.texa == q.texa && memo.gen == g_gen && memo.clut == q.clut && memo.memory == q.memory) {
        id = memo.id;
        ++g_results[static_cast<int>(memo.result)];
        return memo.result;
    }
    Why why;
    const Result r = identify_now(q, id, why);
    ++g_results[static_cast<int>(r)];
    // a stale answer is not kept: whether it asks for a read-back depends on how long ago its pages were drawn, not only on g_gen
    memo = r == Result::stale ? Memo{} : Memo{true, mk, q.texa, g_gen, q.clut, q.memory, r, id};
    if (g_log) {
        const std::uint32_t psm = static_cast<std::uint32_t>(q.tex0 >> 20) & 0x3Fu, tw = static_cast<std::uint32_t>(q.tex0 >> 26) & 0xFu, th = static_cast<std::uint32_t>(q.tex0 >> 30) & 0xFu;
        const std::uint32_t tbp = static_cast<std::uint32_t>(q.tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(q.tex0 >> 14) & 0x3Fu;
        const std::uint32_t cbp = static_cast<std::uint32_t>(q.tex0 >> 37) & 0x3FFFu, csa = static_cast<std::uint32_t>(q.tex0 >> 56) & 0x1Fu, cpsm = static_cast<std::uint32_t>(q.tex0 >> 51) & 0xFu;
        const std::uint32_t mxl = static_cast<std::uint32_t>(q.tex1 >> 2) & 7u;
        // the name shown has bit 14 clear and no TEXA bits: what this build looks up (the pack's own name may carry 0x4000)
        const std::string stem = why.have ? stem_text(why.h0, why.h1, psm | (tw << 6) | (th << 10), psm != kPsmCT32) : std::string("-");
        std::string key = stem + "|" + name(r);
        if (!why.have) key += "|" + std::to_string(tbp) + "|" + std::to_string(psm);
        if (g_logged.insert(key).second) {
            std::fprintf(stderr, "[texrep] %s %s psm=%u tw=%u th=%u tbp=%u tbw=%u cbp=%u csa=%u cpsm=%u mxl=%u\n", stem.c_str(), name(r), psm, tw, th, tbp, tbw, cbp, csa, cpsm, mxl);
            if (r == Result::stale) {
                if (why.stale_page < 0) std::fprintf(stderr, "[texrep-stale] %s: palette only\n", stem.c_str());
                else {
                    const Marker &m = g_page_marker[why.stale_page];
                    std::fprintf(stderr, "[texrep-stale] %s: page %d, last marked by bp=%u bw=%u psm=%u %s box %d,%d-%d,%d\n", stem.c_str(), why.stale_page,
                                 m.bp, m.bw, m.psm, m.z ? "Z" : "frame", m.x0, m.y0, m.x1, m.y1);
                }
            }
        }
    }
    return r;
}

// What is exact and what is conservative:
//  - exact: the shadow equals the GPU's memory for every block that is not stale. Uploads and palette loads are replayed on the CPU in
//    program order; a download copies the GPU's bytes in and clears the stale bits it covers.
//  - conservative: a draw marks the whole span of pages from its frame (and, when it writes depth, Z) base to the last page its box
//    reaches, whether or not a pixel really changed there (masks, tests, scissor are not looked at); an upload clears stale only for
//    blocks it overwrites completely and only for formats whose write replaces every bit; a local copy marks its whole destination span
//    when any source page it reads is stale, and never clears; a palette loaded from stale memory keeps its group stale until the next load.
//    A stale block makes identify answer "stale": the original texture is used, never a guess from old bytes. One exception (TEXTURAS-01): when only
//    the palette is stale and the shadow's palette still names a pack entry, the texture's own blocks being exact, that entry is used.
void set_marker(const Marker &m) { g_marker = m; }

bool refresh_wanted(std::uint32_t &first, std::uint32_t &bytes) {
    ++g_frame;
    if (g_log && g_frame % 60 == 0)
        std::fprintf(stderr, "[texrep-count] frame %u: hit %llu miss %llu ambiguous %llu stale %llu unidentifiable %llu | refreshes %llu (%llu bytes)\n", g_frame,
                     (unsigned long long)g_results[0], (unsigned long long)g_results[1], (unsigned long long)g_results[2], (unsigned long long)g_results[3],
                     (unsigned long long)g_results[4], (unsigned long long)g_refreshes, (unsigned long long)g_refresh_bytes);
    if (g_log && g_frame % 60 == 0)
        std::fprintf(stderr, "[texrep-why] frame %u: stale texture-recent %llu (would hit %llu) texture-settled %llu (%llu) palette %llu (%llu)\n", g_frame,
                     (unsigned long long)(g_stale_kind[0][0] + g_stale_kind[0][1]), (unsigned long long)g_stale_kind[0][1], (unsigned long long)(g_stale_kind[1][0] + g_stale_kind[1][1]),
                     (unsigned long long)g_stale_kind[1][1], (unsigned long long)(g_stale_kind[2][0] + g_stale_kind[2][1]), (unsigned long long)g_stale_kind[2][1]);
    if (g_want_hi <= g_want_lo) return false;
    const std::uint64_t hi = std::min<std::uint64_t>(g_want_hi, kMemory);
    first = static_cast<std::uint32_t>(std::min<std::uint64_t>(g_want_lo, hi));
    bytes = static_cast<std::uint32_t>(hi - first);
    g_want_lo = ~0ull, g_want_hi = 0;
    ++g_refreshes, g_refresh_bytes += bytes;
    if (g_log) std::fprintf(stderr, "[texrep] refresh %u bytes at 0x%06X\n", bytes, first);
    return bytes != 0;
}

void span_stale(std::uint64_t lo, std::uint64_t hi) {
    bool changed = false;
    each_span(lo, hi, [&](std::uint32_t w, std::uint64_t m) {
        if (m & 0xFFFFFFFFull) g_page_drawn[w * 2] = g_frame;
        if (m >> 32) g_page_drawn[w * 2 + 1] = g_frame;
        const std::uint64_t fresh = m & ~g_stale[w];
        changed = changed || fresh != 0;
        if (g_log && (fresh & 0xFFFFFFFFull)) g_page_marker[w * 2] = g_marker;
        if (g_log && (fresh >> 32)) g_page_marker[w * 2 + 1] = g_marker;
        g_stale[w] |= m;
    });
    g_marker = Marker{~0u, 0, 0, 0, 0, 0, 0, 0};  // a call without set_marker before it (reset, depth restore, local copy) shows bp=4294967295
    if (changed) ++g_gen;
}

void rect_written(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h, bool complete) {
    if (!w || !h) return;
    std::uint64_t lo, hi;
    span_of(psm, bp, bw, x, y, x + w - 1, y + h - 1, lo, hi);
    bump(lo, hi);
    Fmt f;
    if (!complete || !g_tab || !fmt_of(psm, f) || !f.full || x + w > 2048 || y + h > 2048) return;
    const std::uint32_t bx0 = (x + f.bw - 1) / f.bw, bx1 = (x + w) / f.bw, by0 = (y + f.bh - 1) / f.bh, by1 = (y + h) / f.bh;
    for (std::uint32_t by = by0; by < by1; ++by)
        for (std::uint32_t bx = bx0; bx < bx1; ++bx) {
            const std::uint32_t block = texel_address(psm, bp, bw, bx * f.bw, by * f.bh) >> 8;
            g_stale[block >> 6] &= ~(1ull << (block & 63));
        }
}

void rect_copied(std::uint32_t sbp, std::uint32_t sbw, std::uint32_t spsm, std::uint32_t sx, std::uint32_t sy, std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm,
                 std::uint32_t dx, std::uint32_t dy, std::uint32_t w, std::uint32_t h) {
    if (!w || !h) return;
    std::uint64_t slo, shi, dlo, dhi;
    span_of(spsm, sbp, sbw, sx, sy, sx + w - 1, sy + h - 1, slo, shi);
    span_of(dpsm, dbp, dbw, dx, dy, dx + w - 1, dy + h - 1, dlo, dhi);
    const bool dirty = any_stale(slo, shi);
    bump(dlo, dhi);
    if (dirty) span_stale(dlo, dhi);
}

void exact(std::uint32_t first, std::uint32_t bytes) {
    if (!bytes) return;
    bump(first, static_cast<std::uint64_t>(first) + bytes);
    const std::uint64_t b0 = (static_cast<std::uint64_t>(first) + 255) >> 8, b1 = (static_cast<std::uint64_t>(first) + bytes) >> 8;  // blocks wholly inside
    if (b1 > b0 && b1 <= kBlocks) each_word(static_cast<std::uint32_t>(b0), static_cast<std::uint32_t>(b1 - 1), [&](std::uint32_t w, std::uint64_t m) { g_stale[w] &= ~m; });
}

void memory_loaded() {
    bump(0, kMemory);
    std::memset(g_stale, 0, sizeof g_stale);
    std::memset(g_clut_stale, 0, sizeof g_clut_stale);
}

void clut_loaded(std::uint64_t tex0, std::uint64_t texclut) {
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu, cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const bool eight = psm == kPsmT8 || psm == 0x1B;
    const std::uint32_t pf = cpsm == 0 ? 0u : cpsm;
    std::uint64_t lo, hi;
    if (csm) {
        const std::uint32_t cbw = static_cast<std::uint32_t>(texclut) & 0x3Fu, cou = static_cast<std::uint32_t>(texclut >> 6) & 0x3Fu, cov = static_cast<std::uint32_t>(texclut >> 12) & 0x3FFu;
        span_of(pf, cbp, cbw, cou * 16, cov, cou * 16 + 255, cov, lo, hi);
    } else {
        span_of(pf, cbp, 1, 0, 0, 15, 15, lo, hi);
    }
    const bool stale = any_stale(lo, hi);
    if (stale && g_enabled && settled(lo, hi)) want(lo, hi);  // the game drew there (TEXTURAS-01): read it back at the frame's end, the next load is exact
    const std::uint32_t count = eight ? 256u : 16u;
    for (std::uint32_t i = 0; i < count; ++i) {  // the slots as load_clut in gs.cpp writes them
        const std::uint32_t slot = csm ? (csa * 16u + i) & 511u : eight ? i : ((csa & 15u) * 16u + i) & 255u;
        g_clut_stale[slot >> 4] = stale;
    }
    ++g_gen;
}

std::uint32_t texel_address(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    Fmt f;
    if (!g_tab || !fmt_of(psm, f)) f = {64, 32, 8, 8, 0, 0, false};
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / f.pw);
    const std::uint32_t page = bp * 256 + ((x / f.pw) + (y / f.ph) * per_row) * 8192;
    const std::uint32_t off = g_tab ? g_tab[f.table + (y & (f.ph - 1)) * f.pw + (x & (f.pw - 1))] >> f.shift : 0;
    return (page + off) & (kMemory - 1);
}

bool block_addresses(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t tw, std::uint32_t th, std::vector<std::uint32_t> &out) {
    out.clear();
    Fmt f;
    if (!supported(psm) || !fmt_of(psm, f) || tw > 10 || th > 10 || (1u << tw) < f.bw || (1u << th) < f.bh) return false;
    const std::uint32_t nx = (1u << tw) / f.bw, ny = (1u << th) / f.bh;
    out.reserve(static_cast<std::size_t>(nx) * ny);
    for (std::uint32_t by = 0; by < ny; ++by)
        for (std::uint32_t bx = 0; bx < nx; ++bx) out.push_back(texel_address(psm, bp, bw, bx * f.bw, by * f.bh) & ~255u);
    return true;
}

std::uint64_t hash_blocks(const std::uint8_t *memory, const std::vector<std::uint32_t> &blocks) {
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    for (std::uint32_t a : blocks) XXH3_64bits_update(&state, memory + a, 256);
    return XXH3_64bits_digest(&state);
}

bool self_check(std::uint32_t &failures) {
    failures = 0;
    if (!g_tab) return false;
    std::vector<std::uint8_t> mem(kMemory);
    std::uint64_t s = 0x9E3779B97F4A7C15ull;
    for (std::uint8_t &b : mem) {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        b = static_cast<std::uint8_t>(s >> 24);
    }
    struct Config {
        std::uint32_t psm, bp, bw, tw, th;
    };
    const Config configs[] = {{kPsmCT32, 0, 4, 7, 6},   {kPsmCT32, 0x120, 8, 9, 8},  {kPsmCT32, 0x3F40, 2, 5, 5}, {kPsmT8, 0x300, 4, 7, 6},    {kPsmT8, 0x1000, 8, 9, 9},
                              {kPsmT8, 0x2A0, 2, 5, 4},  {kPsmT4, 0x200, 2, 7, 7},    {kPsmT4, 0x2A0, 4, 8, 6},   {kPsmT4, 0x1F40, 1, 5, 4},    {kPsmT4, 0x3FE0, 8, 9, 9}};
    for (const Config &c : configs) {
        std::vector<std::uint32_t> addrs;
        Fmt f;
        if (!block_addresses(c.psm, c.bp, c.bw, c.tw, c.th, addrs) || !fmt_of(c.psm, f)) {
            ++failures;
            continue;
        }
        const std::uint32_t width = 1u << c.tw, height = 1u << c.th, nx = width / f.bw;
        const std::uint32_t bytes_per_texel = c.psm == kPsmCT32 ? 4u : 1u;
        std::vector<std::uint8_t> fast, slow(addrs.size() * 256), covered(addrs.size() * 256, 0);
        for (std::uint32_t a : addrs) fast.insert(fast.end(), mem.begin() + a, mem.begin() + a + 256);
        bool bad = false;
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint32_t a = texel_address(c.psm, c.bp, c.bw, x, y), block = (y / f.bh) * nx + x / f.bw;
                if ((a & ~255u) != addrs[block]) bad = true;  // a texel outside its block
                for (std::uint32_t k = 0; k < bytes_per_texel; ++k) {
                    slow[block * 256 + ((a + k) & 255)] = mem[(a + k) & (kMemory - 1)];
                    covered[block * 256 + ((a + k) & 255)] = 1;
                }
            }
        if (std::find(covered.begin(), covered.end(), 0) != covered.end()) bad = true;  // a block byte no texel reaches
        if (slow != fast) bad = true;
        failures += bad ? 1 : 0;
    }
    return failures == 0;
}

ResamplePlan resample_plan(std::uint32_t base_w, std::uint32_t base_h, std::uint32_t png_w, std::uint32_t png_h) {
    const std::uint32_t mw = std::min(png_w, 1024u), mh = std::min(png_h, 1024u);
    std::uint32_t k = 0;
    while (k < 3 && (base_w << (k + 1)) <= mw && (base_h << (k + 1)) <= mh) ++k;
    return {k, base_w << k, base_h << k};
}

void resample(const std::uint32_t *src, std::uint32_t sw, std::uint32_t sh, std::uint32_t dw, std::uint32_t dh, std::vector<std::uint32_t> &out) {
    constexpr int kC = 7;  // premultiplied r, g, b, alpha, then plain r, g, b (kept for output pixels that no alpha reaches)
    std::vector<float> acc(static_cast<std::size_t>(dw) * dh * kC, 0.0f), row(static_cast<std::size_t>(dw) * kC);
    const double sx = static_cast<double>(dw) / sw, sy = static_cast<double>(dh) / sh;  // a source pixel covers this much of the target (clamp to edge: nothing outside is read)
    for (std::uint32_t y = 0; y < sh; ++y) {
        std::fill(row.begin(), row.end(), 0.0f);
        for (std::uint32_t x = 0; x < sw; ++x) {
            const std::uint32_t p = src[static_cast<std::size_t>(y) * sw + x];
            const float r = static_cast<float>(p & 255u), g = static_cast<float>((p >> 8) & 255u), b = static_cast<float>((p >> 16) & 255u), a = static_cast<float>(p >> 24);
            const float v[kC] = {r * a, g * a, b * a, a, r, g, b};
            const double d0 = x * sx, d1 = (x + 1) * sx;
            for (std::uint32_t i = static_cast<std::uint32_t>(d0); i < dw && i < d1; ++i) {
                const float wgt = static_cast<float>(std::min(d1, i + 1.0) - std::max(d0, static_cast<double>(i)));
                if (wgt <= 0.0f) continue;
                for (int c = 0; c < kC; ++c) row[static_cast<std::size_t>(i) * kC + c] += wgt * v[c];
            }
        }
        const double e0 = y * sy, e1 = (y + 1) * sy;
        for (std::uint32_t j = static_cast<std::uint32_t>(e0); j < dh && j < e1; ++j) {
            const float wgt = static_cast<float>(std::min(e1, j + 1.0) - std::max(e0, static_cast<double>(j)));
            if (wgt <= 0.0f) continue;
            float *dst = acc.data() + static_cast<std::size_t>(j) * dw * kC;
            for (std::size_t i = 0; i < row.size(); ++i) dst[i] += wgt * row[i];
        }
    }
    out.resize(static_cast<std::size_t>(dw) * dh);
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
    for (std::size_t i = 0; i < out.size(); ++i) {
        const float *a = acc.data() + i * kC;
        std::uint32_t r, g, b;
        if (a[3] > 1e-6f) r = byte(a[0] / a[3]), g = byte(a[1] / a[3]), b = byte(a[2] / a[3]);
        else r = byte(a[4]), g = byte(a[5]), b = byte(a[6]);
        out[i] = r | (g << 8) | (b << 16) | (byte(a[3]) << 24);
    }
}

}  // namespace ps2::gs::texrep
