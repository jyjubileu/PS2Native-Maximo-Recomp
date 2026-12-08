// The override part of g_decoded (replacement pictures: the PCSX2-style pack, texrep.hpp, and the textures_index.tsv kind): one block per picture,
// handed out by a buddy allocator, the least recently used block leaving when there is no room. A picture is written into the buffer at once
// (wgpuQueueWriteBuffer), ahead of every command of the submit being recorded, so a block that any command of that submit reads (used == serial)
// never leaves: when only such blocks are left, the caller submits first (place(), "split") and goes on. No game or device here: tests/texrep_test.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace ps2::gs::ovcache {

constexpr std::uint32_t kNone = ~0u;

// E4b step 3: the override area's size in MiB (PS2_TEX_GPU_MIB). 112 is evo-e4e's (three trees, 64 + 32 + 16), 256 the default (one tree),
// 512 experimental. Only these: an exact size, never rounded.
constexpr std::uint32_t kAreaMib[] = {64, 112, 128, 256, 512};
constexpr std::uint32_t kAreaDefaultMib = 256;

// the asked size: empty -> the default; else exactly one of kAreaMib, 0 for anything else (not a number, too long, not in the list)
inline std::uint32_t parse_area_mib(const std::string &s) {
    if (s.empty()) return kAreaDefaultMib;
    if (s.size() > 4 || s.find_first_not_of("0123456789") != std::string::npos) return 0;
    const std::uint32_t v = static_cast<std::uint32_t>(std::stoul(s));
    for (const std::uint32_t m : kAreaMib)
        if (m == v) return v;
    return 0;
}

// the biggest of kAreaMib, not over `asked`, with which the whole buffer (base + area) is within `limit`; 0: none is
inline std::uint32_t pick_area_mib(std::uint32_t asked, std::uint64_t base_bytes, std::uint64_t limit_bytes) {
    for (std::size_t i = sizeof(kAreaMib) / sizeof(kAreaMib[0]); i-- > 0;)
        if (kAreaMib[i] <= asked && base_bytes + (static_cast<std::uint64_t>(kAreaMib[i]) << 20) <= limit_bytes) return kAreaMib[i];
    return 0;
}

// Free blocks of 2^k words at offsets that are multiples of 2^k (the allocator of the kept decoded textures, gpu.cpp, made reusable).
// reset() cuts an area of any size into its power-of-two parts, biggest first (28 Mi words: 16 + 8 + 4 Mi), each aligned to its size.
struct Buddy {
    std::uint32_t top = 0;  // the biggest order
    std::vector<std::vector<std::uint32_t>> lists;

    void reset(std::uint32_t words, std::uint32_t max_order) {
        top = max_order;
        lists.assign(max_order + 1, {});
        std::uint32_t at = 0;
        for (std::uint32_t k = max_order + 1; k-- > 0;)
            if (words & (1u << k)) {
                lists[k].push_back(at);
                at += 1u << k;
            }
    }

    void free(std::uint32_t offset, std::uint32_t order) {
        while (order < top) {
            std::vector<std::uint32_t> &list = lists[order];
            const auto buddy = std::find(list.begin(), list.end(), offset ^ (1u << order));
            if (buddy == list.end()) break;
            *buddy = list.back();
            list.pop_back();
            offset &= ~(1u << order);
            ++order;
        }
        lists[order].push_back(offset);
    }

    bool take(std::uint32_t order, std::uint32_t &offset) {
        if (lists.empty()) return false;  // before reset(): nothing free (as the old fixed array of empty lists)
        std::uint32_t k = order;
        while (k <= top && lists[k].empty()) ++k;
        if (k > top) return false;
        offset = lists[k].back();
        lists[k].pop_back();
        while (k > order) {  // split, keep the lower half
            --k;
            lists[k].push_back(offset + (1u << k));
        }
        return true;
    }

    std::uint64_t free_words() const {
        std::uint64_t n = 0;
        for (std::uint32_t k = 0; k < lists.size(); ++k) n += static_cast<std::uint64_t>(lists[k].size()) << k;
        return n;
    }

    std::uint64_t largest_free_words() const {  // with free_words(): how scattered the free space is
        for (std::uint32_t k = static_cast<std::uint32_t>(lists.size()); k-- > 0;)
            if (!lists[k].empty()) return 1ull << k;
        return 0;
    }
};

struct Block {
    std::uint32_t offset = 0, order = 0;
    std::uint64_t used = 0;   // the last submit (serial) whose commands read it
    std::uint64_t owner = 0;  // the caller's name for the picture (owner_kind says which kind)
    std::uint8_t owner_kind = 0;
    bool live = false, owned = false;  // owned: the owner still points here (not after a reload gave it another block)
};

struct Stats {
    std::uint64_t loads = 0, hits = 0, evicted = 0, full = 0, splits = 0, canonical = 0, no_room = 0, orphaned = 0, refused = 0;
};

constexpr std::uint32_t order_of(std::uint64_t words) {  // the smallest k with 2^k >= words
    std::uint32_t k = 0;
    while ((1ull << k) < words) ++k;
    return k;
}

struct Cache {
    Buddy space;
    std::vector<Block> blocks;
    std::vector<std::uint32_t> free_slots;
    std::uint32_t words = 0;
    Stats st;

    void reset(std::uint32_t area_words) {
        words = area_words;
        space.reset(area_words, order_of(area_words + 1) - 1);
        blocks.clear();
        free_slots.clear();
    }

    std::uint64_t used_words() const { return words - space.free_words(); }

    void touch(std::uint32_t slot, std::uint64_t serial) { blocks[slot].used = std::max(blocks[slot].used, serial); }

    // its owner has another block now: it leaves like any other, never while the pending submit reads it
    void orphan(std::uint32_t slot) {
        blocks[slot].owned = false;
        ++st.orphaned;
    }

    template <class Evicted> void drop(std::uint32_t slot, Evicted &&evicted) {
        Block &b = blocks[slot];
        if (b.owned) evicted(b.owner_kind, b.owner, slot);
        space.free(b.offset, b.order);
        b.live = b.owned = false;
        free_slots.push_back(slot);
    }

    // A block of 2^order words for `owner`: free space first, then the least recently used blocks that the pending submit does not read
    // (used < serial; ties: the lower slot). kNone when that is not enough (the caller submits, or uses the original texture).
    template <class Evicted> std::uint32_t alloc(std::uint32_t order, std::uint8_t kind, std::uint64_t owner, std::uint64_t serial, Evicted &&evicted) {
        if (order > space.top) return kNone;
        std::uint32_t offset = 0;
        while (!space.take(order, offset)) {
            std::uint32_t victim = kNone;
            for (std::uint32_t i = 0; i < blocks.size(); ++i) {
                const Block &b = blocks[i];
                if (b.live && b.used < serial && (victim == kNone || b.used < blocks[victim].used)) victim = i;
            }
            if (victim == kNone) return kNone;
            drop(victim, evicted);
            ++st.evicted;
        }
        std::uint32_t slot;
        if (!free_slots.empty()) {
            slot = free_slots.back();
            free_slots.pop_back();
        } else {
            slot = static_cast<std::uint32_t>(blocks.size());
            blocks.emplace_back();
        }
        blocks[slot] = Block{offset, order, serial, owner, kind, true, true};
        return slot;
    }

    // Every block leaves. Only right after a submit, when no recorded command reads the area.
    template <class Evicted> void clear(Evicted &&evicted) {
        for (std::uint32_t i = 0; i < blocks.size(); ++i)
            if (blocks[i].live) drop(i, evicted);
    }
};

// The decoded and resized pictures kept in memory (E4b step 2): a picture that left the card's area comes back with a copy, without the
// inflate and the resampling again. One entry per owner (kind, owner) with the picture's version: a TSV picture changed on disk has a new
// version, and the old pixels are dropped the first time they are asked for, never handed out. Least recently used out first, by bytes,
// under `limit` (0: off, nothing kept); a picture bigger than the limit is not kept. The pixels are shared: a picture a batch is still
// placing stays alive after it leaves the cache, so the memory in use can pass the limit by what one batch holds, never more.
struct Picture {
    std::shared_ptr<const std::vector<std::uint32_t>> words;
    std::uint64_t version = 0;
    std::uint32_t k = 0, png_w = 0, png_h = 0, out_w = 0, out_h = 0;
};

struct RamStats {
    std::uint64_t hits = 0, misses = 0, stale = 0, evicted = 0, kept = 0, too_big = 0;
};

struct RamCache {
    using Key = std::pair<std::uint8_t, std::uint64_t>;
    std::uint64_t limit = 0, bytes = 0;
    std::list<std::pair<Key, Picture>> lru;  // the front is the newest
    std::map<Key, std::list<std::pair<Key, Picture>>::iterator> index;
    RamStats st;

    static std::uint64_t size_of(const Picture &p) { return p.words ? p.words->size() * 4ull : 0; }

    void erase(std::map<Key, std::list<std::pair<Key, Picture>>::iterator>::iterator it) {
        bytes -= size_of(it->second->second);
        lru.erase(it->second);
        index.erase(it);
    }

    void reset(std::uint64_t limit_bytes) {
        lru.clear();
        index.clear();
        bytes = 0;
        limit = limit_bytes;
    }

    // the picture of this version, or nullptr (not kept, or kept for another version: that one leaves now)
    const Picture *find(std::uint8_t kind, std::uint64_t owner, std::uint64_t version) {
        const auto it = index.find({kind, owner});
        if (it == index.end()) {
            ++st.misses;
            return nullptr;
        }
        if (it->second->second.version != version) {
            erase(it);
            ++st.stale;
            ++st.misses;
            return nullptr;
        }
        lru.splice(lru.begin(), lru, it->second);
        ++st.hits;
        return &it->second->second;
    }

    void put(std::uint8_t kind, std::uint64_t owner, const Picture &p) {
        if (!limit) return;
        const std::uint64_t size = size_of(p);
        const auto old = index.find({kind, owner});
        if (old != index.end()) erase(old);
        if (size > limit) {
            ++st.too_big;
            return;
        }
        while (bytes + size > limit && !lru.empty()) {
            erase(index.find(lru.back().first));
            ++st.evicted;
        }
        lru.emplace_front(Key{kind, owner}, p);
        index[{kind, owner}] = lru.begin();
        bytes += size;
        ++st.kept;
    }
};

// Places the pictures one batch reads (requests 0..n-1, each picture once, in the order the batch first reads them). Ops:
//   bool resident(i, slot&)         the picture is in a block already
//   bool load(i, order&)            decodes it (keeps the words for upload), false: refused (the original texture is used)
//   void upload(i, slot)            writes the kept words into the block (and frees them)
//   void keep(i, slot)              the owner now points at the block (orphaning an older one of its own)
//   void evicted(kind, owner, slot) the owner's block left
//   std::uint8_t kind(i); std::uint64_t owner(i)
//   bool can_split(); void submit(); std::uint64_t serial()
// out[i]: the block, or kNone (refused, or no room).
// No room: submit what is recorded (nothing recorded reads this batch's pictures yet: they are given to its set-ups only after this), keep
// this batch's blocks and go on. Still no room (the batch alone needs more than the area, or its blocks are scattered): everything leaves
// (nothing pending reads the area after that submit) and the batch's pictures are placed again from an empty area, biggest first, then in
// request order; what does not fit uses the original texture. That outcome depends only on the batch, never on what was resident before.
template <class Ops> void place(Cache &c, std::uint32_t n, Ops &ops, std::vector<std::uint32_t> &out) {
    out.assign(n, kNone);
    const auto evicted = [&](std::uint8_t k, std::uint64_t o, std::uint32_t s) { ops.evicted(k, o, s); };
    bool split = false;
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t slot = kNone;
        if (ops.resident(i, slot)) {
            c.touch(slot, ops.serial());
            out[i] = slot;
            ++c.st.hits;
            continue;
        }
        std::uint32_t order = 0;
        if (!ops.load(i, order)) {
            ++c.st.refused;
            continue;
        }
        slot = c.alloc(order, ops.kind(i), ops.owner(i), ops.serial(), evicted);
        if (slot == kNone) {
            ++c.st.full;
            if (!split && ops.can_split()) {
                split = true;
                ++c.st.splits;
                ops.submit();
                for (std::uint32_t j = 0; j < i; ++j)
                    if (out[j] != kNone) c.touch(out[j], ops.serial());
                slot = c.alloc(order, ops.kind(i), ops.owner(i), ops.serial(), evicted);
            }
        }
        if (slot == kNone && !split) {  // cannot submit here (the card path, a captured frame): this picture alone falls back
            ++c.st.no_room;
            ops.upload(i, kNone);  // frees the kept words
            continue;
        }
        if (slot == kNone) {
            ++c.st.canonical;
            ops.upload(i, kNone);
            c.clear(evicted);
            std::vector<std::uint32_t> orders(n, kNone), by(n);
            for (std::uint32_t j = 0; j < n; ++j) {
                out[j] = kNone;
                std::uint32_t o = 0;
                if (ops.load(j, o)) orders[j] = o;
            }
            std::iota(by.begin(), by.end(), 0u);
            std::stable_sort(by.begin(), by.end(), [&](std::uint32_t a, std::uint32_t b) { return orders[a] != kNone && (orders[b] == kNone || orders[a] > orders[b]); });
            for (const std::uint32_t j : by) {
                if (orders[j] == kNone) continue;
                const std::uint32_t s = c.alloc(orders[j], ops.kind(j), ops.owner(j), ops.serial(), evicted);
                if (s == kNone) ++c.st.no_room;
                ops.upload(j, s);
                if (s != kNone) {
                    ops.keep(j, s);
                    ++c.st.loads;
                }
                out[j] = s;
            }
            return;
        }
        ops.upload(i, slot);
        ops.keep(i, slot);
        ++c.st.loads;
        out[i] = slot;
    }
}

}  // namespace ps2::gs::ovcache
