const SHARPNESS: f32 = 0.14;
// Smooth edges: how slanted an edge must be (smaller direction part / larger one) and how far along it the blend may reach.
const EDGE_SLANT: f32 = 0.04;
const EDGE_REACH: f32 = 6.0;

struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    history: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
    phase: i32,
    align_source: u32,
    older: u32,
    motion_history: u32,
    oldest: u32,
    dual_history: u32,
    uv_y: f32,
    padding: u32,
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, (1.0 - p.y - 0.5) * blit.uv_y + 0.5);
    return o;
}

fn texel(base: u32, x: i32, y: i32) -> vec4<f32> {
    let cx = u32(clamp(x, 0, i32(blit.width) - 1));
    let cy = u32(clamp(y, 0, i32(blit.height) - 1));
    return unpack4x8unorm(pixels[base + cy * blit.width + cx]);
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
fn sample(base: u32, uv: vec2<f32>) -> vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let t = uv * size;
    var p: vec2<f32>;
    if ((blit.options & 6u) != 0u) {
        p = t - 0.5;
    } else {
        let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
        let d = fract(t) - 0.5;
        let region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    }
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(texel(base, x, y), texel(base, x + 1, y), f.x);
    let bottom = mix(texel(base, x, y + 1), texel(base, x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

fn fields_aligned() -> bool {
    return (blit.options & 16u) != 0u && blit.align_source != 0u;
}

fn uses_history() -> bool {
    if (blit.history == 0u || (blit.options & 8u) != 0u) { return false; }
    return !fields_aligned() || blit.phase != 0;
}

fn motion_fields() -> bool {
    return (blit.options & 32u) != 0u && blit.motion_history != 0u;
}

fn dual_motion_fields() -> bool {
    return (blit.options & 128u) != 0u && blit.dual_history != 0u;
}

// Compare equal parities to avoid treating fixed differences between field phases as motion.
// In 8-bit colour codes, keep the original average through 6 and fade its history weight to zero at 24.
fn motion_difference(a: vec3<f32>, b: vec3<f32>) -> f32 {
    let difference = abs(a - b);
    return max(difference.r, max(difference.g, difference.b));
}

fn motion_blend(current: vec3<f32>, previous: vec3<f32>, motion: f32) -> vec3<f32> {
    let weight = 0.5 * (1.0 - smoothstep(6.0 / 255.0, 24.0 / 255.0, motion));
    if (weight == 0.5) { return (current + previous) * 0.5; }
    return mix(current, previous, weight);
}

fn scene(uv: vec2<f32>) -> vec3<f32> {
    if (!uses_history()) { return sample(blit.current, uv).rgb; }
    if (fields_aligned()) {
        let offset = vec2<f32>(0.0, f32(blit.phase) * 0.5 / f32(blit.height));
        let current = sample(blit.current, uv + offset).rgb;
        let previous = sample(blit.previous, uv - offset).rgb;
        if (motion_fields()) {
            var motion = motion_difference(current, sample(blit.older, uv + offset).rgb);
            if (dual_motion_fields()) {
                motion = max(motion, motion_difference(previous, sample(blit.oldest, uv - offset).rgb));
            }
            return motion_blend(current, previous, motion);
        }
        return (current + previous) * 0.5;
    }
    return (sample(blit.current, uv).rgb + sample(blit.previous, uv).rgb) * 0.5;
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
fn catmull_rom(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
fn linear_weights(u: f32) -> vec4<f32> {
    let b = floor(u);
    let t = u - b;
    if (b < 0.0) { return vec4<f32>(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4<f32>(0.0, 1.0 - t, t, 0.0); }
    return vec4<f32>(0.0, 0.0, 1.0 - t, t);
}

fn row4(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, d: vec3<f32>, w: vec4<f32>) -> vec3<f32> {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
fn sharp_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let t00 = scene_texel(x + -1, y + -1);
    let t01 = scene_texel(x + 0, y + -1);
    let t02 = scene_texel(x + 1, y + -1);
    let t03 = scene_texel(x + 2, y + -1);
    let t10 = scene_texel(x + -1, y + 0);
    let t11 = scene_texel(x + 0, y + 0);
    let t12 = scene_texel(x + 1, y + 0);
    let t13 = scene_texel(x + 2, y + 0);
    let t20 = scene_texel(x + -1, y + 1);
    let t21 = scene_texel(x + 0, y + 1);
    let t22 = scene_texel(x + 1, y + 1);
    let t23 = scene_texel(x + 2, y + 1);
    let t30 = scene_texel(x + -1, y + 2);
    let t31 = scene_texel(x + 0, y + 2);
    let t32 = scene_texel(x + 1, y + 2);
    let t33 = scene_texel(x + 2, y + 2);
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    let d = clamp(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)), vec2<f32>(0.0), vec2<f32>(0.99));
    let cx = catmull_rom(f.x);
    let cy = catmull_rom(f.y);
    let lx = linear_weights(f.x);
    let ly = linear_weights(f.y);
    let wxm = linear_weights(f.x - d.x);
    let wxp = linear_weights(f.x + d.x);
    let wyn = linear_weights(f.y - d.y);
    let wys = linear_weights(f.y + d.y);
    let c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    let n = row4(t00, t01, t02, t03, lx) * wyn.x + row4(t10, t11, t12, t13, lx) * wyn.y + row4(t20, t21, t22, t23, lx) * wyn.z + row4(t30, t31, t32, t33, lx) * wyn.w;
    let s = row4(t00, t01, t02, t03, lx) * wys.x + row4(t10, t11, t12, t13, lx) * wys.y + row4(t20, t21, t22, t23, lx) * wys.z + row4(t30, t31, t32, t33, lx) * wys.w;
    let w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    let e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    let mn = min(min(min(n, s), min(w, e)), c);
    let mx = max(max(max(n, s), max(w, e)), c);
    let amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let k = -amp * SHARPNESS;
    return (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

// Each field moves by half the phase towards a common centre. Odd internal scales
// require interpolation at half a texel. Clamp at the texture boundaries.
fn phase_texel(base: u32, x: i32, y: i32, phase: i32) -> vec3<f32> {
    let row = y + (phase >> 1u);
    let c = texel(base, x, row).rgb;
    if ((phase & 1) == 0) { return c; }
    return (c + texel(base, x, row + 1).rgb) * 0.5;
}

fn scene_texel(x: i32, y: i32) -> vec3<f32> {
    if (!uses_history()) { return texel(blit.current, x, y).rgb; }
    if (fields_aligned()) {
        let current = phase_texel(blit.current, x, y, blit.phase);
        if (motion_fields()) {
            var motion = motion_difference(current, phase_texel(blit.older, x, y, blit.phase));
            // from 24 codes up motion_blend gives the history no weight: the result is `current`, so the other two fields are not read
            if (motion >= 24.0 / 255.0) { return current; }
            let previous = phase_texel(blit.previous, x, y, -blit.phase);
            if (dual_motion_fields()) {
                motion = max(motion, motion_difference(previous, phase_texel(blit.oldest, x, y, -blit.phase)));
            }
            return motion_blend(current, previous, motion);
        }
        return (current + phase_texel(blit.previous, x, y, -blit.phase)) * 0.5;
    }
    return (texel(blit.current, x, y).rgb + texel(blit.previous, x, y).rgb) * 0.5;
}

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let c = vec2<i32>(floor(uv * vec2<f32>(f32(blit.width), f32(blit.height))));
    let nw = luma(scene_texel(c.x - 1, c.y - 1));
    let ne = luma(scene_texel(c.x + 1, c.y - 1));
    let sw = luma(scene_texel(c.x - 1, c.y + 1));
    let se = luma(scene_texel(c.x + 1, c.y + 1));
    let m = luma(scene_texel(c.x, c.y));
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    let ax = abs(direction.x);
    let ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2<f32>(-EDGE_REACH), vec2<f32>(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    let plain = scene(uv);
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return center + (select(b, a, lb < low || lb > high) - plain);
}

// A picture bigger than the window (an upscaled one in a smaller window): the looks above enlarge, and reading a few source pixels
// per screen pixel skips the rest, which put jagged steps along thin edges such as text. Here every screen pixel is the average of
// the source area it covers (2 to 6 smooth reads each way), the clean reduction that upscaling is for; it needs no edge smoothing.
// The n x n smooth reads overlap, and a smooth read gives each source pixel the tent weight max(0, 1 - distance) on each axis, so
// each source pixel is read once here with its weights summed per axis (same sum; 9-16 reads at 4x instead of 36).
fn tent_sum(first: f32, step: f32, n: i32, pixel: f32) -> f32 {
    var w = 0.0;
    for (var i = 0; i < n; i = i + 1) { w = w + max(0.0, 1.0 - abs(first + f32(i) * step - pixel)); }
    return w;
}

fn reduced_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    let n = vec2<i32>(clamp(ceil(footprint) + 1.0, vec2<f32>(2.0), vec2<f32>(6.0)));
    let step = footprint / vec2<f32>(n);
    let first = uv * size - 0.5 + (0.5 / vec2<f32>(n) - 0.5) * footprint;
    let lo = vec2<i32>(floor(first));
    let hi = vec2<i32>(floor(first + step * vec2<f32>(n - 1))) + 1;
    var sum = vec3<f32>(0.0);
    for (var y = lo.y; y <= hi.y; y = y + 1) {
        let wy = tent_sum(first.y, step.y, n.y, f32(y));
        if (wy == 0.0) { continue; }
        for (var x = lo.x; x <= hi.x; x = x + 1) {
            let wx = tent_sum(first.x, step.x, n.x, f32(x));
            if (wx != 0.0) { sum = sum + scene_texel(x, y) * (wx * wy); }
        }
    }
    return sum / f32(n.x * n.y);
}

// Integrate the overlap between the destination pixel footprint and each source texel.
// Nonnegative weights preserve constants and stay within the input colour range.
fn area_scene(uv: vec2<f32>, size: vec2<f32>, footprint: vec2<f32>) -> vec3<f32> {
    let centre = uv * size;
    let begin = max(centre - 0.5 * footprint, vec2<f32>(0.0));
    let end = min(centre + 0.5 * footprint, size);
    let first_texel = vec2<i32>(floor(begin));
    let past_last_texel = vec2<i32>(ceil(end));
    var sum = vec3<f32>(0.0);
    for (var y = first_texel.y; y < past_last_texel.y; y += 1) {
        let wy = min(end.y, f32(y + 1)) - max(begin.y, f32(y));
        for (var x = first_texel.x; x < past_last_texel.x; x += 1) {
            let wx = min(end.x, f32(x + 1)) - max(begin.x, f32(x));
            sum += scene_texel(x, y) * (wx * wy);
        }
    }
    let extent = end - begin;
    return sum / (extent.x * extent.y);
}

fn compose(uv: vec2<f32>, legacy_edges: bool) -> vec4<f32> {
    var c: vec3<f32>;
    if (blit.width > blit.out_width + blit.out_width / 16u || blit.height > blit.out_height + blit.out_height / 16u) {
        if ((blit.options & 64u) != 0u) {
            let size = vec2<f32>(f32(blit.width), f32(blit.height));
            let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
            if (all(footprint >= vec2<f32>(1.0)) && all(footprint <= vec2<f32>(8.0))) {
                return vec4<f32>(clamp(area_scene(uv, size, footprint), vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
            }
        }
        return vec4<f32>(clamp(reduced_scene(uv), vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    if ((blit.options & 4u) != 0u) {
        c = sharp_scene(uv);
    } else {
        c = scene(uv);
    }
    if (legacy_edges && (blit.options & 1u) != 0u) { c = edge_aa(uv, c); }
    return vec4<f32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    return compose(in.uv, true);
}

@fragment
fn fs_scene(in: VertexOut) -> @location(0) vec4<f32> {
    return compose(in.uv, false);
}
