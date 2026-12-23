// LUZ-01 task 3: the directional light's shadow map. Its own module (no gs.wgsl). The map holds, per texel, 16777216 - q with q the
// depth along the light quantised to 24 bits, and atomicMax keeps the nearest caster (the same as an atomicMin of q, with the buffer's
// clear value 0 meaning "empty"). Rebuilt from this frame's triangles only: the buffer is cleared before every frame's pass.
struct Params {
    right: vec4<f32>,  // xyz = light space u axis, w = umin
    up: vec4<f32>,     // xyz = v axis, w = vmin
    fwd: vec4<f32>,    // xyz = w axis (the light's direction), w = wmin
    misc: vec4<f32>,   // x = texel, y = wmax
    ints: vec4<u32>,   // x = map size, y = triangle count
}

@group(0) @binding(0) var<uniform> P: Params;
@group(0) @binding(1) var<storage, read> tris: array<f32>;  // 9 floats a triangle: world positions
@group(0) @binding(2) var<storage, read_write> map: array<atomic<u32>>;
@group(0) @binding(3) var<storage, read_write> viz: array<f32>;  // the debug view's 256 x 256 floats (the AO planes buffer)

const QUANT: f32 = 16777215.0;  // 24 bits: exact in f32

fn light_space(i: u32, t: u32) -> vec3<f32> {
    let b = t * 9u + i * 3u;
    let p = vec3<f32>(tris[b], tris[b + 1u], tris[b + 2u]);
    return vec3<f32>((dot(P.right.xyz, p) - P.right.w) / P.misc.x, (dot(P.up.xyz, p) - P.up.w) / P.misc.x, dot(P.fwd.xyz, p));
}

fn edge(a: vec2<f32>, b: vec2<f32>, c: vec2<f32>) -> f32 {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// One workgroup a triangle (the forest has big terrain triangles and many tiny ones): its 64 threads share the bounding box's texels.
@compute @workgroup_size(64)
fn luz_raster(@builtin(workgroup_id) wg: vec3<u32>, @builtin(local_invocation_index) li: u32) {
    let t = wg.y * 65535u + wg.x;
    if (t >= P.ints.y) {
        return;
    }
    let m = P.ints.x;
    let a = light_space(0u, t);
    let b = light_space(1u, t);
    let c = light_space(2u, t);
    let area = edge(a.xy, b.xy, c.xy);
    if (abs(area) < 1e-6) {
        return;  // edge-on to the light: no area to cover
    }
    let lo = max(floor(min(a.xy, min(b.xy, c.xy))), vec2<f32>(0.0));
    let hi = min(floor(max(a.xy, max(b.xy, c.xy))), vec2<f32>(f32(m) - 1.0));
    if (hi.x < lo.x || hi.y < lo.y) {
        return;
    }
    let bw = u32(hi.x - lo.x) + 1u;
    let n = bw * (u32(hi.y - lo.y) + 1u);
    let inv = 1.0 / area;
    for (var i = li; i < n; i = i + 64u) {
        let px = lo + vec2<f32>(f32(i % bw), f32(i / bw));
        let p = px + vec2<f32>(0.5);
        let w0 = edge(b.xy, c.xy, p) * inv;
        let w1 = edge(c.xy, a.xy, p) * inv;
        let w2 = 1.0 - w0 - w1;
        if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) {
            continue;
        }
        let w = w0 * a.z + w1 * b.z + w2 * c.z;
        let q = min(u32(clamp((w - P.fwd.w) / (P.misc.y - P.fwd.w), 0.0, 1.0) * QUANT), 16777215u);
        atomicMax(&map[u32(px.y) * m + u32(px.x)], 16777216u - q);
    }
}

// The map reduced to 256 x 256 (nearest caster of each block) for REX_LUZ_DEBUG=mapa: 1 = near the light, 0 = far, -1 = empty.
@compute @workgroup_size(8, 8)
fn luz_view(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= 256u || gid.y >= 256u) {
        return;
    }
    let m = P.ints.x;
    let s = m / 256u;
    var best = 0u;
    for (var j = 0u; j < s; j = j + 1u) {
        for (var i = 0u; i < s; i = i + 1u) {
            best = max(best, atomicLoad(&map[(gid.y * s + j) * m + gid.x * s + i]));
        }
    }
    var v = -1.0;
    if (best != 0u) {
        v = clamp(1.0 - f32(16777216u - min(best, 16777216u)) / QUANT, 0.1, 1.0);
    }
    viz[gid.y * 256u + gid.x] = v;
}
