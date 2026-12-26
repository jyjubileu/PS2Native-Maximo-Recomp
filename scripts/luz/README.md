# The dynamic light's shaders

`luz.hlsl` and `bordas.hlsl` in `pcsx2-gs/bin/resources/shaders/dx12` are generated. This folder is their source; change it here.

- `rexao.wgsl`: light, shadows and ambient occlusion. `gerar_luz.py` takes its functions and adds fog, particles, depth of field and water.
- `postaa.wgsl`: FXAA and SMAA 1x (`smaa/LICENSE.txt`) and CAS (`cas-LICENSE.txt`). `gerar_bordas.py` takes the two anti-aliasing filters.

With Python and naga-cli 31.0.1 (`cargo install naga-cli --version 31.0.1`), from this folder:

    python gerar_luz.py rexao.wgsl luz.wgsl
    naga luz.wgsl luz.hlsl --shader-model 51
    python gerar_bordas.py . bordas.wgsl smaa_tables.hpp
    naga bordas.wgsl bordas.hlsl --shader-model 51

Copy the two `.hlsl` files over the ones above, and `smaa_tables.hpp` to `runtime/src/gs/pcsx2`.
