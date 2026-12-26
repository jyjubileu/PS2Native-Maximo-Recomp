struct Vertex {
    float4 position;
    float2 uv;
    int _end_pad_0;
    int _end_pad_1;
};

struct DiagonalEnd {
    int distance_;
    int _pad1_0;
    float2 edge;
};

static const float SMAA_THRESHOLD = 0.05;
static const int SMAA_SEARCH_STEPS = int(16);
static const int SMAA_DIAGONAL_STEPS = int(8);
static const float SMAA_CORNER_ROUNDING = 0.25;

Texture2D<float4> scene_color : register(t0);
Texture2D<float4> edges_tex : register(t1);
Texture2D<float4> area_tex : register(t2);
Texture2D<float4> search_tex : register(t3);
Texture2D<float4> weights_tex : register(t4);
RWTexture2D<unorm float4> result : register(u5);

float4 decode_srgb(float4 v)
{
    return float4(((v.xyz <= (0.04045).xxx) ? (v.xyz / (12.92).xxx) : pow(((v.xyz + (0.055).xxx) / (1.055).xxx), (2.4).xxx)), v.w);
}

int2 clamp_pixel(int2 p, uint2 size)
{
    return clamp(p, (int(0)).xx, asint(asuint(int2(size)) - asuint((int(1)).xx)));
}

int2 naga_f2i32(float2 value) {
    return int2(clamp(value, -2147483600.0, 2147483500.0));
}

uint2 NagaDimensions2D(Texture2D<float4> tex)
{
    uint4 ret;
    tex.GetDimensions(0, ret.x, ret.y, ret.z);
    return ret.xy;
}

float4 filtered_scene_color(float2 uv)
{
    uint2 size_1 = NagaDimensions2D(scene_color);
    float2 p_11 = ((uv * float2(size_1)) - (0.5).xx);
    int2 i_3 = naga_f2i32(floor(p_11));
    float2 f = frac(p_11);
    const int2 _e16 = clamp_pixel(asint(asuint(i_3) + asuint(int2(int(0), int(0)))), size_1);
    float4 _e18 = scene_color.Load(int3(_e16, int(0)));
    const int2 _e24 = clamp_pixel(asint(asuint(i_3) + asuint(int2(int(1), int(0)))), size_1);
    float4 _e26 = scene_color.Load(int3(_e24, int(0)));
    const int2 _e34 = clamp_pixel(asint(asuint(i_3) + asuint(int2(int(0), int(1)))), size_1);
    float4 _e36 = scene_color.Load(int3(_e34, int(0)));
    const int2 _e42 = clamp_pixel(asint(asuint(i_3) + asuint(int2(int(1), int(1)))), size_1);
    float4 _e44 = scene_color.Load(int3(_e42, int(0)));
    return lerp(lerp(_e18, _e26, f.x), lerp(_e36, _e44, f.x), f.y);
}

float4 filtered_edges_tex(float2 uv_1)
{
    uint2 size_2 = NagaDimensions2D(edges_tex);
    float2 p_12 = ((uv_1 * float2(size_2)) - (0.5).xx);
    int2 i_4 = naga_f2i32(floor(p_12));
    float2 f_1 = frac(p_12);
    const int2 _e16 = clamp_pixel(asint(asuint(i_4) + asuint(int2(int(0), int(0)))), size_2);
    float4 _e18 = edges_tex.Load(int3(_e16, int(0)));
    const int2 _e24 = clamp_pixel(asint(asuint(i_4) + asuint(int2(int(1), int(0)))), size_2);
    float4 _e26 = edges_tex.Load(int3(_e24, int(0)));
    const int2 _e34 = clamp_pixel(asint(asuint(i_4) + asuint(int2(int(0), int(1)))), size_2);
    float4 _e36 = edges_tex.Load(int3(_e34, int(0)));
    const int2 _e42 = clamp_pixel(asint(asuint(i_4) + asuint(int2(int(1), int(1)))), size_2);
    float4 _e44 = edges_tex.Load(int3(_e42, int(0)));
    return lerp(lerp(_e18, _e26, f_1.x), lerp(_e36, _e44, f_1.x), f_1.y);
}

float4 filtered_area_tex(float2 uv_2)
{
    uint2 size_3 = NagaDimensions2D(area_tex);
    float2 p_13 = ((uv_2 * float2(size_3)) - (0.5).xx);
    int2 i_5 = naga_f2i32(floor(p_13));
    float2 f_2 = frac(p_13);
    const int2 _e16 = clamp_pixel(asint(asuint(i_5) + asuint(int2(int(0), int(0)))), size_3);
    float4 _e18 = area_tex.Load(int3(_e16, int(0)));
    const int2 _e24 = clamp_pixel(asint(asuint(i_5) + asuint(int2(int(1), int(0)))), size_3);
    float4 _e26 = area_tex.Load(int3(_e24, int(0)));
    const int2 _e34 = clamp_pixel(asint(asuint(i_5) + asuint(int2(int(0), int(1)))), size_3);
    float4 _e36 = area_tex.Load(int3(_e34, int(0)));
    const int2 _e42 = clamp_pixel(asint(asuint(i_5) + asuint(int2(int(1), int(1)))), size_3);
    float4 _e44 = area_tex.Load(int3(_e42, int(0)));
    return lerp(lerp(_e18, _e26, f_2.x), lerp(_e36, _e44, f_2.x), f_2.y);
}

float4 filtered_search_tex(float2 uv_3)
{
    uint2 size_4 = NagaDimensions2D(search_tex);
    float2 p_14 = ((uv_3 * float2(size_4)) - (0.5).xx);
    int2 i_6 = naga_f2i32(floor(p_14));
    float2 f_3 = frac(p_14);
    const int2 _e16 = clamp_pixel(asint(asuint(i_6) + asuint(int2(int(0), int(0)))), size_4);
    float4 _e18 = search_tex.Load(int3(_e16, int(0)));
    const int2 _e24 = clamp_pixel(asint(asuint(i_6) + asuint(int2(int(1), int(0)))), size_4);
    float4 _e26 = search_tex.Load(int3(_e24, int(0)));
    const int2 _e34 = clamp_pixel(asint(asuint(i_6) + asuint(int2(int(0), int(1)))), size_4);
    float4 _e36 = search_tex.Load(int3(_e34, int(0)));
    const int2 _e42 = clamp_pixel(asint(asuint(i_6) + asuint(int2(int(1), int(1)))), size_4);
    float4 _e44 = search_tex.Load(int3(_e42, int(0)));
    return lerp(lerp(_e18, _e26, f_3.x), lerp(_e36, _e44, f_3.x), f_3.y);
}

float4 filtered_scene_linear(float2 uv_4)
{
    uint2 size_5 = NagaDimensions2D(scene_color);
    float2 p_15 = ((uv_4 * float2(size_5)) - (0.5).xx);
    int2 i_7 = naga_f2i32(floor(p_15));
    float2 f_4 = frac(p_15);
    const int2 _e16 = clamp_pixel(asint(asuint(i_7) + asuint(int2(int(0), int(0)))), size_5);
    float4 _e18 = scene_color.Load(int3(_e16, int(0)));
    const float4 _e19 = decode_srgb(_e18);
    const int2 _e25 = clamp_pixel(asint(asuint(i_7) + asuint(int2(int(1), int(0)))), size_5);
    float4 _e27 = scene_color.Load(int3(_e25, int(0)));
    const float4 _e28 = decode_srgb(_e27);
    const int2 _e36 = clamp_pixel(asint(asuint(i_7) + asuint(int2(int(0), int(1)))), size_5);
    float4 _e38 = scene_color.Load(int3(_e36, int(0)));
    const float4 _e39 = decode_srgb(_e38);
    const int2 _e45 = clamp_pixel(asint(asuint(i_7) + asuint(int2(int(1), int(1)))), size_5);
    float4 _e47 = scene_color.Load(int3(_e45, int(0)));
    const float4 _e48 = decode_srgb(_e47);
    return lerp(lerp(_e19, _e28, f_4.x), lerp(_e39, _e48, f_4.x), f_4.y);
}

float3 read_color(int2 p_1)
{
    const int2 _e4 = clamp_pixel(p_1, NagaDimensions2D(scene_color));
    float4 _e6 = scene_color.Load(int3(_e4, int(0)));
    return _e6.xyz;
}

float luma(float3 rgb)
{
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

typedef float ret_Constructarray8_float_[8];
ret_Constructarray8_float_ Constructarray8_float_(float arg0, float arg1, float arg2, float arg3, float arg4, float arg5, float arg6, float arg7) {
    float ret[8] = { arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7 };
    return ret;
}

float4 fxaa(Vertex in_)
{
    float2 distance_ = (0.0).xx;
    float2 ends = (0.0).xx;
    bool2 found = (false).xx;
    int i = int(0);
    bool local_4 = (bool)0;

    uint2 dimensions = NagaDimensions2D(scene_color);
    const int2 _e7 = clamp_pixel(naga_f2i32((in_.uv * float2(dimensions))), dimensions);
    const float3 _e8 = read_color(_e7);
    const float _e9 = luma(_e8);
    const float3 _e14 = read_color(asint(asuint(_e7) + asuint(int2(int(0), int(-1)))));
    const float _e15 = luma(_e14);
    const float3 _e20 = read_color(asint(asuint(_e7) + asuint(int2(int(0), int(1)))));
    const float _e21 = luma(_e20);
    const float3 _e26 = read_color(asint(asuint(_e7) + asuint(int2(int(-1), int(0)))));
    const float _e27 = luma(_e26);
    const float3 _e32 = read_color(asint(asuint(_e7) + asuint(int2(int(1), int(0)))));
    const float _e33 = luma(_e32);
    float high = max(_e9, max(max(_e15, _e21), max(_e27, _e33)));
    float range = (high - min(_e9, min(min(_e15, _e21), min(_e27, _e33))));
    if ((range < max(0.0625, (0.166 * high)))) {
        return float4(_e8, 1.0);
    }
    const float3 _e54 = read_color(asint(asuint(_e7) + asuint(int2(int(-1), int(-1)))));
    const float _e55 = luma(_e54);
    const float3 _e60 = read_color(asint(asuint(_e7) + asuint(int2(int(1), int(-1)))));
    const float _e61 = luma(_e60);
    const float3 _e66 = read_color(asint(asuint(_e7) + asuint(int2(int(-1), int(1)))));
    const float _e67 = luma(_e66);
    const float3 _e72 = read_color(asint(asuint(_e7) + asuint(int2(int(1), int(1)))));
    const float _e73 = luma(_e72);
    float horizontal_1 = ((abs(((_e55 + _e67) - (2.0 * _e27))) + (2.0 * abs(((_e15 + _e21) - (2.0 * _e9))))) + abs(((_e61 + _e73) - (2.0 * _e33))));
    float vertical_4 = ((abs(((_e55 + _e61) - (2.0 * _e15))) + (2.0 * abs(((_e27 + _e33) - (2.0 * _e9))))) + abs(((_e67 + _e73) - (2.0 * _e21))));
    float2 along = ((horizontal_1 >= vertical_4) ? float2(1.0, 0.0) : float2(0.0, 1.0));
    float2 normal = along.yx;
    float negative = ((horizontal_1 >= vertical_4) ? _e15 : _e27);
    float positive_2 = ((horizontal_1 >= vertical_4) ? _e21 : _e33);
    float gradient = max(abs((negative - _e9)), abs((positive_2 - _e9)));
    bool on_negative = (abs((negative - _e9)) >= abs((positive_2 - _e9)));
    float2 across = (on_negative ? -(normal) : normal);
    float edge_luma = ((_e9 + (on_negative ? negative : positive_2)) * 0.5);
    float2 pixel = ((1.0).xx / float2(dimensions));
    float2 uv_5 = ((float2(_e7) + (0.5).xx) * pixel);
    float2 center_ = (uv_5 + ((0.5 * across) * pixel));
    float increments[8] = Constructarray8_float_(1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0);
    uint2 loop_bound = uint2(4294967295u, 4294967295u);
    bool loop_init = true;
    while(true) {
        if (all(loop_bound == uint2(0u, 0u))) { break; }
        loop_bound -= uint2(loop_bound.y == 0u, 1u);
        if (!loop_init) {
            int _e222 = i;
            i = asint(asuint(_e222) + asuint(int(1)));
        }
        loop_init = false;
        int _e174 = i;
        if ((_e174 < int(8))) {
        } else {
            break;
        }
        {
            bool _e178 = found.x;
            if (!(_e178)) {
                float _e181 = distance_.x;
                int _e182 = i;
                distance_.x = (_e181 + increments[min(uint(_e182), 7u)]);
                float _e188 = distance_.x;
                const float4 _e191 = filtered_scene_color((center_ - ((along * pixel) * _e188)));
                const float _e193 = luma(_e191.xyz);
                ends.x = (_e193 - edge_luma);
            }
            bool _e196 = found.y;
            if (!(_e196)) {
                float _e199 = distance_.y;
                int _e200 = i;
                distance_.y = (_e199 + increments[min(uint(_e200), 7u)]);
                float _e206 = distance_.y;
                const float4 _e209 = filtered_scene_color((center_ + ((along * pixel) * _e206)));
                const float _e211 = luma(_e209.xyz);
                ends.y = (_e211 - edge_luma);
            }
            float2 _e213 = ends;
            found = (abs(_e213) >= ((gradient * 0.25)).xx);
            bool2 _e219 = found;
            if (all(_e219)) {
                break;
            }
        }
    }
    float _e225 = distance_.x;
    float _e227 = distance_.y;
    bool first = (_e225 <= _e227);
    float _e230 = ends.y;
    float _e232 = ends.x;
    float endpoint = (first ? _e232 : _e230);
    bool _e235 = found.y;
    bool _e237 = found.x;
    bool closer_found = (first ? _e237 : _e235);
    if (closer_found) {
        local_4 = ((endpoint < 0.0) != (_e9 < edge_luma));
    } else {
        local_4 = false;
    }
    bool across_edge = local_4;
    float _e248 = distance_.x;
    float _e250 = distance_.y;
    float _e253 = distance_.x;
    float _e255 = distance_.y;
    float edge_offset = (across_edge ? (0.5 - (min(_e248, _e250) / (_e253 + _e255))) : 0.0);
    float neighborhood = ((((((2.0 * (((_e15 + _e21) + _e27) + _e33)) + _e55) + _e61) + _e67) + _e73) / 12.0);
    float subpixel = smoothstep(0.0, 1.0, (abs((neighborhood - _e9)) / range));
    float offset = max(edge_offset, ((0.5 * subpixel) * subpixel));
    const float4 _e286 = filtered_scene_color((uv_5 + ((across * pixel) * offset)));
    return _e286;
}

float delta(float3 a, float3 b)
{
    float3 d = abs((a - b));
    return max(d.x, max(d.y, d.z));
}

float2 smaa_edges(Vertex in_1)
{
    int2 p_16 = naga_f2i32(in_1.position.xy);
    const float3 _e4 = read_color(p_16);
    const float3 _e9 = read_color(asint(asuint(p_16) + asuint(int2(int(-1), int(0)))));
    const float _e10 = delta(_e4, _e9);
    const float3 _e15 = read_color(asint(asuint(p_16) + asuint(int2(int(0), int(-1)))));
    const float _e16 = delta(_e4, _e15);
    float2 d_1 = float2(_e10, _e16);
    float2 mask = step((0.05).xx, d_1);
    if (all((mask == (0.0).xx))) {
        return (0.0).xx;
    }
    const float3 _e31 = read_color(asint(asuint(p_16) + asuint(int2(int(1), int(0)))));
    const float _e32 = delta(_e4, _e31);
    const float3 _e37 = read_color(asint(asuint(p_16) + asuint(int2(int(-2), int(0)))));
    const float _e38 = delta(_e4, _e37);
    float dx = max(_e32, _e38);
    const float3 _e44 = read_color(asint(asuint(p_16) + asuint(int2(int(0), int(1)))));
    const float _e45 = delta(_e4, _e44);
    const float3 _e50 = read_color(asint(asuint(p_16) + asuint(int2(int(0), int(-2)))));
    const float _e51 = delta(_e4, _e50);
    float dy = max(_e45, _e51);
    float contrast = max(max(d_1.x, d_1.y), max(dx, dy));
    return (mask * step((contrast).xx, (2.0 * d_1)));
}

float2 edge_at(int2 p_2)
{
    const int2 _e4 = clamp_pixel(p_2, NagaDimensions2D(edges_tex));
    float4 _e6 = edges_tex.Load(int3(_e4, int(0)));
    return _e6.xy;
}

float2 edge_sample(float2 p_3)
{
    const float4 _e5 = filtered_edges_tex((p_3 / float2(NagaDimensions2D(edges_tex))));
    return _e5.xy;
}

float search_length(float2 edge, bool positive)
{
    float2 bias = float2((positive ? 33.5 : 0.5), 32.5);
    float2 uv_6 = (((edge * float2(32.0, -32.0)) + bias) / float2(64.0, 16.0));
    const float4 _e16 = filtered_search_tex(uv_6);
    return _e16.x;
}

float2 area(float2 p_4)
{
    const float4 _e8 = filtered_area_tex(((p_4 + (0.5).xx) / float2(NagaDimensions2D(area_tex))));
    return _e8.xy;
}

float search_axis(float2 p_5, float2 axis, bool positive_1, bool vertical)
{
    float2 pos = (float2)0;
    float2 e = float2(0.0, 1.0);
    int i_1 = int(0);
    bool local_5 = (bool)0;
    bool local_6 = (bool)0;

    float direction = (positive_1 ? 1.0 : -1.0);
    pos = ((p_5 + ((positive_1 ? 1.25 : -0.25) * axis)) - (0.125 * axis.yx));
    uint2 loop_bound_1 = uint2(4294967295u, 4294967295u);
    bool loop_init_1 = true;
    while(true) {
        if (all(loop_bound_1 == uint2(0u, 0u))) { break; }
        loop_bound_1 -= uint2(loop_bound_1.y == 0u, 1u);
        if (!loop_init_1) {
            int _e52 = i_1;
            i_1 = asint(asuint(_e52) + asuint(int(1)));
        }
        loop_init_1 = false;
        int _e23 = i_1;
        if ((_e23 < SMAA_SEARCH_STEPS)) {
            float _e29 = e.y;
            local_5 = (_e29 > 0.8281);
        } else {
            local_5 = false;
        }
        bool _e33 = local_5;
        if (_e33) {
            float _e37 = e.x;
            local_6 = (_e37 == 0.0);
        } else {
            local_6 = false;
        }
        bool _e41 = local_6;
        if (_e41) {
        } else {
            break;
        }
        {
            float2 _e42 = pos;
            const float2 _e43 = edge_sample(_e42);
            e = (vertical ? _e43.yx : _e43);
            float2 _e46 = pos;
            pos = (_e46 + ((direction * 2.0) * axis));
        }
    }
    float2 _e54 = pos;
    float2 _e56 = e;
    const float _e57 = search_length(_e56, positive_1);
    return (dot(_e54, axis) - (direction * (3.25 - (2.007874 * _e57))));
}

float crossing(float2 p_6, bool vertical_1)
{
    const float2 _e2 = edge_sample(p_6);
    return (vertical_1 ? _e2.y : _e2.x);
}

float2 axis_weights(float2 p_7, bool vertical_2)
{
    float2 axis_1 = (vertical_2 ? float2(0.0, 1.0) : float2(1.0, 0.0));
    float2 minor = axis_1.yx;
    const float _e11 = search_axis(p_7, axis_1, false, vertical_2);
    const float _e13 = search_axis(p_7, axis_1, true, vertical_2);
    float2 d_2 = abs(round((float2(_e11, _e13) - (dot(p_7, axis_1)).xx)));
    float2 fixed_coord = (dot(p_7, minor) * minor);
    float2 a_2 = ((_e11 * axis_1) + fixed_coord);
    float2 b_2 = (((_e13 + 1.0) * axis_1) + fixed_coord);
    const float _e31 = crossing((a_2 - (0.25 * minor)), vertical_2);
    const float _e35 = crossing((b_2 - (0.25 * minor)), vertical_2);
    float2 crosses = float2(_e31, _e35);
    const float2 _e44 = area((sqrt(d_2) + (16.0 * round((4.0 * crosses)))));
    float2 near = step(d_2, d_2.yx);
    float2 rounding = ((0.75 * near) / ((near.x + near.y)).xx);
    const float _e56 = crossing((a_2 + minor), vertical_2);
    const float _e62 = crossing((b_2 + minor), vertical_2);
    float plus = ((1.0 - (rounding.x * _e56)) - (rounding.y * _e62));
    const float _e69 = crossing((a_2 - (2.0 * minor)), vertical_2);
    const float _e77 = crossing((b_2 - (2.0 * minor)), vertical_2);
    float minus = ((1.0 - (rounding.x * _e69)) - (rounding.y * _e77));
    return (_e44 * clamp(float2(plus, minus), (0.0).xx, (1.0).xx));
}

DiagonalEnd ConstructDiagonalEnd(int arg0, float2 arg1) {
    DiagonalEnd ret = (DiagonalEnd)0;
    ret.distance_ = arg0;
    ret.edge = arg1;
    return ret;
}

DiagonalEnd diagonal_end(int2 origin, int2 dir, bool shifted)
{
    int2 p_8 = (int2)0;
    DiagonalEnd end = ConstructDiagonalEnd(int(-1), (1.0).xx);
    int i_2 = int(0);
    bool local_7 = (bool)0;

    p_8 = origin;
    uint2 loop_bound_2 = uint2(4294967295u, 4294967295u);
    bool loop_init_2 = true;
    while(true) {
        if (all(loop_bound_2 == uint2(0u, 0u))) { break; }
        loop_bound_2 -= uint2(loop_bound_2.y == 0u, 1u);
        if (!loop_init_2) {
            int _e46 = i_2;
            i_2 = asint(asuint(_e46) + asuint(int(1)));
        }
        loop_init_2 = false;
        int _e11 = i_2;
        if ((_e11 < SMAA_DIAGONAL_STEPS)) {
            float _e18 = end.edge.x;
            float _e21 = end.edge.y;
            local_7 = ((_e18 + _e21) > 1.8);
        } else {
            local_7 = false;
        }
        bool _e26 = local_7;
        if (_e26) {
        } else {
            break;
        }
        {
            int2 _e27 = p_8;
            p_8 = asint(asuint(_e27) + asuint(dir));
            int _e30 = end.distance_;
            end.distance_ = asint(asuint(_e30) + asuint(int(1)));
            int2 _e34 = p_8;
            const float2 _e35 = edge_at(_e34);
            end.edge = _e35;
            if (shifted) {
                int2 _e38 = p_8;
                const float2 _e43 = edge_at(asint(asuint(_e38) + asuint(int2(int(1), int(0)))));
                end.edge.x = _e43.x;
            }
        }
    }
    DiagonalEnd _e48 = end;
    const DiagonalEnd diagonalend = _e48;
    return diagonalend;
}

int naga_neg(int val) {
    return asint(-asuint(val));
}

float2 diagonal_weights(int2 p_9, bool has_west)
{
    float2 weights = (0.0).xx;
    DiagonalEnd a_1 = ConstructDiagonalEnd(int(0), (0.0).xx);
    DiagonalEnd b_1 = (DiagonalEnd)0;

    if (has_west) {
        const DiagonalEnd _e14 = diagonal_end(p_9, int2(int(-1), int(1)), false);
        a_1 = _e14;
        int _e16 = a_1.distance_;
        float _e19 = a_1.edge.y;
        a_1.distance_ = asint(asuint(_e16) + asuint(int((_e19 > 0.9))));
    }
    const DiagonalEnd _e28 = diagonal_end(p_9, int2(int(1), int(-1)), false);
    b_1 = _e28;
    int _e31 = a_1.distance_;
    int _e33 = b_1.distance_;
    if ((asint(asuint(_e31) + asuint(_e33)) > int(2))) {
        int _e38 = a_1.distance_;
        int _e41 = a_1.distance_;
        int2 l = asint(asuint(p_9) + asuint(int2(naga_neg(_e38), _e41)));
        int _e45 = b_1.distance_;
        int _e47 = b_1.distance_;
        int2 r = asint(asuint(p_9) + asuint(int2(_e45, naga_neg(_e47))));
        const float2 _e55 = edge_at(asint(asuint(l) + asuint(int2(int(-1), int(0)))));
        const float2 _e59 = edge_at(l);
        float e1_ = ((2.0 * _e55.y) + _e59.x);
        const float2 _e66 = edge_at(asint(asuint(r) + asuint(int2(int(1), int(0)))));
        const float2 _e74 = edge_at(asint(asuint(r) + asuint(int2(int(1), int(-1)))));
        float e2_ = ((2.0 * _e66.y) + _e74.x);
        float _e82 = a_1.edge.x;
        float _e85 = a_1.edge.y;
        float _e91 = b_1.edge.x;
        float _e94 = b_1.edge.y;
        float2 cross_ = (bool2(((_e82 + _e85) >= 1.8), ((_e91 + _e94) >= 1.8)) ? (0.0).xx : float2(e1_, e2_));
        float2 _e100 = weights;
        int _e105 = a_1.distance_;
        int _e108 = b_1.distance_;
        const float2 _e115 = area(((float2(80.0, 0.0) + float2(float(_e105), float(_e108))) + (20.0 * cross_)));
        weights = (_e100 + _e115);
    }
    const DiagonalEnd _e121 = diagonal_end(p_9, int2(int(-1), int(-1)), true);
    a_1 = _e121;
    b_1 = ConstructDiagonalEnd(int(0), (0.0).xx);
    const float2 _e130 = edge_at(asint(asuint(p_9) + asuint(int2(int(1), int(0)))));
    if ((_e130.x > 0.0)) {
        const DiagonalEnd _e138 = diagonal_end(p_9, int2(int(1), int(1)), true);
        b_1 = _e138;
        int _e140 = b_1.distance_;
        float _e143 = b_1.edge.y;
        b_1.distance_ = asint(asuint(_e140) + asuint(int((_e143 > 0.9))));
    }
    int _e149 = a_1.distance_;
    int _e151 = b_1.distance_;
    if ((asint(asuint(_e149) + asuint(_e151)) > int(2))) {
        int _e156 = a_1.distance_;
        int2 l_1 = asint(asuint(p_9) - asuint((_e156).xx));
        int _e160 = b_1.distance_;
        int2 r_1 = asint(asuint(p_9) + asuint((_e160).xx));
        const float2 _e167 = edge_at(asint(asuint(l_1) + asuint(int2(int(-1), int(0)))));
        const float2 _e175 = edge_at(asint(asuint(l_1) + asuint(int2(int(0), int(-1)))));
        float e1_1 = ((2.0 * _e167.y) + _e175.x);
        const float2 _e182 = edge_at(asint(asuint(r_1) + asuint(int2(int(1), int(0)))));
        float e2_1 = ((2.0 * _e182.y) + _e182.x);
        float _e193 = a_1.edge.x;
        float _e196 = a_1.edge.y;
        float _e202 = b_1.edge.x;
        float _e205 = b_1.edge.y;
        float2 cross_1 = (bool2(((_e193 + _e196) >= 1.8), ((_e202 + _e205) >= 1.8)) ? (0.0).xx : float2(e1_1, e2_1));
        float2 _e211 = weights;
        int _e216 = a_1.distance_;
        int _e219 = b_1.distance_;
        const float2 _e226 = area(((float2(80.0, 0.0) + float2(float(_e216), float(_e219))) + (20.0 * cross_1)));
        weights = (_e211 + _e226.yx);
    }
    float2 _e229 = weights;
    return _e229;
}

float4 smaa_weights(Vertex in_2)
{
    float2 horizontal = (0.0).xx;
    float2 vertical_3 = (0.0).xx;

    int2 p_17 = naga_f2i32(in_2.position.xy);
    const float2 _e4 = edge_at(p_17);
    if ((_e4.y > 0.0)) {
        const float2 _e17 = diagonal_weights(p_17, (_e4.x > 0.0));
        horizontal = _e17;
        float2 _e18 = horizontal;
        if (any((_e18 > (0.0).xx))) {
            float2 _e23 = horizontal;
            float2 _e24 = vertical_3;
            return float4(_e23, _e24);
        }
        const float2 _e29 = axis_weights(in_2.position.xy, false);
        horizontal = _e29;
    }
    if ((_e4.x > 0.0)) {
        const float2 _e36 = axis_weights(in_2.position.xy, true);
        vertical_3 = _e36;
    }
    float2 _e37 = horizontal;
    float2 _e38 = vertical_3;
    return float4(_e37, _e38);
}

float4 read_weights(int2 p_10)
{
    const int2 _e4 = clamp_pixel(p_10, NagaDimensions2D(weights_tex));
    float4 _e6 = weights_tex.Load(int3(_e4, int(0)));
    return _e6;
}

float3 encode_srgb(float3 rgb_1)
{
    return ((rgb_1 <= (0.0031308).xxx) ? (12.92 * rgb_1) : ((1.055 * pow(max(rgb_1, (0.0).xxx), (0.41666666).xxx)) - (0.055).xxx));
}

float4 smaa_neighborhood(Vertex in_3)
{
    uint2 dimensions_1 = NagaDimensions2D(scene_color);
    const int2 _e7 = clamp_pixel(naga_f2i32((in_3.uv * float2(dimensions_1))), dimensions_1);
    const float4 _e8 = read_weights(_e7);
    const float4 _e13 = read_weights(asint(asuint(_e7) + asuint(int2(int(1), int(0)))));
    float2 horizontal_2 = float2(_e13.w, _e8.z);
    const float4 _e21 = read_weights(asint(asuint(_e7) + asuint(int2(int(0), int(1)))));
    float2 vertical_5 = float2(_e21.y, _e8.x);
    bool h = (max(horizontal_2.x, horizontal_2.y) > max(vertical_5.x, vertical_5.y));
    float2 weights_1 = (h ? horizontal_2 : vertical_5);
    float total = (weights_1.x + weights_1.y);
    if ((total < 1e-5)) {
        const float3 _e38 = read_color(_e7);
        return float4(_e38, 1.0);
    }
    float2 pixel_1 = ((1.0).xx / float2(dimensions_1));
    float2 uv_7 = ((float2(_e7) + (0.5).xx) * pixel_1);
    float2 axis_2 = ((h ? float2(1.0, 0.0) : float2(0.0, 1.0)) * pixel_1);
    const float4 _e61 = filtered_scene_linear((uv_7 + (axis_2 * weights_1.x)));
    float3 a_3 = _e61.xyz;
    const float4 _e66 = filtered_scene_linear((uv_7 - (axis_2 * weights_1.y)));
    float3 b_3 = _e66.xyz;
    const float3 _e75 = encode_srgb((((a_3 * weights_1.x) + (b_3 * weights_1.y)) / (total).xxx));
    return float4(_e75, 1.0);
}

Vertex ConstructVertex(float4 arg0, float2 arg1) {
    Vertex ret = (Vertex)0;
    ret.position = arg0;
    ret.uv = arg1;
    return ret;
}

[numthreads(8, 8, 1)]
void fxaa_cs(uint3 gid : SV_DispatchThreadID)
{
    bool local = (bool)0;

    uint2 size_6 = NagaDimensions2D(scene_color);
    if (!((gid.x >= size_6.x))) {
        local = (gid.y >= size_6.y);
    } else {
        local = true;
    }
    bool _e13 = local;
    if (_e13) {
        return;
    }
    float2 at = (float2(gid.xy) + (0.5).xx);
    const float4 _e27 = fxaa(ConstructVertex(float4(at, 0.0, 1.0), (at / float2(size_6))));
    result[gid.xy] = _e27;
    return;
}

[numthreads(8, 8, 1)]
void smaa_edges_cs(uint3 gid_1 : SV_DispatchThreadID)
{
    bool local_1 = (bool)0;

    uint2 size_7 = NagaDimensions2D(scene_color);
    if (!((gid_1.x >= size_7.x))) {
        local_1 = (gid_1.y >= size_7.y);
    } else {
        local_1 = true;
    }
    bool _e13 = local_1;
    if (_e13) {
        return;
    }
    float2 at_1 = (float2(gid_1.xy) + (0.5).xx);
    const float2 _e27 = smaa_edges(ConstructVertex(float4(at_1, 0.0, 1.0), (at_1 / float2(size_7))));
    result[gid_1.xy] = float4(_e27, 0.0, 1.0);
    return;
}

[numthreads(8, 8, 1)]
void smaa_weights_cs(uint3 gid_2 : SV_DispatchThreadID)
{
    bool local_2 = (bool)0;

    uint2 size_8 = NagaDimensions2D(scene_color);
    if (!((gid_2.x >= size_8.x))) {
        local_2 = (gid_2.y >= size_8.y);
    } else {
        local_2 = true;
    }
    bool _e13 = local_2;
    if (_e13) {
        return;
    }
    float2 at_2 = (float2(gid_2.xy) + (0.5).xx);
    const float4 _e27 = smaa_weights(ConstructVertex(float4(at_2, 0.0, 1.0), (at_2 / float2(size_8))));
    result[gid_2.xy] = _e27;
    return;
}

[numthreads(8, 8, 1)]
void smaa_neighborhood_cs(uint3 gid_3 : SV_DispatchThreadID)
{
    bool local_3 = (bool)0;

    uint2 size_9 = NagaDimensions2D(scene_color);
    if (!((gid_3.x >= size_9.x))) {
        local_3 = (gid_3.y >= size_9.y);
    } else {
        local_3 = true;
    }
    bool _e13 = local_3;
    if (_e13) {
        return;
    }
    float2 at_3 = (float2(gid_3.xy) + (0.5).xx);
    const float4 _e27 = smaa_neighborhood(ConstructVertex(float4(at_3, 0.0, 1.0), (at_3 / float2(size_9))));
    result[gid_3.xy] = _e27;
    return;
}
