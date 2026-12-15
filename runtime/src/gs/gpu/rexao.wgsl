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
    if (i >= arrayLength(&rexao_buf)) {
        return REXAO_SKY;
    }
    return rexao_buf[i];
}

fn rexao_put(plane: u32, hx: u32, hy: u32, v: f32) {
    let i = rexao_at(plane, hx, hy);
    if (i < arrayLength(&rexao_buf)) {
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
