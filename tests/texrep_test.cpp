// The PCSX2-compatible texture identity (runtime/src/gs/gpu/texrep.cpp), no game needed: ninja ps2texreptest
// Names, the XXH3 known answer, the block stream against a per-texel walk (the real address tables of gs.cpp), the index and its
// ambiguity rule, identify against a synthetic memory (hit, miss, stale, a rewritten texture), and the resampling sizes.
#include "../runtime/src/gs/gpu/texrep.hpp"
#include "../runtime/src/gs/gpu/ovcache.hpp"

#define XXH_INLINE_ALL
#define XXH_FORCE_MEMORY_ACCESS 0  // as texrep.cpp: the reference hashes must not depend on the aliasing bug it had
#include "../runtime/vendor/xxhash/xxhash.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ps2::gs {
void init();
void swizzle_tables(std::vector<std::uint32_t> &out);
}  // namespace ps2::gs

namespace tr = ps2::gs::texrep;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
            ++g_failed;                                                                 \
        }                                                                               \
    } while (0)

static void touch(const fs::path &p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p).put('x');
}

static std::string hex(std::uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof b, "%llx", static_cast<unsigned long long>(v));
    return b;
}
static std::string bits8(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

static void test_names() {
    tr::ParsedName n;
    CHECK(tr::parse_name("204f716b411cdbd8-d8dff9ade5cebd7b-00006653.png", n));
    CHECK(n.paletted && n.tex0_hash == 0x204f716b411cdbd8ull && n.clut_hash == 0xd8dff9ade5cebd7bull && n.bits == 0x6653);
    CHECK(tr::parse_name("6ade696678acafc8-00006200.PNG", n));
    CHECK(!n.paletted && n.tex0_hash == 0x6ade696678acafc8ull && n.bits == 0x6200);
    CHECK(tr::parse_name("e-f-00001553.png", n));  // no leading zeros: one digit each
    CHECK(n.tex0_hash == 0xe && n.clut_hash == 0xf);
    CHECK(!tr::parse_name("8b3e852432ab46fe-50f1e1611ad22c15-00001553__01.png", n));  // the duplicate copy
    CHECK(!tr::parse_name("1-2-00001553-r10x10.png", n));                               // region
    CHECK(!tr::parse_name("1-2-00001553-mip1.png", n));
    CHECK(!tr::parse_name("1-2-3-4.png", n));
    CHECK(!tr::parse_name("1-2-00001553.txt", n));
    CHECK(!tr::parse_name("g-00001553.png", n));
    CHECK(!tr::parse_name("12345678901234567-00001553.png", n));  // 17 digits
    CHECK(!tr::parse_name("1-1553.png", n));                       // bits are %08x
}

static void test_xxh() {
    CHECK(XXH3_64bits("", 0) == 0x2D06800538D394C2ull);
    // streaming and one shot agree over 256-byte updates
    std::vector<std::uint8_t> data(256 * 5);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<std::uint8_t>(i * 31 + 7);
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    for (int i = 0; i < 5; ++i) XXH3_64bits_update(&st, data.data() + i * 256, 256);
    CHECK(XXH3_64bits_digest(&st) == XXH3_64bits(data.data(), data.size()));
}

static void test_blocks(const std::vector<std::uint32_t> &tables) {
    (void)tables;
    std::uint32_t failures = 0;
    CHECK(tr::self_check(failures));
    CHECK(failures == 0);
    // the unsupported and too small cases are not identifiable
    std::vector<std::uint32_t> a;
    CHECK(!tr::block_addresses(0x02, 0, 4, 7, 6, a));    // CT16
    CHECK(!tr::block_addresses(0x14, 0, 4, 4, 4, a));    // 16 x 16 T4 is under one block (32 x 16)
    CHECK(tr::block_addresses(0x14, 0, 4, 5, 4, a) && a.size() == 1);
    CHECK(tr::block_addresses(0x13, 0, 4, 9, 9, a) && a.size() == (512 / 16) * (512 / 16));
    CHECK(tr::block_addresses(0x00, 0, 4, 7, 6, a) && a.size() == (128 / 8) * (64 / 8));
    for (std::uint32_t x : a) CHECK(x % 256 == 0 && x < tr::kMemory);
}

static void test_index() {
    const fs::path dir = fs::temp_directory_path() / ("texrep_test_idx_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    touch(dir / "a" / "204f716b411cdbd8-d8dff9ade5cebd7b-00006653.png");
    touch(dir / "b" / "204f716b411cdbd8-d8dff9ade5cebd7b-00002653.png");  // differs only in bit 14: ambiguous
    touch(dir / "6ade696678acafc8-00006200.png");
    touch(dir / "c" / "d35840d395b9eca4-12f9c7c36d7d4eaa-000019d4.png");
    touch(dir / "8b3e852432ab46fe-50f1e1611ad22c15-00001553__01.png");
    touch(dir / "notes.txt");
    touch(dir / "weird.png");
    touch(dir / "1-00000002.PNG");  // CT16: indexed, never produced by identify
    std::vector<std::uint32_t> tables;
    ps2::gs::swizzle_tables(tables);
    CHECK(tr::init({dir}, tables.data()));
    const tr::IndexStats &s = tr::stats();
    CHECK(s.names == 5 && s.paletted == 3 && s.direct == 2 && s.unsupported == 1 && s.ignored == 2 && s.ambiguous == 1);
    CHECK(tr::entry_count() == 4);
    std::uint32_t id = 0;
    CHECK(tr::lookup(0x204f716b411cdbd8ull, 0xd8dff9ade5cebd7bull, 0x6653, true, id) == tr::Result::ambiguous && id == tr::kNone);
    CHECK(tr::lookup(0x204f716b411cdbd8ull, 0xd8dff9ade5cebd7bull, 0x2653, true, id) == tr::Result::ambiguous);
    CHECK(tr::lookup(0x6ade696678acafc8ull, 0, 0x6200, false, id) == tr::Result::hit && id != tr::kNone);
    CHECK(tr::lookup(0x6ade696678acafc8ull, 0, 0x2200, false, id) == tr::Result::hit);  // bit 14 masked for CT32
    CHECK(tr::lookup(0x6ade696678acafc8ull, 1, 0x6200, true, id) == tr::Result::miss);
    CHECK(tr::lookup(0xd35840d395b9eca4ull, 0, 0x19d4, true, id) == tr::Result::miss);
    CHECK(tr::lookup(0xd35840d395b9eca4ull, 0x12f9c7c36d7d4eaaull, 0x19d4, true, id) == tr::Result::hit);
    CHECK(tr::lookup(0x1, 0, 0x0002, false, id) == tr::Result::hit && id != tr::kNone);  // an unsupported PSM keeps its bits exactly
    CHECK(tr::entry_stem(id) == "1-00000002");
    CHECK(tr::lookup(0x1, 0, 0x4002, false, id) == tr::Result::miss);
    fs::remove_all(dir);
}

static std::uint64_t tex0_of(std::uint32_t tbp, std::uint32_t tbw, std::uint32_t psm, std::uint32_t tw, std::uint32_t th) {
    return static_cast<std::uint64_t>(tbp) | (static_cast<std::uint64_t>(tbw) << 14) | (static_cast<std::uint64_t>(psm) << 20) | (static_cast<std::uint64_t>(tw) << 26) |
           (static_cast<std::uint64_t>(th) << 30);
}

static void test_identify() {
    std::vector<std::uint32_t> tables;
    ps2::gs::swizzle_tables(tables);
    std::vector<std::uint8_t> mem(tr::kMemory);
    std::uint64_t s = 12345;
    for (std::uint8_t &b : mem) s ^= s << 13, s ^= s >> 7, s ^= s << 17, b = static_cast<std::uint8_t>(s >> 20);
    std::vector<std::uint32_t> clut(512, 0);
    for (std::uint32_t i = 0; i < 512; ++i) clut[i] = 0x80000000u | (i * 0x010203u);

    // the names the pack would hold for: a CT32 256 x 256 at 0x400 (tbw 4), and a T8 128 x 64 at 0x800 (tbw 2) with the palette in slots 0..255
    tr::init({}, tables.data());
    std::vector<std::uint32_t> blocks;
    CHECK(tr::block_addresses(0x00, 0x400, 4, 8, 8, blocks));
    const std::uint64_t h32 = tr::hash_blocks(mem.data(), blocks);
    std::vector<std::uint8_t> flat;
    for (std::uint32_t b : blocks) flat.insert(flat.end(), mem.begin() + b, mem.begin() + b + 256);
    CHECK(h32 == XXH3_64bits(flat.data(), flat.size()));
    CHECK(tr::block_addresses(0x13, 0x800, 2, 7, 6, blocks));
    const std::uint64_t h8 = tr::hash_blocks(mem.data(), blocks);
    std::vector<std::uint32_t> pal(256);
    for (std::uint32_t i = 0; i < 256; ++i) pal[i] = clut[i];
    const std::uint64_t hc = XXH3_64bits(pal.data(), pal.size() * 4);

    const fs::path dir = fs::temp_directory_path() / ("texrep_test_id_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    touch(dir / "x" / (hex(h32) + "-" + bits8(0x00 | (8 << 6) | (8 << 10) | 0x4000) + ".png"));       // bit 14 of an old pack
    touch(dir / "y" / (hex(h8) + "-" + hex(hc) + "-" + bits8(0x13 | (7 << 6) | (6 << 10)) + ".png"));
    CHECK(tr::init({dir}, tables.data()));

    tr::Query q{mem.data(), clut.data(), tex0_of(0x400, 4, 0x00, 8, 8), 0, 0};
    std::uint32_t id = 0;
    CHECK(tr::identify(q, id) == tr::Result::hit && id != tr::kNone);
    CHECK(tr::entry_stem(id).find(hex(h32)) == 0);
    q.tex0 = tex0_of(0x800, 2, 0x13, 7, 6);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // another palette with the same pixels is another texture
    clut[3] ^= 0x00FFFFFFu;
    q.tex0 = tex0_of(0x800, 2, 0x13, 7, 6) | (1ull << 61);  // CLD does not matter
    tr::clut_loaded(q.tex0, 0);                              // the palette buffer changed: what gs.cpp reports after a load
    CHECK(tr::identify(q, id) == tr::Result::miss);
    clut[3] ^= 0x00FFFFFFu;
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // the texture is rewritten (an upload bumps the pages): rehashed, no longer the pack's
    mem[blocks[0] + 5] ^= 0xFF;
    tr::rect_written(0x800, 2, 0x13, 0, 0, 128, 64, true);
    CHECK(tr::identify(q, id) == tr::Result::miss);
    mem[blocks[0] + 5] ^= 0xFF;
    tr::rect_written(0x800, 2, 0x13, 0, 0, 128, 64, true);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // the GPU draws over it: stale, never a guess; a download makes it exact again
    tr::span_stale(0x800 * 256, 0x800 * 256 + 8192);
    CHECK(tr::identify(q, id) == tr::Result::stale && id == tr::kNone);
    tr::exact(0x800 * 256, 8192);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // an upload that covers the stale blocks clears them
    tr::span_stale(0x800 * 256, 0x800 * 256 + 8192);
    tr::rect_written(0x800, 2, 0x13, 0, 0, 128, 64, true);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // a palette loaded from stale memory (here: the palette source is page 0): if its bytes still name the pack entry, the texture's own blocks
    // being exact, the entry is used (TEXTURAS-01); other bytes stay stale, never a miss that could be a guess
    tr::span_stale(0, 8192);
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit && id != tr::kNone);
    clut[3] ^= 0x00FFFFFFu;
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::stale && id == tr::kNone);
    clut[3] ^= 0x00FFFFFFu;
    tr::clut_loaded(q.tex0, 0);
    tr::memory_loaded();  // a state load or reset: everything is exact
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // TEXTURAS-01: a stale answer asks for its pages (or the palette's source) to be read back; the request is handed out once
    std::uint32_t first = 0, bytes = 0;
    // (refresh_wanted is called once a frame); pages drawn in the last 2 frames are a surface the game keeps redrawing and are not asked for
    while (tr::refresh_wanted(first, bytes)) {}
    tr::span_stale(0x800 * 256, 0x800 * 256 + 8192);
    CHECK(tr::identify(q, id) == tr::Result::stale);
    CHECK(!tr::refresh_wanted(first, bytes));  // drawn this frame: not asked
    CHECK(tr::identify(q, id) == tr::Result::stale);
    CHECK(!tr::refresh_wanted(first, bytes));  // drawn the frame before: not asked
    CHECK(tr::identify(q, id) == tr::Result::stale);
    CHECK(tr::refresh_wanted(first, bytes) && first <= 0x800 * 256 && first + bytes >= 0x800 * 256 + 8192 && bytes <= 4u * 8192);
    CHECK(!tr::refresh_wanted(first, bytes));
    tr::exact(first, bytes);  // what gs.cpp does with it
    CHECK(tr::identify(q, id) == tr::Result::hit);
    tr::span_stale(0, 8192);
    tr::clut_loaded(q.tex0, 0);
    CHECK(!tr::refresh_wanted(first, bytes));
    CHECK(!tr::refresh_wanted(first, bytes));
    tr::clut_loaded(q.tex0, 0);  // the game loads the palette again two frames later
    CHECK(tr::refresh_wanted(first, bytes) && first == 0 && bytes > 0 && bytes <= 8192);
    tr::exact(first, bytes);
    tr::clut_loaded(q.tex0, 0);  // the next load reads exact memory
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // formats that are not matched
    q.tex0 = tex0_of(0x800, 2, 0x02, 7, 6);
    CHECK(tr::identify(q, id) == tr::Result::unidentifiable);
    q.tex0 = tex0_of(0x800, 2, 0x14, 4, 4);
    CHECK(tr::identify(q, id) == tr::Result::unidentifiable);
    fs::remove_all(dir);
}

// E4a: 4-bit textures. The palette is the 16 CT32 words of CBP 0x1AA9 that the checkpoint-4x3 scene loads (the shadow and the PCSX2 v2.9.179
// VRAM agree), and 0xade879db93e129d1 is the CLUT hash in the name PCSX2 dumped for that texture (EVOLUTION-E4A-B2.md).
static void test_identify_t4() {
    static const std::uint32_t kPal[16] = {0x00000000, 0x01020202, 0x02050505, 0x070E0E0E, 0x0B161616, 0x09121212, 0x04090909, 0x1B373737,
                                           0x22454545, 0x162C2C2C, 0x11232323, 0x0E1C1C1C, 0x34696969, 0x43868686, 0x58B1B1B1, 0x2A555555};
    constexpr std::uint64_t kH1 = 0xade879db93e129d1ull;
    CHECK(XXH3_64bits(kPal, sizeof kPal) == kH1);
    std::vector<std::uint32_t> tables;
    ps2::gs::swizzle_tables(tables);
    std::vector<std::uint8_t> mem(tr::kMemory);
    std::uint64_t s = 777;
    for (std::uint8_t &b : mem) s ^= s << 13, s ^= s >> 7, s ^= s << 17, b = static_cast<std::uint8_t>(s >> 20);
    std::vector<std::uint32_t> clut(512, 0x80FFFFFFu);  // what is not the palette must not be hashed
    tr::init({}, tables.data());
    std::vector<std::uint32_t> blocks;
    CHECK(tr::block_addresses(0x14, 0xC00, 2, 7, 7, blocks));
    const std::uint64_t h0 = tr::hash_blocks(mem.data(), blocks);
    const std::uint32_t bits = 0x14 | (7 << 6) | (7 << 10);
    const fs::path dir = fs::temp_directory_path() / ("texrep_test_t4_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    touch(dir / (hex(h0) + "-" + hex(kH1) + "-" + bits8(bits) + ".png"));
    CHECK(tr::init({dir}, tables.data()));
    std::uint32_t id = 0;
    // CSA (bits 56..60), CSM (bit 55), CLD (bits 61..63) of a TEX0 at 0xC00, tbw 2, 128 x 128, palette at CBP 0x1AA9
    const auto tex0 = [](std::uint64_t csa, std::uint64_t csm, std::uint64_t cld) { return tex0_of(0xC00, 2, 0x14, 7, 7) | (0x1AA9ull << 37) | (csa << 56) | (csm << 55) | (cld << 61); };
    const auto put = [&](std::uint32_t first) { for (std::uint32_t i = 0; i < 16; ++i) clut[first + i] = kPal[i]; };

    // CSM1, CSA 0: slots 0..15
    put(0);
    tr::Query q{mem.data(), clut.data(), tex0(0, 0, 1), 0, 0};
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit && id != tr::kNone);
    // a reload of another palette at the same CBP and CSA (CLD 1): the Memo must not answer with the old palette
    clut[5] ^= 0x00010101u;
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::miss && id == tr::kNone);
    clut[5] ^= 0x00010101u;
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // CSA 3 (CSM1): slots 48..63; slots 0..15 hold something else
    std::fill(clut.begin(), clut.end(), 0x80FFFFFFu);
    put(48);
    q.tex0 = tex0(3, 0, 1);
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // CSA 19 in CSM1 wraps to slots 48..63 (CSA & 15); in CSM2 it is slots 304..319
    q.tex0 = tex0(19, 0, 1);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    q.tex0 = tex0(19, 1, 1);
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::miss);
    put(304);
    tr::clut_loaded(q.tex0, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    // CLD does not change which texture it is (CLD 0 keeps the palette)
    q.tex0 = tex0(19, 1, 0);
    CHECK(tr::identify(q, id) == tr::Result::hit);
    fs::remove_all(dir);
}

static void test_resample() {
    const auto plan = [](std::uint32_t bw, std::uint32_t bh, std::uint32_t pw, std::uint32_t ph, std::uint32_t k, std::uint32_t w, std::uint32_t h) {
        const tr::ResamplePlan p = tr::resample_plan(bw, bh, pw, ph);
        return p.k == k && p.w == w && p.h == h;
    };
    CHECK(plan(128, 64, 4899, 2449, 3, 1024, 512));
    CHECK(plan(256, 64, 1024, 280, 2, 1024, 256));
    CHECK(plan(32, 32, 1024, 1024, 3, 256, 256));
    CHECK(plan(512, 512, 1024, 1024, 1, 1024, 1024));
    CHECK(plan(512, 512, 600, 600, 0, 512, 512));
    CHECK(plan(256, 256, 100, 100, 0, 256, 256));  // smaller than the base: k = 0, upsampled

    // opaque red left half, transparent (hidden blue) right half: the border keeps red, the hidden colour is not mixed in
    const std::uint32_t sw = 16, sh = 8;
    std::vector<std::uint32_t> src(sw * sh), out;
    for (std::uint32_t y = 0; y < sh; ++y)
        for (std::uint32_t x = 0; x < sw; ++x) src[y * sw + x] = x < 8 ? (0xFFu | (128u << 24)) : (0xFF0000u);
    tr::resample(src.data(), sw, sh, 5, 3, out);  // not a multiple: fractional coverage
    CHECK(out.size() == 15);
    for (std::uint32_t y = 0; y < 3; ++y) {
        const std::uint32_t border = out[y * 5 + 2];  // covers source columns 6.4 .. 9.6: part red, part transparent
        CHECK((border & 0xFFFFFFu) == 0x0000FFu);     // red (r in the low byte), no blue bled in
        CHECK((border >> 24) > 0 && (border >> 24) < 128);
        CHECK((out[y * 5 + 0] & 0xFFFFFFu) == 0x0000FFu && (out[y * 5 + 0] >> 24) == 128);
        CHECK((out[y * 5 + 4] >> 24) == 0 && (out[y * 5 + 4] & 0xFFFFFFu) == 0xFF0000u);  // hidden colour kept where nothing is visible
    }
    // exact size is not resampled by the loader; the filter alone with the same size is the identity
    std::vector<std::uint32_t> same;
    tr::resample(src.data(), sw, sh, sw, sh, same);
    CHECK(same == src);
}

// ---- E4b: the override cache (ovcache.hpp), on a tiny area. The fake keeps a tag per word of the area (owner * 1000 + version) and the
// references the recorded commands of the pending submit hold; at each submit every reference must still find its own tag (a picture
// overwritten before the card reads it is exactly the H-E2 defect), and no upload may land on a referenced block.
namespace oc = ps2::gs::ovcache;

static void test_buddy() {
    oc::Buddy b;
    std::uint32_t o = 0;
    CHECK(!b.take(0, o));  // before reset: nothing
    b.reset(28, 4);        // 16 + 8 + 4
    CHECK(b.free_words() == 28);
    std::uint32_t a = 0, c = 0, d = 0;
    CHECK(b.take(4, a) && a == 0);
    CHECK(b.take(3, c) && c == 16);
    CHECK(b.take(2, d) && d == 24);
    CHECK(!b.take(0, o));
    b.free(d, 2), b.free(c, 3), b.free(a, 4);
    CHECK(b.free_words() == 28);
    CHECK(b.lists[4].size() == 1 && b.lists[3].size() == 1 && b.lists[2].size() == 1);  // no merge past the area (28 ^ 4, 24 at order 3)
    b.reset(16, 4);  // fragmentation: one word taken, 15 free, no 16 block
    CHECK(b.take(0, o) && o == 0);
    CHECK(b.free_words() == 15 && !b.take(4, a));
    CHECK(b.take(3, a) && a == 8);
    b.free(a, 3), b.free(o, 0);
    CHECK(b.take(4, a) && a == 0);  // merged back whole
    CHECK(oc::order_of(1) == 0 && oc::order_of(2) == 1 && oc::order_of(3) == 2 && oc::order_of(1u << 20) == 20);
}

struct FakeOps {
    struct Own {
        std::uint32_t order = 0, version = 0;
        std::uint32_t slot = oc::kNone;
        bool dirty = false, bad = false;
    };
    struct Ref {
        std::uint32_t offset, order, tag;
    };
    oc::Cache c;
    std::uint64_t ser = 1;
    bool splittable = true;
    int submits = 0, errors = 0;
    std::vector<std::uint32_t> area, req, out;
    std::vector<Own> own;
    std::vector<Ref> pending;

    FakeOps(std::uint32_t words, std::uint32_t owners) : area(words, 0), own(owners) { c.reset(words); }
    std::uint32_t tag(std::uint32_t owner) const { return owner * 1000 + own[owner].version + 1; }
    bool overlaps(std::uint32_t off, std::uint32_t order, const Ref &r) const { return off < r.offset + (1u << r.order) && r.offset < off + (1u << order); }

    bool resident(std::uint32_t i, std::uint32_t &slot) {
        const Own &o = own[req[i]];
        if (o.slot == oc::kNone || o.dirty) return false;
        slot = o.slot;
        return true;
    }
    bool load(std::uint32_t i, std::uint32_t &order) {
        if (own[req[i]].bad) return false;
        order = own[req[i]].order;
        return true;
    }
    void upload(std::uint32_t i, std::uint32_t slot) {
        if (slot == oc::kNone) return;
        const oc::Block &b = c.blocks[slot];
        for (const Ref &r : pending)
            if (overlaps(b.offset, b.order, r)) ++errors;  // a recorded command still reads that memory
        for (std::uint32_t w = 0; w < (1u << b.order); ++w) area[b.offset + w] = tag(req[i]);
    }
    void keep(std::uint32_t i, std::uint32_t slot) {
        Own &o = own[req[i]];
        if (o.slot != oc::kNone && o.slot != slot) c.orphan(o.slot);
        o.slot = slot;
        o.dirty = false;
    }
    void evicted(std::uint8_t, std::uint64_t owner, std::uint32_t slot) {
        if (own[owner].slot == slot) own[owner].slot = oc::kNone;
    }
    std::uint8_t kind(std::uint32_t) const { return 0; }
    std::uint64_t owner(std::uint32_t i) const { return req[i]; }
    bool can_split() const { return splittable; }
    void submit() {  // the card runs what was recorded: each reference must find its picture
        for (const Ref &r : pending)
            for (std::uint32_t w = 0; w < (1u << r.order); ++w)
                if (area[r.offset + w] != r.tag) {
                    ++errors;
                    break;
                }
        pending.clear();
        ++ser;
        ++submits;
    }
    std::uint64_t serial() const { return ser; }
    // one batch: place, then its set-ups "record" what they read
    void batch(const std::vector<std::uint32_t> &owners) {
        req = owners;
        oc::place(c, static_cast<std::uint32_t>(req.size()), *this, out);
        for (std::uint32_t i = 0; i < req.size(); ++i)
            if (out[i] != oc::kNone) {
                const oc::Block &b = c.blocks[out[i]];
                if (!b.live || b.used != ser) ++errors;  // what a batch reads is live and protected for this submit
                pending.push_back({b.offset, b.order, tag(req[i])});
            }
    }
};

static void test_ovcache_lru_and_pending() {
    FakeOps f(16, 8);
    for (auto &o : f.own) o.order = 2;  // 4 words each: 4 fit
    f.batch({0, 1, 2, 3});
    CHECK(f.c.st.loads == 4 && f.c.st.evicted == 0);
    f.submit();
    f.batch({0, 1});  // 0 and 1 now used in serial 2; 2 and 3 are older
    f.batch({4});      // room from the least recently used (2), never from 0/1 (pending)
    CHECK(f.own[2].slot == oc::kNone && f.own[0].slot != oc::kNone && f.own[1].slot != oc::kNone && f.own[4].slot != oc::kNone);
    CHECK(f.c.st.evicted == 1 && f.submits == 1);
    // only pending blocks left: alloc refuses, place() splits (a submit), then evicts
    f.batch({3, 5});  // 3 resident (touched), 5 needs room: 0,1,4 pending, 3 pending -> full -> split
    CHECK(f.c.st.full == 1 && f.c.st.splits == 1 && f.submits == 2);
    CHECK(f.own[3].slot != oc::kNone && f.own[5].slot != oc::kNone);  // the batch's own block survived the split
    f.submit();
    CHECK(f.errors == 0);
    // directly: alloc never takes a block used by the pending submit
    oc::Cache c;
    c.reset(8);
    const auto none = [](std::uint8_t, std::uint64_t, std::uint32_t) {};
    CHECK(c.alloc(3, 0, 1, 7, none) != oc::kNone);
    CHECK(c.alloc(0, 0, 2, 7, none) == oc::kNone);  // same serial: protected
    CHECK(c.alloc(0, 0, 2, 8, none) != oc::kNone);  // next submit: may leave
}

static void test_ovcache_too_big_and_determinism() {
    // a batch that needs more than the area: re-placed from empty, biggest first; what does not fit falls back, the same whatever was resident
    const auto run = [](const std::vector<std::uint32_t> &history, std::vector<std::uint32_t> &placed, oc::Stats &st) {
        FakeOps f(16, 10);
        const std::uint32_t orders[10] = {3, 3, 2, 2, 1, 1, 0, 0, 3, 2};
        for (std::uint32_t i = 0; i < 10; ++i) f.own[i].order = orders[i];
        for (std::uint32_t h : history) f.batch({h}), f.submit();
        f.batch({6, 2, 0, 8, 3, 4});  // 1 + 4 + 8 + 8 + 4 + 2 = 27 > 16
        placed.clear();
        for (std::uint32_t i = 0; i < f.req.size(); ++i) placed.push_back(f.out[i] != oc::kNone);
        f.submit();
        st = f.c.st;
        return f.errors;
    };
    std::vector<std::uint32_t> p1, p2, p3;
    oc::Stats s1, s2, s3;
    CHECK(run({}, p1, s1) == 0);
    CHECK(run({7, 9, 2, 5}, p2, s2) == 0);
    CHECK(run({0, 8, 3, 1, 6}, p3, s3) == 0);
    CHECK(p1 == p2 && p1 == p3);
    CHECK(s1.canonical == 1 && s1.no_room == s2.no_room && s1.no_room == s3.no_room && s1.no_room > 0);
    // biggest first: 0 and 8 (8 words each) fill the 16; the rest fall back
    CHECK((p1 == std::vector<std::uint32_t>{0, 0, 1, 1, 0, 0}));
    // the card path / a captured frame cannot submit: the picture alone falls back, nothing is overwritten
    FakeOps g(16, 4);
    g.splittable = false;
    for (auto &o : g.own) o.order = 3;
    g.batch({0, 1});
    g.batch({2});  // 0 and 1 pending, no split
    CHECK(g.out[0] == oc::kNone && g.c.st.no_room == 1 && g.c.st.splits == 0);
    g.submit();
    CHECK(g.errors == 0);
}

// E4b step 3: PS2_TEX_GPU_MIB (exact sizes only), the size taken under the device's limits, and the real-size areas: a 150 MiB batch of
// 1K (4 MiB) and 512 (1 MiB) pictures fits one 256 MiB tree with no re-placement, and not evo-e4e's 112 MiB (64 + 32 + 16).
static void test_area_size() {
    CHECK(oc::parse_area_mib("") == 256);
    for (const char *ok : {"64", "112", "128", "256", "512"}) CHECK(oc::parse_area_mib(ok) == static_cast<std::uint32_t>(std::stoul(ok)));
    for (const char *bad : {"0", "100", "1024", "96", "-64", "256 ", "abc", "99999999999999999999", "0x100", "11 2"}) CHECK(oc::parse_area_mib(bad) == 0);
    const std::uint64_t base = 48ull << 20, mib = 1ull << 20;
    CHECK(oc::pick_area_mib(256, base, 2048 * mib) == 256);
    CHECK(oc::pick_area_mib(112, base, 2048 * mib) == 112);  // never rounded to 64
    CHECK(oc::pick_area_mib(512, base, 2048 * mib) == 512);
    CHECK(oc::pick_area_mib(256, base, base + 256 * mib) == 256);      // exactly at the limit
    CHECK(oc::pick_area_mib(256, base, base + 256 * mib - 1) == 128);  // one byte short: down the list
    CHECK(oc::pick_area_mib(256, base, 160 * mib) == 112);
    CHECK(oc::pick_area_mib(512, base, 128 * mib) == 64);  // the WebGPU default binding
    CHECK(oc::pick_area_mib(256, base, 100 * mib) == 0);   // none: replacement off
    CHECK(oc::pick_area_mib(64, base, 40 * mib) == 0);     // the base alone is over
    struct Ops {
        std::vector<std::uint32_t> orders, slot;
        std::uint64_t ser = 1;
        bool resident(std::uint32_t i, std::uint32_t &s) { return (s = slot[i]) != oc::kNone; }
        bool load(std::uint32_t i, std::uint32_t &o) { return o = orders[i], true; }
        void upload(std::uint32_t, std::uint32_t) {}
        void keep(std::uint32_t i, std::uint32_t s) { slot[i] = s; }
        void evicted(std::uint8_t, std::uint64_t o, std::uint32_t s) {
            if (slot[o] == s) slot[o] = oc::kNone;
        }
        std::uint8_t kind(std::uint32_t) const { return 0; }
        std::uint64_t owner(std::uint32_t i) const { return i; }
        bool can_split() const { return true; }
        void submit() { ++ser; }
        std::uint64_t serial() const { return ser; }
    };
    const auto run = [](std::uint32_t area_mib, oc::Stats &st) {
        oc::Cache c;
        c.reset(area_mib << 18);
        Ops ops;
        for (std::uint32_t i = 0; i < 30; ++i) ops.orders.push_back(20);  // 30 x 4 MiB
        for (std::uint32_t i = 0; i < 30; ++i) ops.orders.push_back(18);  // 30 x 1 MiB: 150 MiB
        ops.slot.assign(ops.orders.size(), oc::kNone);
        std::vector<std::uint32_t> out;
        for (int frame = 0; frame < 3; ++frame) oc::place(c, static_cast<std::uint32_t>(ops.orders.size()), ops, out), ops.submit();
        st = c.st;
        return std::count(out.begin(), out.end(), oc::kNone);
    };
    oc::Stats big, old;
    CHECK(run(256, big) == 0);
    CHECK(big.loads == 60 && big.hits == 120 && big.canonical == 0 && big.no_room == 0 && big.splits == 0 && big.evicted == 0);
    CHECK(run(112, old) > 0);
    CHECK(old.canonical > 0 && old.no_room > 0);
    std::printf("area 256 MiB: loads %llu hits %llu | 112 MiB: loads %llu re-placed %llu no room %llu\n", static_cast<unsigned long long>(big.loads),
                static_cast<unsigned long long>(big.hits), static_cast<unsigned long long>(old.loads), static_cast<unsigned long long>(old.canonical),
                static_cast<unsigned long long>(old.no_room));
}

static void test_ovcache_reload_and_random() {
    // hot reload: the new picture gets another block; the old one is orphaned and, while pending, never reused
    FakeOps f(16, 6);
    for (auto &o : f.own) o.order = 2;
    f.batch({0, 1, 2});
    f.own[0].dirty = true, ++f.own[0].version;  // reloaded on disk (TSV hot reload / invalidation)
    f.batch({0, 3});                             // new 0 + 3: 16 words in use, old 0 orphaned and pending
    CHECK(f.c.st.orphaned == 1);
    f.batch({4});  // everything pending: split; the orphan may leave only after it
    CHECK(f.c.st.splits == 1);
    f.submit();
    CHECK(f.errors == 0);
    // refused picture: the original is used, nothing placed
    f.own[5].bad = true;
    f.batch({5});
    CHECK(f.out[0] == oc::kNone && f.c.st.refused == 1);
    // random batches, reloads and submits on a fragmented area: no reference ever finds another picture
    FakeOps r(64, 40);
    std::uint32_t seed = 12345;
    const auto rnd = [&](std::uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
    for (auto &o : r.own) o.order = rnd(5);
    for (int it = 0; it < 4000; ++it) {
        std::vector<std::uint32_t> b;
        const std::uint32_t n = 1 + rnd(9);
        while (b.size() < n) {
            const std::uint32_t o = rnd(40);
            if (std::find(b.begin(), b.end(), o) == b.end()) b.push_back(o);
        }
        r.splittable = rnd(10) != 0;
        if (rnd(8) == 0) {
            const std::uint32_t o = rnd(40);
            r.own[o].dirty = true, ++r.own[o].version;
        }
        r.batch(b);
        if (rnd(3) == 0) r.submit();
    }
    r.submit();
    CHECK(r.errors == 0);
    CHECK(r.c.st.splits > 0 && r.c.st.canonical > 0 && r.c.st.evicted > 0 && r.c.st.orphaned > 0);
    std::printf("ovcache random: loads %llu evicted %llu splits %llu re-placed %llu no room %llu orphaned %llu\n",
                static_cast<unsigned long long>(r.c.st.loads), static_cast<unsigned long long>(r.c.st.evicted), static_cast<unsigned long long>(r.c.st.splits),
                static_cast<unsigned long long>(r.c.st.canonical), static_cast<unsigned long long>(r.c.st.no_room), static_cast<unsigned long long>(r.c.st.orphaned));
}

// E4b step 2: the pictures kept in memory (RamCache): LRU by bytes, the limit, versions (a TSV picture changed on disk), off at 0,
// a picture bigger than the limit, and pixels that stay alive for a batch after leaving.
static void test_ramcache() {
    const auto pic = [](std::uint32_t words, std::uint32_t fill, std::uint64_t version) {
        oc::Picture p;
        p.words = std::make_shared<const std::vector<std::uint32_t>>(words, fill);
        p.version = version;
        return p;
    };
    oc::RamCache off;
    off.put(0, 1, pic(4, 1, 0));
    CHECK(off.bytes == 0 && !off.find(0, 1, 0));  // limit 0: nothing kept (replacement off)
    oc::RamCache c;
    c.reset(64);  // bytes: 16 words
    c.put(0, 1, pic(4, 1, 0));
    c.put(0, 2, pic(4, 2, 0));
    c.put(1, 1, pic(4, 3, 0));  // the same owner number, the other kind: another picture
    CHECK(c.bytes == 48 && c.index.size() == 3);
    const oc::Picture *p = c.find(0, 1, 0);  // 0/1 becomes the newest
    CHECK(p && (*p->words)[0] == 1);
    const auto alive = c.find(0, 2, 0)->words;  // a batch holds 0/2
    c.find(0, 1, 0);
    c.put(0, 3, pic(12, 4, 0));  // 48 bytes: 1/1 (oldest) and 0/2 leave, 0/1 (used last) stays
    CHECK(c.st.evicted == 2 && c.bytes == 64 && !c.find(1, 1, 0) && !c.find(0, 2, 0) && c.find(0, 1, 0));
    CHECK(alive && alive->size() == 4 && (*alive)[0] == 2);  // still readable by its holder
    c.put(0, 1, pic(4, 5, 1));  // version 1 replaces version 0 of the same owner
    CHECK(!c.find(0, 1, 0) && c.st.stale == 1);  // the old version is never handed out (and asking for it drops the new one too: it is not the one asked)
    c.put(0, 1, pic(4, 6, 2));
    p = c.find(0, 1, 2);
    CHECK(p && (*p->words)[0] == 6);
    c.put(0, 9, pic(32, 7, 0));  // 128 bytes > limit: not kept, nothing else leaves
    CHECK(c.st.too_big == 1 && !c.find(0, 9, 0) && c.find(0, 1, 2));
    std::uint64_t sum = 0;
    for (const auto &e : c.lru) sum += oc::RamCache::size_of(e.second);
    CHECK(sum == c.bytes && c.bytes <= c.limit && c.index.size() == c.lru.size());
}

int main() {
    test_ramcache();
    test_buddy();
    test_ovcache_lru_and_pending();
    test_ovcache_too_big_and_determinism();
    test_ovcache_reload_and_random();
    test_area_size();
#ifdef _WIN32
    _putenv_s("PS2_GS", "software");  // the tables only: no WebGPU device
#else
    setenv("PS2_GS", "software", 1);
#endif
    ps2::gs::init();
    std::vector<std::uint32_t> tables;
    ps2::gs::swizzle_tables(tables);
    tr::init({}, tables.data());
    test_names();
    test_xxh();
    test_blocks(tables);
    test_index();
    test_identify();
    test_identify_t4();
    test_resample();
    std::printf(g_failed ? "texrep: %d FAILED\n" : "texrep: all ok\n", g_failed);
    return g_failed ? 1 : 0;
}
