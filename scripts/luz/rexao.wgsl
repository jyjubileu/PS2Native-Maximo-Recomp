// ReX Lighting: screen-space ambient occlusion from the game's own depth buffer.
//
// This text is appended to gs.wgsl at run time (rexao.cpp) and compiled as a module of its own, so it uses gs.wgsl's helpers
// (prm, locate, read_sample, write_sample, the vram/tables/params bindings of group 0) and adds one buffer in group 1. The
// pipelines of gs.wgsl are not changed by it.
//
// Depth: the graphics chip's Z buffer as the game left it in emulated memory, one value per internal sample (SCALE x SCALE per
// pixel). Maximo writes z = K * q with q = 1/w (REX-LIGHTING-01.md, fit over 2,949 vertices of the 4119 trace: K ~ 1,026,525), so
// the view depth is d = K / z (bigger z = nearer, as the chip's GEQUAL/GREATER tests have it). z = 0 is the cleared value: sky,
// nothing drawn.
//
// Passes, each a dispatch of 8 x 8 threads, all over one picture (the frame buffer of the draw that triggers the effect):
//   rexao_depth   half resolution: one coherent depth layer per 2 x 2 block of internal samples
//   rexao_main    half resolution: occlusion (Alchemy / Scalable AO estimator, McGuire et al. 2011/2012), from the half depth
//   rexao_gtao    half resolution: the same output by GTAO (Jimenez et al. 2016) when the mode is gtao, in place of rexao_main
//   rexao_blur    half resolution: separable bilateral filter, weights fall with depth difference (prm 13: 0 across, 1 down)
//   rexao_apply   full internal resolution: depth-aware upsample, multiply the colour (alpha kept), or the debug views
//
// Parameter record (prm): 0 fbp, 1 fbw, 2 fpsm, 3 zbp, 4 zpsm, 5 x0, 6 y0, 7 width, 8 height (pixels), 9 half width,
// 10 half height (samples), 11 sample count, 12 debug (0 none, 1 depth, 2 ao), 13 blur direction, 14 frame number,
// 15 rows per displayed line (2 for a field picture), floats (bitcast): 16 K, 17 radius (view units), 18 intensity (0..1),
// 19 bias (fraction of the radius), 20 focal length in pixels, 21 fade start, 22 fade end (view depth), 23 largest radius in
// half-resolution samples, 24 contrast (exponent on the occlusion).
// REX-LIGHTING-05 investigation switches (all zero = the 04 behaviour): 25 flags (bit 0 no near-tap weight, bit 1 no
// compression; bit 3 GTAO instead of the SAO estimator, bit 4 GTAO rotates its slices per frame, for the temporal filter), 26 vertical focal length in displayed lines (float; 20 is then the horizontal one), 27 sine of the angle bias
// (float), 28 normal mode (0 the 04 plane test, 1 the 03 nearer side, 2 the side that best continues its own slope),
// 29 depth mode (0 the 04 coherent layer, 1 the nearest sample of the block, 2 as 0 plus full-resolution taps),
// debug 3 writes the raw 24-bit Z into RGB, debug 4 the reconstructed normal.
// REX-LIGHTING-05: 30 Z offset (float) added to the raw Z before K / z. With the game camera's projection (gpu.cpp) the view
// depth is d = K / (z + 926), fx and fy come from the camera; the fixed model of the 04 sends 0 here.
// REX-LIGHTING-08 (Lighting 06, fase 2) experimental spatial switches, all zero = the c13 behaviour (gpu.cpp, REX_AO_BLUR_* and
// REX_AO_UPSAMPLE): 31 filter flags (bit 0 vertical taps counted in field rows, as many as across; bit 1 depth weight against the
// centre's own plane instead of its depth; bit 2 normal weight, which makes rexao_main keep the normal in plane 3), 32 filter sigma
// (float, 0 = 2.5), 33 filter half extent in samples (0 = 4), 34 upsample mode (1 = normalised by the matching weight, nearest
// matching cell where none match, no fade at silhouettes), 35 normal weight exponent (float).
// REX-LIGHTING-10 ReX Temporal (rexao_temporal; all zero = off): 36 on, 37 alpha min (f), 38 phi now, 39 phi before (f, field rows),
// 40-48 M = R_before R_now^T (row r, column c at 40 + 3 r + c), 49-51 b = t_before - M t_now (f), 52 fx before, 53 fy before (f, field
// rows), 54 history valid, 55 plane rexao_apply reads the AO from (2), 56 H read, 57 H write, 58 Dp read, 59 Dp write (planes),
// 60 clamp margin, 61 depth tolerance (f), 62 fy now in field rows (f; 26 is fy * rows), 63 clamp mode (0 keep the age, 1 restart it, 2 none).

@group(1) @binding(0) var<storage, read_write> rexao_buf: array<f32>;
// LUZ-01 task 4 (debug 8, the light receiver; rexao.cpp cuts the //LUZ-A and //LUZ-B regions and the //LUZ-C line out when the device has no 9th storage buffer). The shadow map is luz.wgsl's: 16777216 - q per texel (q = depth along the light, 24 bits), 0 = empty.
// luz_p (rexao.hpp write_luz_params): v[0..2] the light box axes right/up/fwd (xyz) with umin/vmin/wmin in w; v[3] = (texel, wmax, map size, shadow
// on); v[4] = (ambient, sun, point scale, point count); v[5] = (shadow distance); v[6 + 2 i] = point i (xyz, radius), v[7 + 2 i] = its colour. The pose is in the record (prm 40-53, 62).
//LUZ-A-BEGIN
@group(1) @binding(1) var<storage, read_write> luz_map: array<u32>;
@group(1) @binding(2) var<uniform> luz_p: array<vec4<f32>, 96>;
//LUZ-A-END

const REXAO_SKY: f32 = -1.0;

fn rexao_f(i: u32) -> f32 {
    return bitcast<f32>(prm(i));
}

fn rexao_n() -> u32 {
    return prm(9u) * prm(10u);
}

// the buffer holds three half-resolution planes: 0 depth, 1 occlusion, 2 filter scratch (08: 3 the packed normal, only with the
// normal weight of the filter, when gpu.cpp makes the buffer twice as large)
fn rexao_at(plane: u32, hx: u32, hy: u32) -> u32 {
    return plane * rexao_n() + hy * prm(9u) + hx;
}

fn rexao_get(plane: u32, hx: u32, hy: u32) -> f32 {
    let i = rexao_at(plane, hx, hy);
    if (i >= rexao_n() * 23u) {  // light.hpp kPlanes. Not arrayLength: the buffer is a D3D12 root descriptor, whose size is undefined (0: a blue screen)
        return REXAO_SKY;
    }
    return rexao_buf[i];
}

fn rexao_put(plane: u32, hx: u32, hy: u32, v: f32) {
    let i = rexao_at(plane, hx, hy);
    if (i < rexao_n() * 23u) {
        rexao_buf[i] = v;
    }
}

fn rexao_z_at(sx: u32, sy: u32) -> u32 {
    let x = prm(5u) + sx / SCALE;
    let y = prm(6u) + sy / SCALE;
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    return read_sample(prm(4u), prm(3u), prm(1u), x, y, k);
}

// Linear view depth of an internal sample, also used directly by Depth Debug.
fn rexao_depth_at(sx: u32, sy: u32) -> f32 {
    let z = rexao_z_at(sx, sy);
    if (z == 0u) {
        return REXAO_SKY;
    }
    return rexao_f(16u) / (f32(z) + rexao_f(30u));
}

// Depth comparisons tolerate two steps of the original integer Z, even where one step in view space is large.
fn rexao_depth_step(d: f32) -> f32 {
    return d * d / rexao_f(16u);
}

// view-space position of a half-resolution sample with depth d (camera looks down +z; y grows downwards like the picture)
fn rexao_pos(hx: f32, hy: f32, d: f32) -> vec3<f32> {
    let s = f32(SCALE);
    let w = f32(prm(7u));
    let h = f32(prm(8u));
    let u = min(hx * 2.0 + 1.0, w * s - 0.5) / s - w * 0.5;
    let v = (min(hy * 2.0 + 1.0, h * s - 0.5) / s - h * 0.5) * f32(prm(15u));
    return vec3<f32>(u / rexao_f(20u) * d, v / rexao_focal_y() * d, d);
}

// 05: vertical focal length (displayed lines); 0 keeps the horizontal one, as up to the 04
fn rexao_focal_y() -> f32 {
    let f = rexao_f(26u);
    return select(rexao_f(20u), f, f > 0.0);
}

// 05: view-space position of a full-resolution internal sample
fn rexao_pos_full(sx: u32, sy: u32, d: f32) -> vec3<f32> {
    return rexao_pos((f32(sx) - 0.5) * 0.5, (f32(sy) - 0.5) * 0.5, d);
}

fn rexao_z_cell(sx: u32, sy: u32) -> vec4<u32> {
    if (SCALE % 2u == 0u) {
        // A 2 x 2 block fits in one GS pixel at 2x/4x, so its taps share a swizzled address.
        let l = locate(prm(4u), prm(3u), prm(1u), prm(5u) + sx / SCALE, prm(6u) + sy / SCALE);
        let k = (sy % SCALE) * SCALE + sx % SCALE;
        return vec4<u32>(load_at(l, k), load_at(l, k + 1u), load_at(l, k + SCALE), load_at(l, k + SCALE + 1u));
    }
    let x1 = min(sx + 1u, prm(7u) * SCALE - 1u);
    let y1 = min(sy + 1u, prm(8u) * SCALE - 1u);
    return vec4<u32>(rexao_z_at(sx, sy), rexao_z_at(x1, sy), rexao_z_at(sx, y1), rexao_z_at(x1, y1));
}

@compute @workgroup_size(8, 8)
fn rexao_depth(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(9u) || gid.y >= prm(10u)) {
        return;
    }
    let z = vec4<f32>(rexao_z_cell(gid.x * 2u, gid.y * 2u));
    let lows = min(z.xz, z.yw);
    let highs = max(z.xz, z.yw);
    let last = max(highs.x, highs.y);
    if (last == 0.0) {
        rexao_put(0u, gid.x, gid.y, REXAO_SKY);
        return;
    }
    if (prm(29u) == 1u) {
        rexao_put(0u, gid.x, gid.y, rexao_f(16u) / (last + rexao_f(30u)));  // 05 variant: the nearest sample of the block, no averaging
        return;
    }
    let first = min(lows.x, lows.y);
    let inner_a = max(lows.x, lows.y);
    let inner_b = min(highs.x, highs.y);
    // Lower median of nonzero Z. When two surfaces cover equal area, keep the farther one to avoid widening silhouettes.
    let median = select(max(inner_a, inner_b), min(inner_a, inner_b), first > 0.0);
    let reference_z = select(last, median, median > 0.0);
    let k = rexao_f(16u);
    let limit = max(min(0.02 * reference_z, 0.5 * rexao_f(17u) * reference_z * reference_z / k) + 2.0, 2.0);
    let valid = select(vec4<f32>(0.0), vec4<f32>(1.0), z > vec4<f32>(0.0));
    let blend = valid * (vec4<f32>(1.0) - smoothstep(vec4<f32>(0.5 * limit), vec4<f32>(limit), abs(z - reference_z)));
    // Averaging inverse depth keeps a locally planar block at its centre.
    let weight = dot(blend, vec4<f32>(1.0));
    rexao_put(0u, gid.x, gid.y, k * weight / (dot(blend, z) + rexao_f(30u) * weight));
}

fn rexao_tangent(c: vec3<f32>, a: vec3<f32>, b: vec3<f32>, limit: f32, inv_depth: f32, regular: bool) -> vec3<f32> {
    let gap_a = abs(a.z - c.z);
    let gap_b = abs(b.z - c.z);
    if (regular && a.z > 0.0 && b.z > 0.0) {
        // Inverse depth varies linearly along a projected plane. Test this without dividing by either neighbour.
        let residual = abs(a.z + b.z - 2.0 * a.z * b.z * inv_depth);
        if (max(gap_a, gap_b) <= 4.0 * limit && residual <= 0.2 * limit) {
            return (b - a) * 0.5;
        }
    }
    // Guide the finite differences by continuity. An axis with no compatible neighbour contributes zero.
    let wa = select(0.0, max(0.0, 1.0 - gap_a / limit), a.z > 0.0);
    let wb = select(0.0, max(0.0, 1.0 - gap_b / limit), b.z > 0.0);
    return (c - a) * wa + (b - c) * wb;
}

// 05 variant 1: the 03 rule, the neighbour whose depth is closer to the centre
fn rexao_side03(c: vec3<f32>, a: vec3<f32>, b: vec3<f32>) -> vec3<f32> {
    let ok_a = a.z > 0.0;
    let ok_b = b.z > 0.0;
    if (ok_a && (!ok_b || abs(a.z - c.z) <= abs(b.z - c.z))) {
        return c - a;
    }
    if (ok_b) {
        return b - c;
    }
    return vec3<f32>(0.0);
}

// 05 variant 2: the side whose two samples best continue the centre's inverse depth in a straight line (one facet, never an
// average across a crease). a2/b2 are the second neighbours' depths.
fn rexao_side_best(c: vec3<f32>, a: vec3<f32>, b: vec3<f32>, a2: f32, b2: f32) -> vec3<f32> {
    let ic = 1.0 / c.z;
    var ea = 1e30;
    var eb = 1e30;
    if (a.z > 0.0 && a2 > 0.0) {
        ea = abs(2.0 / a.z - 1.0 / a2 - ic);
    } else if (a.z > 0.0) {
        ea = 1e29 + abs(1.0 / a.z - ic);
    }
    if (b.z > 0.0 && b2 > 0.0) {
        eb = abs(2.0 / b.z - 1.0 / b2 - ic);
    } else if (b.z > 0.0) {
        eb = 1e29 + abs(1.0 / b.z - ic);
    }
    if (ea >= 1e30 && eb >= 1e30) {
        return vec3<f32>(0.0);
    }
    return select(b - c, c - a, ea <= eb);
}

fn rexao_hash(x: u32, y: u32) -> f32 {
    // 4 x 4 interleaved rotation: the bilateral filter removes its pattern
    let i = (x & 3u) + (y & 3u) * 4u;
    var order = array<u32, 16>(0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u, 3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u);
    return (f32(order[i]) + 0.5) / 16.0;
}

// The view-space normal of a half-resolution cell (facing the camera), by the modes of prm 28; zero when the neighbours give no
// plane. Shared by rexao_main and rexao_gtao.
fn rexao_cell_normal(gx: u32, gy: u32, hw: u32, hh: u32, d: f32, p: vec3<f32>) -> vec3<f32> {
    let fx = f32(gx);
    let fy = f32(gy);
    // The border has only one usable neighbour, and the last half cell can contain a single internal sample.
    let xl = max(gx, 1u) - 1u;
    let xr = min(gx + 1u, hw - 1u);
    let yu = max(gy, 1u) - 1u;
    let yd = min(gy + 1u, hh - 1u);
    let dl = select(0.0, max(rexao_get(0u, xl, gy), 0.0), xl != gx);
    let dr = select(0.0, max(rexao_get(0u, xr, gy), 0.0), xr != gx);
    let du = select(0.0, max(rexao_get(0u, gx, yu), 0.0), yu != gy);
    let dd = select(0.0, max(rexao_get(0u, gx, yd), 0.0), yd != gy);
    let radius = rexao_f(17u);
    let inv_depth = 1.0 / d;
    let quantization = 2.0 * rexao_depth_step(d);
    let normal_limit = max(min(0.035 * d, radius) + quantization, 1e-6);
    let regular_x = xr * 2u + 1u < prm(7u) * SCALE;
    let regular_y = yd * 2u + 1u < prm(8u) * SCALE;
    let pl = rexao_pos(f32(xl), fy, dl);
    let pr = rexao_pos(f32(xr), fy, dr);
    let pu = rexao_pos(fx, f32(yu), du);
    let pd = rexao_pos(fx, f32(yd), dd);
    var tx = vec3<f32>(0.0);
    var ty = vec3<f32>(0.0);
    let normal_mode = prm(28u);
    if (normal_mode == 1u) {
        tx = rexao_side03(p, pl, pr);
        ty = rexao_side03(p, pu, pd);
    } else if (normal_mode == 2u) {
        let x2l = max(xl, 1u) - 1u;
        let x2r = min(xr + 1u, hw - 1u);
        let y2u = max(yu, 1u) - 1u;
        let y2d = min(yd + 1u, hh - 1u);
        let dl2 = select(0.0, max(rexao_get(0u, x2l, gy), 0.0), x2l != xl);
        let dr2 = select(0.0, max(rexao_get(0u, x2r, gy), 0.0), x2r != xr);
        let du2 = select(0.0, max(rexao_get(0u, gx, y2u), 0.0), y2u != yu);
        let dd2 = select(0.0, max(rexao_get(0u, gx, y2d), 0.0), y2d != yd);
        tx = rexao_side_best(p, pl, pr, dl2, dr2);
        ty = rexao_side_best(p, pu, pd, du2, dd2);
    } else {
        tx = rexao_tangent(p, pl, pr, normal_limit, inv_depth, regular_x);
        ty = rexao_tangent(p, pu, pd, normal_limit, inv_depth, regular_y);
    }
    var n = cross(tx, ty);
    let nl = length(n);
    if (nl < 1e-12) {
        return vec3<f32>(0.0);
    }
    n = n / nl;
    if (dot(n, p) > 0.0) {
        n = -n;  // facing the camera
    }
    return n;
}

@compute @workgroup_size(8, 8)
fn rexao_main(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    if ((prm(31u) & 4u) != 0u) {
        rexao_put(3u, gid.x, gid.y, 0.0);  // 08: no normal (alpha 0) until one is found below
    }
    let d = rexao_get(0u, gid.x, gid.y);
    if (d <= 0.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    let fx = f32(gid.x);
    let fy = f32(gid.y);
    let p = rexao_pos(fx, fy, d);

    let radius = rexao_f(17u);
    let inv_depth = 1.0 / d;
    let quantization = 2.0 * rexao_depth_step(d);
    let n = rexao_cell_normal(gid.x, gid.y, hw, hh, d, p);
    if (dot(n, n) == 0.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    if ((prm(31u) & 4u) != 0u) {
        // 08: the normal for the filter's normal weight. The top byte is fixed at 0x40 so the stored bits are always an ordinary
        // float (never NaN or denormal, which the card may not keep); 0 = no normal.
        rexao_put(3u, gid.x, gid.y, bitcast<f32>(pack4x8unorm(vec4<f32>(n * 0.5 + 0.5, 64.0 / 255.0))));
    }
    if (prm(12u) == 4u) {
        // 05 normal view: packed into the occlusion plane, the filter is skipped for this view
        rexao_put(1u, gid.x, gid.y, bitcast<f32>(pack4x8unorm(vec4<f32>(n * 0.5 + 0.5, 1.0))));
        return;
    }

    let r2 = radius * radius;
    // the 24-bit depth's own step at this distance (d^2 / K) keeps flat ground from shadowing itself far away
    let bias = rexao_f(19u) * radius + quantization;
    // the radius on screen, in half-resolution samples: radius * focal / d pixels, SCALE / 2 samples per pixel
    let r_px = min(radius * rexao_f(20u) * inv_depth * f32(SCALE) * 0.5, rexao_f(23u));
    if (r_px < 1.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    let count = max(prm(11u), 1u);
    // Fixed in raster coordinates across fields. One vertical field sample covers two displayed lines.
    let spin = rexao_hash(gid.x, gid.y) * 6.2831853;
    // One field row stands for prm 15 displayed lines; with its own vertical focal length (05) the spiral becomes an ellipse.
    let inv_rows = rexao_focal_y() / rexao_f(20u) / f32(prm(15u));
    let flags = prm(25u);
    let sin_bias = rexao_f(27u);
    let full_taps = prm(29u) == 2u;
    let sw = prm(7u) * SCALE;
    let sh = prm(8u) * SCALE;
    var sum = 0.0;
    for (var i = 0u; i < count; i = i + 1u) {
        let a = (f32(i) + 0.5) / f32(count);
        let angle = a * 7.0 * 6.2831853 + spin;  // a spiral of 7 turns (the SAO paper's choice for 8 to 16 taps)
        let h = r_px * a;
        let ox = fx + cos(angle) * h;
        let oy = fy + sin(angle) * h * inv_rows;
        if (ox < -0.5 || oy < -0.5 || ox >= f32(hw) - 0.5 || oy >= f32(hh) - 0.5) {
            continue;
        }
        var q = vec3<f32>(0.0);
        if (full_taps) {
            // 05 variant: the tap reads the chip's Z at its own internal sample, not the 2 x 2 reduction
            let sx = min(u32(max(ox * 2.0 + 1.0, 0.0)), sw - 1u);
            let sy = min(u32(max(oy * 2.0 + 1.0, 0.0)), sh - 1u);
            let dq = rexao_depth_at(sx, sy);
            if (dq <= 0.0) {
                continue;
            }
            q = rexao_pos_full(sx, sy, dq);
        } else {
            let qx = u32(ox + 0.5);
            let qy = u32(oy + 0.5);
            let dq = rexao_get(0u, qx, qy);
            if (dq <= 0.0) {
                continue;  // sky does not occlude
            }
            q = rexao_pos(f32(qx), f32(qy), dq);
        }
        let v = q - p;
        let vv = dot(v, v);
        let vn = dot(v, n);
        let f = max(r2 - vv, 0.0);  // range check: nothing beyond the radius (no halos around silhouettes)
        // Downweight very close taps, where small facets and quantised normals dominate the estimate.
        let near_weight = select(smoothstep(0.0144 * r2, 0.09 * r2, vv), 1.0, (flags & 1u) != 0u);
        // 05: angle bias (as in HBAO): a tap counts only above a cone around the tangent plane, so shallow creases never do
        let lift = vn - bias - sin_bias * sqrt(vv);
        sum = sum + near_weight * f * f * f * max(lift / (vv + 0.01 * r2), 0.0);
    }
    // prm 24: contrast (an exponent, as in the SAO paper's reference code; 1 leaves the estimate as it is)
    let ao = pow(max(0.0, 1.0 - sum * 5.0 / (r2 * r2 * r2 * f32(count))), max(rexao_f(24u), 0.1));
    let obscurance = 1.0 - ao;
    // Compress dense occlusion smoothly while preserving weak contacts and the same response on all geometry.
    let compressed = select(1.0 - obscurance * (1.0 - 0.35 * obscurance), ao, (flags & 2u) != 0u);
    rexao_put(1u, gid.x, gid.y, compressed);
}

// Interleaved gradient noise (Jimenez 2014): a cheap, well spread per-cell value in [0, 1) that the filter turns into smooth grain.
fn rexao_ign(x: u32, y: u32) -> f32 {
    return fract(52.9829189 * fract(0.06711056 * f32(x) + 0.00583715 * f32(y)));
}

// GTAO (Jimenez et al. 2016): visibility from the horizon angles of a few screen slices, with the cosine-weighted integral done
// analytically for the surface normal. It replaces rexao_main (flags bit 3), takes the same half depth plane, the same normal and
// the same radius on screen, and writes plane 1 in the same form (1 = open, 0 = fully occluded), so blur, temporal and apply are
// unchanged. Bit 4 adds a golden-ratio step per frame to the noise (the temporal filter then averages it out); without it the
// grain is fixed in time and cannot flicker.
@compute @workgroup_size(8, 8)
fn rexao_gtao(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    if ((prm(31u) & 4u) != 0u) {
        rexao_put(3u, gid.x, gid.y, 0.0);
    }
    let d = rexao_get(0u, gid.x, gid.y);
    if (d <= 0.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    let fx = f32(gid.x);
    let fy = f32(gid.y);
    let p = rexao_pos(fx, fy, d);
    let n = rexao_cell_normal(gid.x, gid.y, hw, hh, d, p);
    if (dot(n, n) == 0.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    if ((prm(31u) & 4u) != 0u) {
        rexao_put(3u, gid.x, gid.y, bitcast<f32>(pack4x8unorm(vec4<f32>(n * 0.5 + 0.5, 64.0 / 255.0))));
    }
    if (prm(12u) == 4u) {
        rexao_put(1u, gid.x, gid.y, bitcast<f32>(pack4x8unorm(vec4<f32>(n * 0.5 + 0.5, 1.0))));
        return;
    }
    let radius = rexao_f(17u);
    // the radius on screen in half-resolution samples, as in rexao_main
    let r_px = min(radius * rexao_f(20u) / d * f32(SCALE) * 0.5, rexao_f(23u));
    if (r_px < 1.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    let inv_rows = rexao_focal_y() / rexao_f(20u) / f32(prm(15u));
    let view = normalize(-p);
    let count = max(prm(11u), 4u);
    let slices = max(count / 4u, 1u);
    let steps = max(count / 2u, 1u);
    var turn = 0.0;
    if ((prm(25u) & 16u) != 0u) {
        turn = fract(f32(prm(14u)) * 0.618034);
    }
    let noise_angle = fract(rexao_ign(gid.x, gid.y) + turn);
    let noise_step = fract(rexao_ign(gid.y + 37u, gid.x + 91u) + turn);
    let first = 1.0;  // the march starts a cell away: the centre's own neighbours are what the near fade below removes
    var visibility = 0.0;
    var weight = 0.0;
    for (var i = 0u; i < slices; i = i + 1u) {
        let phi = (f32(i) + noise_angle) / f32(slices) * 3.14159265;
        let dir = vec2<f32>(cos(phi), sin(phi));
        // the screen direction is also the view-space one (x right, y down): the cell steps carry the focal lengths
        let dir3 = vec3<f32>(dir, 0.0);
        let axis = normalize(cross(dir3, view));
        let ortho = dir3 - view * dot(dir3, view);
        // the normal in the slice plane
        let proj_n = n - axis * dot(n, axis);
        let proj_len = length(proj_n);
        if (proj_len < 1e-5) {
            continue;
        }
        let n_ang = select(-1.0, 1.0, dot(ortho, proj_n) >= 0.0) * acos(clamp(dot(proj_n / proj_len, view), -1.0, 1.0));
        var cos_h = vec2<f32>(-1.0);  // the highest horizon cosine on the negative (x) and positive (y) side
        for (var side = 0u; side < 2u; side = side + 1u) {
            let sgn = select(-1.0, 1.0, side == 1u);
            for (var j = 0u; j < steps; j = j + 1u) {
                let h = first + (f32(j) + noise_step) / f32(steps) * (r_px - first);
                let ox = fx + sgn * dir.x * h;
                let oy = fy + sgn * dir.y * h * inv_rows;
                if (ox < -0.5 || oy < -0.5 || ox >= f32(hw) - 0.5 || oy >= f32(hh) - 0.5) {
                    break;
                }
                let qx = u32(ox + 0.5);
                let qy = u32(oy + 0.5);
                let dq = rexao_get(0u, qx, qy);
                if (dq <= 0.0) {
                    continue;  // sky does not occlude
                }
                let delta = rexao_pos(f32(qx), f32(qy), dq) - p;
                let len = length(delta);
                if (len < 1e-6) {
                    continue;
                }
                let fall = smoothstep(0.6 * radius, radius, len);  // samples near the radius fade out (no halos at silhouettes)
                // very close samples fade out too, as rexao_main's near weight: there the cell's quantised depth and the facets
                // make the horizon jump between neighbours, which is the shimmer when the camera moves
                let near = 1.0 - smoothstep(0.12 * radius, 0.3 * radius, len);
                let c = mix(dot(delta, view) / len, -1.0, max(fall, near));
                if (side == 0u) {
                    cos_h.x = max(cos_h.x, c);
                } else {
                    cos_h.y = max(cos_h.y, c);
                }
            }
        }
        // horizons clamped to the hemisphere of the normal, then the analytic cosine-weighted arc
        let h1 = n_ang + max(-acos(clamp(cos_h.x, -1.0, 1.0)) - n_ang, -1.5707963);
        let h2 = n_ang + min(acos(clamp(cos_h.y, -1.0, 1.0)) - n_ang, 1.5707963);
        let sn = sin(n_ang);
        let cn = cos(n_ang);
        let arc = 0.25 * ((-cos(2.0 * h1 - n_ang) + cn + 2.0 * h1 * sn) + (-cos(2.0 * h2 - n_ang) + cn + 2.0 * h2 * sn));
        visibility = visibility + proj_len * arc;
        weight = weight + proj_len;
    }
    // plane 1 holds 1 - obscurance like rexao_main; the SAO compression is not used (the arc is already a smooth cosine-weighted
    // visibility, REX_AO_CONTRAST still applies as the exponent). Intensity stays in rexao_apply.
    // slot 19 (the SAO bias, unused here) carries the GTAO strength (REX_AO_GTAO_STRENGTH in gpu.cpp)
    let open = 1.0 -(1.0 - select(1.0, clamp(visibility / weight, 0.0, 1.0), weight > 0.0)) * rexao_f(19u);
    rexao_put(1u, gid.x, gid.y, pow(open, max(rexao_f(24u), 0.1)));
}

// 08: one cell's depth along the filter's axis (0 outside the picture or sky)
fn rexao_axis_depth(x: i32, y: i32, hw: u32, hh: u32) -> f32 {
    if (x < 0 || y < 0 || x >= i32(hw) || y >= i32(hh)) {
        return 0.0;
    }
    return max(rexao_get(0u, u32(x), u32(y)), 0.0);
}

fn rexao_normal_at(hx: u32, hy: u32) -> vec4<f32> {
    return unpack4x8unorm(bitcast<u32>(rexao_get(3u, hx, hy)));
}

// 08 (Lighting 06, fase 2): the bilateral filter with the experimental switches of prm 31-33 and 35. Never reached with all of them
// zero, so the c13 filter below stays as it was.
fn rexao_blur_x(gid: vec3<u32>, hw: u32, hh: u32) {
    let down = prm(13u) != 0u;
    let src = select(1u, 2u, down);
    let dst = select(2u, 1u, down);
    let dc = rexao_get(0u, gid.x, gid.y);
    if (dc <= 0.0) {
        rexao_put(dst, gid.x, gid.y, 1.0);
        return;
    }
    let flags = prm(31u);
    let sigma = select(2.5, rexao_f(32u), rexao_f(32u) > 0.0);
    let reach = select(4, i32(prm(33u)), prm(33u) > 0u);
    // bit 0: vertical taps in field rows, as many as across (the c13 counts them in displayed lines, so a field picture gets half)
    let rows_v = down && (flags & 1u) == 0u;
    let step = select(1, i32(prm(15u)), rows_v);
    let extent = reach / step;
    let limit = max(min(0.025 * dc, 0.75 * rexao_f(17u)) + 2.0 * rexao_depth_step(dc), 1e-6);
    let cx = i32(gid.x);
    let cy = i32(gid.y);
    let ax = select(1, 0, down);
    let ay = select(0, 1, down);
    // bit 1: the centre's own plane along the axis (inverse depth is linear on a projected plane); minmod of the two one-sided
    // slopes, so a crease or a silhouette next to the centre gives no slope and the test falls back to the plain depth difference
    var slope = 0.0;
    if ((flags & 2u) != 0u) {
        let da = rexao_axis_depth(cx - ax, cy - ay, hw, hh);
        let db = rexao_axis_depth(cx + ax, cy + ay, hw, hh);
        let ic = 1.0 / dc;
        if (da > 0.0 && db > 0.0 && abs(da - dc) <= 4.0 * limit && abs(db - dc) <= 4.0 * limit) {
            let sa = ic - 1.0 / da;
            let sb = 1.0 / db - ic;
            slope = select(0.0, select(sb, sa, abs(sa) < abs(sb)), sa * sb > 0.0);
        }
    }
    let use_normal = (flags & 4u) != 0u;
    let nc = rexao_normal_at(gid.x, gid.y);
    let npow = max(rexao_f(35u), 1.0);
    var total = 0.0;
    var weight = 0.0;
    for (var t = -extent; t <= extent; t = t + 1) {
        let x = cx + t * ax;
        let y = cy + t * ay;
        if (x < 0 || y < 0 || x >= i32(hw) || y >= i32(hh)) {
            continue;
        }
        let di = rexao_get(0u, u32(x), u32(y));
        if (di <= 0.0) {
            continue;
        }
        let dist = f32(t * step);
        let g = exp(-dist * dist / (2.0 * sigma * sigma));
        var expected = dc;
        if (slope != 0.0) {
            let inv = 1.0 / dc + slope * f32(t);
            expected = select(dc, 1.0 / inv, inv > 0.0);
        }
        var w = g * max(0.0, 1.0 - abs(di - expected) / limit);
        if (use_normal && nc.w > 0.2) {
            let ni = rexao_normal_at(u32(x), u32(y));
            if (ni.w > 0.2) {
                let c = dot(nc.xyz * 2.0 - 1.0, ni.xyz * 2.0 - 1.0);
                w = w * pow(max(c, 0.0), npow);
            }
        }
        total = total + rexao_get(src, u32(x), u32(y)) * w;
        weight = weight + w;
    }
    rexao_put(dst, gid.x, gid.y, select(1.0, total / weight, weight > 1e-6));
}

@compute @workgroup_size(8, 8)
fn rexao_blur(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    if (prm(31u) != 0u || prm(32u) != 0u || prm(33u) != 0u) {
        rexao_blur_x(gid, hw, hh);
        return;
    }
    let down = prm(13u) != 0u;
    let src = select(1u, 2u, down);
    let dst = select(2u, 1u, down);
    let dc = rexao_get(0u, gid.x, gid.y);
    if (dc <= 0.0) {
        rexao_put(dst, gid.x, gid.y, 1.0);
        return;
    }
    var total = 0.0;
    var weight = 0.0;
    let step = select(1, i32(prm(15u)), down);
    let extent = 4 / step;
    let limit = max(min(0.025 * dc, 0.75 * rexao_f(17u)) + 2.0 * rexao_depth_step(dc), 1e-6);
    for (var t = -extent; t <= extent; t = t + 1) {
        var x = i32(gid.x);
        var y = i32(gid.y);
        if (down) {
            y = y + t;
        } else {
            x = x + t;
        }
        if (x < 0 || y < 0 || x >= i32(hw) || y >= i32(hh)) {
            continue;
        }
        let di = rexao_get(0u, u32(x), u32(y));
        if (di <= 0.0) {
            continue;
        }
        let dist = f32(t * step);
        let g = exp(-dist * dist / (2.0 * 2.5 * 2.5));
        let e = max(0.0, 1.0 - abs(di - dc) / limit);
        let w = g * e;
        total = total + rexao_get(src, u32(x), u32(y)) * w;
        weight = weight + w;
    }
    rexao_put(dst, gid.x, gid.y, select(1.0, total / weight, weight > 1e-6));
}

// 10 (REX-LIGHTING-10, ReX Temporal, rexao_temporal): runs after the last rexao_blur, only with prm 36 set. Reads the filtered AO
// (plane 1), reprojects each half-resolution cell into the previous frame with the game camera's pose, blends it with the history
// there (neighbourhood-clamped, depth-gated) and writes the result to plane 2, which rexao_apply then reads (prm 55). History
// planes ping-pong: H holds f32(age) * 2 + ao (age 0..15, decode age = floor(v / 2)), Dp the cell's depth. Everything is half
// resolution; the full-resolution upsample in rexao_apply is unchanged.
fn rexao_temporal_cell(plane: u32, x: u32, y: u32) -> vec2<f32> {
    let v = rexao_get(plane, x, y);
    let age = floor(v * 0.5);
    return vec2<f32>(age, v - 2.0 * age);
}

@compute @workgroup_size(8, 8)
fn rexao_temporal(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    let out_plane = prm(55u);
    let h_read = prm(56u);
    let h_write = prm(57u);
    let d_read = prm(58u);
    let d_write = prm(59u);
    let cur = rexao_get(1u, gid.x, gid.y);
    let d = rexao_get(0u, gid.x, gid.y);
    rexao_put(d_write, gid.x, gid.y, d);
    if (d <= 0.0) {
        rexao_put(out_plane, gid.x, gid.y, cur);
        rexao_put(h_write, gid.x, gid.y, 1.0);  // age 0, unoccluded
        rexao_put(d_write, gid.x, gid.y, REXAO_SKY);
        return;
    }
    var age = 0.0;
    var hist = cur;
    var found = false;
    if (prm(54u) != 0u) {
        // the cell's view-space position with the field phase taken out (the picture's y includes phi), then into the previous frame
        var v = rexao_pos(f32(gid.x), f32(gid.y), d);
        v.y = v.y - rexao_f(38u) / rexao_f(62u) * d;
        let vp = vec3<f32>(dot(vec3<f32>(rexao_f(40u), rexao_f(41u), rexao_f(42u)), v) + rexao_f(49u),
                           dot(vec3<f32>(rexao_f(43u), rexao_f(44u), rexao_f(45u)), v) + rexao_f(50u),
                           dot(vec3<f32>(rexao_f(46u), rexao_f(47u), rexao_f(48u)), v) + rexao_f(51u));
        if (vp.z > 1e-3) {
            let s = f32(SCALE);
            let xp = f32(prm(7u)) * 0.5 + rexao_f(52u) * vp.x / vp.z;
            let yp = f32(prm(8u)) * 0.5 + rexao_f(53u) * vp.y / vp.z + rexao_f(39u);
            let hx = (xp * s - 1.0) * 0.5;
            let hy = (yp * s - 1.0) * 0.5;
            if (hx >= 0.0 && hy >= 0.0 && hx <= f32(hw - 1u) && hy <= f32(hh - 1u)) {
                let x0 = u32(hx);
                let y0 = u32(hy);
                let x1 = min(x0 + 1u, hw - 1u);
                let y1 = min(y0 + 1u, hh - 1u);
                let ax = hx - f32(x0);
                let ay = hy - f32(y0);
                let tol = max(rexao_f(61u) * vp.z, 2.0 * rexao_depth_step(vp.z));
                var total = 0.0;
                var weight = 0.0;
                var youngest = 15.0;
                for (var j = 0u; j < 4u; j = j + 1u) {
                    let qx = select(x0, x1, (j & 1u) != 0u);
                    let qy = select(y0, y1, (j & 2u) != 0u);
                    let bw = select(1.0 - ax, ax, (j & 1u) != 0u) * select(1.0 - ay, ay, (j & 2u) != 0u);
                    let dq = rexao_get(d_read, qx, qy);
                    if (dq <= 0.0 || abs(dq - vp.z) >= tol) {
                        continue;
                    }
                    let e = rexao_temporal_cell(h_read, qx, qy);
                    total = total + e.y * bw;
                    weight = weight + bw;
                    youngest = min(youngest, e.x);
                }
                if (weight >= 0.25) {
                    found = true;
                    hist = total / weight;
                    age = youngest;
                }
            }
        }
    }
    var ao = cur;
    if (found) {
        // clamp the history to the current 3 x 3 neighbourhood, so what the scene no longer shows cannot ghost; outside it, restart
        var mn = cur;
        var mx = cur;
        for (var dy = -1; dy <= 1; dy = dy + 1) {
            for (var dx = -1; dx <= 1; dx = dx + 1) {
                let nx = clamp(i32(gid.x) + dx, 0, i32(hw) - 1);
                let ny = clamp(i32(gid.y) + dy, 0, i32(hh) - 1);
                let n = rexao_get(1u, u32(nx), u32(ny));
                mn = min(mn, n);
                mx = max(mx, n);
            }
        }
        let margin = rexao_f(60u);
        // prm 63 (REX_AO_TEMPORAL_CLAMP): 0 keep the clamped history and its age (the usual TAA rule), 1 restart the age where the clamp
        // cut (the first 06b build: with this noisy AO it threw the history away almost everywhere), 2 no clamp
        let mode = prm(63u) & 3u;
        let clamped = select(clamp(hist, mn - margin, mx + margin), hist, mode == 2u);
        if (mode == 1u && clamped != hist) {
            age = 0.0;
        }
        let alpha = max(1.0 / (age + 1.0), rexao_f(37u));
        ao = mix(clamped, cur, alpha);
    }
    ao = clamp(ao, 0.0, 1.0);
    let stored_age = select(0.0, min(age + 1.0, 15.0), prm(54u) != 0u);
    // prm 63 bit 4 (REX_AO_TEMPORAL_VIEW=age, diagnostic): the picture shows the history's age instead (darker = older; 0 = rejected)
    rexao_put(out_plane, gid.x, gid.y, select(ao, 1.0 - stored_age / 15.0 * 0.9, (prm(63u) & 16u) != 0u));
    // a discarded history (prm 54 = 0) stores age 0; a rejected cell or a matched one stores min(age + 1, 15)
    rexao_put(h_write, gid.x, gid.y, stored_age * 2.0 + ao);
}

fn rexao_half_coord(pixel: u32, size: u32) -> f32 {
    let last = f32((size - 1u) / 2u);
    let h = (f32(pixel) - 0.5) * 0.5;
    if ((size & 1u) != 0u && h > last - 1.0) {
        return max(0.0, last - 1.0 + (h - (last - 1.0)) * (4.0 / 3.0));
    }
    return clamp(h, 0.0, last);
}

//LUZ-B-BEGIN
// view -> world, pose by columns at prm 40..48 (world = eye + R^T view; see debug 6)
fn luz_to_world(v: vec3<f32>) -> vec3<f32> {
    return vec3<f32>(
        rexao_f(40u) * v.x + rexao_f(41u) * v.y + rexao_f(42u) * v.z,
        rexao_f(43u) * v.x + rexao_f(44u) * v.y + rexao_f(45u) * v.z,
        rexao_f(46u) * v.x + rexao_f(47u) * v.y + rexao_f(48u) * v.z);
}

// 1 = lit, 0 = in shadow: a 3 x 3 texel box filtered bilinearly (4 x 4 taps, the outer ones weighted by the receiver's position inside its texel, so
// the result changes smoothly instead of in steps one texel wide), each tap comparing the receiver's depth along the light, less a bias that grows
// with the surface's slope to the light, with the nearest caster of that texel.
fn luz_shadow(w: vec3<f32>, ndl: f32) -> f32 {
    let texel = luz_p[3].x;
    let m = u32(luz_p[3].z);
    let u = (dot(luz_p[0].xyz, w) - luz_p[0].w) / texel - 0.5;
    let v = (dot(luz_p[1].xyz, w) - luz_p[1].w) / texel - 0.5;
    let z = dot(luz_p[2].xyz, w);
    let slope = sqrt(max(1.0 - ndl * ndl, 0.0)) / max(ndl, 0.2);
    let bias = texel * (1.0 + 1.5 * min(slope, 4.0));
    let range = luz_p[3].y - luz_p[2].w;
    let c = vec2<i32>(i32(floor(u)), i32(floor(v)));
    let fr = vec2<f32>(fract(u), fract(v));
    var lit = 0.0;
    for (var j = -1; j <= 2; j = j + 1) {
        for (var i = -1; i <= 2; i = i + 1) {
            let weight = select(select(1.0, fr.x, i == 2), 1.0 - fr.x, i == -1) * select(select(1.0, fr.y, j == 2), 1.0 - fr.y, j == -1);
            let tx = c.x + i;
            let ty = c.y + j;
            var tap = 1.0;
            if (tx >= 0 && ty >= 0 && tx < i32(m) && ty < i32(m)) {
                let stored = luz_map[u32(ty) * m + u32(tx)];
                if (stored != 0u && luz_p[2].w + f32(16777216u - min(stored, 16777216u)) / 16777215.0 * range < z - bias) {
                    tap = 0.0;
                }
            }
            lit = lit + weight * tap;
        }
    }
    return lit / 9.0;
}
// LUZ-RT (luz_p[5].y = 1): one ray from o against the sun (towards -fwd) over the triangles of o's cell. luz_map holds the grid of
// luz.hpp build_rt_grid. luz_p[5].z: how far in front of o a triangle must be. 1 = lit, 0 = in shadow.
fn luz_word(i: u32) -> f32 {
    return bitcast<f32>(luz_map[i]);
}
fn luz_rt_shadow(o: vec3<f32>) -> f32 {
    let n = luz_map[0];
    let u = dot(luz_p[0].xyz, o);
    let v = dot(luz_p[1].xyz, o);
    let z = dot(luz_p[2].xyz, o) - luz_p[5].z;
    let cu = (u - luz_word(3u)) * luz_word(5u);
    let cv = (v - luz_word(4u)) * luz_word(6u);
    if (!(cu >= 0.0 && cv >= 0.0 && cu <= f32(n) && cv <= f32(n))) {
        return 1.0;
    }
    let cx = min(u32(cu), n - 1u);
    let cy = min(u32(cv), n - 1u);
    let cell = 8u + 2u * (cy * n + cx);
    let table = luz_map[cell];
    let k = luz_map[cell + 1u];  // the cell's k x k sub-grid
    let sx = min(u32(max(cu - f32(cx), 0.0) * f32(k)), k - 1u);
    let sy = min(u32(max(cv - f32(cy), 0.0) * f32(k)), k - 1u);
    let first = luz_map[table + sy * k + sx];
    let last = min(luz_map[table + sy * k + sx + 1u], first + 1024u);  // luz.hpp kRtCellCap
    let tris = luz_map[2];
    for (var i = first; i < last; i = i + 1u) {
        let t = tris + luz_map[i] * 12u;
        if (luz_word(t + 3u) >= z) {
            continue;  // the whole triangle is behind the pixel
        }
        let du = u - luz_word(t);
        let dv = v - luz_word(t + 1u);
        let inv = luz_word(t + 7u);
        let a = (du * luz_word(t + 9u) - dv * luz_word(t + 8u)) * inv;
        let b = (luz_word(t + 4u) * dv - luz_word(t + 5u) * du) * inv;
        if (a >= -1e-4 && b >= -1e-4 && a + b <= 1.0001 && luz_word(t + 2u) + a * luz_word(t + 6u) + b * luz_word(t + 10u) < z) {
            return 0.0;
        }
    }
    return 1.0;
}
// LUZ-RT2 (luz_p[5].w = 1): the DL06 lighting (RT01 occlusion, GI04 indirect light, direct light with falloff) with shadows by rays against a
// BVH of the frame's triangles (luz.hpp build_bvh, in luz_map). Half resolution: luz_rt2_trace writes planes 8 (direct, packed), 10 (indirect,
// packed), 12 (occlusion), 14 (node visits of the worst ray, -1 over the cap); luz_rt2_blur filters 8/10/12 through 9/11/13; luz_rt2_apply.
// luz_p[20] = (RT01 strength, intensity, radius, lamp size), [21] = (sun cone tan, ray offset, lamp clearance, shadowed lamps), [22] = (GI on,
// rays per light, the least lamp light worth rays, step 1|2), [23] = sun colour. GI helpers as in the DL06 (gi_source, gi_read, gi_store).
fn gi_source(pixel: vec2<u32>) -> vec3<f32> {
    let s = pixel * 2u;
    let k = (s.y % SCALE) * SCALE + s.x % SCALE;
    let c = read_sample(prm(2u), prm(0u), prm(1u), prm(5u) + s.x / SCALE, prm(6u) + s.y / SCALE, k);
    let rgb = unpack4x8unorm(c).rgb;
    let peak = max(rgb.r, max(rgb.g, rgb.b));
    return rgb * rgb * (1.18 / (1.0 + 4.0 * peak * peak));
}
fn gi_read(plane: u32, x: u32, y: u32) -> vec3<f32> {
    return gi_unpack(bitcast<u32>(rexao_get(plane, x, y)));
}
fn gi_unpack(packed: u32) -> vec3<f32> {
    return vec3<f32>(vec3<u32>(packed, packed >> 10u, packed >> 20u) & vec3<u32>(1023u, 1023u, 511u)) / vec3<f32>(1023.0, 1023.0, 511.0);
}
fn gi_store(plane: u32, x: u32, y: u32, light: vec3<f32>) {
    let v = vec3<u32>(clamp(light, vec3<f32>(0.0), vec3<f32>(1.0)) * vec3<f32>(1023.0, 1023.0, 511.0) + 0.5);
    rexao_put(plane, x, y, bitcast<f32>(0x40000000u | v.x | (v.y << 10u) | (v.z << 20u)));
}

const LUZ_BVH_CAP: u32 = 1536u;  // node visits per pixel (all its rays); past it the pixel's remaining rays count as lit
var<private> luz_visits: u32;
const LUZ_LAMP_GAIN: f32 = 5.0;  // a full lamp's light, in times the picture's own
const LUZ_BOUNCE_GAIN: f32 = 5.0;
const LUZ_SUN_SHADE: f32 = 0.55;  // how much of the picture's light a full sun shadow takes
const LUZ_UNKNOWN: u32 = 0x60000000u;  // a direct-light cell not traced (bit 29, above gi_store's 29 bits of colour); still an ordinary float

// any hit along o + t dir, 0 < t < tmax (dir not normalised)
// base: where the tree starts in luz_map, 0 = characters and objects, luz_map[4] = the scenery near the lamps
fn luz_bvh_hit(base: u32, o: vec3<f32>, dir: vec3<f32>, tmax: f32) -> bool {
    if (luz_map[base] == 0u) {
        return false;
    }
    let nodes = base + luz_map[base + 1u];
    let tris = base + luz_map[base + 2u];
    let safe = select(dir, vec3<f32>(1e-20), abs(dir) < vec3<f32>(1e-20));
    let inv = 1.0 / safe;
    var stack: array<u32, 64>;  // luz.hpp kBvhStack
    var sp = 0u;
    var node = 0u;
    loop {
        luz_visits = luz_visits + 1u;
        if (luz_visits > LUZ_BVH_CAP) {
            return false;
        }
        let b = nodes + node * 8u;
        let lo = vec3<f32>(luz_word(b), luz_word(b + 1u), luz_word(b + 2u));
        let hi = vec3<f32>(luz_word(b + 4u), luz_word(b + 5u), luz_word(b + 6u));
        let t0 = (lo - o) * inv;
        let t1 = (hi - o) * inv;
        let tn = min(t0, t1);
        let tf = max(t0, t1);
        let enter = max(max(tn.x, tn.y), max(tn.z, 0.0));
        let leave = min(min(tf.x, tf.y), min(tf.z, tmax));
        var descend = false;
        if (enter <= leave) {
            let a = luz_map[b + 3u];
            let c = luz_map[b + 7u];
            if ((a & 0x80000000u) != 0u) {
                let first = a & 0x7FFFFFFFu;
                for (var i = 0u; i < c; i = i + 1u) {
                    let t = tris + (first + i) * 9u;
                    let v0 = vec3<f32>(luz_word(t), luz_word(t + 1u), luz_word(t + 2u));
                    let e1 = vec3<f32>(luz_word(t + 3u), luz_word(t + 4u), luz_word(t + 5u));
                    let e2 = vec3<f32>(luz_word(t + 6u), luz_word(t + 7u), luz_word(t + 8u));
                    let pv = cross(dir, e2);
                    let det = dot(e1, pv);
                    if (abs(det) < 1e-12) {
                        continue;
                    }
                    let id = 1.0 / det;
                    let tv = o - v0;
                    let u = dot(tv, pv) * id;
                    if (u < 0.0 || u > 1.0) {
                        continue;
                    }
                    let qv = cross(tv, e1);
                    let v = dot(dir, qv) * id;
                    if (v < 0.0 || u + v > 1.0) {
                        continue;
                    }
                    let th = dot(e2, qv) * id;
                    if (th > 0.0 && th < tmax) {
                        return true;
                    }
                }
            } else if (sp < 63u) {
                stack[sp] = c;
                sp = sp + 1u;
                node = a;
                descend = true;
            }
        }
        if (!descend) {
            if (sp == 0u) {
                return false;
            }
            sp = sp - 1u;
            node = stack[sp];
        }
    }
    return false;  // (not reached; naga wants a return after the loop)
}

// a point of the unit disk across `axis` (jittered stratified ring j of `rays`)
fn luz_disk(axis: vec3<f32>, j: u32, rays: u32, e1: f32, e2: f32) -> vec3<f32> {
    let up = select(vec3<f32>(0.0, 1.0, 0.0), vec3<f32>(1.0, 0.0, 0.0), abs(axis.y) > 0.9);
    let t1 = normalize(cross(up, axis));
    let t2 = cross(axis, t1);
    let r = sqrt((f32(j) + e1) / f32(rays));
    let a = 6.2831853 * (e2 + 0.618034 * f32(j));
    return (t1 * cos(a) + t2 * sin(a)) * r;
}

// world position of a half-resolution cell (as luz_apply has it for a full-resolution sample)
fn luz_wpos(hx: u32, hy: u32, d: f32) -> vec3<f32> {
    let s = f32(SCALE);
    let px = f32(prm(5u)) + f32(2u * hx + 1u) / s - 0.5 + rexao_f(52u);
    let py = f32(prm(6u)) + f32(2u * hy + 1u) / s - 0.5 + rexao_f(53u);
    let view = vec3<f32>((px - 2048.0) / rexao_f(20u) * d, (py - 2048.0) / rexao_f(62u) * d, d);
    return vec3<f32>(rexao_f(49u), rexao_f(50u), rexao_f(51u)) + luz_to_world(view);
}

// the direct light of one half-resolution cell: the sun and the lamps (DL06 power), shadows by rays through the BVH -> planes 8 and 14
fn luz_rt2_direct(x: u32, y: u32) {
    let hw = prm(9u);
    let hh = prm(10u);
    gi_store(8u, x, y, vec3<f32>(0.0));
    rexao_put(14u, x, y, 0.0);
    rexao_put(15u, x, y, 0.0);
    let d = rexao_get(0u, x, y);
    if (d <= 0.0) {
        return;
    }
    let nv = rexao_cell_normal(x, y, hw, hh, d, rexao_pos(f32(x), f32(y), d));
    if (dot(nv, nv) == 0.0) {
        return;
    }
    let shift = select(0u, SCALE / 4u, prm(15u) == 2u && (prm(14u) & 1u) != 0u);
    let row = y - min(y, shift);
    let noise_angle = rexao_ign(x, row);
    let noise_step = rexao_ign(row + 37u, x + 91u);
    let cell = d / (rexao_f(20u) * f32(SCALE) * 0.5);
    let n = luz_to_world(nv);
    let w = luz_wpos(x, y, d);
    let o = w + n * max(luz_p[21].y, 2.0 * cell);
    let rays = u32(luz_p[22].y);
    luz_visits = 0u;
    var lighting = vec3<f32>(0.0);
    let count = min(u32(luz_p[4].w), 32u);
    var val: array<f32, 32>;
    var lamp_top = 0.0;  // the strongest lamp's light that reaches here (falloff power x diffuse x its brightest channel)
    for (var i = 0u; i < count; i = i + 1u) {
        val[i] = 0.0;
        let lv = luz_p[32u + 2u * i].xyz - w;
        let r = length(lv) / luz_p[32u + 2u * i].w;
        if (r < 1.0) {
            let power = 0.82 * (1.0 - smoothstep(0.0, 1.0, r)) / (1.0 + 2.0 * r * r);
            val[i] = power * max(dot(n, lv) / max(length(lv), 0.001), 0.0);
        }
    }
    let lamps = u32(luz_p[21].w);
    for (var i = 0u; i < count; i = i + 1u) {
        if (val[i] <= 0.0) {
            continue;
        }
        var rank = 0u;  // the strongest `lamps` lamps at this pixel get rays; the others light it unshadowed
        for (var k = 0u; k < count; k = k + 1u) {
            rank = rank + select(0u, 1u, val[k] > val[i] || (val[k] == val[i] && k < i));
        }
        var lit = 1.0;
        let rgb = clamp(luz_p[33u + 2u * i].xyz, vec3<f32>(0.0), vec3<f32>(1.0));
        if (rank < lamps && val[i] * max(rgb.x, max(rgb.y, rgb.z)) > luz_p[22].z) {  // (a faint lamp at this pixel is not worth its rays)
            let lp = luz_p[32u + 2u * i].xyz;
            let axis = normalize(lp - o);
            lit = 0.0;
            for (var j = 0u; j < rays; j = j + 1u) {
                let dir = lp + luz_disk(axis, j, rays, noise_step, noise_angle) * luz_p[20].w - o;
                let tmax = 1.0 - luz_p[21].z / max(length(dir), 1e-3);  // stop short of the lamp's own glass and frame
                lit = lit + select(1.0, 0.0, tmax > 0.0 && (luz_bvh_hit(0u, o, dir, tmax) || luz_bvh_hit(luz_map[4], o, dir, tmax)));
            }
            lit = lit / f32(rays);
        }
        lighting = lighting + rgb * (val[i] * lit);
        lamp_top = max(lamp_top, val[i] * lit * max(rgb.x, max(rgb.y, rgb.z)));
    }
    if (luz_p[3].w > 0.5) {
        let to_sun = -normalize(luz_p[2].xyz);
        let diffuse = max(dot(n, to_sun), 0.0);
        if (diffuse > 0.0) {
            let sun_rgb = clamp(luz_p[23].xyz, vec3<f32>(0.0), vec3<f32>(1.0));
            // round 2: where a lamp outshines the sun, only the lamp's shadow shows; the lamp's light falls smoothly to 0 at its radius, so
            // the sun's shadow comes back smoothly too (no edge to flicker). Round 3: a lamp that is itself blocked here lifts nothing, and the lamp
            // must outshine the sun (not just match it) first, so no place loses both shadows
            let sun_top = 0.48 * diffuse * max(sun_rgb.x, max(sun_rgb.y, sun_rgb.z));
            let dom = luz_p[23].w * smoothstep(0.5, 0.8, lamp_top / max(lamp_top + sun_top, 1e-4));
            var lit = 1.0;
            if (dom < 0.999) {
                lit = 0.0;
                // 40 units: the scenery stops no ray, so a longer one would shade the floor below too (casters are under 20 away, measured)
                for (var j = 0u; j < rays; j = j + 1u) {
                    let dir = normalize(to_sun + luz_disk(to_sun, j, rays, noise_step, noise_angle) * luz_p[21].x);
                    lit = lit + select(1.0, 0.0, luz_bvh_hit(0u, o, dir, 40.0));
                }
                lit = mix(lit / f32(rays), 1.0, dom);
            }
            // the game already lit its scene and painted the scenery's shadows, so the sun adds nothing: a character or object in its way
            // darkens the picture (as the game's own round shadow did)
            rexao_put(15u, x, y, (1.0 - lit) * LUZ_SUN_SHADE * smoothstep(0.0, 0.3, diffuse));
        }
    }
    gi_store(8u, x, y, lighting);
    rexao_put(14u, x, y, select(f32(luz_visits), -1.0, luz_visits > LUZ_BVH_CAP));
}

// prm 13 = 2: the direct light alone on the even cells (one thread per 2 x 2 cells: luz_p[22].w = 2, a quarter of the rays, and the threads of a
// group all trace); otherwise the whole cell, with the direct light marked unknown on every cell in that mode (the filter fills them in)
@compute @workgroup_size(8, 8)
fn luz_rt2_trace(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (prm(13u) == 2u) {
        if (gid.x * 2u < hw && gid.y * 2u < hh) {
            luz_rt2_direct(gid.x * 2u, gid.y * 2u);
        }
        return;
    }
    if (luz_p[24].w > 1.5) {  // half the cells, as on a chessboard (its rows anchored like the noise); the blur fills the others from their neighbours
        let shift = select(0u, SCALE / 4u, prm(15u) == 2u && (prm(14u) & 1u) != 0u);
        let x = gid.x * 2u + ((gid.y - min(gid.y, shift)) & 1u);
        luz_rt2_cell(x ^ 1u, gid.y, false);
        luz_rt2_cell(x, gid.y, true);
    } else {
        luz_rt2_cell(gid.x, gid.y, true);
    }
}
fn luz_rt2_cell(x: u32, y: u32, traced: bool) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (x >= hw || y >= hh) {
        return;
    }
    let gid = vec2<u32>(x, y);
    if (luz_p[22].w > 1.5) {
        rexao_put(8u, x, y, bitcast<f32>(LUZ_UNKNOWN));
        rexao_put(14u, x, y, 0.0);
    } else {
        luz_rt2_direct(x, y);
    }
    let d = rexao_get(0u, gid.x, gid.y);
    // the DL06 noise: fixed in the picture, anchored across alternating field rows
    let shift = select(0u, SCALE / 4u, prm(15u) == 2u && (prm(14u) & 1u) != 0u);
    let row = gid.y - min(gid.y, shift);
    if (d > 0.0 && !traced) {
        rexao_put(10u, gid.x, gid.y, bitcast<f32>(LUZ_UNKNOWN));
        rexao_put(12u, gid.x, gid.y, -1.0);
        return;
    }
    gi_store(10u, gid.x, gid.y, vec3<f32>(0.0));
    rexao_put(12u, gid.x, gid.y, 1.0);
    if (d <= 0.0) {
        return;
    }
    let fx = f32(gid.x);
    let fy = f32(gid.y);
    let p = rexao_pos(fx, fy, d);
    let nv = rexao_cell_normal(gid.x, gid.y, hw, hh, d, p);
    if (dot(nv, nv) == 0.0) {
        return;
    }
    let noise_angle = rexao_ign(gid.x, row);
    let noise_step = rexao_ign(row + 37u, gid.x + 91u);
    let focal = rexao_f(20u) * f32(SCALE) * 0.5;
    let cell = d / focal;

    // RT01 occlusion and GI04 indirect light: cosine-weighted hemisphere rays against the visible depth layer (DL06 port, no player cast)
    let radius = luz_p[20].z;
    let r_px = min(radius * rexao_f(20u) / d * f32(SCALE) * 0.5, rexao_f(23u));
    if (r_px < 1.0) {
        return;
    }
    let gi = luz_p[22].x > 0.5;
    let inv_rows = rexao_focal_y() / rexao_f(20u) / f32(prm(15u));
    let up = select(vec3<f32>(0.0, 0.0, 1.0), vec3<f32>(0.0, 1.0, 0.0), abs(nv.z) > 0.95);
    let tangent = normalize(cross(up, nv));
    let bitangent = cross(nv, tangent);
    let reach = r_px * cell;
    let hemi = 8u;
    var blocked = 0.0;
    var incoming = vec3<f32>(0.0);
    for (var j = 0u; j < hemi; j = j + 1u) {
        let u = (f32(j) + 0.5) / f32(hemi);
        let angle = 6.2831853 * (noise_angle + 0.618034 * f32(j));
        if (gi) {
            let offset = vec2<f32>(cos(angle), sin(angle) * inv_rows) * (3.0 * r_px * u);
            let screen = vec2<i32>(floor(vec2<f32>(fx, fy) + offset + 0.5));
            if (all(screen >= vec2<i32>(0)) && all(screen < vec2<i32>(i32(hw), i32(hh)))) {
                let xy = vec2<u32>(screen);
                let z = rexao_get(0u, xy.x, xy.y);
                let delta = rexao_pos(f32(xy.x), f32(xy.y), z) - p;
                let dist = max(length(delta), cell);
                let cosine = dot(nv, delta) / dist;
                if (z > 0.0 && cosine > 0.04 && dist < 4.0 * radius) {
                    let mid = (gid + xy) / 2u;
                    let zm = rexao_get(0u, mid.x, mid.y);
                    let separation = zm - 2.0 * d * z / (d + z);
                    let visible = select(smoothstep(-4.0 * cell, 0.0, separation), 1.0, zm <= 0.0);
                    incoming = incoming + gi_source(xy) * cosine * visible * (1.0 - dist / (4.0 * radius));
                }
            }
        }
        let ray = sqrt(u) * (cos(angle) * tangent + sin(angle) * bitangent) + sqrt(1.0 - u) * nv;
        for (var k = 1u; k <= 8u; k = k + 1u) {
            let t = (f32(k) - 0.75 * noise_step) / 8.0;
            let q = p + nv * cell + ray * (t * t * reach);
            if (q.z <= 0.0) {
                break;
            }
            let uv = vec2<f32>(fx, fy) + (q.xy / q.z - p.xy / d) * vec2<f32>(focal, focal * inv_rows);
            let pixel = vec2<i32>(floor(uv + 0.5));
            if (any(pixel < vec2<i32>(0)) || any(pixel >= vec2<i32>(i32(hw), i32(hh)))) {
                break;
            }
            let z = rexao_get(0u, u32(pixel.x), u32(pixel.y));
            let gap = q.z - z;
            if (z > 0.0 && gap > 0.5 * cell && gap < max(2.0 * cell, 0.25 * reach)) {
                blocked = blocked + 1.0 - t * t;
                if (gi) {
                    let delta = rexao_pos(f32(pixel.x), f32(pixel.y), z) - p;
                    let facing = smoothstep(0.0, 0.25, dot(delta, nv) / max(length(delta), cell));
                    incoming = incoming + gi_source(vec2<u32>(pixel)) * facing * (1.0 - t * t);
                }
                break;
            }
        }
    }
    let ao = clamp(1.0 - luz_p[20].x * blocked / f32(hemi), 0.0, 1.0);
    if (gi) {
        gi_store(10u, gid.x, gid.y, sqrt(incoming / f32(hemi)));
    }
    rexao_put(12u, gid.x, gid.y, pow(ao, max(rexao_f(24u), 0.1)));
}

// Slope of 1/depth per cell along an axis (linear in the picture on a plane), from the side that bends less: a cell weighed against the depth its
// own plane would have there. The plain depth difference rejects every row above and below on distant grazing ground.
fn luz_islope(x: u32, y: u32, down: bool, dc: f32) -> f32 {
    let ax = select(1u, 0u, down);
    let ay = 1u - ax;
    let inv = 1.0 / dc;
    var a = 1e9;
    var b = 1e9;
    if (x >= ax && y >= ay) {
        let d = rexao_get(0u, x - ax, y - ay);
        if (d > 0.0) { a = inv - 1.0 / d; }
    }
    if (x + ax < prm(9u) && y + ay < prm(10u)) {
        let d = rexao_get(0u, x + ax, y + ay);
        if (d > 0.0) { b = 1.0 / d - inv; }
    }
    let s = select(b, a, abs(a) < abs(b));
    return select(s, 0.0, abs(s) > 1e8);
}

// bilateral filter of the three planes along one axis (prm 13: 0 across 8/10/12 -> 9/11/13, 1 down back); the indirect light reaches wider (DL06)
@compute @workgroup_size(8, 8)
fn luz_rt2_blur(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    let down = (prm(13u) & 1u) != 0u;
    let gap = select(1, 3, (prm(13u) & 2u) != 0u);  // the second round reads every third cell of what the first one smoothed: the reach of 13 taps with 7
    let src = select(8u, 9u, down);
    let dst = select(9u, 8u, down);
    let dc = rexao_get(0u, gid.x, gid.y);
    if (dc <= 0.0) {
        gi_store(dst, gid.x, gid.y, vec3<f32>(0.0));
        gi_store(dst + 2u, gid.x, gid.y, vec3<f32>(0.0));
        rexao_put(dst + 4u, gid.x, gid.y, 1.0);
        rexao_put(dst + 7u, gid.x, gid.y, 0.0);
        return;
    }
    let limit = max(min(0.025 * dc, 0.75 * luz_p[20].z) + 2.0 * rexao_depth_step(dc), 1e-6);
    let cx = i32(gid.x);
    let cy = i32(gid.y);
    let ax = select(1, 0, down);
    let ay = select(0, 1, down);
    let slope = luz_islope(gid.x, gid.y, down, dc);
    var direct = vec3<f32>(0.0);
    var shade = 0.0;
    var light = vec3<f32>(0.0);
    var occ = 0.0;
    var weight = 0.0;
    var direct_weight = 0.0;
    var light_weight = 0.0;
    for (var k = -3; k <= 3; k = k + 1) {
        let g = exp(-f32(k * k) / 4.0);
        let t = k * gap;
        let x = cx + t * ax;
        let y = cy + t * ay;
        if (x >= 0 && y >= 0 && x < i32(hw) && y < i32(hh)) {
            let di = rexao_get(0u, u32(x), u32(y));
            if (di > 0.0) {
                let wgt = g * max(0.0, 1.0 - abs(di - dc) / limit);
                let lit = bitcast<u32>(rexao_get(src, u32(x), u32(y)));
                let known = select(1.0, 0.0, (lit & 0x20000000u) != 0u);
                let want = 1.0 / max(1.0 / dc + f32(t) * slope, 1e-5);  // the centre's plane at that cell
                let wd = g * known * max(0.0, 1.0 - abs(di - want) / (limit * max(di / dc, 1.0)));
                direct = direct + gi_unpack(lit) * wd;
                shade = shade + rexao_get(src + 7u, u32(x), u32(y)) * wd;
                direct_weight = direct_weight + wd;
                let shut = rexao_get(src + 4u, u32(x), u32(y));  // < 0: not traced
                let wo = select(0.0, wgt, shut >= 0.0);
                occ = occ + shut * wo;
                weight = weight + wo;
            }
        }
        let r = t + t / 2;
        let lx = u32(clamp(cx + r * ax, 0, i32(hw) - 1));
        let ly = u32(clamp(cy + r * ay, 0, i32(hh) - 1));
        let ld = rexao_get(0u, lx, ly);
        let bounced = bitcast<u32>(rexao_get(src + 2u, lx, ly));
        let lw = select(0.0, sqrt(g) * (1.0 - smoothstep(0.3, 3.0, abs(ld - dc) / limit)), ld > 0.0 && (bounced & 0x20000000u) == 0u);
        light = light + gi_unpack(bounced) * lw;
        light_weight = light_weight + lw;
    }
    if (direct_weight > 1e-6) {
        gi_store(dst, gid.x, gid.y, direct / direct_weight);
        rexao_put(dst + 7u, gid.x, gid.y, shade / direct_weight);
    } else {
        rexao_put(dst, gid.x, gid.y, bitcast<f32>(LUZ_UNKNOWN));
    }
    if (light_weight > 1e-6) {
        gi_store(dst + 2u, gid.x, gid.y, light / light_weight);
    } else {
        rexao_put(dst + 2u, gid.x, gid.y, bitcast<f32>(LUZ_UNKNOWN));
    }
    rexao_put(dst + 4u, gid.x, gid.y, select(-1.0, occ / max(weight, 1e-6), weight > 1e-6));
}

// the DL06 composition at full resolution: occlusion (rexao_apply's shade), indirect light, then the direct light added towards white
// Round 6, the picture's finish (luz_p[24] = bloom strength, least brightness that blooms, colour grading strength): applied with the light, so
// before the game draws its HUD. The bloom is an eighth of the picture each way: prm 13 = 0 collects the bright parts of the picture as the game
// drew it into plane 9, 1 filters it across into 11, 2 down back into 9 (both free once luz_rt2_blur is done).
@compute @workgroup_size(8, 8)
fn luz_rt2_bloom(@builtin(global_invocation_id) gid: vec3<u32>) {
    let size = vec2<u32>((prm(9u) + 3u) / 4u, (prm(10u) + 3u) / 4u);
    if (gid.x >= size.x || gid.y >= size.y) {
        return;
    }
    var sum = vec3<f32>(0.0);
    if (prm(13u) == 0u) {
        for (var j = 0u; j < 16u; j = j + 1u) {
            let h = min(gid.xy * 4u + vec2<u32>(j & 3u, j >> 2u), vec2<u32>(prm(9u), prm(10u)) - 1u) * 2u;
            let c = read_sample(prm(2u), prm(0u), prm(1u), prm(5u) + h.x / SCALE, prm(6u) + h.y / SCALE, (h.y % SCALE) * SCALE + h.x % SCALE);
            let rgb = unpack4x8unorm(c).rgb;
            sum = sum + rgb * smoothstep(luz_p[24].y, 1.0, max(rgb.r, max(rgb.g, rgb.b)));
        }
        gi_store(9u, gid.x, gid.y, sum / 16.0);
        return;
    }
    let down = prm(13u) == 2u;
    let sigma = select(6.0, 6.0 / f32(prm(15u)), down);  // a field picture has half the rows
    var weight = 0.0;
    for (var o = -14; o <= 14; o = o + 1) {
        let q = clamp(vec2<i32>(gid.xy) + select(vec2<i32>(o, 0), vec2<i32>(0, o), down), vec2<i32>(0), vec2<i32>(size) - 1);
        let w = exp(-0.5 * f32(o * o) / (sigma * sigma));
        sum = sum + gi_read(select(9u, 11u, down), u32(q.x), u32(q.y)) * w;
        weight = weight + w;
    }
    gi_store(select(11u, 9u, down), gid.x, gid.y, sum / weight);
}
fn luz_finish(gid: vec3<u32>, colour: vec3<f32>) -> vec3<f32> {  // 0..255 in and out
    var c = clamp(colour / 255.0, vec3<f32>(0.0), vec3<f32>(1.0));
    if (luz_p[24].x > 0.0) {
        let last = vec2<f32>(f32((prm(9u) + 3u) / 4u - 1u), f32((prm(10u) + 3u) / 4u - 1u));
        let p = clamp((vec2<f32>(gid.xy) + 0.5) / 8.0 - 0.5, vec2<f32>(0.0), last);
        let a = vec2<u32>(p);
        let b = min(a + 1u, vec2<u32>(last));
        let f = fract(p);
        let glow = mix(mix(gi_read(9u, a.x, a.y), gi_read(9u, b.x, a.y), f.x), mix(gi_read(9u, a.x, b.y), gi_read(9u, b.x, b.y), f.x), f.y);
        // most of it where the picture is dark: a flame that is bright already keeps its shape
        let amount = glow * luz_p[24].x / (1.0 + glow * luz_p[24].x);
        c = c + (1.0 - c) * amount * (1.0 - max(c.r, max(c.g, c.b)));
    }
    if (luz_p[24].z > 0.0) {
        // contrast around a dark grey (0.25, the game's own middle) that keeps black and white where they are, a little more colour, cool shadows and warm lights
        let l = clamp(dot(c, vec3<f32>(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
        let up = pow(l, 1.15);
        let l2 = up / max(up + 0.848 * pow(1.0 - l, 1.15), 1e-5);
        var g = mix(vec3<f32>(l2), c * (l2 / max(l, 1e-3)), 1.08);
        g = g * mix(vec3<f32>(0.96, 1.0, 1.05), vec3<f32>(1.04, 1.0, 0.95), smoothstep(0.05, 0.6, l));
        c = clamp(mix(c, g, luz_p[24].z), vec3<f32>(0.0), vec3<f32>(1.0));
    }
    return c * 255.0;
}

fn luz_rt2_apply(gid: vec3<u32>, x: u32, y: u32, k: u32, psm: u32, d: f32) {
    let finish = luz_p[24].x > 0.0 || luz_p[24].z > 0.0;
    if (finish && (read_sample(psm, prm(0u), prm(1u), x, y, k) & 0xFFFFFFu) == 0u) {  // a black row is a cut scene's bar: it takes no bloom
        var row = 0u;
        for (var j = 1u; j < 8u; j = j + 1u) {
            row = row | read_sample(psm, prm(0u), prm(1u), prm(5u) + prm(7u) * j / 8u, y, k);
        }
        if ((row & 0xFFFFFFu) == 0u) {
            return;
        }
    }
    if (d <= 0.0) {  // the sky: no light, only the finish
        if (finish) {
            let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
            let rgb = vec3<u32>(luz_finish(gid, vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu))) + 0.5);
            write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | rgb.x | (rgb.y << 8u) | (rgb.z << 16u));
        }
        return;
    }
    let sw = prm(7u) * SCALE;
    let sh = prm(8u) * SCALE;
    let hx = rexao_half_coord(gid.x, sw);
    let hy = rexao_half_coord(gid.y, sh);
    let x0 = u32(hx);
    let y0 = u32(hy);
    let x1 = min(x0 + 1u, prm(9u) - 1u);
    let y1 = min(y0 + 1u, prm(10u) - 1u);
    let ax = clamp(hx - f32(x0), 0.0, 1.0);
    let ay = clamp(hy - f32(y0), 0.0, 1.0);
    var total = 0.0;
    var weight = 0.0;
    var direct = vec3<f32>(0.0);
    var shade = 0.0;
    var bounce = vec3<f32>(0.0);
    let limit = max(min(0.02 * d, 0.5 * luz_p[20].z) + 2.0 * rexao_depth_step(d), 1e-6);
    var direct_weight = 0.0;
    let nx = select(x0, x1, ax > 0.5);
    let ny = select(y0, y1, ay > 0.5);
    let dn = rexao_get(0u, nx, ny);
    var slope = vec2<f32>(0.0);
    if (dn > 0.0) {
        slope = vec2<f32>(luz_islope(nx, ny, false, dn), luz_islope(nx, ny, true, dn));
    }
    for (var j = 0u; j < 4u; j = j + 1u) {
        let qx = select(x0, x1, (j & 1u) != 0u);
        let qy = select(y0, y1, (j & 2u) != 0u);
        let bw = select(1.0 - ax, ax, (j & 1u) != 0u) * select(1.0 - ay, ay, (j & 2u) != 0u);
        let dq = rexao_get(0u, qx, qy);
        if (dq <= 0.0) {
            continue;
        }
        let shut = rexao_get(12u, qx, qy);
        let w = select(0.0, bw * max(0.0, 1.0 - abs(dq - d) / limit), shut >= 0.0);
        total = total + (1.0 - shut) * w;
        let known = select(1.0, 0.0, (bitcast<u32>(rexao_get(8u, qx, qy)) & 0x20000000u) != 0u);
        let want = 1.0 / max(1.0 / d + (f32(qx) - hx) * slope.x + (f32(qy) - hy) * slope.y, 1e-5);
        let wd = bw * known * max(0.0, 1.0 - abs(dq - want) / limit);
        direct = direct + gi_read(8u, qx, qy) * wd;
        shade = shade + rexao_get(15u, qx, qy) * wd;
        direct_weight = direct_weight + wd;
        bounce = bounce + gi_read(10u, qx, qy) * w;
        weight = weight + w;
    }
    let intensity = luz_p[20].y;
    let fade = 1.0 - smoothstep(rexao_f(21u), rexao_f(22u), d);
    let ao = 1.0 - (total / max(weight, 0.5)) * intensity * fade;
    direct = direct * (fade / max(direct_weight, 0.05));
    shade = shade * (fade / max(direct_weight, 0.05));
    bounce = bounce * (fade / max(weight, 0.5));
    let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
    let rgb = vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu));
    let luma = dot(rgb, vec3<f32>(0.2126, 0.7152, 0.0722));
    let dark = smoothstep(4.0, 20.0, luma) * (1.0 - smoothstep(35.0, 90.0, luma));
    let occ = 1.0 - ao;
    let contact = 1.0 - smoothstep(0.05, 0.30, occ);
    var shaded = rgb * (1.0 - occ * (1.0 + 0.45 * dark * contact));
    shaded = shaded * (1.0 - shade);
    // round 8: a surface gives back light in proportion to its own colour, so what is dark in the picture stays dark. (Until then the light pulled every
    // pixel towards white, the dark ones most: a veil over the picture.)
    var gain = LUZ_LAMP_GAIN * direct;
    if (luz_p[22].x > 0.5) {
        gain = gain + LUZ_BOUNCE_GAIN * intensity * bounce / (vec3<f32>(1.0) + 4.0 * bounce);
    }
    let added = rgb * gain;
    shaded = shaded + (vec3<f32>(255.0) - shaded) * (added / (added + vec3<f32>(255.0)));  // (never past white)
    if (finish) {
        shaded = luz_finish(gid, shaded);
    }
    let out_rgb = vec3<u32>(clamp(shaded, vec3<f32>(0.0), vec3<f32>(255.0)) + 0.5);
    let o = (c & 0xFF000000u) | out_rgb.x | (out_rgb.y << 8u) | (out_rgb.z << 16u);
    if (o != c) {
        write_sample(psm, prm(0u), prm(1u), x, y, k, o);
    }
}

// The factor on the scene colour: the sun's shadow as the ratio of (ambient + sun * lit * n.l) to (ambient + sun * n.l), which is 1 wherever nothing
// shadows the pixel (the game already lit its scene), plus the point lights added on top. Alpha stays.
fn luz_apply(gid: vec3<u32>, x: u32, y: u32, k: u32, psm: u32, d: f32) {
    if (luz_p[5].w > 0.5) {
        luz_rt2_apply(gid, x, y, k, psm, d);
        return;
    }
    if (d <= 0.0) {
        return;
    }
    let s = f32(SCALE);
    let px = f32(prm(5u)) + (f32(gid.x) + 0.5) / s - 0.5 + rexao_f(52u);
    let py = f32(prm(6u)) + (f32(gid.y) + 0.5) / s - 0.5 + rexao_f(53u);
    let view = vec3<f32>((px - 2048.0) / rexao_f(20u) * d, (py - 2048.0) / rexao_f(62u) * d, d);
    let w = vec3<f32>(rexao_f(49u), rexao_f(50u), rexao_f(51u)) + luz_to_world(view);
    // the surface normal from the half-resolution depth plane, as rexao_main has it (view space, facing the camera), turned to the world
    let hx = min(gid.x / 2u, prm(9u) - 1u);
    let hy = min(gid.y / 2u, prm(10u) - 1u);
    let dc = rexao_get(0u, hx, hy);
    var n = vec3<f32>(0.0);
    if (dc > 0.0) {
        let nv = rexao_cell_normal(hx, hy, prm(9u), prm(10u), dc, rexao_pos(f32(hx), f32(hy), dc));
        if (dot(nv, nv) > 0.0) {
            n = luz_to_world(nv);
        }
    }
    let has_n = dot(n, n) > 0.0;
    var shade = 1.0;
    if (luz_p[3].w > 0.5) {
        let ndl = select(1.0, max(dot(n, -luz_p[2].xyz), 0.0), has_n);
        // the map ends at luz_p[5].x view units (luz.hpp kShadowFar): fade the shadow out before it
        var lit = 1.0;
        if (luz_p[5].y > 0.5) {
            if (ndl > 0.0) {  // facing away from the sun the factor is 1 whatever the ray finds
                lit = luz_rt_shadow(w + n * luz_p[5].z);
            }
        } else {
            lit = mix(luz_shadow(w, ndl), 1.0, smoothstep(0.8 * luz_p[5].x, luz_p[5].x, d));
        }
        let base = luz_p[4].x + luz_p[4].y * ndl;
        shade = (luz_p[4].x + luz_p[4].y * lit * ndl) / base;
    }
    var add = vec3<f32>(0.0);
    for (var i = 0u; i < u32(luz_p[4].w); i = i + 1u) {
        let lv = luz_p[6u + 2u * i].xyz - w;
        let dist = length(lv);
        let radius = luz_p[6u + 2u * i].w;
        if (dist < radius && dist > 1e-3) {
            let t = 1.0 - dist / radius;
            let ndl = select(0.5, max(dot(n, lv / dist), 0.0), has_n);
            add = add + luz_p[7u + 2u * i].xyz * (t * t * ndl * luz_p[4].z);
        }
    }
    let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
    let rgb = vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu));
    let out_rgb = vec3<u32>(clamp(rgb * (vec3<f32>(shade) + add) + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));
    let o = (c & 0xFF000000u) | out_rgb.x | (out_rgb.y << 8u) | (out_rgb.z << 16u);
    if (o != c) {
        write_sample(psm, prm(0u), prm(1u), x, y, k, o);
    }
}
//LUZ-B-END

@compute @workgroup_size(8, 8)
fn rexao_apply(@builtin(global_invocation_id) gid: vec3<u32>) {
    let sw = prm(7u) * SCALE;
    let sh = prm(8u) * SCALE;
    if (gid.x >= sw || gid.y >= sh) {
        return;
    }
    let x = prm(5u) + gid.x / SCALE;
    let y = prm(6u) + gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let psm = prm(2u);
    let d = rexao_depth_at(gid.x, gid.y);
    let debug = prm(12u);

    if (debug == 1u) {
        // depth view: near white, far dark (logarithmic, 1 to 4096 view units); nothing drawn = dark blue
        var rgb = vec3<f32>(0.05, 0.05, 0.35);
        if (d > 0.0) {
            let g = 1.0 - clamp(log2(max(d, 1.0)) / 12.0, 0.0, 1.0);
            rgb = vec3<f32>(g);
        }
        let o = vec3<u32>(clamp(rgb * 255.0 + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));
        let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
        write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | o.x | (o.y << 8u) | (o.z << 16u));
        return;
    }
    if (debug == 5u) {
        // 05 raw Z dump: each internal sample's 24-bit Z into the planes buffer (row-major, full resolution); the picture is untouched
        let i = gid.y * sw + gid.x;
        if (i < arrayLength(&rexao_buf)) {
            rexao_buf[i] = f32(rexao_z_at(gid.x, gid.y));  // exact: 24 bits fit the mantissa (no denormal bitcast)
        }
        return;
    }
    if (debug == 3u) {
        // 05 raw Z: the chip's 24-bit value in R (low), G, B (high); lossless in a 32-bit frame buffer
        let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
        write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | (rexao_z_at(gid.x, gid.y) & 0xFFFFFFu));
        return;
    }
    if (debug == 4u) {
        // 05 normal view: nearest half-resolution cell; sky and rejected cells grey
        var packed = 0x808080u;
        if (d > 0.0) {
            let hx = min(gid.x / 2u, prm(9u) - 1u);
            let hy = min(gid.y / 2u, prm(10u) - 1u);
            let v = rexao_get(1u, hx, hy);
            let u = bitcast<u32>(v);
            if (u != bitcast<u32>(1.0)) {
                packed = u & 0xFFFFFFu;
            }
        }
        let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
        write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | packed);
        return;
    }

    if (debug == 7u) {
        // LUZ-01 shadow map view: the 256 x 256 reduced map (luz.wgsl luz_view, written into the planes buffer) in the bottom left corner (the HUD covers the top left), a third
        // of the picture high; near the light white, far dark, no caster dark blue. The rest of the picture is untouched.
        let side = sh / 3u;
        if (gid.x < side && gid.y + side >= sh) {
            let v = rexao_buf[((gid.y + side - sh) * 256u / side) * 256u + gid.x * 256u / side];
            let rgb = select(vec3<f32>(0.05, 0.05, 0.35), vec3<f32>(v), v >= 0.0);
            let o = vec3<u32>(clamp(rgb * 255.0 + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));
            let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
            write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | o.x | (o.y << 8u) | (o.z << 16u));
        }
        return;
    }
    if (debug == 6u) {
        // LUZ-01 world view: each sample with a depth is painted by its world position (R x, G y, B z, each fract(p / period)); no depth: black.
        // view = ((px - 2048) / fx, (py - 2048) / fy, 1) d with px, py the primitive coordinates of the sample (framebuffer position + XYOFFSET,
        // pixel centres on the integers), world = eye + R^T view (R by columns at prm 40..48, eye at 49..51; luz.hpp).
        var packed = 0u;
        if (d > 0.0) {
            let s = f32(SCALE);
            let px = f32(prm(5u)) + (f32(gid.x) + 0.5) / s - 0.5 + rexao_f(52u);
            let py = f32(prm(6u)) + (f32(gid.y) + 0.5) / s - 0.5 + rexao_f(53u);
            let v = vec3<f32>((px - 2048.0) / rexao_f(20u) * d, (py - 2048.0) / rexao_f(62u) * d, d);
            let w = vec3<f32>(
                rexao_f(49u) + rexao_f(40u) * v.x + rexao_f(41u) * v.y + rexao_f(42u) * v.z,
                rexao_f(50u) + rexao_f(43u) * v.x + rexao_f(44u) * v.y + rexao_f(45u) * v.z,
                rexao_f(51u) + rexao_f(46u) * v.x + rexao_f(47u) * v.y + rexao_f(48u) * v.z);
            let q = w / rexao_f(54u);
            let o = vec3<u32>(clamp(fract(q) * 255.0 + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));
            packed = o.x | (o.y << 8u) | (o.z << 16u);
        }
        let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
        write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | packed);
        return;
    }

    if (debug == 8u) {
        luz_apply(gid, x, y, k, psm, d);  //LUZ-C
        return;
    }

    var ao = 1.0;
    // 10: with ReX Temporal the AO to read is in the plane of prm 55 (2); 0 keeps plane 1, as before
    let ao_plane = select(1u, prm(55u), prm(55u) != 0u);
    if (d > 0.0 && prm(34u) == 1u) {
        // 08 upsample mode 1: the same four cells and weights, normalised by the weight that matched (no fade towards unoccluded
        // where a silhouette leaves few matching cells, which flickers as the edge moves); with no match at all, the cell nearest
        // in depth if it is within reach, else unoccluded.
        let hx = rexao_half_coord(gid.x, sw);
        let hy = rexao_half_coord(gid.y, sh);
        let x0 = u32(hx);
        let y0 = u32(hy);
        let x1 = min(x0 + 1u, prm(9u) - 1u);
        let y1 = min(y0 + 1u, prm(10u) - 1u);
        let ax = clamp(hx - f32(x0), 0.0, 1.0);
        let ay = clamp(hy - f32(y0), 0.0, 1.0);
        var total = 0.0;
        var weight = 0.0;
        var nearest = 1e30;
        var nearest_occ = 0.0;
        let limit = max(min(0.02 * d, 0.5 * rexao_f(17u)) + 2.0 * rexao_depth_step(d), 1e-6);
        for (var j = 0u; j < 4u; j = j + 1u) {
            let qx = select(x0, x1, (j & 1u) != 0u);
            let qy = select(y0, y1, (j & 2u) != 0u);
            let bw = max(select(1.0 - ax, ax, (j & 1u) != 0u) * select(1.0 - ay, ay, (j & 2u) != 0u), 1e-3);
            let dq = rexao_get(0u, qx, qy);
            if (dq <= 0.0) {
                continue;
            }
            let gap = abs(dq - d);
            let occ = 1.0 - rexao_get(ao_plane, qx, qy);
            if (gap < nearest) {
                nearest = gap;
                nearest_occ = occ;
            }
            let w = bw * max(0.0, 1.0 - gap / limit);
            total = total + occ * w;
            weight = weight + w;
        }
        var occ = 0.0;
        if (weight > 1e-4) {
            occ = total / weight;
        } else if (nearest <= 2.0 * limit) {
            occ = nearest_occ;
        }
        let fade = 1.0 - smoothstep(rexao_f(21u), rexao_f(22u), d);
        ao = 1.0 - occ * rexao_f(18u) * fade;
    } else if (d > 0.0) {
        // Upsample around the centre of each depth cell, guided by the full-resolution surface.
        let hx = rexao_half_coord(gid.x, sw);
        let hy = rexao_half_coord(gid.y, sh);
        let x0 = u32(hx);
        let y0 = u32(hy);
        let x1 = min(x0 + 1u, prm(9u) - 1u);
        let y1 = min(y0 + 1u, prm(10u) - 1u);
        let ax = clamp(hx - f32(x0), 0.0, 1.0);
        let ay = clamp(hy - f32(y0), 0.0, 1.0);
        var total = 0.0;
        var weight = 0.0;
        let limit = max(min(0.02 * d, 0.5 * rexao_f(17u)) + 2.0 * rexao_depth_step(d), 1e-6);
        for (var j = 0u; j < 4u; j = j + 1u) {
            let qx = select(x0, x1, (j & 1u) != 0u);
            let qy = select(y0, y1, (j & 2u) != 0u);
            let bw = select(1.0 - ax, ax, (j & 1u) != 0u) * select(1.0 - ay, ay, (j & 2u) != 0u);
            let dq = rexao_get(0u, qx, qy);
            if (dq <= 0.0) {
                continue;
            }
            let w = bw * max(0.0, 1.0 - abs(dq - d) / limit);
            total = total + (1.0 - rexao_get(ao_plane, qx, qy)) * w;
            weight = weight + w;
        }
        // Fade to unoccluded if the matching half-resolution footprint is too small to trust.
        let fade = 1.0 - smoothstep(rexao_f(21u), rexao_f(22u), d);
        ao = 1.0 - (total / max(weight, 0.5)) * rexao_f(18u) * fade;
    }

    if (debug == 2u) {
        let g = u32(clamp(ao * 255.0 + 0.5, 0.0, 255.0));
        let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
        write_sample(psm, prm(0u), prm(1u), x, y, k, (c & 0xFF000000u) | g | (g << 8u) | (g << 16u));
        return;
    }
    if (ao >= 1.0) {
        return;  // unchanged: no write
    }
    let c = read_sample(psm, prm(0u), prm(1u), x, y, k);
    let rgb = vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu));
    let luma = dot(rgb, vec3<f32>(0.2126, 0.7152, 0.0722));
    let dark = smoothstep(4.0, 20.0, luma) * (1.0 - smoothstep(35.0, 90.0, luma));
    let occ = 1.0 - ao;
    let contact = 1.0 - smoothstep(0.05, 0.30, occ);
    let shade = 1.0 - occ * (1.0 + 0.45 * dark * contact);
    let out_rgb = vec3<u32>(rgb * shade + 0.5);
    let o = (c & 0xFF000000u) | out_rgb.x | (out_rgb.y << 8u) | (out_rgb.z << 16u);
    if (o == c) {
        return;
    }
    write_sample(psm, prm(0u), prm(1u), x, y, k, o);
}
