# xxHash (vendored)

- Upstream: https://github.com/Cyan4973/xxHash
- Version: v0.8.3 (tag commit `e626a72bc2321cd320e953a0ccf1584cad60f363`)
- Files: `xxhash.h` (single header, used with `XXH_INLINE_ALL`), `LICENSE`, both unmodified.
- License: BSD-2-Clause (see `LICENSE`).
- SHA-256: `xxhash.h` 17973c0dc49d9854ca26caa191f0e12f7a424b68858d9a78de3860d959d85e4b, `LICENSE` 6ffedbc0f7878612d2b23589f1ff2ab15633e1df7963a5d9fc750ec5500c7e7a
- Used by `runtime/src/gs/gpu/texrep.cpp` (XXH3-64, seed 0) to name textures the way PCSX2 replacement packs do.
  XXH3-64 output is stable across xxHash 0.8.x releases.
