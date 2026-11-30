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
//   rexao_blur    half resolution: separable bilateral filter, weights fall with depth difference (prm 13: 0 across, 1 down)
//   rexao_apply   full internal resolution: depth-aware upsample, multiply the colour (alpha kept), or the debug views
//
// Parameter record (prm): 0 fbp, 1 fbw, 2 fpsm, 3 zbp, 4 zpsm, 5 x0, 6 y0, 7 width, 8 height (pixels), 9 half width,
// 10 half height (samples), 11 sample count, 12 debug (0 none, 1 depth, 2 ao), 13 blur direction, 14 frame number,
// 15 rows per displayed line (2 for a field picture), floats (bitcast): 16 K, 17 radius (view units), 18 intensity (0..1),
// 19 bias (fraction of the radius), 20 focal length in pixels, 21 fade start, 22 fade end (view depth), 23 largest radius in
// half-resolution samples, 24 contrast (exponent on the occlusion).
// REX-LIGHTING-05 investigation switches (all zero = the 04 behaviour): 25 flags (bit 0 no near-tap weight, bit 1 no
// compression), 26 vertical focal length in displayed lines (float; 20 is then the horizontal one), 27 sine of the angle bias
// (float), 28 normal mode (0 the 04 plane test, 1 the 03 nearer side, 2 the side that best continues its own slope),
// 29 depth mode (0 the 04 coherent layer, 1 the nearest sample of the block, 2 as 0 plus full-resolution taps),
// debug 3 writes the raw 24-bit Z into RGB, debug 4 the reconstructed normal.
// REX-LIGHTING-05: 30 Z offset (float) added to the raw Z before K / z. With the game camera's projection (gpu.cpp) the view
// depth is d = K / (z + 926), fx and fy come from the camera; the fixed model of the 04 sends 0 here.

@group(1) @binding(0) var<storage, read_write> rexao_buf: array<f32>;

const REXAO_SKY: f32 = -1.0;

fn rexao_f(i: u32) -> f32 {
    return bitcast<f32>(prm(i));
}

fn rexao_n() -> u32 {
    return prm(9u) * prm(10u);
}

// the buffer holds three half-resolution planes: 0 depth, 1 occlusion, 2 filter scratch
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

@compute @workgroup_size(8, 8)
fn rexao_main(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
        return;
    }
    let d = rexao_get(0u, gid.x, gid.y);
    if (d <= 0.0) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    let fx = f32(gid.x);
    let fy = f32(gid.y);
    let p = rexao_pos(fx, fy, d);

    // The border has only one usable neighbour, and the last half cell can contain a single internal sample.
    let xl = max(gid.x, 1u) - 1u;
    let xr = min(gid.x + 1u, hw - 1u);
    let yu = max(gid.y, 1u) - 1u;
    let yd = min(gid.y + 1u, hh - 1u);
    let dl = select(0.0, max(rexao_get(0u, xl, gid.y), 0.0), xl != gid.x);
    let dr = select(0.0, max(rexao_get(0u, xr, gid.y), 0.0), xr != gid.x);
    let du = select(0.0, max(rexao_get(0u, gid.x, yu), 0.0), yu != gid.y);
    let dd = select(0.0, max(rexao_get(0u, gid.x, yd), 0.0), yd != gid.y);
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
        let dl2 = select(0.0, max(rexao_get(0u, x2l, gid.y), 0.0), x2l != xl);
        let dr2 = select(0.0, max(rexao_get(0u, x2r, gid.y), 0.0), x2r != xr);
        let du2 = select(0.0, max(rexao_get(0u, gid.x, y2u), 0.0), y2u != yu);
        let dd2 = select(0.0, max(rexao_get(0u, gid.x, y2d), 0.0), y2d != yd);
        tx = rexao_side_best(p, pl, pr, dl2, dr2);
        ty = rexao_side_best(p, pu, pd, du2, dd2);
    } else {
        tx = rexao_tangent(p, pl, pr, normal_limit, inv_depth, regular_x);
        ty = rexao_tangent(p, pu, pd, normal_limit, inv_depth, regular_y);
    }
    var n = cross(tx, ty);
    let nl = length(n);
    if (nl < 1e-12) {
        rexao_put(1u, gid.x, gid.y, 1.0);
        return;
    }
    n = n / nl;
    if (dot(n, p) > 0.0) {
        n = -n;  // facing the camera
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

@compute @workgroup_size(8, 8)
fn rexao_blur(@builtin(global_invocation_id) gid: vec3<u32>) {
    let hw = prm(9u);
    let hh = prm(10u);
    if (gid.x >= hw || gid.y >= hh) {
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
    if (d > 0.0) {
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
            total = total + (1.0 - rexao_get(1u, qx, qy)) * w;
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
