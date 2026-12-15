#pragma once
// PCSX2-compatible texture replacement identity (E4, "P1"). Standalone: no WebGPU, no gs.cpp symbols. The renderer (gpu.cpp) owns the
// calls; everything here runs on the drawing thread (the one that runs gs::write and gpu::draw), so there are no locks.
//
// Replacement files are named like the ones a PCSX2 pack uses: <TEX0Hash>-<CLUTHash>-<bits>.png (paletted) or <TEX0Hash>-<bits>.png
// (direct), hex without leading zeros for the hashes and %08x for bits. Hashes are XXH3-64 (seed 0) of the raw 256-byte GS blocks of the
// texture (CT32, T8, T4 only) and of the decoded palette as RGBA8 words. The runtime is MIT; the format is reimplemented from its
// description (nothing copied from GPL code).
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps2::gs::texrep {

inline constexpr std::uint32_t kNone = 0xFFFFFFFFu;
inline constexpr std::uint32_t kMemory = 4u << 20;

enum class Result : std::uint8_t { hit, miss, ambiguous, stale, unidentifiable };
const char *name(Result r);

// ---- the index (names only; built once by init, immutable until the next init) ----
struct IndexStats {
    std::uint32_t names = 0, paletted = 0, direct = 0, unsupported = 0, ignored = 0, ambiguous = 0;
};
struct ParsedName {
    std::uint64_t tex0_hash = 0, clut_hash = 0;
    std::uint32_t bits = 0;
    bool paletted = false;
};
// filename with its extension; false: not a base-level PCSX2 name (other extension, region/mip/duplicate suffixes, bad hex)
bool parse_name(const std::string &filename, ParsedName &out);
// swizzle: the tables of ps2::gs::swizzle_tables (same layout as the shader). Returns true when at least one usable name was indexed.
bool init(const std::vector<std::filesystem::path> &roots, const std::uint32_t *swizzle);
bool enabled();  // the index is not empty
const IndexStats &stats();
std::uint32_t entry_count();
const std::filesystem::path &entry_path(std::uint32_t id);
std::string entry_stem(std::uint32_t id);
void entry_size(std::uint32_t id, std::uint32_t &tw, std::uint32_t &th);  // log2 of the base texture
// the index lookup alone (bits already normalised by the caller; for tests)
Result lookup(std::uint64_t tex0_hash, std::uint64_t clut_hash, std::uint32_t bits, bool paletted, std::uint32_t &id);

// ---- identification ----
struct Query {
    const std::uint8_t *memory;  // the 4 MiB shadow of graphics memory (gs::memory())
    const std::uint32_t *clut;   // State::clut, 512 slots
    std::uint64_t tex0, texa, tex1;
};
// hit: `id` is the replacement entry. Anything else leaves `id` kNone and the original texture is used.
Result identify(const Query &q, std::uint32_t &id);

// ---- the shadow's bookkeeping (see texrep.cpp for what is exact and what is conservative) ----
void span_stale(std::uint64_t lo, std::uint64_t hi);  // the GPU wrote these bytes (a draw's frame or Z pages, a depth restore)
// diag (PS2_TEX_NAMES_LOG=1): the draw the next span_stale comes from, so a "stale" answer can say which write made the texture stale
struct Marker {
    std::uint32_t bp, bw, psm, z;
    int x0, y0, x1, y1;
};
void set_marker(const Marker &m);
// The span that stale answers since the last call asked for (the game drew into texture or palette memory: Maximo does, TEXTURAS-01).
// gs.cpp reads it back from the GPU at the frame's end and calls exact(); false = nothing asked. Clears the request.
bool refresh_wanted(std::uint32_t &first, std::uint32_t &bytes);
void rect_written(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h, bool complete);  // host->local
void rect_copied(std::uint32_t sbp, std::uint32_t sbw, std::uint32_t spsm, std::uint32_t sx, std::uint32_t sy, std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm,
                 std::uint32_t dx, std::uint32_t dy, std::uint32_t w, std::uint32_t h);  // local->local
void exact(std::uint32_t first, std::uint32_t bytes);  // a download made the shadow equal to the GPU for these bytes
void memory_loaded();                                   // the whole shadow was replaced (state load, reset)
void clut_loaded(std::uint64_t tex0, std::uint64_t texclut);  // after the CPU palette buffer was refilled from the shadow

// ---- pure helpers (also used by the test) ----
// byte address (in the 4 MiB, wrapped) of a texel's data and of the 256-byte block that holds it, from the same address tables as the shader.
// psm: any format of the tables (CT32 0x00, CT24 0x01, CT16 0x02/0x0A, Z 0x30..., T8 0x13, T4 0x14, T8H/T4H 0x1B/0x24/0x2C).
std::uint32_t texel_address(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y);
// the addresses of the blocks (Y outer, X inner) of the rectangle 0,0,2^tw,2^th; false when psm is not CT32/T8/T4 or the texture is smaller than a block
bool block_addresses(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t tw, std::uint32_t th, std::vector<std::uint32_t> &out);
std::uint64_t hash_blocks(const std::uint8_t *memory, const std::vector<std::uint32_t> &blocks);
// the block stream of block_addresses against the bytes a per-texel walk finds; failures = number of configurations that differ
bool self_check(std::uint32_t &failures);

struct ResamplePlan {
    std::uint32_t k, w, h;
};
// target = base << k, k the largest of 0..3 with the target inside min(png, 1024) on both axes (0 when the png is smaller than the base)
ResamplePlan resample_plan(std::uint32_t base_w, std::uint32_t base_h, std::uint32_t png_w, std::uint32_t png_h);
// area (box) filter in premultiplied alpha, exact fractional coverage per axis, clamp to edge. Pixels are r | g << 8 | b << 16 | a << 24.
void resample(const std::uint32_t *src, std::uint32_t sw, std::uint32_t sh, std::uint32_t dw, std::uint32_t dh, std::vector<std::uint32_t> &out);

}  // namespace ps2::gs::texrep
