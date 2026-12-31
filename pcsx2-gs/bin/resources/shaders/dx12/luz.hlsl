static const float REXAO_SKY = -1.0;
static const uint LUZ_BVH_CAP = 1536u;
static const float LUZ_LAMP_GAIN = 5.0;
static const float LUZ_BOUNCE_GAIN = 5.0;
static const float LUZ_SUN_SHADE = 0.55;
static const uint LUZ_UNKNOWN = 1610612736u;

cbuffer params : register(b0) { uint4 params[16]; }
cbuffer luz_p : register(b1) { float4 luz_p[96]; }
ByteAddressBuffer luz_map : register(t2);
RWByteAddressBuffer rexao_buf : register(u3);
Texture2D<float4> picture : register(t4);
Texture2D<float4> depth_2 : register(t5);
RWTexture2D<unorm float4> lit_picture : register(u6);
static uint lit_now = (uint)0;
static uint luz_visits = (uint)0;

uint naga_div(uint lhs, uint rhs) {
    return lhs / (rhs == 0u ? 1u : rhs);
}

uint naga_mod(uint lhs, uint rhs) {
    return lhs % (rhs == 0u ? 1u : rhs);
}

uint prm(uint i_6)
{
    uint _e8 = params[naga_div(i_6, 4u)][naga_mod(i_6, 4u)];
    return _e8;
}

uint SCALE()
{
    const uint _e1 = prm(60u);
    return _e1;
}

uint2 sample_at(uint x_1, uint y_1, uint k_1)
{
    const uint _e4 = SCALE();
    const uint _e6 = SCALE();
    const uint _e8 = SCALE();
    return ((uint2(x_1, y_1) * _e4) + uint2(naga_mod(k_1, _e6), naga_div(k_1, _e8)));
}

uint read_sample(uint psm, uint bp, uint bw, uint x_2, uint y_2, uint k_2)
{
    const uint2 _e7 = sample_at(x_2, y_2, k_2);
    float4 _e9 = picture.Load(int3(_e7, int(0)));
    return (uint(round(clamp(_e9[0], 0.0, 1.0) * 255.0)) | uint(round(clamp(_e9[1], 0.0, 1.0) * 255.0)) << 8 | uint(round(clamp(_e9[2], 0.0, 1.0) * 255.0)) << 16 | uint(round(clamp(_e9[3], 0.0, 1.0) * 255.0)) << 24);
}

void write_sample(uint psm_1, uint bp_1, uint bw_1, uint x_3, uint y_3, uint k_3, uint v_1)
{
    lit_now = v_1;
    const uint2 _e9 = sample_at(x_3, y_3, k_3);
    lit_picture[_e9] = (float4(v_1 & 0xFF, v_1 >> 8 & 0xFF, v_1 >> 16 & 0xFF, v_1 >> 24) / 255.0);
    return;
}

uint naga_f2u32(float value) {
    return uint(clamp(value, 0.0, 4294967000.0));
}

uint rexao_z_at(uint sx, uint sy)
{
    const uint _e4 = prm(5u);
    const uint _e6 = prm(6u);
    const uint _e8 = SCALE();
    float4 _e13 = depth_2.Load(int3(((uint2(_e4, _e6) * _e8) + uint2(sx, sy)), int(0)));
    return naga_f2u32(min((_e13.x * 4294967300.0), 4294967000.0));
}

uint4 rexao_z_cell(uint sx_1, uint sy_1)
{
    const uint _e5 = prm(7u);
    const uint _e6 = SCALE();
    uint x1_ = min((sx_1 + 1u), ((_e5 * _e6) - 1u));
    const uint _e14 = prm(8u);
    const uint _e15 = SCALE();
    uint y1_ = min((sy_1 + 1u), ((_e14 * _e15) - 1u));
    const uint _e20 = rexao_z_at(sx_1, sy_1);
    const uint _e21 = rexao_z_at(x1_, sy_1);
    const uint _e22 = rexao_z_at(sx_1, y1_);
    const uint _e23 = rexao_z_at(x1_, y1_);
    return uint4(_e20, _e21, _e22, _e23);
}

float rexao_half_coord(uint pixel, uint size)
{
    bool local_48 = (bool)0;

    float last = float(naga_div((size - 1u), 2u));
    float h_1 = ((float(pixel) - 0.5) * 0.5);
    if (((size & 1u) != 0u)) {
        local_48 = (h_1 > (last - 1.0));
    } else {
        local_48 = false;
    }
    bool _e22 = local_48;
    if (_e22) {
        return max(0.0, ((last - 1.0) + ((h_1 - (last - 1.0)) * 1.3333334)));
    }
    return clamp(h_1, 0.0, last);
}

uint rexao_n()
{
    const uint _e1 = prm(9u);
    const uint _e3 = prm(10u);
    return (_e1 * _e3);
}

uint rexao_at(uint plane, uint hx, uint hy)
{
    const uint _e3 = rexao_n();
    const uint _e6 = prm(9u);
    return (((plane * _e3) + (hy * _e6)) + hx);
}

float rexao_get(uint plane_1, uint hx_1, uint hy_1)
{
    const uint _e3 = rexao_at(plane_1, hx_1, hy_1);
    const uint _e4 = rexao_n();
    if ((_e3 >= (_e4 * 23u))) {  // light.hpp kPlanes. Not GetDimensions: this is a root descriptor, whose size D3D12 leaves undefined (0: a blue screen)
        return REXAO_SKY;
    }
    float _e10 = asfloat(rexao_buf.Load(_e3*4));
    return _e10;
}

void rexao_put(uint plane_2, uint hx_2, uint hy_2, float v_2)
{
    const uint _e4 = rexao_at(plane_2, hx_2, hy_2);
    const uint _e5 = rexao_n();
    if ((_e4 < (_e5 * 23u))) {
        rexao_buf.Store(_e4*4, asuint(v_2));
        return;
    } else {
        return;
    }
}

float rexao_f(uint i_7)
{
    const uint _e1 = prm(i_7);
    return asfloat(_e1);
}

float rexao_focal_y()
{
    const float _e1 = rexao_f(26u);
    const float _e3 = rexao_f(20u);
    return ((_e1 > 0.0) ? _e1 : _e3);
}

float3 rexao_pos(float hx_3, float hy_3, float d_1)
{
    const uint _e3 = SCALE();
    float s = float(_e3);
    const uint _e6 = prm(7u);
    float w_2 = float(_e6);
    const uint _e9 = prm(8u);
    float h_2 = float(_e9);
    float u = ((min(((hx_3 * 2.0) + 1.0), ((w_2 * s) - 0.5)) / s) - (w_2 * 0.5));
    const uint _e36 = prm(15u);
    float v_4 = (((min(((hy_3 * 2.0) + 1.0), ((h_2 * s) - 0.5)) / s) - (h_2 * 0.5)) * float(_e36));
    const float _e40 = rexao_f(20u);
    const float _e43 = rexao_focal_y();
    return float3(((u / _e40) * d_1), ((v_4 / _e43) * d_1), d_1);
}

float rexao_depth_step(float d_2)
{
    const float _e3 = rexao_f(16u);
    return ((d_2 * d_2) / _e3);
}

float2 rexao_temporal_cell(uint plane_3, uint x_4, uint y_4)
{
    const float _e3 = rexao_get(plane_3, x_4, y_4);
    float age_1 = floor((_e3 * 0.5));
    return float2(age_1, (_e3 - (2.0 * age_1)));
}

float rexao_axis_depth(int x_5, int y_5, uint hw, uint hh)
{
    bool local_49 = (bool)0;
    bool local_50 = (bool)0;
    bool local_51 = (bool)0;

    if (!((x_5 < int(0)))) {
        local_49 = (y_5 < int(0));
    } else {
        local_49 = true;
    }
    bool _e12 = local_49;
    if (!(_e12)) {
        local_50 = (x_5 >= int(hw));
    } else {
        local_50 = true;
    }
    bool _e19 = local_50;
    if (!(_e19)) {
        local_51 = (y_5 >= int(hh));
    } else {
        local_51 = true;
    }
    bool _e26 = local_51;
    if (_e26) {
        return 0.0;
    }
    const float _e31 = rexao_get(0u, uint(x_5), uint(y_5));
    return max(_e31, 0.0);
}

float4 rexao_normal_at(uint hx_4, uint hy_4)
{
    const float _e3 = rexao_get(3u, hx_4, hy_4);
    uint _e4 = asuint(_e3);
    return (float4(_e4 & 0xFF, _e4 >> 8 & 0xFF, _e4 >> 16 & 0xFF, _e4 >> 24) / 255.0);
}

int naga_neg(int val) {
    return asint(-asuint(val));
}

int naga_div(int lhs, int rhs) {
    return lhs / (((lhs == int(-2147483647 - 1) & rhs == -1) | (rhs == 0)) ? 1 : rhs);
}

void rexao_blur_x(uint3 gid_12, uint hw_1, uint hh_1)
{
    bool local_52 = (bool)0;
    float slope = 0.0;
    bool local_53 = (bool)0;
    bool local_54 = (bool)0;
    bool local_55 = (bool)0;
    float total_4 = 0.0;
    float weight_7 = 0.0;
    int t_2 = (int)0;
    bool local_56 = (bool)0;
    bool local_57 = (bool)0;
    bool local_58 = (bool)0;
    float expected = (float)0;
    float w = (float)0;
    bool local_59 = (bool)0;

    const uint _e4 = prm(13u);
    bool down_1 = (_e4 != 0u);
    uint src = (down_1 ? 2u : 1u);
    uint dst_ = (down_1 ? 1u : 2u);
    const float _e16 = rexao_get(0u, gid_12.x, gid_12.y);
    if ((_e16 <= 0.0)) {
        rexao_put(dst_, gid_12.x, gid_12.y, 1.0);
        return;
    }
    const uint _e23 = prm(31u);
    const float _e25 = rexao_f(32u);
    const float _e27 = rexao_f(32u);
    float sigma = ((_e27 > 0.0) ? _e25 : 2.5);
    const uint _e33 = prm(33u);
    const uint _e36 = prm(33u);
    int reach = ((_e36 > 0u) ? int(_e33) : int(4));
    if (down_1) {
        local_52 = ((_e23 & 1u) == 0u);
    } else {
        local_52 = false;
    }
    bool rows_v = local_52;
    const uint _e50 = prm(15u);
    int step_ = (rows_v ? int(_e50) : int(1));
    int extent = naga_div(reach, step_);
    const float _e58 = rexao_f(17u);
    const float _e62 = rexao_depth_step(_e16);
    float limit_1 = max((min((0.025 * _e16), (0.75 * _e58)) + (2.0 * _e62)), 1e-6);
    int cx = int(gid_12.x);
    int cy = int(gid_12.y);
    int ax = (down_1 ? int(0) : int(1));
    int ay = (down_1 ? int(1) : int(0));
    if (((_e23 & 2u) != 0u)) {
        const float _e86 = rexao_axis_depth(asint(asuint(cx) - asuint(ax)), asint(asuint(cy) - asuint(ay)), hw_1, hh_1);
        const float _e89 = rexao_axis_depth(asint(asuint(cx) + asuint(ax)), asint(asuint(cy) + asuint(ay)), hw_1, hh_1);
        float ic = (1.0 / _e16);
        if ((_e86 > 0.0)) {
            local_53 = (_e89 > 0.0);
        } else {
            local_53 = false;
        }
        bool _e99 = local_53;
        if (_e99) {
            local_54 = (abs((_e86 - _e16)) <= (4.0 * limit_1));
        } else {
            local_54 = false;
        }
        bool _e108 = local_54;
        if (_e108) {
            local_55 = (abs((_e89 - _e16)) <= (4.0 * limit_1));
        } else {
            local_55 = false;
        }
        bool _e117 = local_55;
        if (_e117) {
            float sa = (ic - (1.0 / _e86));
            float sb = ((1.0 / _e89) - ic);
            slope = (((sa * sb) > 0.0) ? ((abs(sa) < abs(sb)) ? sa : sb) : 0.0);
        }
    }
    bool use_normal = ((_e23 & 4u) != 0u);
    const float4 _e139 = rexao_normal_at(gid_12.x, gid_12.y);
    const float _e141 = rexao_f(35u);
    float npow = max(_e141, 1.0);
    t_2 = naga_neg(extent);
    uint2 loop_bound = uint2(4294967295u, 4294967295u);
    bool loop_init = true;
    while(true) {
        if (all(loop_bound == uint2(0u, 0u))) { break; }
        loop_bound -= uint2(loop_bound.y == 0u, 1u);
        if (!loop_init) {
            int _e264 = t_2;
            t_2 = asint(asuint(_e264) + asuint(int(1)));
        }
        loop_init = false;
        int _e150 = t_2;
        if ((_e150 <= extent)) {
        } else {
            break;
        }
        {
            int _e152 = t_2;
            int x_14 = asint(asuint(cx) + asuint(asint(asuint(_e152) * asuint(ax))));
            int _e155 = t_2;
            int y_14 = asint(asuint(cy) + asuint(asint(asuint(_e155) * asuint(ay))));
            if (!((x_14 < int(0)))) {
                local_56 = (y_14 < int(0));
            } else {
                local_56 = true;
            }
            bool _e166 = local_56;
            if (!(_e166)) {
                local_57 = (x_14 >= int(hw_1));
            } else {
                local_57 = true;
            }
            bool _e173 = local_57;
            if (!(_e173)) {
                local_58 = (y_14 >= int(hh_1));
            } else {
                local_58 = true;
            }
            bool _e180 = local_58;
            if (_e180) {
                continue;
            }
            const float _e184 = rexao_get(0u, uint(x_14), uint(y_14));
            if ((_e184 <= 0.0)) {
                continue;
            }
            int _e187 = t_2;
            float dist = float(asint(asuint(_e187) * asuint(step_)));
            float g_1 = exp(((-(dist) * dist) / ((2.0 * sigma) * sigma)));
            expected = _e16;
            float _e198 = slope;
            if ((_e198 != 0.0)) {
                float _e203 = slope;
                int _e204 = t_2;
                float inv = ((1.0 / _e16) + (_e203 * float(_e204)));
                expected = ((inv > 0.0) ? (1.0 / inv) : _e16);
            }
            float _e213 = expected;
            w = (g_1 * max(0.0, (1.0 - (abs((_e184 - _e213)) / limit_1))));
            if (use_normal) {
                local_59 = (_e139.w > 0.2);
            } else {
                local_59 = false;
            }
            bool _e229 = local_59;
            if (_e229) {
                const float4 _e232 = rexao_normal_at(uint(x_14), uint(y_14));
                if ((_e232.w > 0.2)) {
                    float c_6 = dot(((_e139.xyz * 2.0) - (1.0).xxx), ((_e232.xyz * 2.0) - (1.0).xxx));
                    float _e249 = w;
                    w = (_e249 * pow(max(c_6, 0.0), npow));
                }
            }
            float _e254 = total_4;
            const float _e257 = rexao_get(src, uint(x_14), uint(y_14));
            float _e258 = w;
            total_4 = (_e254 + (_e257 * _e258));
            float _e261 = weight_7;
            float _e262 = w;
            weight_7 = (_e261 + _e262);
        }
    }
    float _e269 = total_4;
    float _e270 = weight_7;
    float _e272 = weight_7;
    rexao_put(dst_, gid_12.x, gid_12.y, ((_e272 > 1e-6) ? (_e269 / _e270) : 1.0));
    return;
}

float3 rexao_side03_(float3 c_2, float3 a, float3 b)
{
    bool local_60 = (bool)0;
    bool local_61 = (bool)0;

    bool ok_a = (a.z > 0.0);
    bool ok_b = (b.z > 0.0);
    if (ok_a) {
        if (!(!(ok_b))) {
            local_61 = (abs((a.z - c_2.z)) <= abs((b.z - c_2.z)));
        } else {
            local_61 = true;
        }
        bool _e25 = local_61;
        local_60 = _e25;
    } else {
        local_60 = false;
    }
    bool _e27 = local_60;
    if (_e27) {
        return (c_2 - a);
    }
    if (ok_b) {
        return (b - c_2);
    }
    return (0.0).xxx;
}

float3 rexao_side_best(float3 c_3, float3 a_1, float3 b_1, float a2_, float b2_)
{
    float ea = 1e30;
    float eb = 1e30;
    bool local_62 = (bool)0;
    bool local_63 = (bool)0;
    bool local_64 = (bool)0;

    float ic_1 = (1.0 / c_3.z);
    if ((a_1.z > 0.0)) {
        local_62 = (a2_ > 0.0);
    } else {
        local_62 = false;
    }
    bool _e20 = local_62;
    if (_e20) {
        ea = abs((((2.0 / a_1.z) - (1.0 / a2_)) - ic_1));
    } else {
        if ((a_1.z > 0.0)) {
            ea = (1e29 + abs(((1.0 / a_1.z) - ic_1)));
        }
    }
    if ((b_1.z > 0.0)) {
        local_63 = (b2_ > 0.0);
    } else {
        local_63 = false;
    }
    bool _e47 = local_63;
    if (_e47) {
        eb = abs((((2.0 / b_1.z) - (1.0 / b2_)) - ic_1));
    } else {
        if ((b_1.z > 0.0)) {
            eb = (1e29 + abs(((1.0 / b_1.z) - ic_1)));
        }
    }
    float _e66 = ea;
    if ((_e66 >= 1e30)) {
        float _e71 = eb;
        local_64 = (_e71 >= 1e30);
    } else {
        local_64 = false;
    }
    bool _e75 = local_64;
    if (_e75) {
        return (0.0).xxx;
    }
    float _e80 = ea;
    float _e81 = eb;
    return ((_e80 <= _e81) ? (c_3 - a_1) : (b_1 - c_3));
}

float3 rexao_tangent(float3 c_4, float3 a_2, float3 b_2, float limit, float inv_depth, bool regular)
{
    bool local_65 = (bool)0;
    bool local_66 = (bool)0;
    bool local_67 = (bool)0;

    float gap_a = abs((a_2.z - c_4.z));
    float gap_b = abs((b_2.z - c_4.z));
    if (regular) {
        local_65 = (a_2.z > 0.0);
    } else {
        local_65 = false;
    }
    bool _e20 = local_65;
    if (_e20) {
        local_66 = (b_2.z > 0.0);
    } else {
        local_66 = false;
    }
    bool _e27 = local_66;
    if (_e27) {
        float residual = abs(((a_2.z + b_2.z) - (((2.0 * a_2.z) * b_2.z) * inv_depth)));
        if ((max(gap_a, gap_b) <= (4.0 * limit))) {
            local_67 = (residual <= (0.2 * limit));
        } else {
            local_67 = false;
        }
        bool _e49 = local_67;
        if (_e49) {
            return ((b_2 - a_2) * 0.5);
        }
    }
    float wa = ((a_2.z > 0.0) ? max(0.0, (1.0 - (gap_a / limit))) : 0.0);
    float wb = ((b_2.z > 0.0) ? max(0.0, (1.0 - (gap_b / limit))) : 0.0);
    return (((c_4 - a_2) * wa) + ((b_2 - c_4) * wb));
}

float3 rexao_cell_normal(uint gx, uint gy, uint hw_2, uint hh_2, float d_3, float3 p)
{
    float3 tx = (0.0).xxx;
    float3 ty = (0.0).xxx;
    float3 n = (float3)0;

    float fx = float(gx);
    float fy = float(gy);
    uint xl = (max(gx, 1u) - 1u);
    uint xr = min((gx + 1u), (hw_2 - 1u));
    uint yu = (max(gy, 1u) - 1u);
    uint yd = min((gy + 1u), (hh_2 - 1u));
    const float _e27 = rexao_get(0u, xl, gy);
    float dl = ((xl != gx) ? max(_e27, 0.0) : 0.0);
    const float _e34 = rexao_get(0u, xr, gy);
    float dr = ((xr != gx) ? max(_e34, 0.0) : 0.0);
    const float _e41 = rexao_get(0u, gx, yu);
    float du = ((yu != gy) ? max(_e41, 0.0) : 0.0);
    const float _e48 = rexao_get(0u, gx, yd);
    float dd = ((yd != gy) ? max(_e48, 0.0) : 0.0);
    const float _e55 = rexao_f(17u);
    float inv_depth_1 = (1.0 / d_3);
    const float _e58 = rexao_depth_step(d_3);
    float quantization = (2.0 * _e58);
    float normal_limit = max((min((0.035 * d_3), _e55) + quantization), 1e-6);
    const uint _e72 = prm(7u);
    const uint _e73 = SCALE();
    bool regular_x = (((xr * 2u) + 1u) < (_e72 * _e73));
    const uint _e81 = prm(8u);
    const uint _e82 = SCALE();
    bool regular_y = (((yd * 2u) + 1u) < (_e81 * _e82));
    const float3 _e86 = rexao_pos(float(xl), fy, dl);
    const float3 _e88 = rexao_pos(float(xr), fy, dr);
    const float3 _e90 = rexao_pos(fx, float(yu), du);
    const float3 _e92 = rexao_pos(fx, float(yd), dd);
    const uint _e100 = prm(28u);
    if ((_e100 == 1u)) {
        const float3 _e103 = rexao_side03_(p, _e86, _e88);
        tx = _e103;
        const float3 _e104 = rexao_side03_(p, _e90, _e92);
        ty = _e104;
    } else {
        if ((_e100 == 2u)) {
            uint x2l = (max(xl, 1u) - 1u);
            uint x2r = min((xr + 1u), (hw_2 - 1u));
            uint y2u = (max(yu, 1u) - 1u);
            uint y2d = min((yd + 1u), (hh_2 - 1u));
            const float _e126 = rexao_get(0u, x2l, gy);
            float dl2_ = ((x2l != xl) ? max(_e126, 0.0) : 0.0);
            const float _e133 = rexao_get(0u, x2r, gy);
            float dr2_ = ((x2r != xr) ? max(_e133, 0.0) : 0.0);
            const float _e140 = rexao_get(0u, gx, y2u);
            float du2_ = ((y2u != yu) ? max(_e140, 0.0) : 0.0);
            const float _e147 = rexao_get(0u, gx, y2d);
            float dd2_ = ((y2d != yd) ? max(_e147, 0.0) : 0.0);
            const float3 _e153 = rexao_side_best(p, _e86, _e88, dl2_, dr2_);
            tx = _e153;
            const float3 _e154 = rexao_side_best(p, _e90, _e92, du2_, dd2_);
            ty = _e154;
        } else {
            const float3 _e155 = rexao_tangent(p, _e86, _e88, normal_limit, inv_depth_1, regular_x);
            tx = _e155;
            const float3 _e156 = rexao_tangent(p, _e90, _e92, normal_limit, inv_depth_1, regular_y);
            ty = _e156;
        }
    }
    float3 _e157 = tx;
    float3 _e158 = ty;
    n = cross(_e157, _e158);
    float3 _e161 = n;
    float nl = length(_e161);
    if ((nl < 1e-12)) {
        return (0.0).xxx;
    }
    float3 _e167 = n;
    n = (_e167 / (nl).xxx);
    float3 _e170 = n;
    if ((dot(_e170, p) > 0.0)) {
        float3 _e174 = n;
        n = -(_e174);
    }
    float3 _e176 = n;
    return _e176;
}

float rexao_ign(uint x_6, uint y_6)
{
    return frac((52.982918 * frac(((0.06711056 * float(x_6)) + (0.00583715 * float(y_6))))));
}

typedef uint ret_Constructarray16_uint_[16];
ret_Constructarray16_uint_ Constructarray16_uint_(uint arg0, uint arg1, uint arg2, uint arg3, uint arg4, uint arg5, uint arg6, uint arg7, uint arg8, uint arg9, uint arg10, uint arg11, uint arg12, uint arg13, uint arg14, uint arg15) {
    uint ret[16] = { arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9, arg10, arg11, arg12, arg13, arg14, arg15 };
    return ret;
}

float rexao_hash(uint x_7, uint y_7)
{
    uint order[16] = Constructarray16_uint_(0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u, 3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u);

    uint i_19 = ((x_7 & 3u) + ((y_7 & 3u) * 4u));
    uint _e28 = order[min(uint(i_19), 15u)];
    return ((float(_e28) + 0.5) / 16.0);
}

float rexao_depth_at(uint sx_2, uint sy_2)
{
    const uint _e2 = rexao_z_at(sx_2, sy_2);
    if ((_e2 == 0u)) {
        return REXAO_SKY;
    }
    const float _e7 = rexao_f(16u);
    const float _e10 = rexao_f(30u);
    return (_e7 / (float(_e2) + _e10));
}

float3 rexao_pos_full(uint sx_3, uint sy_3, float d_4)
{
    const float3 _e13 = rexao_pos(((float(sx_3) - 0.5) * 0.5), ((float(sy_3) - 0.5) * 0.5), d_4);
    return _e13;
}

float3 luz_to_world(float3 v_3)
{
    const float _e2 = rexao_f(40u);
    const float _e6 = rexao_f(41u);
    const float _e11 = rexao_f(42u);
    const float _e16 = rexao_f(43u);
    const float _e20 = rexao_f(44u);
    const float _e25 = rexao_f(45u);
    const float _e30 = rexao_f(46u);
    const float _e34 = rexao_f(47u);
    const float _e39 = rexao_f(48u);
    return float3((((_e2 * v_3.x) + (_e6 * v_3.y)) + (_e11 * v_3.z)), (((_e16 * v_3.x) + (_e20 * v_3.y)) + (_e25 * v_3.z)), (((_e30 * v_3.x) + (_e34 * v_3.y)) + (_e39 * v_3.z)));
}

float luz_dice(int2 i_8)
{
    uint h = (uint)0;

    h = ((asuint(i_8.x) * 374761393u) + (asuint(i_8.y) * 668265263u));
    uint _e11 = h;
    uint _e12 = h;
    h = ((_e11 ^ (_e12 >> 13u)) * 1274126177u);
    uint _e18 = h;
    uint _e19 = h;
    return (float(((_e18 ^ (_e19 >> 16u)) & 65535u)) / 65535.0);
}

int2 naga_f2i32(float2 value) {
    return int2(clamp(value, -2147483600.0, 2147483500.0));
}

float luz_noise(float2 p_1)
{
    int2 i_20 = naga_f2i32(floor(p_1));
    float2 f = frac(p_1);
    float2 u_1 = ((f * f) * ((3.0).xx - (2.0 * f)));
    const float _e11 = luz_dice(i_20);
    const float _e16 = luz_dice(asint(asuint(i_20) + asuint(int2(int(1), int(0)))));
    const float _e23 = luz_dice(asint(asuint(i_20) + asuint(int2(int(0), int(1)))));
    const float _e28 = luz_dice(asint(asuint(i_20) + asuint(int2(int(1), int(1)))));
    return lerp(lerp(_e11, _e16, u_1.x), lerp(_e23, _e28, u_1.x), u_1.y);
}

float3 gi_unpack(uint packed)
{
    return (float3((uint3(packed, (packed >> 10u), (packed >> 20u)) & uint3(1023u, 1023u, 511u))) / float3(1023.0, 1023.0, 511.0));
}

float3 gi_read(uint plane_4, uint x_8, uint y_8)
{
    const float _e3 = rexao_get(plane_4, x_8, y_8);
    const float3 _e5 = gi_unpack(asuint(_e3));
    return _e5;
}

float3 luz_fog(uint3 gid_13, float depth, float3 colour)
{
    float banks = 1.0;
    float2 sum_4 = float2(0.0, 0.0001);
    uint i_9 = 0u;
    float3 glow = (0.0).xxx;
    float keep = 0.0;
    uint i_10 = 0u;
    bool local_68 = (bool)0;
    bool local_69 = (bool)0;

    const uint _e3 = SCALE();
    float s_1 = float(_e3);
    const uint _e6 = prm(5u);
    const float _e17 = rexao_f(52u);
    float px = (((float(_e6) + ((float(gid_13.x) + 0.5) / s_1)) - 0.5) + _e17);
    const uint _e20 = prm(6u);
    const float _e31 = rexao_f(53u);
    float py = (((float(_e20) + ((float(gid_13.y) + 0.5) / s_1)) - 0.5) + _e31);
    const float _e36 = rexao_f(20u);
    const float _e41 = rexao_f(62u);
    const float3 _e45 = luz_to_world(float3(((px - 2048.0) / _e36), ((py - 2048.0) / _e41), 1.0));
    const float _e47 = rexao_f(49u);
    const float _e49 = rexao_f(50u);
    const float _e51 = rexao_f(51u);
    float3 eye = float3(_e47, _e49, _e51);
    bool sky_1 = (depth <= 0.0);
    float3 dir_1 = normalize(_e45);
    float reach_1 = (sky_1 ? 400.0 : min((depth * length(_e45)), 400.0));
    float low = luz_p[27].x;
    float _e73 = luz_p[27].y;
    float from_y = (max((eye.y - low), -1.0) / _e73);
    float _e85 = luz_p[27].y;
    float to_y = (max(((eye.y + (dir_1.y * reach_1)) - low), -1.0) / _e85);
    float step_y = (to_y - from_y);
    float mean = ((abs(step_y) < 0.01) ? exp(-(from_y)) : ((exp(-(from_y)) - exp(-(to_y))) / step_y));
    float _e105 = luz_p[29].z;
    if ((_e105 > 0.0)) {
        uint2 loop_bound_1 = uint2(4294967295u, 4294967295u);
        bool loop_init_1 = true;
        while(true) {
            if (all(loop_bound_1 == uint2(0u, 0u))) { break; }
            loop_bound_1 -= uint2(loop_bound_1.y == 0u, 1u);
            if (!loop_init_1) {
                uint _e186 = i_9;
                i_9 = (_e186 + 1u);
            }
            loop_init_1 = false;
            uint _e114 = i_9;
            if ((_e114 < 3u)) {
            } else {
                break;
            }
            {
                uint _e117 = i_9;
                float t_3 = (14.0 * pow(1.9, float(_e117)));
                float3 at = (eye + (dir_1 * t_3));
                float _e138 = luz_p[27].y;
                float w_3 = (clamp(((reach_1 - t_3) / t_3), 0.0, 1.0) * exp((-(max((at.y - low), -1.0)) / _e138)));
                if ((w_3 < 0.002)) {
                    continue;
                }
                float4 _e153 = luz_p[29];
                float _e159 = luz_p[29].w;
                float2 p_3 = (((at.xz + (at.y * float2(0.9, -0.7))) - _e153.xy) / (_e159).xx);
                float2 _e162 = sum_4;
                const float _e163 = luz_noise(p_3);
                float4 _e170 = luz_p[29];
                const float _e178 = luz_noise((((p_3 * 2.3) + (_e170.xy * 0.05)) + (17.0).xx));
                sum_4 = (_e162 + (float2(((0.65 * _e163) + (0.35 * _e178)), 1.0) * w_3));
            }
        }
        float _e190 = sum_4.y;
        float seen_1 = clamp((_e190 * 4.0), 0.0, 1.0);
        float _e199 = luz_p[29].z;
        float _e202 = sum_4.x;
        float _e204 = sum_4.y;
        banks = max((1.0 + ((_e199 * seen_1) * ((2.0 * smoothstep(0.28, 0.72, (_e202 / _e204))) - 1.0))), 0.0);
    }
    float _e221 = luz_p[28].y;
    float distance_ = (max((reach_1 - _e221), 0.0) * (sky_1 ? exp((-14.0 * max(dir_1.y, 0.0))) : 1.0));
    float _e237 = luz_p[26].w;
    float _e242 = luz_p[27].z;
    float _e244 = banks;
    float _e252 = luz_p[27].w;
    float _e256 = luz_p[28].y;
    float _e262 = banks;
    float amount = min((1.0 - exp((-(_e237) * (((_e242 * distance_) * lerp(1.0, _e244, 0.4)) + (((_e252 * max((reach_1 - _e256), 0.0)) * mean) * _e262))))), 0.8);
    float _e277 = luz_p[4].w;
    uint count_1 = min(naga_f2u32(_e277), 32u);
    uint2 loop_bound_2 = uint2(4294967295u, 4294967295u);
    bool loop_init_2 = true;
    while(true) {
        if (all(loop_bound_2 == uint2(0u, 0u))) { break; }
        loop_bound_2 -= uint2(loop_bound_2.y == 0u, 1u);
        if (!loop_init_2) {
            uint _e373 = i_10;
            i_10 = (_e373 + 1u);
        }
        loop_init_2 = false;
        uint _e283 = i_10;
        if ((_e283 < count_1)) {
        } else {
            break;
        }
        {
            uint _e288 = i_10;
            float4 _e292 = luz_p[(32u + (2u * _e288))];
            float3 to = (_e292.xyz - eye);
            float along = dot(to, dir_1);
            uint _e299 = i_10;
            float r = luz_p[(32u + (2u * _e299))].w;
            float h2_ = max((dot(to, to) - (along * along)), 0.0);
            if (!((h2_ >= (r * r)))) {
                local_68 = (along < -(r));
            } else {
                local_68 = true;
            }
            bool _e318 = local_68;
            if (!(_e318)) {
                local_69 = (along > (reach_1 + r));
            } else {
                local_69 = true;
            }
            bool _e325 = local_69;
            if (_e325) {
                continue;
            }
            float h_3 = sqrt((h2_ + 9.0));
            float edge = (1.0 - (h2_ / (r * r)));
            uint _e336 = i_10;
            float own = luz_p[(33u + (2u * _e336))].w;
            keep = max(keep, ((own > 0.0) ? min((2.0 * edge), 1.0) : 0.0));
            float3 _e342 = glow;
            uint _e346 = i_10;
            float4 _e350 = luz_p[(33u + (2u * _e346))];
            glow = (_e342 + (clamp(_e350.xyz, (0.0).xxx, (1.0).xxx) * ((((edge * edge) * ((own > 0.0) ? own : 1.0)) * (atan(((reach_1 - along) / h_3)) + atan((along / h_3)))) / h_3)));
        }
    }
    float3 _e376 = glow;
    float _e380 = luz_p[26].w;
    float _e385 = luz_p[28].x;
    float _e387 = banks;
    glow = (((_e376 * _e380) * _e385) * lerp(1.0, _e387, 0.5));
    const float3 _e395 = gi_read(3u, 0u, 0u);
    float _e399 = luz_p[28].z;
    float _e404 = luz_p[28].w;
    float3 fog = min(((_e395 * _e399) + (_e404).xxx), (1.0).xxx);
    float3 over = (colour - fog);
    float3 c_7 = lerp(colour, fog, (amount * (1.0 - (keep * smoothstep(0.0, 0.25, max(over.x, max(over.y, over.z)))))));
    float3 _e414 = glow;
    float3 _e415 = glow;
    const float _e424 = rexao_ign(gid_13.x, gid_13.y);
    return ((c_7 + (((1.0).xxx - c_7) * (_e414 / ((1.0).xxx + _e415)))) + (((_e424 - 0.5) / 255.0)).xxx);
}

float3 luz_specks(uint3 gid_14, float depth_1, float3 colour_1)
{
    float3 light_1 = (0.0).xxx;
    uint i_11 = 0u;

    const uint _e8 = SCALE();
    float2 at_1 = ((float2(gid_14.xy) + (0.5).xx) / (float(_e8)).xx);
    float _e16 = luz_p[30].x;
    float _e25 = luz_p[30].y;
    uint tile = asuint(luz_map.Load(((naga_f2u32(_e16) + (naga_f2u32((at_1.y / 16.0)) * naga_f2u32(_e25))) + naga_f2u32((at_1.x / 16.0)))*4));
    uint2 loop_bound_3 = uint2(4294967295u, 4294967295u);
    bool loop_init_3 = true;
    while(true) {
        if (all(loop_bound_3 == uint2(0u, 0u))) { break; }
        loop_bound_3 -= uint2(loop_bound_3.y == 0u, 1u);
        if (!loop_init_3) {
            uint _e133 = i_11;
            i_11 = (_e133 + 1u);
        }
        loop_init_3 = false;
        uint _e41 = i_11;
        if ((_e41 < (tile & 255u))) {
        } else {
            break;
        }
        {
            float _e48 = luz_p[30].z;
            uint _e54 = i_11;
            uint _e57 = asuint(luz_map.Load(((tile >> 8u) + _e54)*4));
            uint k_7 = (naga_f2u32(_e48) + (8u * _e57));
            uint _e62 = asuint(luz_map.Load(k_7*4));
            uint _e68 = asuint(luz_map.Load((k_7 + 1u)*4));
            uint _e76 = asuint(luz_map.Load((k_7 + 3u)*4));
            uint _e82 = asuint(luz_map.Load((k_7 + 4u)*4));
            float2 off = ((at_1 - float2(asfloat(_e62), asfloat(_e68))) * float2(asfloat(_e76), asfloat(_e82)));
            float r2_ = dot(off, off);
            if ((r2_ >= 1.0)) {
                continue;
            }
            uint _e93 = asuint(luz_map.Load((k_7 + 2u)*4));
            float front = ((depth_1 <= 0.0) ? 1.0 : clamp(((depth_1 - asfloat(_e93)) * 4.0), 0.0, 1.0));
            float3 _e105 = light_1;
            uint _e110 = asuint(luz_map.Load((k_7 + 5u)*4));
            uint _e116 = asuint(luz_map.Load((k_7 + 6u)*4));
            uint _e122 = asuint(luz_map.Load((k_7 + 7u)*4));
            light_1 = (_e105 + (float3(asfloat(_e110), asfloat(_e116), asfloat(_e122)) * (((1.0 - r2_) * (1.0 - r2_)) * front)));
        }
    }
    float3 _e139 = light_1;
    return min((colour_1 + (((1.0).xxx - colour_1) * _e139)), (1.0).xxx);
}

uint2 naga_f2u32(float2 value) {
    return uint2(clamp(value, 0.0, 4294967000.0));
}

float3 luz_finish(uint3 gid_15, float d_5, float3 colour_2)
{
    float3 c_5 = (float3)0;
    bool local_70 = (bool)0;
    float3 g = (float3)0;

    c_5 = clamp((colour_2 / (255.0).xxx), (0.0).xxx, (1.0).xxx);
    float _e15 = luz_p[26].w;
    if ((_e15 > 0.0)) {
        float3 _e18 = c_5;
        const float3 _e19 = luz_fog(gid_15, d_5, _e18);
        c_5 = _e19;
    }
    float _e23 = luz_p[30].w;
    if ((_e23 > 0.0)) {
        float _e31 = luz_p[31].y;
        local_70 = (_e31 <= 0.0);
    } else {
        local_70 = false;
    }
    bool _e35 = local_70;
    if (_e35) {
        float3 _e36 = c_5;
        const float3 _e37 = luz_specks(gid_15, d_5, _e36);
        c_5 = _e37;
    }
    float _e41 = luz_p[24].x;
    if ((_e41 > 0.0)) {
        const uint _e45 = prm(9u);
        const uint _e54 = prm(10u);
        float2 last_1 = float2(float((naga_div((_e45 + 3u), 4u) - 1u)), float((naga_div((_e54 + 3u), 4u) - 1u)));
        float2 p_4 = clamp((((float2(gid_15.xy) + (0.5).xx) / (8.0).xx) - (0.5).xx), (0.0).xx, last_1);
        uint2 a_4 = naga_f2u32(p_4);
        uint2 b_4 = min((a_4 + (1u).xx), naga_f2u32(last_1));
        float2 f_1 = frac(p_4);
        const float3 _e87 = gi_read(9u, a_4.x, a_4.y);
        const float3 _e91 = gi_read(9u, b_4.x, a_4.y);
        const float3 _e97 = gi_read(9u, a_4.x, b_4.y);
        const float3 _e101 = gi_read(9u, b_4.x, b_4.y);
        float3 glow_1 = lerp(lerp(_e87, _e91, f_1.x), lerp(_e97, _e101, f_1.x), f_1.y);
        float _e109 = luz_p[24].x;
        float _e114 = luz_p[24].x;
        float3 amount_1 = ((glow_1 * _e109) / ((1.0).xxx + (glow_1 * _e114)));
        float3 _e120 = c_5;
        float3 _e121 = c_5;
        float _e127 = c_5.x;
        float _e129 = c_5.y;
        float _e131 = c_5.z;
        c_5 = (_e120 + ((((1.0).xxx - _e121) * amount_1) * (1.0 - max(_e127, max(_e129, _e131)))));
    }
    float _e141 = luz_p[24].z;
    if ((_e141 > 0.0)) {
        float3 _e144 = c_5;
        float l = clamp(dot(_e144, float3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
        float up = pow(l, 1.15);
        float l2_ = (up / max((up + (0.848 * pow((1.0 - l), 1.15))), 1e-5));
        float3 _e166 = c_5;
        g = lerp((l2_).xxx, (_e166 * (l2_ / max(l, 0.001))), 1.08);
        float3 _e174 = g;
        g = (_e174 * lerp(float3(0.96, 1.0, 1.05), float3(1.04, 1.0, 0.95), smoothstep(0.05, 0.6, l)));
        float3 _e188 = c_5;
        float3 _e189 = g;
        float _e193 = luz_p[24].z;
        c_5 = clamp(lerp(_e188, _e189, _e193), (0.0).xxx, (1.0).xxx);
    }
    float3 _e200 = c_5;
    return (_e200 * 255.0);
}

float luz_islope(uint x_9, uint y_9, bool down, float dc)
{
    float a_3 = 1000000000.0;
    float b_3 = 1000000000.0;
    bool local_71 = (bool)0;
    bool local_72 = (bool)0;

    uint ax_1 = (down ? 0u : 1u);
    uint ay_1 = (1u - ax_1);
    float inv_1 = (1.0 / dc);
    if ((x_9 >= ax_1)) {
        local_71 = (y_9 >= ay_1);
    } else {
        local_71 = false;
    }
    bool _e20 = local_71;
    if (_e20) {
        const float _e24 = rexao_get(0u, (x_9 - ax_1), (y_9 - ay_1));
        if ((_e24 > 0.0)) {
            a_3 = (inv_1 - (1.0 / _e24));
        }
    }
    const uint _e32 = prm(9u);
    if (((x_9 + ax_1) < _e32)) {
        const uint _e38 = prm(10u);
        local_72 = ((y_9 + ay_1) < _e38);
    } else {
        local_72 = false;
    }
    bool _e41 = local_72;
    if (_e41) {
        const float _e45 = rexao_get(0u, (x_9 + ax_1), (y_9 + ay_1));
        if ((_e45 > 0.0)) {
            b_3 = ((1.0 / _e45) - inv_1);
        }
    }
    float _e51 = b_3;
    float _e52 = a_3;
    float _e53 = a_3;
    float _e55 = b_3;
    float s_2 = ((abs(_e53) < abs(_e55)) ? _e52 : _e51);
    return ((abs(s_2) > 100000000.0) ? 0.0 : s_2);
}

uint3 naga_f2u32(float3 value) {
    return uint3(clamp(value, 0.0, 4294967000.0));
}

void luz_rt2_apply(uint3 gid_16, uint x_10, uint y_10, uint k_4, uint psm_2, float d_6)
{
    bool local_73 = (bool)0;
    bool local_74 = (bool)0;
    bool local_75 = (bool)0;
    bool local_76 = (bool)0;
    uint row = 0u;
    uint j_7 = 1u;
    float total_5 = 0.0;
    float weight_8 = 0.0;
    float3 direct_1 = (0.0).xxx;
    float shade_1 = 0.0;
    float3 bounce = (0.0).xxx;
    float bounce_weight = 0.0;
    float direct_weight_1 = 0.0;
    float2 slope_1 = (0.0).xx;
    uint j_8 = 0u;
    float3 shaded = (float3)0;
    float3 gain = (float3)0;
    uint i_12 = 0u;

    float _e9 = luz_p[24].x;
    if (!((_e9 > 0.0))) {
        float _e18 = luz_p[24].z;
        local_73 = (_e18 > 0.0);
    } else {
        local_73 = true;
    }
    bool _e22 = local_73;
    if (!(_e22)) {
        float _e29 = luz_p[26].w;
        local_74 = (_e29 > 0.0);
    } else {
        local_74 = true;
    }
    bool _e33 = local_74;
    if (!(_e33)) {
        float _e40 = luz_p[30].w;
        local_75 = (_e40 > 0.0);
    } else {
        local_75 = true;
    }
    bool finish = local_75;
    if (finish) {
        const uint _e48 = prm(0u);
        const uint _e50 = prm(1u);
        const uint _e51 = read_sample(psm_2, _e48, _e50, x_10, y_10, k_4);
        local_76 = ((_e51 & 16777215u) == 0u);
    } else {
        local_76 = false;
    }
    bool _e57 = local_76;
    if (_e57) {
        uint2 loop_bound_4 = uint2(4294967295u, 4294967295u);
        bool loop_init_4 = true;
        while(true) {
            if (all(loop_bound_4 == uint2(0u, 0u))) { break; }
            loop_bound_4 -= uint2(loop_bound_4.y == 0u, 1u);
            if (!loop_init_4) {
                uint _e81 = j_7;
                j_7 = (_e81 + 1u);
            }
            loop_init_4 = false;
            uint _e62 = j_7;
            if ((_e62 < 8u)) {
            } else {
                break;
            }
            {
                uint _e65 = row;
                const uint _e67 = prm(0u);
                const uint _e69 = prm(1u);
                const uint _e71 = prm(5u);
                const uint _e73 = prm(7u);
                uint _e74 = j_7;
                const uint _e79 = read_sample(psm_2, _e67, _e69, (_e71 + naga_div((_e73 * _e74), 8u)), y_10, k_4);
                row = (_e65 | _e79);
            }
        }
        uint _e84 = row;
        if (((_e84 & 16777215u) == 0u)) {
            return;
        }
    }
    if ((d_6 <= 0.0)) {
        if (finish) {
            const uint _e92 = prm(0u);
            const uint _e94 = prm(1u);
            const uint _e95 = read_sample(psm_2, _e92, _e94, x_10, y_10, k_4);
            const float3 _e110 = luz_finish(gid_16, d_6, float3(float((_e95 & 255u)), float(((_e95 >> 8u) & 255u)), float(((_e95 >> 16u) & 255u))));
            uint3 rgb_1 = naga_f2u32((_e110 + (0.5).xxx));
            const uint _e116 = prm(0u);
            const uint _e118 = prm(1u);
            write_sample(psm_2, _e116, _e118, x_10, y_10, k_4, ((((_e95 & 4278190080u) | rgb_1.x) | (rgb_1.y << 8u)) | (rgb_1.z << 16u)));
        }
        return;
    }
    const uint _e132 = prm(7u);
    const uint _e133 = SCALE();
    uint sw = (_e132 * _e133);
    const uint _e136 = prm(8u);
    const uint _e137 = SCALE();
    uint sh = (_e136 * _e137);
    const float _e140 = rexao_half_coord(gid_16.x, sw);
    const float _e142 = rexao_half_coord(gid_16.y, sh);
    uint x0_ = naga_f2u32(_e140);
    uint y0_ = naga_f2u32(_e142);
    const uint _e148 = prm(9u);
    uint x1_1 = min((x0_ + 1u), (_e148 - 1u));
    const uint _e155 = prm(10u);
    uint y1_1 = min((y0_ + 1u), (_e155 - 1u));
    float ax_2 = clamp((_e140 - float(x0_)), 0.0, 1.0);
    float ay_2 = clamp((_e142 - float(y0_)), 0.0, 1.0);
    float _e188 = luz_p[20].z;
    const float _e192 = rexao_depth_step(d_6);
    float limit_2 = max((min((0.02 * d_6), (0.5 * _e188)) + (2.0 * _e192)), 1e-6);
    uint nx = ((ax_2 > 0.5) ? x1_1 : x0_);
    uint ny = ((ay_2 > 0.5) ? y1_1 : y0_);
    const float _e207 = rexao_get(0u, nx, ny);
    if ((_e207 > 0.0)) {
        const float _e214 = luz_islope(nx, ny, false, _e207);
        const float _e216 = luz_islope(nx, ny, true, _e207);
        slope_1 = float2(_e214, _e216);
    }
    uint2 loop_bound_5 = uint2(4294967295u, 4294967295u);
    bool loop_init_5 = true;
    while(true) {
        if (all(loop_bound_5 == uint2(0u, 0u))) { break; }
        loop_bound_5 -= uint2(loop_bound_5.y == 0u, 1u);
        if (!loop_init_5) {
            uint _e345 = j_8;
            j_8 = (_e345 + 1u);
        }
        loop_init_5 = false;
        uint _e220 = j_8;
        if ((_e220 < 4u)) {
        } else {
            break;
        }
        {
            uint _e223 = j_8;
            uint qx = (((_e223 & 1u) != 0u) ? x1_1 : x0_);
            uint _e229 = j_8;
            uint qy = (((_e229 & 2u) != 0u) ? y1_1 : y0_);
            uint _e237 = j_8;
            uint _e245 = j_8;
            float bw_2 = ((((_e237 & 1u) != 0u) ? ax_2 : (1.0 - ax_2)) * (((_e245 & 2u) != 0u) ? ay_2 : (1.0 - ay_2)));
            const float _e253 = rexao_get(0u, qx, qy);
            if ((_e253 <= 0.0)) {
                continue;
            }
            const float _e257 = rexao_get(12u, qx, qy);
            float w_4 = ((_e257 >= 0.0) ? (bw_2 * max(0.0, (1.0 - (abs((_e253 - d_6)) / limit_2)))) : 0.0);
            float _e270 = total_5;
            total_5 = (_e270 + ((1.0 - _e257) * w_4));
            const float _e276 = rexao_get(8u, qx, qy);
            float known = (((asuint(_e276) & 536870912u) != 0u) ? 0.0 : 1.0);
            float _e290 = slope_1.x;
            float _e296 = slope_1.y;
            float want = (1.0 / max((((1.0 / d_6) + ((float(qx) - _e140) * _e290)) + ((float(qy) - _e142) * _e296)), 1e-5));
            float wd = ((bw_2 * known) * max(0.0, (1.0 - (abs((_e253 - want)) / limit_2))));
            float3 _e312 = direct_1;
            const float3 _e314 = gi_read(8u, qx, qy);
            direct_1 = (_e312 + (_e314 * wd));
            float _e317 = shade_1;
            const float _e319 = rexao_get(15u, qx, qy);
            shade_1 = (_e317 + (_e319 * wd));
            float _e322 = direct_weight_1;
            direct_weight_1 = (_e322 + wd);
            float _e324 = weight_8;
            weight_8 = (_e324 + w_4);
            float wb_1 = ((_e257 >= 0.0) ? (bw_2 * max(0.01, (1.0 - (abs((_e253 - want)) / limit_2)))) : 0.0);
            float3 _e338 = bounce;
            const float3 _e340 = gi_read(10u, qx, qy);
            bounce = (_e338 + (_e340 * wb_1));
            float _e343 = bounce_weight;
            bounce_weight = (_e343 + wb_1);
        }
    }
    float intensity = luz_p[20].y;
    const float _e353 = rexao_f(21u);
    const float _e355 = rexao_f(22u);
    float fade = (1.0 - smoothstep(_e353, _e355, d_6));
    float _e359 = total_5;
    float _e360 = weight_8;
    float ao_2 = (1.0 - (((_e359 / max(_e360, 0.5)) * intensity) * fade));
    float3 _e368 = direct_1;
    float _e369 = direct_weight_1;
    direct_1 = (_e368 * (fade / max(_e369, 0.05)));
    float _e374 = shade_1;
    float _e375 = direct_weight_1;
    shade_1 = (_e374 * (fade / max(_e375, 0.05)));
    float3 _e380 = bounce;
    float _e381 = bounce_weight;
    bounce = (_e380 * (fade / max(_e381, 0.0005)));
    const uint _e387 = prm(0u);
    const uint _e389 = prm(1u);
    const uint _e390 = read_sample(psm_2, _e387, _e389, x_10, y_10, k_4);
    float3 rgb_2 = float3(float((_e390 & 255u)), float(((_e390 >> 8u) & 255u)), float(((_e390 >> 16u) & 255u)));
    float luma = dot(rgb_2, float3(0.2126, 0.7152, 0.0722));
    float dark = (smoothstep(4.0, 20.0, luma) * (1.0 - smoothstep(35.0, 90.0, luma)));
    float occ_2 = (1.0 - ao_2);
    float contact = (1.0 - smoothstep(0.05, 0.3, occ_2));
    shaded = (rgb_2 * (1.0 - (occ_2 * (1.0 + ((0.45 * dark) * contact)))));
    float3 _e436 = shaded;
    float _e437 = shade_1;
    shaded = (_e436 * (1.0 - _e437));
    float _e444 = luz_p[22].x;
    float _e450 = luz_p[22].x;
    float _e455 = shade_1;
    float bounced = (min(_e444, 1.0) + (max((_e450 - 1.0), 0.0) * (1.0 - smoothstep(0.0, 0.25, max(_e455, (1.0 - ao_2))))));
    float3 _e467 = direct_1;
    gain = (LUZ_LAMP_GAIN * _e467);
    float _e473 = luz_p[22].x;
    if ((_e473 > 0.0)) {
        float3 _e476 = gain;
        float3 _e480 = bounce;
        float3 _e484 = bounce;
        gain = (_e476 + ((((LUZ_BOUNCE_GAIN * bounced) * intensity) * _e480) / ((1.0).xxx + (4.0 * _e484))));
    }
    float _e493 = luz_p[31].x;
    if ((_e493 > 0.0)) {
        const uint _e496 = SCALE();
        float s_3 = float(_e496);
        const uint _e499 = prm(5u);
        const float _e502 = rexao_f(52u);
        const uint _e505 = prm(6u);
        const float _e508 = rexao_f(53u);
        float2 at_2 = (((float2((float(_e499) + _e502), (float(_e505) + _e508)) + ((float2(gid_16.xy) + (0.5).xx) / (s_3).xx)) - (0.5).xx) - (2048.0).xx);
        const float _e526 = rexao_f(49u);
        const float _e528 = rexao_f(50u);
        const float _e530 = rexao_f(51u);
        const float _e534 = rexao_f(20u);
        const float _e538 = rexao_f(62u);
        const float3 _e542 = luz_to_world(float3((at_2.x / _e534), (at_2.y / _e538), 1.0));
        float3 w_5 = (float3(_e526, _e528, _e530) + (_e542 * d_6));
        uint2 loop_bound_6 = uint2(4294967295u, 4294967295u);
        bool loop_init_6 = true;
        while(true) {
            if (all(loop_bound_6 == uint2(0u, 0u))) { break; }
            loop_bound_6 -= uint2(loop_bound_6.y == 0u, 1u);
            if (!loop_init_6) {
                uint _e594 = i_12;
                i_12 = (_e594 + 1u);
            }
            loop_init_6 = false;
            uint _e547 = i_12;
            float _e551 = luz_p[31].x;
            if ((_e547 < naga_f2u32(_e551))) {
            } else {
                break;
            }
            {
                uint _e557 = i_12;
                float4 _e561 = luz_p[(80u + (2u * _e557))];
                uint _e568 = i_12;
                float _e573 = luz_p[(80u + (2u * _e568))].w;
                float near = (1.0 - smoothstep(0.4, 1.0, (length((_e561.xyz - w_5)) / _e573)));
                float3 _e580 = gain;
                uint _e585 = i_12;
                float4 _e589 = luz_p[(81u + (2u * _e585))];
                gain = max(_e580, ((LUZ_LAMP_GAIN * _e589.xyz) * near));
            }
        }
    }
    float3 _e597 = gain;
    float3 added = (rgb_2 * _e597);
    float3 _e599 = shaded;
    float3 _e602 = shaded;
    shaded = (_e599 + (((255.0).xxx - _e602) * (added / (added + (255.0).xxx))));
    if (finish) {
        float3 _e610 = shaded;
        const float3 _e611 = luz_finish(gid_16, d_6, _e610);
        shaded = _e611;
    }
    float3 _e612 = shaded;
    uint3 out_rgb = naga_f2u32((clamp(_e612, (0.0).xxx, (255.0).xxx) + (0.5).xxx));
    uint o_2 = ((((_e390 & 4278190080u) | out_rgb.x) | (out_rgb.y << 8u)) | (out_rgb.z << 16u));
    if ((o_2 != _e390)) {
        const uint _e636 = prm(0u);
        const uint _e638 = prm(1u);
        write_sample(psm_2, _e636, _e638, x_10, y_10, k_4, o_2);
        return;
    } else {
        return;
    }
}

void gi_store(uint plane_5, uint x_11, uint y_11, float3 light_2)
{
    uint3 v_5 = naga_f2u32(((clamp(light_2, (0.0).xxx, (1.0).xxx) * float3(1023.0, 1023.0, 511.0)) + (0.5).xxx));
    rexao_put(plane_5, x_11, y_11, asfloat((((1073741824u | v_5.x) | (v_5.y << 10u)) | (v_5.z << 20u))));
    return;
}

void luz_fog_colour()
{
    float4 far = (0.0).xxxx;
    uint i_13 = 0u;

    uint2 loop_bound_7 = uint2(4294967295u, 4294967295u);
    bool loop_init_7 = true;
    while(true) {
        if (all(loop_bound_7 == uint2(0u, 0u))) { break; }
        loop_bound_7 -= uint2(loop_bound_7.y == 0u, 1u);
        if (!loop_init_7) {
            uint _e83 = i_13;
            i_13 = (_e83 + 1u);
        }
        loop_init_7 = false;
        uint _e5 = i_13;
        if ((_e5 < 384u)) {
        } else {
            break;
        }
        {
            uint _e9 = i_13;
            const uint _e16 = prm(9u);
            uint _e21 = i_13;
            const uint _e28 = prm(10u);
            uint2 h_4 = uint2(naga_div((((2u * naga_mod(_e9, 24u)) + 1u) * _e16), 48u), naga_div((((2u * naga_div(_e21, 24u)) + 1u) * _e28), 32u));
            const float _e36 = rexao_get(0u, h_4.x, h_4.y);
            uint2 q_2 = (h_4 * 2u);
            const uint _e40 = prm(2u);
            const uint _e42 = prm(0u);
            const uint _e44 = prm(1u);
            const uint _e46 = prm(5u);
            const uint _e48 = SCALE();
            const uint _e52 = prm(6u);
            const uint _e54 = SCALE();
            const uint _e58 = SCALE();
            const uint _e60 = SCALE();
            const uint _e63 = SCALE();
            const uint _e66 = read_sample(_e40, _e42, _e44, (_e46 + naga_div(q_2.x, _e48)), (_e52 + naga_div(q_2.y, _e54)), ((naga_mod(q_2.y, _e58) * _e60) + naga_mod(q_2.x, _e63)));
            float4 _e67 = far;
            far = (_e67 + (float4((float4(_e66 & 0xFF, _e66 >> 8 & 0xFF, _e66 >> 16 & 0xFF, _e66 >> 24) / 255.0).xyz, 1.0) * ((_e36 <= 0.0) ? 1.0 : (0.02 + smoothstep(40.0, 200.0, _e36)))));
        }
    }
    float4 _e86 = far;
    float _e89 = far.w;
    float3 now = (_e86.xyz / (_e89).xxx);
    const float _e95 = rexao_get(3u, 0u, 0u);
    uint old = asuint(_e95);
    const float3 _e100 = gi_unpack(old);
    gi_store(3u, 0u, 0u, (((old & 3221225472u) == 1073741824u) ? lerp(_e100, now, 0.06) : now));
    return;
}

float3 luz_wpos(uint hx_5, uint hy_5, float d_7)
{
    const uint _e3 = SCALE();
    float s_4 = float(_e3);
    const uint _e6 = prm(5u);
    const float _e18 = rexao_f(52u);
    float px_1 = (((float(_e6) + (float(((2u * hx_5) + 1u)) / s_4)) - 0.5) + _e18);
    const uint _e21 = prm(6u);
    const float _e33 = rexao_f(53u);
    float py_1 = (((float(_e21) + (float(((2u * hy_5) + 1u)) / s_4)) - 0.5) + _e33);
    const float _e38 = rexao_f(20u);
    const float _e44 = rexao_f(62u);
    float3 view = float3((((px_1 - 2048.0) / _e38) * d_7), (((py_1 - 2048.0) / _e44) * d_7), d_7);
    const float _e49 = rexao_f(49u);
    const float _e51 = rexao_f(50u);
    const float _e53 = rexao_f(51u);
    const float3 _e55 = luz_to_world(view);
    return (float3(_e49, _e51, _e53) + _e55);
}

float3 luz_disk(float3 axis, uint j_9, uint rays, float e1_, float e2_)
{
    float3 up_1 = ((abs(axis.y) > 0.9) ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0));
    float3 t1_ = normalize(cross(up_1, axis));
    float3 t2_ = cross(axis, t1_);
    float r_1 = sqrt(((float(j_9) + e1_) / float(rays)));
    float a_5 = (6.2831855 * (e2_ + (0.618034 * float(j_9))));
    return (((t1_ * cos(a_5)) + (t2_ * sin(a_5))) * r_1);
}

float luz_word(uint i_14)
{
    uint _e3 = asuint(luz_map.Load(i_14*4));
    return asfloat(_e3);
}

bool luz_bvh_hit(uint base, float3 o_1, float3 dir, float tmax)
{
    uint stack[64] = (uint[64])0;
    uint sp = 0u;
    uint node = 0u;
    bool descend = (bool)0;
    uint i_15 = (uint)0;
    bool local_77 = (bool)0;
    bool local_78 = (bool)0;
    bool local_79 = (bool)0;

    uint _e6 = asuint(luz_map.Load(base*4));
    if ((_e6 == 0u)) {
        return false;
    }
    uint _e14 = asuint(luz_map.Load((base + 1u)*4));
    uint nodes = (base + _e14);
    uint _e20 = asuint(luz_map.Load((base + 2u)*4));
    uint tris = (base + _e20);
    float3 safe = ((abs(dir) < (1e-20).xxx) ? (1e-20).xxx : dir);
    float3 inv_2 = ((1.0).xxx / safe);
    uint2 loop_bound_8 = uint2(4294967295u, 4294967295u);
    while(true) {
        if (all(loop_bound_8 == uint2(0u, 0u))) { break; }
        loop_bound_8 -= uint2(loop_bound_8.y == 0u, 1u);
        uint _e39 = luz_visits;
        luz_visits = (_e39 + 1u);
        uint _e43 = luz_visits;
        if ((_e43 > LUZ_BVH_CAP)) {
            return false;
        }
        uint _e47 = node;
        uint b_5 = (nodes + (_e47 * 8u));
        const float _e51 = luz_word(b_5);
        const float _e54 = luz_word((b_5 + 1u));
        const float _e57 = luz_word((b_5 + 2u));
        float3 lo_1 = float3(_e51, _e54, _e57);
        const float _e61 = luz_word((b_5 + 4u));
        const float _e64 = luz_word((b_5 + 5u));
        const float _e67 = luz_word((b_5 + 6u));
        float3 hi_1 = float3(_e61, _e64, _e67);
        float3 t0_ = ((lo_1 - o_1) * inv_2);
        float3 t1_1 = ((hi_1 - o_1) * inv_2);
        float3 tn = min(t0_, t1_1);
        float3 tf = max(t0_, t1_1);
        float enter = max(max(tn.x, tn.y), max(tn.z, 0.0));
        float leave = min(min(tf.x, tf.y), min(tf.z, tmax));
        descend = false;
        if ((enter <= leave)) {
            uint a_6 = asuint(luz_map.Load((b_5 + 3u)*4));
            uint c_8 = asuint(luz_map.Load((b_5 + 7u)*4));
            if (((a_6 & 2147483648u) != 0u)) {
                uint first = (a_6 & 2147483647u);
                i_15 = 0u;
                uint2 loop_bound_9 = uint2(4294967295u, 4294967295u);
                bool loop_init_8 = true;
                while(true) {
                    if (all(loop_bound_9 == uint2(0u, 0u))) { break; }
                    loop_bound_9 -= uint2(loop_bound_9.y == 0u, 1u);
                    if (!loop_init_8) {
                        uint _e186 = i_15;
                        i_15 = (_e186 + 1u);
                    }
                    loop_init_8 = false;
                    uint _e109 = i_15;
                    if ((_e109 < c_8)) {
                    } else {
                        break;
                    }
                    {
                        uint _e111 = i_15;
                        uint t_4 = (tris + ((first + _e111) * 9u));
                        const float _e116 = luz_word(t_4);
                        const float _e119 = luz_word((t_4 + 1u));
                        const float _e122 = luz_word((t_4 + 2u));
                        float3 v0_ = float3(_e116, _e119, _e122);
                        const float _e126 = luz_word((t_4 + 3u));
                        const float _e129 = luz_word((t_4 + 4u));
                        const float _e132 = luz_word((t_4 + 5u));
                        float3 e1_1 = float3(_e126, _e129, _e132);
                        const float _e136 = luz_word((t_4 + 6u));
                        const float _e139 = luz_word((t_4 + 7u));
                        const float _e142 = luz_word((t_4 + 8u));
                        float3 e2_1 = float3(_e136, _e139, _e142);
                        float3 pv = cross(dir, e2_1);
                        float det = dot(e1_1, pv);
                        if ((abs(det) < 1e-12)) {
                            continue;
                        }
                        float id = (1.0 / det);
                        float3 tv = (o_1 - v0_);
                        float u_2 = (dot(tv, pv) * id);
                        if (!((u_2 < 0.0))) {
                            local_77 = (u_2 > 1.0);
                        } else {
                            local_77 = true;
                        }
                        bool _e162 = local_77;
                        if (_e162) {
                            continue;
                        }
                        float3 qv = cross(tv, e1_1);
                        float v_6 = (dot(dir, qv) * id);
                        if (!((v_6 < 0.0))) {
                            local_78 = ((u_2 + v_6) > 1.0);
                        } else {
                            local_78 = true;
                        }
                        bool _e175 = local_78;
                        if (_e175) {
                            continue;
                        }
                        float th = (dot(e2_1, qv) * id);
                        if ((th > 0.0)) {
                            local_79 = (th < tmax);
                        } else {
                            local_79 = false;
                        }
                        bool _e184 = local_79;
                        if (_e184) {
                            return true;
                        }
                    }
                }
            } else {
                uint _e189 = sp;
                if ((_e189 < 63u)) {
                    uint _e192 = sp;
                    stack[min(uint(_e192), 63u)] = c_8;
                    uint _e194 = sp;
                    sp = (_e194 + 1u);
                    node = a_6;
                    descend = true;
                }
            }
        }
        bool _e198 = descend;
        if (!(_e198)) {
            uint _e200 = sp;
            if ((_e200 == 0u)) {
                return false;
            }
            uint _e204 = sp;
            sp = (_e204 - 1u);
            uint _e207 = sp;
            uint _e209 = stack[min(uint(_e207), 63u)];
            node = _e209;
        }
    }
    return false;
}

void luz_rt2_direct(uint x_12, uint y_12)
{
    bool local_80 = (bool)0;
    float3 lighting = (0.0).xxx;
    float val[32] = (float[32])0;
    float lamp_top = 0.0;
    uint i_16 = 0u;
    float top = (float)0;
    float second = 0.0;
    uint best = 0u;
    uint i_17 = 0u;
    float sun_share = (float)0;
    float shade_2 = 0.0;
    uint i_18 = 0u;
    float lit_ = (float)0;
    uint rank = (uint)0;
    uint k_5 = (uint)0;
    bool local_81 = (bool)0;
    bool local_82 = (bool)0;
    bool local_83 = (bool)0;
    bool local_84 = (bool)0;
    bool local_85 = (bool)0;
    float open = (float)0;
    float free = (float)0;
    uint j_10 = (uint)0;
    bool local_86 = (bool)0;
    bool local_87 = (bool)0;
    bool local_88 = (bool)0;
    bool local_89 = (bool)0;
    bool local_90 = (bool)0;
    float lit_1 = 0.0;
    uint j_11 = 0u;

    const uint _e3 = prm(9u);
    const uint _e5 = prm(10u);
    gi_store(8u, x_12, y_12, (0.0).xxx);
    rexao_put(14u, x_12, y_12, 0.0);
    rexao_put(15u, x_12, y_12, 0.0);
    const float _e14 = rexao_get(0u, x_12, y_12);
    if ((_e14 <= 0.0)) {
        return;
    }
    const float3 _e19 = rexao_pos(float(x_12), float(y_12), _e14);
    const float3 _e20 = rexao_cell_normal(x_12, y_12, _e3, _e5, _e14, _e19);
    if ((dot(_e20, _e20) == 0.0)) {
        return;
    }
    const uint _e25 = SCALE();
    const uint _e29 = prm(15u);
    if ((_e29 == 2u)) {
        const uint _e35 = prm(14u);
        local_80 = ((_e35 & 1u) != 0u);
    } else {
        local_80 = false;
    }
    bool _e41 = local_80;
    uint shift = (_e41 ? naga_div(_e25, 4u) : 0u);
    uint row_1 = (y_12 - min(y_12, shift));
    const float _e45 = rexao_ign(x_12, row_1);
    const float _e50 = rexao_ign((row_1 + 37u), (x_12 + 91u));
    const float _e52 = rexao_f(20u);
    const uint _e53 = SCALE();
    float cell_2 = (_e14 / ((_e52 * float(_e53)) * 0.5));
    const float3 _e59 = luz_to_world(_e20);
    const float3 _e60 = luz_wpos(x_12, y_12, _e14);
    float _e64 = luz_p[21].y;
    float3 o_3 = (_e60 + (_e59 * max(_e64, (2.0 * cell_2))));
    float _e73 = luz_p[22].y;
    uint rays_1 = naga_f2u32(_e73);
    luz_visits = 0u;
    float _e83 = luz_p[4].w;
    uint count_2 = min(naga_f2u32(_e83), 32u);
    uint2 loop_bound_10 = uint2(4294967295u, 4294967295u);
    bool loop_init_9 = true;
    while(true) {
        if (all(loop_bound_10 == uint2(0u, 0u))) { break; }
        loop_bound_10 -= uint2(loop_bound_10.y == 0u, 1u);
        if (!loop_init_9) {
            uint _e161 = i_16;
            i_16 = (_e161 + 1u);
        }
        loop_init_9 = false;
        uint _e91 = i_16;
        if ((_e91 < count_2)) {
        } else {
            break;
        }
        {
            uint _e93 = i_16;
            val[min(uint(_e93), 31u)] = 0.0;
            uint _e99 = i_16;
            float4 _e103 = luz_p[(32u + (2u * _e99))];
            float3 lv = (_e103.xyz - _e60);
            uint _e110 = i_16;
            float _e115 = luz_p[(32u + (2u * _e110))].w;
            float r_2 = (length(lv) / _e115);
            if ((r_2 < 1.0)) {
                float power = ((0.82 * (1.0 - smoothstep(0.0, 1.0, r_2))) / (1.0 + ((2.0 * r_2) * r_2)));
                uint _e135 = i_16;
                float glow_2 = luz_p[(33u + (2u * _e135))].w;
                float facing = (dot(_e59, lv) / max(length(lv), 0.001));
                uint _e146 = i_16;
                val[min(uint(_e146), 31u)] = (power * ((glow_2 > 0.0) ? ((glow_2 * max((facing + 0.5), 0.0)) / 1.5) : max(facing, 0.0)));
            }
        }
    }
    float _e167 = luz_p[21].w;
    uint lamps = naga_f2u32(_e167);
    float4 _e171 = luz_p[2];
    float3 to_sun = -(normalize(_e171.xyz));
    float _e181 = luz_p[3].w;
    float diffuse = ((_e181 > 0.5) ? max(dot(_e59, to_sun), 0.0) : 0.0);
    float4 _e188 = luz_p[23];
    float3 sun_rgb = clamp(_e188.xyz, (0.0).xxx, (1.0).xxx);
    top = ((0.48 * diffuse) * max(sun_rgb.x, max(sun_rgb.y, sun_rgb.z)));
    uint2 loop_bound_11 = uint2(4294967295u, 4294967295u);
    bool loop_init_10 = true;
    while(true) {
        if (all(loop_bound_11 == uint2(0u, 0u))) { break; }
        loop_bound_11 -= uint2(loop_bound_11.y == 0u, 1u);
        if (!loop_init_10) {
            uint _e243 = i_17;
            i_17 = (_e243 + 1u);
        }
        loop_init_10 = false;
        uint _e210 = i_17;
        if ((_e210 < count_2)) {
        } else {
            break;
        }
        {
            uint _e215 = i_17;
            float4 _e219 = luz_p[(33u + (2u * _e215))];
            float3 rgb_3 = clamp(_e219.xyz, (0.0).xxx, (1.0).xxx);
            uint _e226 = i_17;
            float _e228 = val[min(uint(_e226), 31u)];
            float shine = (_e228 * max(rgb_3.x, max(rgb_3.y, rgb_3.z)));
            float _e235 = top;
            if ((shine > _e235)) {
                float _e237 = top;
                second = _e237;
                top = shine;
                uint _e238 = i_17;
                best = (_e238 + 1u);
            } else {
                float _e241 = second;
                second = max(_e241, shine);
            }
        }
    }
    float _e246 = top;
    float _e247 = top;
    float _e248 = second;
    float lead = smoothstep(0.5, 0.55, (_e246 / max((_e247 + _e248), 0.0001)));
    float _e259 = luz_p[25].w;
    float4 _e262 = luz_p[25];
    float close = (_e259 * (1.0 - smoothstep(9.0, 15.0, length((_e60 - _e262.xyz)))));
    float _e275 = luz_p[26].x;
    uint chosen = naga_f2u32(_e275);
    uint _e277 = best;
    float _e285 = luz_p[26].y;
    sun_share = lerp(((_e277 == 0u) ? lead : 0.0), ((chosen == 0u) ? _e285 : 0.0), close);
    uint2 loop_bound_12 = uint2(4294967295u, 4294967295u);
    bool loop_init_11 = true;
    while(true) {
        if (all(loop_bound_12 == uint2(0u, 0u))) { break; }
        loop_bound_12 -= uint2(loop_bound_12.y == 0u, 1u);
        if (!loop_init_11) {
            uint _e576 = i_18;
            i_18 = (_e576 + 1u);
        }
        loop_init_11 = false;
        uint _e296 = i_18;
        if ((_e296 < count_2)) {
        } else {
            break;
        }
        {
            uint _e298 = i_18;
            float _e300 = val[min(uint(_e298), 31u)];
            if ((_e300 <= 0.0)) {
                continue;
            }
            uint _e306 = i_18;
            float4 _e310 = luz_p[(33u + (2u * _e306))];
            float3 rgb_4 = clamp(_e310.xyz, (0.0).xxx, (1.0).xxx);
            uint _e317 = i_18;
            float _e319 = val[min(uint(_e317), 31u)];
            float shine_1 = (_e319 * max(rgb_4.x, max(rgb_4.y, rgb_4.z)));
            uint _e329 = i_18;
            float glow_3 = luz_p[(33u + (2u * _e329))].w;
            uint _e335 = best;
            uint _e336 = i_18;
            float _e345 = luz_p[26].y;
            uint _e346 = i_18;
            float share = lerp(((_e335 == (_e336 + 1u)) ? lead : 0.0), ((chosen == (_e346 + 1u)) ? _e345 : 0.0), close);
            lit_ = 1.0;
            float _e358 = luz_p[22].z;
            if ((shine_1 > _e358)) {
                uint _e363 = i_18;
                float4 _e367 = luz_p[(32u + (2u * _e363))];
                float3 lp = _e367.xyz;
                float3 axis_1 = normalize((lp - o_3));
                rank = 0u;
                k_5 = 0u;
                uint2 loop_bound_13 = uint2(4294967295u, 4294967295u);
                bool loop_init_12 = true;
                while(true) {
                    if (all(loop_bound_13 == uint2(0u, 0u))) { break; }
                    loop_bound_13 -= uint2(loop_bound_13.y == 0u, 1u);
                    if (!loop_init_12) {
                        uint _e423 = k_5;
                        k_5 = (_e423 + 1u);
                    }
                    loop_init_12 = false;
                    uint _e375 = k_5;
                    if ((_e375 < count_2)) {
                    } else {
                        break;
                    }
                    {
                        uint _e377 = rank;
                        uint _e383 = k_5;
                        float _e388 = luz_p[(33u + (2u * _e383))].w;
                        if ((_e388 <= 0.0)) {
                            uint _e393 = k_5;
                            float _e395 = val[min(uint(_e393), 31u)];
                            uint _e396 = i_18;
                            float _e398 = val[min(uint(_e396), 31u)];
                            if (!((_e395 > _e398))) {
                                uint _e403 = k_5;
                                float _e405 = val[min(uint(_e403), 31u)];
                                uint _e406 = i_18;
                                float _e408 = val[min(uint(_e406), 31u)];
                                if ((_e405 == _e408)) {
                                    uint _e412 = k_5;
                                    uint _e413 = i_18;
                                    local_83 = (_e412 < _e413);
                                } else {
                                    local_83 = false;
                                }
                                bool _e416 = local_83;
                                local_82 = _e416;
                            } else {
                                local_82 = true;
                            }
                            bool _e418 = local_82;
                            local_81 = _e418;
                        } else {
                            local_81 = false;
                        }
                        bool _e420 = local_81;
                        rank = (_e377 + (_e420 ? 1u : 0u));
                    }
                }
                if ((glow_3 <= 0.0)) {
                    uint _e430 = rank;
                    if (!((_e430 < lamps))) {
                        local_85 = (share > 0.0);
                    } else {
                        local_85 = true;
                    }
                    bool _e438 = local_85;
                    local_84 = _e438;
                } else {
                    local_84 = false;
                }
                bool walls = local_84;
                float _e444 = luz_p[21].z;
                float _e448 = luz_p[26].z;
                float stop = ((glow_3 > 0.0) ? _e448 : _e444);
                open = 0.0;
                free = 0.0;
                j_10 = 0u;
                uint2 loop_bound_14 = uint2(4294967295u, 4294967295u);
                bool loop_init_13 = true;
                while(true) {
                    if (all(loop_bound_14 == uint2(0u, 0u))) { break; }
                    loop_bound_14 -= uint2(loop_bound_14.y == 0u, 1u);
                    if (!loop_init_13) {
                        uint _e523 = j_10;
                        j_10 = (_e523 + 1u);
                    }
                    loop_init_13 = false;
                    uint _e458 = j_10;
                    if ((_e458 < rays_1)) {
                    } else {
                        break;
                    }
                    {
                        uint _e460 = j_10;
                        const float3 _e461 = luz_disk(axis_1, _e460, rays_1, _e50, _e45);
                        float _e465 = luz_p[20].w;
                        float3 dir_2 = ((lp + (_e461 * _e465)) - o_3);
                        float tmax_1 = (1.0 - (stop / max(length(dir_2), 0.001)));
                        float _e475 = open;
                        if (walls) {
                            local_86 = (tmax_1 > 0.0);
                        } else {
                            local_86 = false;
                        }
                        bool _e481 = local_86;
                        if (_e481) {
                            uint _e486 = asuint(luz_map.Load(16));
                            float _e490 = luz_p[21].y;
                            const bool _e497 = luz_bvh_hit(_e486, (o_3 + (_e59 * max((1.0 - _e490), 0.0))), dir_2, tmax_1);
                            local_87 = _e497;
                        } else {
                            local_87 = false;
                        }
                        bool _e499 = local_87;
                        open = (_e475 + (_e499 ? 0.0 : 1.0));
                        float _e504 = free;
                        if ((share > 0.0)) {
                            local_88 = (tmax_1 > 0.0);
                        } else {
                            local_88 = false;
                        }
                        bool _e512 = local_88;
                        if (_e512) {
                            const bool _e516 = luz_bvh_hit(0u, o_3, dir_2, tmax_1);
                            local_89 = _e516;
                        } else {
                            local_89 = false;
                        }
                        bool _e518 = local_89;
                        free = (_e504 + (_e518 ? 0.0 : 1.0));
                    }
                }
                float _e526 = open;
                open = (_e526 / float(rays_1));
                float _e529 = free;
                float hidden = ((share * (1.0 - (_e529 / float(rays_1)))) * ((glow_3 > 0.0) ? smoothstep(0.0, 0.3, dot(_e59, axis_1)) : 1.0));
                float _e544 = sun_share;
                float _e545 = open;
                sun_share = max(_e544, (share * (1.0 - _e545)));
                float _e550 = open;
                lit_ = (_e550 * (1.0 - hidden));
                float _e554 = shade_2;
                shade_2 = max(_e554, ((glow_3 > 0.0) ? ((hidden * LUZ_SUN_SHADE) * clamp((4.0 * shine_1), 0.0, 1.0)) : 0.0));
            }
            float3 _e568 = lighting;
            uint _e569 = i_18;
            float _e571 = val[min(uint(_e569), 31u)];
            float _e572 = lit_;
            lighting = (_e568 + (rgb_4 * (_e571 * _e572)));
        }
    }
    if ((diffuse > 0.0)) {
        float _e583 = sun_share;
        local_90 = (_e583 > 0.0);
    } else {
        local_90 = false;
    }
    bool _e587 = local_90;
    if (_e587) {
        uint2 loop_bound_15 = uint2(4294967295u, 4294967295u);
        bool loop_init_14 = true;
        while(true) {
            if (all(loop_bound_15 == uint2(0u, 0u))) { break; }
            loop_bound_15 -= uint2(loop_bound_15.y == 0u, 1u);
            if (!loop_init_14) {
                uint _e611 = j_11;
                j_11 = (_e611 + 1u);
            }
            loop_init_14 = false;
            uint _e592 = j_11;
            if ((_e592 < rays_1)) {
            } else {
                break;
            }
            {
                uint _e594 = j_11;
                const float3 _e595 = luz_disk(to_sun, _e594, rays_1, _e50, _e45);
                float _e599 = luz_p[21].x;
                float3 dir_3 = normalize((to_sun + (_e595 * _e599)));
                float _e603 = lit_1;
                const bool _e606 = luz_bvh_hit(0u, o_3, dir_3, 40.0);
                lit_1 = (_e603 + (_e606 ? 0.0 : 1.0));
            }
        }
        float _e614 = shade_2;
        float _e615 = sun_share;
        float _e616 = lit_1;
        shade_2 = max(_e614, (((_e615 * (1.0 - (_e616 / float(rays_1)))) * LUZ_SUN_SHADE) * smoothstep(0.0, 0.3, diffuse)));
    }
    float _e630 = shade_2;
    rexao_put(15u, x_12, y_12, _e630);
    float3 _e632 = lighting;
    gi_store(8u, x_12, y_12, _e632);
    uint _e635 = luz_visits;
    uint _e638 = luz_visits;
    rexao_put(14u, x_12, y_12, ((_e638 > LUZ_BVH_CAP) ? -1.0 : float(_e635)));
    return;
}

float3 gi_source(uint2 pixel_1)
{
    uint2 s_5 = (pixel_1 * 2u);
    const uint _e4 = SCALE();
    const uint _e6 = SCALE();
    const uint _e9 = SCALE();
    uint k_8 = ((naga_mod(s_5.y, _e4) * _e6) + naga_mod(s_5.x, _e9));
    const uint _e13 = prm(2u);
    const uint _e15 = prm(0u);
    const uint _e17 = prm(1u);
    const uint _e19 = prm(5u);
    const uint _e21 = SCALE();
    const uint _e25 = prm(6u);
    const uint _e27 = SCALE();
    const uint _e30 = read_sample(_e13, _e15, _e17, (_e19 + naga_div(s_5.x, _e21)), (_e25 + naga_div(s_5.y, _e27)), k_8);
    float3 rgb_5 = (float4(_e30 & 0xFF, _e30 >> 8 & 0xFF, _e30 >> 16 & 0xFF, _e30 >> 24) / 255.0).xyz;
    float peak = max(rgb_5.x, max(rgb_5.y, rgb_5.z));
    return ((rgb_5 * rgb_5) * (1.18 / (1.0 + ((4.0 * peak) * peak))));
}

uint2 naga_div(uint2 lhs, uint2 rhs) {
    return lhs / (rhs == 0u ? 1u : rhs);
}

void luz_rt2_cell(uint x_13, uint y_13, bool traced)
{
    bool local_91 = (bool)0;
    bool local_92 = (bool)0;
    bool local_93 = (bool)0;
    float blocked = 0.0;
    float3 incoming = (0.0).xxx;
    uint j_12 = 0u;
    bool local_94 = (bool)0;
    bool local_95 = (bool)0;
    bool local_96 = (bool)0;
    uint k_6 = (uint)0;
    bool local_97 = (bool)0;
    bool local_98 = (bool)0;
    bool local_99 = (bool)0;

    const uint _e4 = prm(9u);
    const uint _e6 = prm(10u);
    if (!((x_13 >= _e4))) {
        local_91 = (y_13 >= _e6);
    } else {
        local_91 = true;
    }
    bool _e13 = local_91;
    if (_e13) {
        return;
    }
    uint2 gid_17 = uint2(x_13, y_13);
    float _e18 = luz_p[22].w;
    if ((_e18 > 1.5)) {
        rexao_put(8u, x_13, y_13, asfloat(LUZ_UNKNOWN));
        rexao_put(14u, x_13, y_13, 0.0);
    } else {
        luz_rt2_direct(x_13, y_13);
    }
    const float _e29 = rexao_get(0u, gid_17.x, gid_17.y);
    const uint _e31 = SCALE();
    const uint _e35 = prm(15u);
    if ((_e35 == 2u)) {
        const uint _e41 = prm(14u);
        local_92 = ((_e41 & 1u) != 0u);
    } else {
        local_92 = false;
    }
    bool _e47 = local_92;
    uint shift_1 = (_e47 ? naga_div(_e31, 4u) : 0u);
    uint row_2 = (gid_17.y - min(gid_17.y, shift_1));
    if ((_e29 > 0.0)) {
        local_93 = !(traced);
    } else {
        local_93 = false;
    }
    bool _e59 = local_93;
    if (_e59) {
        rexao_put(10u, gid_17.x, gid_17.y, asfloat(LUZ_UNKNOWN));
        rexao_put(12u, gid_17.x, gid_17.y, -1.0);
        return;
    }
    gi_store(10u, gid_17.x, gid_17.y, (0.0).xxx);
    rexao_put(12u, gid_17.x, gid_17.y, 1.0);
    if ((_e29 <= 0.0)) {
        return;
    }
    float fx_1 = float(gid_17.x);
    float fy_1 = float(gid_17.y);
    const float3 _e84 = rexao_pos(fx_1, fy_1, _e29);
    const float3 _e87 = rexao_cell_normal(gid_17.x, gid_17.y, _e4, _e6, _e29, _e84);
    if ((dot(_e87, _e87) == 0.0)) {
        return;
    }
    const float _e92 = rexao_ign(gid_17.x, row_2);
    const float _e98 = rexao_ign((row_2 + 37u), (gid_17.x + 91u));
    const float _e100 = rexao_f(20u);
    const uint _e101 = SCALE();
    float focal = ((_e100 * float(_e101)) * 0.5);
    float cell_3 = (_e29 / focal);
    float radius = luz_p[20].z;
    const float _e112 = rexao_f(20u);
    const uint _e115 = SCALE();
    const float _e121 = rexao_f(23u);
    float r_px = min(((((radius * _e112) / _e29) * float(_e115)) * 0.5), _e121);
    if ((r_px < 1.0)) {
        return;
    }
    float _e128 = luz_p[22].x;
    bool gi = (_e128 > 0.0);
    const float _e131 = rexao_focal_y();
    const float _e133 = rexao_f(20u);
    const uint _e136 = prm(15u);
    float inv_rows = ((_e131 / _e133) / float(_e136));
    float3 up_2 = ((abs(_e87.z) > 0.95) ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0));
    float3 tangent = normalize(cross(up_2, _e87));
    float3 bitangent = cross(_e87, tangent);
    float reach_2 = (r_px * cell_3);
    uint2 loop_bound_16 = uint2(4294967295u, 4294967295u);
    bool loop_init_15 = true;
    while(true) {
        if (all(loop_bound_16 == uint2(0u, 0u))) { break; }
        loop_bound_16 -= uint2(loop_bound_16.y == 0u, 1u);
        if (!loop_init_15) {
            uint _e424 = j_12;
            j_12 = (_e424 + 1u);
        }
        loop_init_15 = false;
        uint _e164 = j_12;
        if ((_e164 < 8u)) {
        } else {
            break;
        }
        {
            uint _e166 = j_12;
            float u_3 = ((float(_e166) + 0.5) / float(8u));
            uint _e172 = j_12;
            float angle = (6.2831855 * (_e92 + (0.618034 * float(_e172))));
            if (gi) {
                float2 offset = (float2(cos(angle), (sin(angle) * inv_rows)) * ((3.0 * r_px) * u_3));
                int2 screen = naga_f2i32(floor(((float2(fx_1, fy_1) + offset) + (0.5).xx)));
                if (all((screen >= (int(0)).xx))) {
                    local_94 = all((screen < int2(int(_e4), int(_e6))));
                } else {
                    local_94 = false;
                }
                bool _e206 = local_94;
                if (_e206) {
                    uint2 xy = uint2(screen);
                    const float _e211 = rexao_get(0u, xy.x, xy.y);
                    const float3 _e216 = rexao_pos(float(xy.x), float(xy.y), _e211);
                    float3 delta = (_e216 - _e84);
                    float dist_1 = max(length(delta), cell_3);
                    float cosine = (dot(_e87, delta) / dist_1);
                    if ((_e211 > 0.0)) {
                        local_95 = (cosine > 0.04);
                    } else {
                        local_95 = false;
                    }
                    bool _e229 = local_95;
                    if (_e229) {
                        local_96 = (dist_1 < (4.0 * radius));
                    } else {
                        local_96 = false;
                    }
                    bool _e236 = local_96;
                    if (_e236) {
                        uint2 mid = naga_div((gid_17 + xy), (2u).xx);
                        const float _e244 = rexao_get(0u, mid.x, mid.y);
                        float separation = (_e244 - (((2.0 * _e29) * _e211) / (_e29 + _e211)));
                        float visible = ((_e244 <= 0.0) ? 1.0 : smoothstep((-4.0 * cell_3), 0.0, separation));
                        float3 _e259 = incoming;
                        const float3 _e260 = gi_source(xy);
                        incoming = (_e259 + (((_e260 * cosine) * visible) * (1.0 - (dist_1 / (4.0 * radius)))));
                    }
                }
            }
            float3 ray = ((sqrt(u_3) * ((cos(angle) * tangent) + (sin(angle) * bitangent))) + (sqrt((1.0 - u_3)) * _e87));
            k_6 = 1u;
            uint2 loop_bound_17 = uint2(4294967295u, 4294967295u);
            bool loop_init_16 = true;
            while(true) {
                if (all(loop_bound_17 == uint2(0u, 0u))) { break; }
                loop_bound_17 -= uint2(loop_bound_17.y == 0u, 1u);
                if (!loop_init_16) {
                    uint _e421 = k_6;
                    k_6 = (_e421 + 1u);
                }
                loop_init_16 = false;
                uint _e284 = k_6;
                if ((_e284 <= 8u)) {
                } else {
                    break;
                }
                {
                    uint _e287 = k_6;
                    float t_5 = ((float(_e287) - (0.75 * _e98)) / 8.0);
                    float3 q_3 = ((_e84 + (_e87 * cell_3)) + (ray * ((t_5 * t_5) * reach_2)));
                    if ((q_3.z <= 0.0)) {
                        break;
                    }
                    float2 uv = (float2(fx_1, fy_1) + (((q_3.xy / (q_3.z).xx) - (_e84.xy / (_e29).xx)) * float2(focal, (focal * inv_rows))));
                    int2 pixel_2 = naga_f2i32(floor((uv + (0.5).xx)));
                    if (!(any((pixel_2 < (int(0)).xx)))) {
                        local_97 = any((pixel_2 >= int2(int(_e4), int(_e6))));
                    } else {
                        local_97 = true;
                    }
                    bool _e334 = local_97;
                    if (_e334) {
                        break;
                    }
                    const float _e340 = rexao_get(0u, uint(pixel_2.x), uint(pixel_2.y));
                    float gap = (q_3.z - _e340);
                    if ((_e340 > 0.0)) {
                        local_98 = (gap > (0.5 * cell_3));
                    } else {
                        local_98 = false;
                    }
                    bool _e351 = local_98;
                    if (_e351) {
                        local_99 = (gap < max((2.0 * cell_3), (0.25 * reach_2)));
                    } else {
                        local_99 = false;
                    }
                    bool _e361 = local_99;
                    if (_e361) {
                        const float3 _e366 = rexao_pos(float(pixel_2.x), float(pixel_2.y), _e340);
                        float3 rise = (_e366 - _e84);
                        const float3 _e376 = rexao_pos(float(pixel_2.x), float(pixel_2.y), _e340);
                        const float3 _e377 = rexao_cell_normal(uint(pixel_2.x), uint(pixel_2.y), _e4, _e6, _e340, _e376);
                        float _e378 = blocked;
                        blocked = (_e378 + (((1.0 - (t_5 * t_5)) * smoothstep(0.1736, 0.342, (dot(rise, _e87) / max(length(rise), 0.0001)))) * (1.0 - smoothstep(0.6, 0.85, dot(_e377, _e87)))));
                        if (gi) {
                            const float3 _e403 = rexao_pos(float(pixel_2.x), float(pixel_2.y), _e340);
                            float3 delta_1 = (_e403 - _e84);
                            float facing_1 = smoothstep(0.0, 0.25, (dot(delta_1, _e87) / max(length(delta_1), cell_3)));
                            float3 _e412 = incoming;
                            const float3 _e414 = gi_source(uint2(pixel_2));
                            incoming = (_e412 + ((_e414 * facing_1) * (1.0 - (t_5 * t_5))));
                        }
                        break;
                    }
                }
            }
        }
    }
    float _e430 = luz_p[20].x;
    float _e431 = blocked;
    float ao_3 = clamp((1.0 - ((_e430 * _e431) / float(8u))), 0.0, 1.0);
    if (gi) {
        float3 _e443 = incoming;
        gi_store(10u, gid_17.x, gid_17.y, sqrt((_e443 / (float(8u)).xxx)));
    }
    const float _e452 = rexao_f(24u);
    rexao_put(12u, gid_17.x, gid_17.y, pow(ao_3, max(_e452, 0.1)));
    return;
}

float luz_ripple(float2 p_2)
{
    const float _e2 = rexao_f(58u);
    const float _e9 = luz_noise(((p_2 * 0.9) + float2(_e2, (0.7 * _e2))));
    const float _e21 = luz_noise((((p_2 * 2.3) - float2((0.8 * _e2), (1.3 * _e2))) + (31.0).xx));
    return (_e9 + (0.5 * _e21));
}

float3 luz_to_view(float3 w_1)
{
    const float _e2 = rexao_f(40u);
    const float _e6 = rexao_f(43u);
    const float _e11 = rexao_f(46u);
    const float _e16 = rexao_f(41u);
    const float _e20 = rexao_f(44u);
    const float _e25 = rexao_f(47u);
    const float _e30 = rexao_f(42u);
    const float _e34 = rexao_f(45u);
    const float _e39 = rexao_f(48u);
    return float3((((_e2 * w_1.x) + (_e6 * w_1.y)) + (_e11 * w_1.z)), (((_e16 * w_1.x) + (_e20 * w_1.y)) + (_e25 * w_1.z)), (((_e30 * w_1.x) + (_e34 * w_1.y)) + (_e39 * w_1.z)));
}

float2 luz_cell_of(float3 q_1)
{
    const float _e2 = rexao_f(20u);
    const float _e6 = rexao_f(62u);
    const uint _e17 = prm(5u);
    const float _e20 = rexao_f(52u);
    const uint _e23 = prm(6u);
    const float _e26 = rexao_f(53u);
    float2 at_3 = (((float2((_e2 * q_1.x), (_e6 * q_1.y)) / (q_1.z).xx) + (2048.0).xx) - float2((float(_e17) + _e20), (float(_e23) + _e26)));
    const uint _e33 = SCALE();
    return (((at_3 + (0.5).xx) * float(_e33)) * 0.5);
}

float luz_blur_at(float d_8)
{
    float _e4 = luz_p[31].z;
    float _e9 = luz_p[31].w;
    float _e21 = luz_p[31].y;
    const uint _e23 = SCALE();
    return (((((d_8 <= 0.0) ? 1.0 : smoothstep(0.0, 1.0, ((d_8 - _e4) * _e9))) * _e21) * float(_e23)) * 0.5);
}

[numthreads(8, 8, 1)]
void rexao_temporal(uint3 gid : SV_DispatchThreadID)
{
    bool local = (bool)0;
    float age = 0.0;
    float hist = (float)0;
    bool found = false;
    float3 v = (float3)0;
    bool local_1 = (bool)0;
    bool local_2 = (bool)0;
    bool local_3 = (bool)0;
    float total = 0.0;
    float weight = 0.0;
    float youngest = 15.0;
    uint j = 0u;
    bool local_4 = (bool)0;
    float ao = (float)0;
    float mn = (float)0;
    float mx = (float)0;
    int dy = int(-1);
    int dx = (int)0;
    bool local_5 = (bool)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    if (!((gid.x >= _e2))) {
        local = (gid.y >= _e4);
    } else {
        local = true;
    }
    bool _e13 = local;
    if (_e13) {
        return;
    }
    const uint _e15 = prm(55u);
    const uint _e17 = prm(56u);
    const uint _e19 = prm(57u);
    const uint _e21 = prm(58u);
    const uint _e23 = prm(59u);
    const float _e27 = rexao_get(1u, gid.x, gid.y);
    const float _e31 = rexao_get(0u, gid.x, gid.y);
    rexao_put(_e23, gid.x, gid.y, _e31);
    if ((_e31 <= 0.0)) {
        rexao_put(_e15, gid.x, gid.y, _e27);
        rexao_put(_e19, gid.x, gid.y, 1.0);
        rexao_put(_e23, gid.x, gid.y, REXAO_SKY);
        return;
    }
    hist = _e27;
    const uint _e50 = prm(54u);
    if ((_e50 != 0u)) {
        const float3 _e57 = rexao_pos(float(gid.x), float(gid.y), _e31);
        v = _e57;
        float _e61 = v.y;
        const float _e63 = rexao_f(38u);
        const float _e65 = rexao_f(62u);
        v.y = (_e61 - ((_e63 / _e65) * _e31));
        const float _e70 = rexao_f(40u);
        const float _e72 = rexao_f(41u);
        const float _e74 = rexao_f(42u);
        float3 _e76 = v;
        const float _e79 = rexao_f(49u);
        const float _e82 = rexao_f(43u);
        const float _e84 = rexao_f(44u);
        const float _e86 = rexao_f(45u);
        float3 _e88 = v;
        const float _e91 = rexao_f(50u);
        const float _e94 = rexao_f(46u);
        const float _e96 = rexao_f(47u);
        const float _e98 = rexao_f(48u);
        float3 _e100 = v;
        const float _e103 = rexao_f(51u);
        float3 vp = float3((dot(float3(_e70, _e72, _e74), _e76) + _e79), (dot(float3(_e82, _e84, _e86), _e88) + _e91), (dot(float3(_e94, _e96, _e98), _e100) + _e103));
        if ((vp.z > 0.001)) {
            const uint _e109 = SCALE();
            float s_6 = float(_e109);
            const uint _e112 = prm(7u);
            const float _e117 = rexao_f(52u);
            float xp = ((float(_e112) * 0.5) + ((_e117 * vp.x) / vp.z));
            const uint _e124 = prm(8u);
            const float _e129 = rexao_f(53u);
            const float _e136 = rexao_f(39u);
            float yp = (((float(_e124) * 0.5) + ((_e129 * vp.y) / vp.z)) + _e136);
            float hx_6 = (((xp * s_6) - 1.0) * 0.5);
            float hy_6 = (((yp * s_6) - 1.0) * 0.5);
            if ((hx_6 >= 0.0)) {
                local_1 = (hy_6 >= 0.0);
            } else {
                local_1 = false;
            }
            bool _e155 = local_1;
            if (_e155) {
                local_2 = (hx_6 <= float((_e2 - 1u)));
            } else {
                local_2 = false;
            }
            bool _e163 = local_2;
            if (_e163) {
                local_3 = (hy_6 <= float((_e4 - 1u)));
            } else {
                local_3 = false;
            }
            bool _e171 = local_3;
            if (_e171) {
                uint x0_1 = naga_f2u32(hx_6);
                uint y0_1 = naga_f2u32(hy_6);
                uint x1_2 = min((x0_1 + 1u), (_e2 - 1u));
                uint y1_2 = min((y0_1 + 1u), (_e4 - 1u));
                float ax_3 = (hx_6 - float(x0_1));
                float ay_3 = (hy_6 - float(y0_1));
                const float _e189 = rexao_f(61u);
                const float _e193 = rexao_depth_step(vp.z);
                float tol = max((_e189 * vp.z), (2.0 * _e193));
                uint2 loop_bound_18 = uint2(4294967295u, 4294967295u);
                bool loop_init_17 = true;
                while(true) {
                    if (all(loop_bound_18 == uint2(0u, 0u))) { break; }
                    loop_bound_18 -= uint2(loop_bound_18.y == 0u, 1u);
                    if (!loop_init_17) {
                        uint _e259 = j;
                        j = (_e259 + 1u);
                    }
                    loop_init_17 = false;
                    uint _e205 = j;
                    if ((_e205 < 4u)) {
                    } else {
                        break;
                    }
                    {
                        uint _e208 = j;
                        uint qx_1 = (((_e208 & 1u) != 0u) ? x1_2 : x0_1);
                        uint _e214 = j;
                        uint qy_1 = (((_e214 & 2u) != 0u) ? y1_2 : y0_1);
                        uint _e222 = j;
                        uint _e230 = j;
                        float bw_3 = ((((_e222 & 1u) != 0u) ? ax_3 : (1.0 - ax_3)) * (((_e230 & 2u) != 0u) ? ay_3 : (1.0 - ay_3)));
                        const float _e237 = rexao_get(_e21, qx_1, qy_1);
                        if (!((_e237 <= 0.0))) {
                            local_4 = (abs((_e237 - vp.z)) >= tol);
                        } else {
                            local_4 = true;
                        }
                        bool _e248 = local_4;
                        if (_e248) {
                            continue;
                        }
                        const float2 _e249 = rexao_temporal_cell(_e17, qx_1, qy_1);
                        float _e250 = total;
                        total = (_e250 + (_e249.y * bw_3));
                        float _e254 = weight;
                        weight = (_e254 + bw_3);
                        float _e256 = youngest;
                        youngest = min(_e256, _e249.x);
                    }
                }
                float _e262 = weight;
                if ((_e262 >= 0.25)) {
                    found = true;
                    float _e266 = total;
                    float _e267 = weight;
                    hist = (_e266 / _e267);
                    float _e269 = youngest;
                    age = _e269;
                }
            }
        }
    }
    ao = _e27;
    bool _e271 = found;
    if (_e271) {
        mn = _e27;
        mx = _e27;
        uint2 loop_bound_19 = uint2(4294967295u, 4294967295u);
        bool loop_init_18 = true;
        while(true) {
            if (all(loop_bound_19 == uint2(0u, 0u))) { break; }
            loop_bound_19 -= uint2(loop_bound_19.y == 0u, 1u);
            if (!loop_init_18) {
                int _e313 = dy;
                dy = asint(asuint(_e313) + asuint(int(1)));
            }
            loop_init_18 = false;
            int _e276 = dy;
            if ((_e276 <= int(1))) {
            } else {
                break;
            }
            {
                dx = int(-1);
                uint2 loop_bound_20 = uint2(4294967295u, 4294967295u);
                bool loop_init_19 = true;
                while(true) {
                    if (all(loop_bound_20 == uint2(0u, 0u))) { break; }
                    loop_bound_20 -= uint2(loop_bound_20.y == 0u, 1u);
                    if (!loop_init_19) {
                        int _e310 = dx;
                        dx = asint(asuint(_e310) + asuint(int(1)));
                    }
                    loop_init_19 = false;
                    int _e281 = dx;
                    if ((_e281 <= int(1))) {
                    } else {
                        break;
                    }
                    {
                        int _e286 = dx;
                        int nx_1 = clamp(asint(asuint(int(gid.x)) + asuint(_e286)), int(0), asint(asuint(int(_e2)) - asuint(int(1))));
                        int _e295 = dy;
                        int ny_1 = clamp(asint(asuint(int(gid.y)) + asuint(_e295)), int(0), asint(asuint(int(_e4)) - asuint(int(1))));
                        const float _e305 = rexao_get(1u, uint(nx_1), uint(ny_1));
                        float _e306 = mn;
                        mn = min(_e306, _e305);
                        float _e308 = mx;
                        mx = max(_e308, _e305);
                    }
                }
            }
        }
        const float _e317 = rexao_f(29u);
        const uint _e319 = prm(63u);
        uint mode = (_e319 & 3u);
        float _e322 = hist;
        float _e323 = mn;
        float _e325 = mx;
        float _e328 = hist;
        float clamped = ((mode == 2u) ? _e328 : clamp(_e322, (_e323 - _e317), (_e325 + _e317)));
        if ((mode == 1u)) {
            float _e336 = hist;
            local_5 = (clamped != _e336);
        } else {
            local_5 = false;
        }
        bool _e339 = local_5;
        if (_e339) {
            age = 0.0;
        }
        float _e341 = age;
        const float _e347 = rexao_f(37u);
        float alpha = max((1.0 / (_e341 + 1.0)), _e347);
        ao = lerp(clamped, _e27, alpha);
    }
    float _e350 = ao;
    ao = clamp(_e350, 0.0, 1.0);
    float _e354 = age;
    const uint _e360 = prm(54u);
    float stored_age = ((_e360 != 0u) ? min((_e354 + 1.0), 15.0) : 0.0);
    float _e367 = ao;
    const uint _e375 = prm(63u);
    rexao_put(_e15, gid.x, gid.y, (((_e375 & 16u) != 0u) ? (1.0 - ((stored_age / 15.0) * 0.9)) : _e367));
    float _e385 = ao;
    rexao_put(_e19, gid.x, gid.y, ((stored_age * 2.0) + _e385));
    return;
}

[numthreads(8, 8, 1)]
void rexao_blur(uint3 gid_1 : SV_DispatchThreadID)
{
    bool local_6 = (bool)0;
    bool local_7 = (bool)0;
    bool local_8 = (bool)0;
    float total_1 = 0.0;
    float weight_1 = 0.0;
    int t = (int)0;
    int x = (int)0;
    int y = (int)0;
    bool local_9 = (bool)0;
    bool local_10 = (bool)0;
    bool local_11 = (bool)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    if (!((gid_1.x >= _e2))) {
        local_6 = (gid_1.y >= _e4);
    } else {
        local_6 = true;
    }
    bool _e13 = local_6;
    if (_e13) {
        return;
    }
    const uint _e15 = prm(31u);
    if (!((_e15 != 0u))) {
        const uint _e22 = prm(32u);
        local_7 = (_e22 != 0u);
    } else {
        local_7 = true;
    }
    bool _e26 = local_7;
    if (!(_e26)) {
        const uint _e31 = prm(33u);
        local_8 = (_e31 != 0u);
    } else {
        local_8 = true;
    }
    bool _e35 = local_8;
    if (_e35) {
        rexao_blur_x(gid_1, _e2, _e4);
        return;
    }
    const uint _e37 = prm(13u);
    bool down_2 = (_e37 != 0u);
    uint src_1 = (down_2 ? 2u : 1u);
    uint dst_1 = (down_2 ? 1u : 2u);
    const float _e49 = rexao_get(0u, gid_1.x, gid_1.y);
    if ((_e49 <= 0.0)) {
        rexao_put(dst_1, gid_1.x, gid_1.y, 1.0);
        return;
    }
    const uint _e60 = prm(15u);
    int step_1 = (down_2 ? int(_e60) : int(1));
    int extent_1 = naga_div(int(4), step_1);
    const float _e69 = rexao_f(17u);
    const float _e73 = rexao_depth_step(_e49);
    float limit_3 = max((min((0.025 * _e49), (0.75 * _e69)) + (2.0 * _e73)), 1e-6);
    t = naga_neg(extent_1);
    uint2 loop_bound_21 = uint2(4294967295u, 4294967295u);
    bool loop_init_20 = true;
    while(true) {
        if (all(loop_bound_21 == uint2(0u, 0u))) { break; }
        loop_bound_21 -= uint2(loop_bound_21.y == 0u, 1u);
        if (!loop_init_20) {
            int _e156 = t;
            t = asint(asuint(_e156) + asuint(int(1)));
        }
        loop_init_20 = false;
        int _e81 = t;
        if ((_e81 <= extent_1)) {
        } else {
            break;
        }
        {
            x = int(gid_1.x);
            y = int(gid_1.y);
            if (down_2) {
                int _e89 = y;
                int _e90 = t;
                y = asint(asuint(_e89) + asuint(_e90));
            } else {
                int _e92 = x;
                int _e93 = t;
                x = asint(asuint(_e92) + asuint(_e93));
            }
            int _e95 = x;
            if (!((_e95 < int(0)))) {
                int _e101 = y;
                local_9 = (_e101 < int(0));
            } else {
                local_9 = true;
            }
            bool _e105 = local_9;
            if (!(_e105)) {
                int _e109 = x;
                local_10 = (_e109 >= int(_e2));
            } else {
                local_10 = true;
            }
            bool _e113 = local_10;
            if (!(_e113)) {
                int _e117 = y;
                local_11 = (_e117 >= int(_e4));
            } else {
                local_11 = true;
            }
            bool _e121 = local_11;
            if (_e121) {
                continue;
            }
            int _e123 = x;
            int _e125 = y;
            const float _e127 = rexao_get(0u, uint(_e123), uint(_e125));
            if ((_e127 <= 0.0)) {
                continue;
            }
            int _e130 = t;
            float dist_2 = float(asint(asuint(_e130) * asuint(step_1)));
            float g_2 = exp(((-(dist_2) * dist_2) / 12.5));
            float e = max(0.0, (1.0 - (abs((_e127 - _e49)) / limit_3)));
            float w_6 = (g_2 * e);
            float _e146 = total_1;
            int _e147 = x;
            int _e149 = y;
            const float _e151 = rexao_get(src_1, uint(_e147), uint(_e149));
            total_1 = (_e146 + (_e151 * w_6));
            float _e154 = weight_1;
            weight_1 = (_e154 + w_6);
        }
    }
    float _e161 = total_1;
    float _e162 = weight_1;
    float _e164 = weight_1;
    rexao_put(dst_1, gid_1.x, gid_1.y, ((_e164 > 1e-6) ? (_e161 / _e162) : 1.0));
    return;
}

[numthreads(8, 8, 1)]
void rexao_gtao(uint3 gid_2 : SV_DispatchThreadID)
{
    bool local_12 = (bool)0;
    float turn = 0.0;
    float visibility = 0.0;
    float weight_2 = 0.0;
    uint i = 0u;
    float2 cos_h = (float2)0;
    uint side = (uint)0;
    uint j_1 = (uint)0;
    bool local_13 = (bool)0;
    bool local_14 = (bool)0;
    bool local_15 = (bool)0;
    float c = (float)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    if (!((gid_2.x >= _e2))) {
        local_12 = (gid_2.y >= _e4);
    } else {
        local_12 = true;
    }
    bool _e13 = local_12;
    if (_e13) {
        return;
    }
    const uint _e15 = prm(31u);
    if (((_e15 & 4u) != 0u)) {
        rexao_put(3u, gid_2.x, gid_2.y, 0.0);
    }
    const float _e27 = rexao_get(0u, gid_2.x, gid_2.y);
    if ((_e27 <= 0.0)) {
        rexao_put(1u, gid_2.x, gid_2.y, 1.0);
        return;
    }
    float fx_2 = float(gid_2.x);
    float fy_2 = float(gid_2.y);
    const float3 _e38 = rexao_pos(fx_2, fy_2, _e27);
    const float3 _e41 = rexao_cell_normal(gid_2.x, gid_2.y, _e2, _e4, _e27, _e38);
    if ((dot(_e41, _e41) == 0.0)) {
        rexao_put(1u, gid_2.x, gid_2.y, 1.0);
        return;
    }
    const uint _e50 = prm(31u);
    if (((_e50 & 4u) != 0u)) {
        float4 _e64 = float4(((_e41 * 0.5) + (0.5).xxx), 0.2509804);
        rexao_put(3u, gid_2.x, gid_2.y, asfloat((uint(round(clamp(_e64[0], 0.0, 1.0) * 255.0)) | uint(round(clamp(_e64[1], 0.0, 1.0) * 255.0)) << 8 | uint(round(clamp(_e64[2], 0.0, 1.0) * 255.0)) << 16 | uint(round(clamp(_e64[3], 0.0, 1.0) * 255.0)) << 24)));
    }
    const uint _e68 = prm(12u);
    if ((_e68 == 4u)) {
        float4 _e80 = float4(((_e41 * 0.5) + (0.5).xxx), 1.0);
        rexao_put(1u, gid_2.x, gid_2.y, asfloat((uint(round(clamp(_e80[0], 0.0, 1.0) * 255.0)) | uint(round(clamp(_e80[1], 0.0, 1.0) * 255.0)) << 8 | uint(round(clamp(_e80[2], 0.0, 1.0) * 255.0)) << 16 | uint(round(clamp(_e80[3], 0.0, 1.0) * 255.0)) << 24)));
        return;
    }
    const float _e84 = rexao_f(17u);
    const float _e86 = rexao_f(20u);
    const uint _e89 = SCALE();
    const float _e95 = rexao_f(23u);
    float r_px_1 = min(((((_e84 * _e86) / _e27) * float(_e89)) * 0.5), _e95);
    if ((r_px_1 < 1.0)) {
        rexao_put(1u, gid_2.x, gid_2.y, 1.0);
        return;
    }
    const float _e103 = rexao_focal_y();
    const float _e105 = rexao_f(20u);
    const uint _e108 = prm(15u);
    float inv_rows_1 = ((_e103 / _e105) / float(_e108));
    float3 view_1 = normalize(-(_e38));
    const uint _e114 = prm(11u);
    uint count_3 = max(_e114, 4u);
    uint slices = max(naga_div(count_3, 4u), 1u);
    uint steps = max(naga_div(count_3, 2u), 1u);
    const uint _e128 = prm(25u);
    if (((_e128 & 16u) != 0u)) {
        const uint _e134 = prm(14u);
        turn = frac((float(_e134) * 0.618034));
    }
    const float _e141 = rexao_ign(gid_2.x, gid_2.y);
    float _e142 = turn;
    float noise_angle = frac((_e141 + _e142));
    const float _e151 = rexao_ign((gid_2.y + 37u), (gid_2.x + 91u));
    float _e152 = turn;
    float noise_step = frac((_e151 + _e152));
    uint2 loop_bound_22 = uint2(4294967295u, 4294967295u);
    bool loop_init_21 = true;
    while(true) {
        if (all(loop_bound_22 == uint2(0u, 0u))) { break; }
        loop_bound_22 -= uint2(loop_bound_22.y == 0u, 1u);
        if (!loop_init_21) {
            uint _e385 = i;
            i = (_e385 + 1u);
        }
        loop_init_21 = false;
        uint _e162 = i;
        if ((_e162 < slices)) {
        } else {
            break;
        }
        {
            uint _e164 = i;
            float phi = (((float(_e164) + noise_angle) / float(slices)) * 3.1415927);
            float2 dir_4 = float2(cos(phi), sin(phi));
            float3 dir3_ = float3(dir_4, 0.0);
            float3 axis_2 = normalize(cross(dir3_, view_1));
            float3 ortho = (dir3_ - (view_1 * dot(dir3_, view_1)));
            float3 proj_n = (_e41 - (axis_2 * dot(_e41, axis_2)));
            float proj_len = length(proj_n);
            if ((proj_len < 1e-5)) {
                continue;
            }
            float n_ang = (((dot(ortho, proj_n) >= 0.0) ? 1.0 : -1.0) * acos(clamp(dot((proj_n / (proj_len).xxx), view_1), -1.0, 1.0)));
            cos_h = (-1.0).xx;
            side = 0u;
            uint2 loop_bound_23 = uint2(4294967295u, 4294967295u);
            bool loop_init_22 = true;
            while(true) {
                if (all(loop_bound_23 == uint2(0u, 0u))) { break; }
                loop_bound_23 -= uint2(loop_bound_23.y == 0u, 1u);
                if (!loop_init_22) {
                    uint _e331 = side;
                    side = (_e331 + 1u);
                }
                loop_init_22 = false;
                uint _e206 = side;
                if ((_e206 < 2u)) {
                } else {
                    break;
                }
                {
                    uint _e209 = side;
                    float sgn = ((_e209 == 1u) ? 1.0 : -1.0);
                    j_1 = 0u;
                    uint2 loop_bound_24 = uint2(4294967295u, 4294967295u);
                    bool loop_init_23 = true;
                    while(true) {
                        if (all(loop_bound_24 == uint2(0u, 0u))) { break; }
                        loop_bound_24 -= uint2(loop_bound_24.y == 0u, 1u);
                        if (!loop_init_23) {
                            uint _e328 = j_1;
                            j_1 = (_e328 + 1u);
                        }
                        loop_init_23 = false;
                        uint _e217 = j_1;
                        if ((_e217 < steps)) {
                        } else {
                            break;
                        }
                        {
                            uint _e219 = j_1;
                            float h_5 = (1.0 + (((float(_e219) + noise_step) / float(steps)) * (r_px_1 - 1.0)));
                            float ox = (fx_2 + ((sgn * dir_4.x) * h_5));
                            float oy = (fy_2 + (((sgn * dir_4.y) * h_5) * inv_rows_1));
                            if (!((ox < -0.5))) {
                                local_13 = (oy < -0.5);
                            } else {
                                local_13 = true;
                            }
                            bool _e244 = local_13;
                            if (!(_e244)) {
                                local_14 = (ox >= (float(_e2) - 0.5));
                            } else {
                                local_14 = true;
                            }
                            bool _e253 = local_14;
                            if (!(_e253)) {
                                local_15 = (oy >= (float(_e4) - 0.5));
                            } else {
                                local_15 = true;
                            }
                            bool _e262 = local_15;
                            if (_e262) {
                                break;
                            }
                            uint qx_2 = naga_f2u32((ox + 0.5));
                            uint qy_2 = naga_f2u32((oy + 0.5));
                            const float _e270 = rexao_get(0u, qx_2, qy_2);
                            if ((_e270 <= 0.0)) {
                                continue;
                            }
                            const float3 _e275 = rexao_pos(float(qx_2), float(qy_2), _e270);
                            float3 delta_2 = (_e275 - _e38);
                            float len = length(delta_2);
                            if ((len < 1e-6)) {
                                continue;
                            }
                            float fall = smoothstep((0.6 * _e84), _e84, len);
                            float near_1 = (1.0 - smoothstep((0.12 * _e84), (0.3 * _e84), len));
                            c = lerp((dot(delta_2, view_1) / len), -1.0, max(fall, near_1));
                            float _e296 = c;
                            float _e298 = cos_h.y;
                            float _e300 = cos_h.x;
                            uint _e301 = side;
                            if ((_e296 <= ((_e301 == 0u) ? _e300 : _e298))) {
                                continue;
                            }
                            float _e306 = c;
                            const float3 _e308 = rexao_cell_normal(qx_2, qy_2, _e2, _e4, _e270, (delta_2 + _e38));
                            c = lerp(_e306, -1.0, smoothstep(0.6, 0.85, dot(_e308, _e41)));
                            uint _e315 = side;
                            if ((_e315 == 0u)) {
                                float _e320 = cos_h.x;
                                float _e321 = c;
                                cos_h.x = max(_e320, _e321);
                            } else {
                                float _e325 = cos_h.y;
                                float _e326 = c;
                                cos_h.y = max(_e325, _e326);
                            }
                        }
                    }
                }
            }
            float _e335 = cos_h.x;
            float h1_ = (n_ang + max((-(acos(clamp(_e335, -1.0, 1.0))) - n_ang), -1.5707963));
            float _e346 = cos_h.y;
            float h2_1 = (n_ang + min((acos(clamp(_e346, -1.0, 1.0)) - n_ang), 1.5707963));
            float sn = sin(n_ang);
            float cn = cos(n_ang);
            float arc = (0.25 * (((-(cos(((2.0 * h1_) - n_ang))) + cn) + ((2.0 * h1_) * sn)) + ((-(cos(((2.0 * h2_1) - n_ang))) + cn) + ((2.0 * h2_1) * sn))));
            float _e380 = visibility;
            visibility = (_e380 + (proj_len * arc));
            float _e383 = weight_2;
            weight_2 = (_e383 + proj_len);
        }
    }
    float _e388 = visibility;
    float _e389 = weight_2;
    float _e394 = weight_2;
    const float _e402 = rexao_f(19u);
    float open_1 = (1.0 - ((1.0 - ((_e394 > 0.0) ? clamp((_e388 / _e389), 0.0, 1.0) : 1.0)) * _e402));
    const float _e410 = rexao_f(24u);
    rexao_put(1u, gid_2.x, gid_2.y, pow(open_1, max(_e410, 0.1)));
    return;
}

[numthreads(8, 8, 1)]
void rexao_main(uint3 gid_3 : SV_DispatchThreadID)
{
    bool local_16 = (bool)0;
    float sum = 0.0;
    uint i_1 = 0u;
    bool local_17 = (bool)0;
    bool local_18 = (bool)0;
    bool local_19 = (bool)0;
    float3 q = (float3)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    if (!((gid_3.x >= _e2))) {
        local_16 = (gid_3.y >= _e4);
    } else {
        local_16 = true;
    }
    bool _e13 = local_16;
    if (_e13) {
        return;
    }
    const uint _e15 = prm(31u);
    if (((_e15 & 4u) != 0u)) {
        rexao_put(3u, gid_3.x, gid_3.y, 0.0);
    }
    const float _e27 = rexao_get(0u, gid_3.x, gid_3.y);
    if ((_e27 <= 0.0)) {
        rexao_put(1u, gid_3.x, gid_3.y, 1.0);
        return;
    }
    float fx_3 = float(gid_3.x);
    float fy_3 = float(gid_3.y);
    const float3 _e38 = rexao_pos(fx_3, fy_3, _e27);
    const float _e40 = rexao_f(17u);
    float inv_depth_2 = (1.0 / _e27);
    const float _e43 = rexao_depth_step(_e27);
    float quantization_1 = (2.0 * _e43);
    const float3 _e48 = rexao_cell_normal(gid_3.x, gid_3.y, _e2, _e4, _e27, _e38);
    if ((dot(_e48, _e48) == 0.0)) {
        rexao_put(1u, gid_3.x, gid_3.y, 1.0);
        return;
    }
    const uint _e57 = prm(31u);
    if (((_e57 & 4u) != 0u)) {
        float4 _e71 = float4(((_e48 * 0.5) + (0.5).xxx), 0.2509804);
        rexao_put(3u, gid_3.x, gid_3.y, asfloat((uint(round(clamp(_e71[0], 0.0, 1.0) * 255.0)) | uint(round(clamp(_e71[1], 0.0, 1.0) * 255.0)) << 8 | uint(round(clamp(_e71[2], 0.0, 1.0) * 255.0)) << 16 | uint(round(clamp(_e71[3], 0.0, 1.0) * 255.0)) << 24)));
    }
    const uint _e75 = prm(12u);
    if ((_e75 == 4u)) {
        float4 _e87 = float4(((_e48 * 0.5) + (0.5).xxx), 1.0);
        rexao_put(1u, gid_3.x, gid_3.y, asfloat((uint(round(clamp(_e87[0], 0.0, 1.0) * 255.0)) | uint(round(clamp(_e87[1], 0.0, 1.0) * 255.0)) << 8 | uint(round(clamp(_e87[2], 0.0, 1.0) * 255.0)) << 16 | uint(round(clamp(_e87[3], 0.0, 1.0) * 255.0)) << 24)));
        return;
    }
    float r2_1 = (_e40 * _e40);
    const float _e92 = rexao_f(19u);
    float bias = ((_e92 * _e40) + quantization_1);
    const float _e96 = rexao_f(20u);
    const uint _e99 = SCALE();
    const float _e105 = rexao_f(23u);
    float r_px_2 = min(((((_e40 * _e96) * inv_depth_2) * float(_e99)) * 0.5), _e105);
    if ((r_px_2 < 1.0)) {
        rexao_put(1u, gid_3.x, gid_3.y, 1.0);
        return;
    }
    const uint _e114 = prm(11u);
    uint count_4 = max(_e114, 1u);
    const float _e119 = rexao_hash(gid_3.x, gid_3.y);
    float spin = (_e119 * 6.2831855);
    const float _e122 = rexao_focal_y();
    const float _e124 = rexao_f(20u);
    const uint _e127 = prm(15u);
    float inv_rows_2 = ((_e122 / _e124) / float(_e127));
    const uint _e131 = prm(25u);
    const float _e133 = rexao_f(27u);
    const uint _e135 = prm(29u);
    bool full_taps = (_e135 == 2u);
    const uint _e139 = prm(7u);
    const uint _e140 = SCALE();
    uint sw_1 = (_e139 * _e140);
    const uint _e143 = prm(8u);
    const uint _e144 = SCALE();
    uint sh_1 = (_e143 * _e144);
    uint2 loop_bound_25 = uint2(4294967295u, 4294967295u);
    bool loop_init_24 = true;
    while(true) {
        if (all(loop_bound_25 == uint2(0u, 0u))) { break; }
        loop_bound_25 -= uint2(loop_bound_25.y == 0u, 1u);
        if (!loop_init_24) {
            uint _e297 = i_1;
            i_1 = (_e297 + 1u);
        }
        loop_init_24 = false;
        uint _e150 = i_1;
        if ((_e150 < count_4)) {
        } else {
            break;
        }
        {
            uint _e152 = i_1;
            float a_7 = ((float(_e152) + 0.5) / float(count_4));
            float angle_1 = (((a_7 * 7.0) * 6.2831855) + spin);
            float h_6 = (r_px_2 * a_7);
            float ox_1 = (fx_3 + (cos(angle_1) * h_6));
            float oy_1 = (fy_3 + ((sin(angle_1) * h_6) * inv_rows_2));
            if (!((ox_1 < -0.5))) {
                local_17 = (oy_1 < -0.5);
            } else {
                local_17 = true;
            }
            bool _e179 = local_17;
            if (!(_e179)) {
                local_18 = (ox_1 >= (float(_e2) - 0.5));
            } else {
                local_18 = true;
            }
            bool _e188 = local_18;
            if (!(_e188)) {
                local_19 = (oy_1 >= (float(_e4) - 0.5));
            } else {
                local_19 = true;
            }
            bool _e197 = local_19;
            if (_e197) {
                continue;
            }
            q = (0.0).xxx;
            if (full_taps) {
                uint sx_4 = min(naga_f2u32(max(((ox_1 * 2.0) + 1.0), 0.0)), (sw_1 - 1u));
                uint sy_4 = min(naga_f2u32(max(((oy_1 * 2.0) + 1.0), 0.0)), (sh_1 - 1u));
                const float _e221 = rexao_depth_at(sx_4, sy_4);
                if ((_e221 <= 0.0)) {
                    continue;
                }
                const float3 _e224 = rexao_pos_full(sx_4, sy_4, _e221);
                q = _e224;
            } else {
                uint qx_3 = naga_f2u32((ox_1 + 0.5));
                uint qy_3 = naga_f2u32((oy_1 + 0.5));
                const float _e232 = rexao_get(0u, qx_3, qy_3);
                if ((_e232 <= 0.0)) {
                    continue;
                }
                const float3 _e237 = rexao_pos(float(qx_3), float(qy_3), _e232);
                q = _e237;
            }
            float3 _e238 = q;
            float3 v_7 = (_e238 - _e38);
            float vv = dot(v_7, v_7);
            float vn = dot(v_7, _e48);
            float f_2 = max((r2_1 - vv), 0.0);
            float near_weight = (((_e131 & 1u) != 0u) ? 1.0 : smoothstep((0.0144 * r2_1), (0.09 * r2_1), vv));
            float lift = ((vn - bias) - (_e133 * sqrt(vv)));
            if ((((near_weight * f_2) * lift) > 0.0)) {
                uint hx_7 = naga_f2u32((ox_1 + 0.5));
                uint hy_7 = naga_f2u32((oy_1 + 0.5));
                const float _e271 = rexao_get(0u, hx_7, hy_7);
                const float3 _e278 = rexao_pos(float(hx_7), float(hy_7), max(_e271, 0.001));
                const float3 _e279 = rexao_cell_normal(hx_7, hy_7, _e2, _e4, max(_e271, 0.001), _e278);
                float _e280 = sum;
                sum = (_e280 + ((((((near_weight * f_2) * f_2) * f_2) * lift) / (vv + (0.01 * r2_1))) * (1.0 - smoothstep(0.6, 0.85, dot(_e279, _e48)))));
            }
        }
    }
    float _e300 = sum;
    const float _e313 = rexao_f(24u);
    float ao_4 = pow(max(0.0, (1.0 - ((_e300 * 5.0) / (((r2_1 * r2_1) * r2_1) * float(count_4))))), max(_e313, 0.1));
    float obscurance = (1.0 - ao_4);
    float compressed = (((_e131 & 2u) != 0u) ? ao_4 : (1.0 - (obscurance * (1.0 - (0.35 * obscurance)))));
    rexao_put(1u, gid_3.x, gid_3.y, compressed);
    return;
}

[numthreads(8, 8, 1)]
void luz_rt2_bloom(uint3 gid_4 : SV_DispatchThreadID)
{
    bool local_20 = (bool)0;
    float3 sum_1 = (0.0).xxx;
    uint j_2 = 0u;
    float weight_3 = 0.0;
    int o = int(-14);

    const uint _e2 = prm(9u);
    const uint _e8 = prm(10u);
    uint2 size_1 = uint2(naga_div((_e2 + 3u), 4u), naga_div((_e8 + 3u), 4u));
    if (!((gid_4.x >= size_1.x))) {
        local_20 = (gid_4.y >= size_1.y);
    } else {
        local_20 = true;
    }
    bool _e24 = local_20;
    if (_e24) {
        return;
    }
    const uint _e26 = prm(13u);
    if ((_e26 == 3u)) {
        if (((gid_4.x + gid_4.y) == 0u)) {
            luz_fog_colour();
        }
        return;
    }
    const uint _e38 = prm(13u);
    if ((_e38 == 0u)) {
        uint2 loop_bound_26 = uint2(4294967295u, 4294967295u);
        bool loop_init_25 = true;
        while(true) {
            if (all(loop_bound_26 == uint2(0u, 0u))) { break; }
            loop_bound_26 -= uint2(loop_bound_26.y == 0u, 1u);
            if (!loop_init_25) {
                uint _e112 = j_2;
                j_2 = (_e112 + 1u);
            }
            loop_init_25 = false;
            uint _e43 = j_2;
            if ((_e43 < 16u)) {
            } else {
                break;
            }
            {
                uint _e49 = j_2;
                uint _e52 = j_2;
                const uint _e58 = prm(9u);
                const uint _e60 = prm(10u);
                uint2 h_7 = (min(((gid_4.xy * 4u) + uint2((_e49 & 3u), (_e52 >> 2u))), (uint2(_e58, _e60) - (1u).xx)) * 2u);
                const uint _e69 = prm(2u);
                const uint _e71 = prm(0u);
                const uint _e73 = prm(1u);
                const uint _e75 = prm(5u);
                const uint _e77 = SCALE();
                const uint _e81 = prm(6u);
                const uint _e83 = SCALE();
                const uint _e87 = SCALE();
                const uint _e89 = SCALE();
                const uint _e92 = SCALE();
                const uint _e95 = read_sample(_e69, _e71, _e73, (_e75 + naga_div(h_7.x, _e77)), (_e81 + naga_div(h_7.y, _e83)), ((naga_mod(h_7.y, _e87) * _e89) + naga_mod(h_7.x, _e92)));
                float3 rgb_6 = (float4(_e95 & 0xFF, _e95 >> 8 & 0xFF, _e95 >> 16 & 0xFF, _e95 >> 24) / 255.0).xyz;
                float3 _e98 = sum_1;
                float _e102 = luz_p[24].y;
                sum_1 = (_e98 + (rgb_6 * smoothstep(_e102, 1.0, max(rgb_6.x, max(rgb_6.y, rgb_6.z)))));
            }
        }
        float3 _e118 = sum_1;
        gi_store(9u, gid_4.x, gid_4.y, (_e118 / (16.0).xxx));
        return;
    }
    const uint _e123 = prm(13u);
    bool down_3 = (_e123 == 2u);
    const uint _e127 = prm(15u);
    float sigma_1 = (down_3 ? (6.0 / float(_e127)) : 6.0);
    uint2 loop_bound_27 = uint2(4294967295u, 4294967295u);
    bool loop_init_26 = true;
    while(true) {
        if (all(loop_bound_27 == uint2(0u, 0u))) { break; }
        loop_bound_27 -= uint2(loop_bound_27.y == 0u, 1u);
        if (!loop_init_26) {
            int _e179 = o;
            o = asint(asuint(_e179) + asuint(int(1)));
        }
        loop_init_26 = false;
        int _e137 = o;
        if ((_e137 <= int(14))) {
        } else {
            break;
        }
        {
            int _e142 = o;
            int _e145 = o;
            int2 q_4 = clamp(asint(asuint(int2(gid_4.xy)) + asuint((down_3 ? int2(int(0), _e145) : int2(_e142, int(0))))), (int(0)).xx, asint(asuint(int2(size_1)) - asuint((int(1)).xx)));
            int _e157 = o;
            int _e158 = o;
            float w_7 = exp(((-0.5 * float(asint(asuint(_e157) * asuint(_e158)))) / (sigma_1 * sigma_1)));
            float3 _e166 = sum_1;
            const float3 _e174 = gi_read((down_3 ? 11u : 9u), uint(q_4.x), uint(q_4.y));
            sum_1 = (_e166 + (_e174 * w_7));
            float _e177 = weight_3;
            weight_3 = (_e177 + w_7);
        }
    }
    float3 _e187 = sum_1;
    float _e188 = weight_3;
    gi_store((down_3 ? 9u : 11u), gid_4.x, gid_4.y, (_e187 / (_e188).xxx));
    return;
}

[numthreads(8, 8, 1)]
void luz_rt2_blur(uint3 gid_5 : SV_DispatchThreadID)
{
    bool local_21 = (bool)0;
    float3 direct = (0.0).xxx;
    float shade = 0.0;
    float3 light = (0.0).xxx;
    float occ = 0.0;
    float weight_4 = 0.0;
    float direct_weight = 0.0;
    float light_weight = 0.0;
    int k = int(-3);
    bool local_22 = (bool)0;
    bool local_23 = (bool)0;
    bool local_24 = (bool)0;
    bool local_25 = (bool)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    if (!((gid_5.x >= _e2))) {
        local_21 = (gid_5.y >= _e4);
    } else {
        local_21 = true;
    }
    bool _e13 = local_21;
    if (_e13) {
        return;
    }
    const uint _e15 = prm(13u);
    bool down_4 = ((_e15 & 1u) != 0u);
    const uint _e21 = prm(13u);
    int gap_1 = (((_e21 & 2u) != 0u) ? int(3) : int(1));
    uint src_2 = (down_4 ? 9u : 8u);
    uint dst_2 = (down_4 ? 8u : 9u);
    const float _e38 = rexao_get(0u, gid_5.x, gid_5.y);
    if ((_e38 <= 0.0)) {
        gi_store(dst_2, gid_5.x, gid_5.y, (0.0).xxx);
        gi_store((dst_2 + 2u), gid_5.x, gid_5.y, (0.0).xxx);
        rexao_put((dst_2 + 4u), gid_5.x, gid_5.y, 1.0);
        rexao_put((dst_2 + 7u), gid_5.x, gid_5.y, 0.0);
        return;
    }
    float _e66 = luz_p[20].z;
    const float _e70 = rexao_depth_step(_e38);
    float limit_4 = max((min((0.025 * _e38), (0.75 * _e66)) + (2.0 * _e70)), 1e-6);
    int cx_1 = int(gid_5.x);
    int cy_1 = int(gid_5.y);
    int ax_4 = (down_4 ? int(0) : int(1));
    int ay_4 = (down_4 ? int(1) : int(0));
    const float _e88 = luz_islope(gid_5.x, gid_5.y, down_4, _e38);
    uint2 loop_bound_28 = uint2(4294967295u, 4294967295u);
    bool loop_init_27 = true;
    while(true) {
        if (all(loop_bound_28 == uint2(0u, 0u))) { break; }
        loop_bound_28 -= uint2(loop_bound_28.y == 0u, 1u);
        if (!loop_init_27) {
            int _e272 = k;
            k = asint(asuint(_e272) + asuint(int(1)));
        }
        loop_init_27 = false;
        int _e107 = k;
        if ((_e107 <= int(3))) {
        } else {
            break;
        }
        {
            int _e110 = k;
            int _e111 = k;
            float g_3 = exp((-(float(asint(asuint(_e110) * asuint(_e111)))) / 4.0));
            int _e118 = k;
            int t_6 = asint(asuint(_e118) * asuint(gap_1));
            int x_15 = asint(asuint(cx_1) + asuint(asint(asuint(t_6) * asuint(ax_4))));
            int y_15 = asint(asuint(cy_1) + asuint(asint(asuint(t_6) * asuint(ay_4))));
            if ((x_15 >= int(0))) {
                local_22 = (y_15 >= int(0));
            } else {
                local_22 = false;
            }
            bool _e131 = local_22;
            if (_e131) {
                local_23 = (x_15 < int(_e2));
            } else {
                local_23 = false;
            }
            bool _e137 = local_23;
            if (_e137) {
                local_24 = (y_15 < int(_e4));
            } else {
                local_24 = false;
            }
            bool _e143 = local_24;
            if (_e143) {
                const float _e147 = rexao_get(0u, uint(x_15), uint(y_15));
                if ((_e147 > 0.0)) {
                    float wgt = (g_3 * max(0.0, (1.0 - (abs((_e147 - _e38)) / limit_4))));
                    const float _e160 = rexao_get(src_2, uint(x_15), uint(y_15));
                    uint lit_2 = asuint(_e160);
                    float known_1 = (((lit_2 & 536870912u) != 0u) ? 0.0 : 1.0);
                    float want_1 = (1.0 / max(((1.0 / _e38) + (float(t_6) * _e88)), 1e-5));
                    float wd_1 = ((g_3 * known_1) * max(0.0, (1.0 - (abs((_e147 - want_1)) / (limit_4 * max((_e147 / _e38), 1.0))))));
                    float3 _e191 = direct;
                    const float3 _e192 = gi_unpack(lit_2);
                    direct = (_e191 + (_e192 * wd_1));
                    float _e195 = shade;
                    const float _e200 = rexao_get((src_2 + 7u), uint(x_15), uint(y_15));
                    shade = (_e195 + (_e200 * wd_1));
                    float _e203 = direct_weight;
                    direct_weight = (_e203 + wd_1);
                    const float _e209 = rexao_get((src_2 + 4u), uint(x_15), uint(y_15));
                    float wo = ((_e209 >= 0.0) ? wgt : 0.0);
                    float _e214 = occ;
                    occ = (_e214 + (_e209 * wo));
                    float _e217 = weight_4;
                    weight_4 = (_e217 + wo);
                }
            }
            int r_3 = asint(asuint(t_6) + asuint(naga_div(t_6, int(2))));
            uint lx = uint(clamp(asint(asuint(cx_1) + asuint(asint(asuint(r_3) * asuint(ax_4)))), int(0), asint(asuint(int(_e2)) - asuint(int(1)))));
            uint ly = uint(clamp(asint(asuint(cy_1) + asuint(asint(asuint(r_3) * asuint(ay_4)))), int(0), asint(asuint(int(_e4)) - asuint(int(1)))));
            const float _e239 = rexao_get(0u, lx, ly);
            const float _e242 = rexao_get((src_2 + 2u), lx, ly);
            uint bounced_1 = asuint(_e242);
            if ((_e239 > 0.0)) {
                local_25 = ((bounced_1 & 536870912u) == 0u);
            } else {
                local_25 = false;
            }
            bool _e263 = local_25;
            float lw = (_e263 ? (sqrt(g_3) * (1.0 - smoothstep(0.3, 3.0, (abs((_e239 - _e38)) / limit_4)))) : 0.0);
            float3 _e266 = light;
            const float3 _e267 = gi_unpack(bounced_1);
            light = (_e266 + (_e267 * lw));
            float _e270 = light_weight;
            light_weight = (_e270 + lw);
        }
    }
    float _e275 = direct_weight;
    if ((_e275 > 1e-6)) {
        float3 _e280 = direct;
        float _e281 = direct_weight;
        gi_store(dst_2, gid_5.x, gid_5.y, (_e280 / (_e281).xxx));
        float _e288 = shade;
        float _e289 = direct_weight;
        rexao_put((dst_2 + 7u), gid_5.x, gid_5.y, (_e288 / _e289));
    } else {
        rexao_put(dst_2, gid_5.x, gid_5.y, asfloat(LUZ_UNKNOWN));
    }
    float _e295 = light_weight;
    if ((_e295 > 1e-6)) {
        float3 _e302 = light;
        float _e303 = light_weight;
        gi_store((dst_2 + 2u), gid_5.x, gid_5.y, (_e302 / (_e303).xxx));
    } else {
        rexao_put((dst_2 + 2u), gid_5.x, gid_5.y, asfloat(LUZ_UNKNOWN));
    }
    float _e316 = occ;
    float _e317 = weight_4;
    float _e321 = weight_4;
    rexao_put((dst_2 + 4u), gid_5.x, gid_5.y, ((_e321 > 1e-6) ? (_e316 / max(_e317, 1e-6)) : -1.0));
    return;
}

[numthreads(8, 8, 1)]
void luz_rt2_trace(uint3 gid_6 : SV_DispatchThreadID)
{
    bool local_26 = (bool)0;
    uint cell = (uint)0;
    uint count = 1u;
    bool local_27 = (bool)0;
    uint i_2 = 0u;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    const uint _e6 = prm(13u);
    if ((_e6 == 2u)) {
        if (((gid_6.x * 2u) < _e2)) {
            local_26 = ((gid_6.y * 2u) < _e4);
        } else {
            local_26 = false;
        }
        bool _e20 = local_26;
        if (_e20) {
            luz_rt2_direct((gid_6.x * 2u), (gid_6.y * 2u));
        }
        return;
    }
    cell = gid_6.x;
    float _e34 = luz_p[24].w;
    if ((_e34 > 1.5)) {
        const uint _e38 = SCALE();
        const uint _e42 = prm(15u);
        if ((_e42 == 2u)) {
            const uint _e48 = prm(14u);
            local_27 = ((_e48 & 1u) != 0u);
        } else {
            local_27 = false;
        }
        bool _e54 = local_27;
        uint shift_2 = (_e54 ? naga_div(_e38, 4u) : 0u);
        uint x_16 = ((gid_6.x * 2u) + ((gid_6.y - min(gid_6.y, shift_2)) & 1u));
        cell = (x_16 ^ 1u);
        count = 2u;
    }
    uint2 loop_bound_29 = uint2(4294967295u, 4294967295u);
    bool loop_init_28 = true;
    while(true) {
        if (all(loop_bound_29 == uint2(0u, 0u))) { break; }
        loop_bound_29 -= uint2(loop_bound_29.y == 0u, 1u);
        if (!loop_init_28) {
            uint _e84 = i_2;
            i_2 = (_e84 + 1u);
        }
        loop_init_28 = false;
        uint _e71 = i_2;
        uint _e72 = count;
        if ((_e71 < _e72)) {
        } else {
            break;
        }
        {
            uint _e74 = cell;
            uint _e76 = i_2;
            uint _e79 = count;
            luz_rt2_cell(_e74, gid_6.y, ((_e76 + 1u) == _e79));
            uint _e81 = cell;
            cell = (_e81 ^ 1u);
        }
    }
    return;
}

[numthreads(8, 8, 1)]
void rexao_depth(uint3 gid_7 : SV_DispatchThreadID)
{
    bool local_28 = (bool)0;

    const uint _e3 = prm(9u);
    if (!((gid_7.x >= _e3))) {
        const uint _e10 = prm(10u);
        local_28 = (gid_7.y >= _e10);
    } else {
        local_28 = true;
    }
    bool _e13 = local_28;
    if (_e13) {
        return;
    }
    const uint4 _e20 = rexao_z_cell((gid_7.x * 2u), (gid_7.y * 2u));
    float4 z = float4(_e20);
    float2 lows = min(z.xz, z.yw);
    float2 highs = max(z.xz, z.yw);
    float last_2 = max(highs.x, highs.y);
    if ((last_2 == 0.0)) {
        rexao_put(0u, gid_7.x, gid_7.y, REXAO_SKY);
        return;
    }
    const uint _e38 = prm(29u);
    if ((_e38 == 1u)) {
        const float _e45 = rexao_f(16u);
        const float _e47 = rexao_f(30u);
        rexao_put(0u, gid_7.x, gid_7.y, (_e45 / (last_2 + _e47)));
        return;
    }
    float first_1 = min(lows.x, lows.y);
    float inner_a = max(lows.x, lows.y);
    float inner_b = min(highs.x, highs.y);
    float median = ((first_1 > 0.0) ? min(inner_a, inner_b) : max(inner_a, inner_b));
    float reference_z = ((median > 0.0) ? median : last_2);
    const float _e68 = rexao_f(16u);
    const float _e72 = rexao_f(17u);
    float limit_5 = max((min((0.02 * reference_z), ((((0.5 * _e72) * reference_z) * reference_z) / _e68)) + 2.0), 2.0);
    float4 valid = ((z > (0.0).xxxx) ? (1.0).xxxx : (0.0).xxxx);
    float4 blend = (valid * ((1.0).xxxx - smoothstep(((0.5 * limit_5)).xxxx, (limit_5).xxxx, abs((z - (reference_z).xxxx)))));
    float weight_9 = dot(blend, (1.0).xxxx);
    const float _e112 = rexao_f(30u);
    rexao_put(0u, gid_7.x, gid_7.y, ((_e68 * weight_9) / (dot(blend, z) + (_e112 * weight_9))));
    return;
}

[numthreads(8, 8, 1)]
void light_apply(uint3 gid_8 : SV_DispatchThreadID)
{
    bool local_29 = (bool)0;
    bool local_30 = (bool)0;

    const uint _e3 = prm(7u);
    const uint _e4 = SCALE();
    if (!((gid_8.x >= (_e3 * _e4)))) {
        const uint _e12 = prm(8u);
        const uint _e13 = SCALE();
        local_29 = (gid_8.y >= (_e12 * _e13));
    } else {
        local_29 = true;
    }
    bool _e17 = local_29;
    if (_e17) {
        return;
    }
    const uint _e19 = prm(5u);
    const uint _e21 = SCALE();
    uint x_17 = (_e19 + naga_div(gid_8.x, _e21));
    const uint _e25 = prm(6u);
    const uint _e27 = SCALE();
    uint y_16 = (_e25 + naga_div(gid_8.y, _e27));
    const uint _e31 = SCALE();
    const uint _e33 = SCALE();
    const uint _e36 = SCALE();
    uint k_9 = ((naga_mod(gid_8.y, _e31) * _e33) + naga_mod(gid_8.x, _e36));
    const uint _e45 = read_sample(0u, 0u, 0u, x_17, y_16, k_9);
    write_sample(0u, 0u, 0u, x_17, y_16, k_9, _e45);
    const float _e49 = rexao_depth_at(gid_8.x, gid_8.y);
    luz_rt2_apply(gid_8, x_17, y_16, k_9, 0u, _e49);
    float _e53 = luz_p[31].y;
    if (!((_e53 > 0.0))) {
        const uint _e60 = prm(55u);
        local_30 = (_e60 > 0u);
    } else {
        local_30 = true;
    }
    bool _e64 = local_30;
    if (_e64) {
        uint _e83 = lit_now;
        gi_store(((17u + (gid_8.x & 1u)) + (2u * (gid_8.y & 1u))), naga_div(gid_8.x, 2u), naga_div(gid_8.y, 2u), (float4(_e83 & 0xFF, _e83 >> 8 & 0xFF, _e83 >> 16 & 0xFF, _e83 >> 24) / 255.0).xyz);
        return;
    } else {
        return;
    }
}

[numthreads(8, 8, 1)]
void ao_apply(uint3 gid_9 : SV_DispatchThreadID)
{
    bool local_31 = (bool)0;
    float3 rgb = float3(0.05, 0.05, 0.35);
    float ao_1 = 1.0;
    bool local_32 = (bool)0;
    float total_2 = 0.0;
    float weight_5 = 0.0;
    float nearest = 1e30;
    float nearest_occ = 0.0;
    uint j_3 = 0u;
    float occ_1 = 0.0;
    float total_3 = 0.0;
    float weight_6 = 0.0;
    uint j_4 = 0u;

    const uint _e2 = prm(7u);
    const uint _e3 = SCALE();
    uint sw_2 = (_e2 * _e3);
    const uint _e6 = prm(8u);
    const uint _e7 = SCALE();
    uint sh_2 = (_e6 * _e7);
    if (!((gid_9.x >= sw_2))) {
        local_31 = (gid_9.y >= sh_2);
    } else {
        local_31 = true;
    }
    bool _e17 = local_31;
    if (_e17) {
        return;
    }
    const uint _e19 = prm(5u);
    const uint _e21 = SCALE();
    uint x_18 = (_e19 + naga_div(gid_9.x, _e21));
    const uint _e25 = prm(6u);
    const uint _e27 = SCALE();
    uint y_17 = (_e25 + naga_div(gid_9.y, _e27));
    const uint _e31 = SCALE();
    const uint _e33 = SCALE();
    const uint _e36 = SCALE();
    uint k_10 = ((naga_mod(gid_9.y, _e31) * _e33) + naga_mod(gid_9.x, _e36));
    const uint _e40 = prm(2u);
    const float _e43 = rexao_depth_at(gid_9.x, gid_9.y);
    const uint _e45 = prm(12u);
    const uint _e52 = read_sample(0u, 0u, 0u, x_18, y_17, k_10);
    write_sample(0u, 0u, 0u, x_18, y_17, k_10, _e52);
    if ((_e45 == 1u)) {
        if ((_e43 > 0.0)) {
            float g_4 = (1.0 - clamp((log2(max(_e43, 1.0)) / 12.0), 0.0, 1.0));
            rgb = (g_4).xxx;
        }
        float3 _e73 = rgb;
        uint3 o_4 = naga_f2u32(clamp(((_e73 * 255.0) + (0.5).xxx), (0.0).xxx, (255.0).xxx));
        const uint _e86 = prm(0u);
        const uint _e88 = prm(1u);
        const uint _e89 = read_sample(_e40, _e86, _e88, x_18, y_17, k_10);
        const uint _e91 = prm(0u);
        const uint _e93 = prm(1u);
        write_sample(_e40, _e91, _e93, x_18, y_17, k_10, ((((_e89 & 4278190080u) | o_4.x) | (o_4.y << 8u)) | (o_4.z << 16u)));
        return;
    }
    const uint _e110 = prm(55u);
    const uint _e112 = prm(55u);
    uint ao_plane = ((_e112 != 0u) ? _e110 : 1u);
    if ((_e43 > 0.0)) {
        const uint _e121 = prm(34u);
        local_32 = (_e121 == 1u);
    } else {
        local_32 = false;
    }
    bool _e125 = local_32;
    if (_e125) {
        const float _e127 = rexao_half_coord(gid_9.x, sw_2);
        const float _e129 = rexao_half_coord(gid_9.y, sh_2);
        uint x0_2 = naga_f2u32(_e127);
        uint y0_2 = naga_f2u32(_e129);
        const uint _e135 = prm(9u);
        uint x1_3 = min((x0_2 + 1u), (_e135 - 1u));
        const uint _e142 = prm(10u);
        uint y1_3 = min((y0_2 + 1u), (_e142 - 1u));
        float ax_5 = clamp((_e127 - float(x0_2)), 0.0, 1.0);
        float ay_5 = clamp((_e129 - float(y0_2)), 0.0, 1.0);
        const float _e167 = rexao_f(17u);
        const float _e171 = rexao_depth_step(_e43);
        float limit_6 = max((min((0.02 * _e43), (0.5 * _e167)) + (2.0 * _e171)), 1e-6);
        uint2 loop_bound_30 = uint2(4294967295u, 4294967295u);
        bool loop_init_29 = true;
        while(true) {
            if (all(loop_bound_30 == uint2(0u, 0u))) { break; }
            loop_bound_30 -= uint2(loop_bound_30.y == 0u, 1u);
            if (!loop_init_29) {
                uint _e235 = j_3;
                j_3 = (_e235 + 1u);
            }
            loop_init_29 = false;
            uint _e179 = j_3;
            if ((_e179 < 4u)) {
            } else {
                break;
            }
            {
                uint _e182 = j_3;
                uint qx_4 = (((_e182 & 1u) != 0u) ? x1_3 : x0_2);
                uint _e188 = j_3;
                uint qy_4 = (((_e188 & 2u) != 0u) ? y1_3 : y0_2);
                uint _e196 = j_3;
                uint _e204 = j_3;
                float bw_4 = max(((((_e196 & 1u) != 0u) ? ax_5 : (1.0 - ax_5)) * (((_e204 & 2u) != 0u) ? ay_5 : (1.0 - ay_5))), 0.001);
                const float _e214 = rexao_get(0u, qx_4, qy_4);
                if ((_e214 <= 0.0)) {
                    continue;
                }
                float gap_2 = abs((_e214 - _e43));
                const float _e219 = rexao_get(ao_plane, qx_4, qy_4);
                float occ_3 = (1.0 - _e219);
                float _e222 = nearest;
                if ((gap_2 < _e222)) {
                    nearest = gap_2;
                    nearest_occ = occ_3;
                }
                float w_8 = (bw_4 * max(0.0, (1.0 - (gap_2 / limit_6))));
                float _e230 = total_2;
                total_2 = (_e230 + (occ_3 * w_8));
                float _e233 = weight_5;
                weight_5 = (_e233 + w_8);
            }
        }
        float _e240 = weight_5;
        if ((_e240 > 0.0001)) {
            float _e243 = total_2;
            float _e244 = weight_5;
            occ_1 = (_e243 / _e244);
        } else {
            float _e246 = nearest;
            if ((_e246 <= (2.0 * limit_6))) {
                float _e250 = nearest_occ;
                occ_1 = _e250;
            }
        }
        const float _e252 = rexao_f(21u);
        const float _e254 = rexao_f(22u);
        float fade_1 = (1.0 - smoothstep(_e252, _e254, _e43));
        float _e258 = occ_1;
        const float _e260 = rexao_f(18u);
        ao_1 = (1.0 - ((_e258 * _e260) * fade_1));
    } else {
        if ((_e43 > 0.0)) {
            const float _e268 = rexao_half_coord(gid_9.x, sw_2);
            const float _e270 = rexao_half_coord(gid_9.y, sh_2);
            uint x0_3 = naga_f2u32(_e268);
            uint y0_3 = naga_f2u32(_e270);
            const uint _e276 = prm(9u);
            uint x1_4 = min((x0_3 + 1u), (_e276 - 1u));
            const uint _e283 = prm(10u);
            uint y1_4 = min((y0_3 + 1u), (_e283 - 1u));
            float ax_6 = clamp((_e268 - float(x0_3)), 0.0, 1.0);
            float ay_6 = clamp((_e270 - float(y0_3)), 0.0, 1.0);
            const float _e304 = rexao_f(17u);
            const float _e308 = rexao_depth_step(_e43);
            float limit_7 = max((min((0.02 * _e43), (0.5 * _e304)) + (2.0 * _e308)), 1e-6);
            uint2 loop_bound_31 = uint2(4294967295u, 4294967295u);
            bool loop_init_30 = true;
            while(true) {
                if (all(loop_bound_31 == uint2(0u, 0u))) { break; }
                loop_bound_31 -= uint2(loop_bound_31.y == 0u, 1u);
                if (!loop_init_30) {
                    uint _e368 = j_4;
                    j_4 = (_e368 + 1u);
                }
                loop_init_30 = false;
                uint _e316 = j_4;
                if ((_e316 < 4u)) {
                } else {
                    break;
                }
                {
                    uint _e319 = j_4;
                    uint qx_5 = (((_e319 & 1u) != 0u) ? x1_4 : x0_3);
                    uint _e325 = j_4;
                    uint qy_5 = (((_e325 & 2u) != 0u) ? y1_4 : y0_3);
                    uint _e333 = j_4;
                    uint _e341 = j_4;
                    float bw_5 = ((((_e333 & 1u) != 0u) ? ax_6 : (1.0 - ax_6)) * (((_e341 & 2u) != 0u) ? ay_6 : (1.0 - ay_6)));
                    const float _e349 = rexao_get(0u, qx_5, qy_5);
                    if ((_e349 <= 0.0)) {
                        continue;
                    }
                    float w_9 = (bw_5 * max(0.0, (1.0 - (abs((_e349 - _e43)) / limit_7))));
                    float _e360 = total_3;
                    const float _e361 = rexao_get(ao_plane, qx_5, qy_5);
                    total_3 = (_e360 + ((1.0 - _e361) * w_9));
                    float _e366 = weight_6;
                    weight_6 = (_e366 + w_9);
                }
            }
            const float _e372 = rexao_f(21u);
            const float _e374 = rexao_f(22u);
            float fade_2 = (1.0 - smoothstep(_e372, _e374, _e43));
            float _e378 = total_3;
            float _e379 = weight_6;
            const float _e384 = rexao_f(18u);
            ao_1 = (1.0 - (((_e378 / max(_e379, 0.5)) * _e384) * fade_2));
        }
    }
    if ((_e45 == 2u)) {
        float _e391 = ao_1;
        uint g_5 = naga_f2u32(clamp(((_e391 * 255.0) + 0.5), 0.0, 255.0));
        const uint _e401 = prm(0u);
        const uint _e403 = prm(1u);
        const uint _e404 = read_sample(_e40, _e401, _e403, x_18, y_17, k_10);
        const uint _e406 = prm(0u);
        const uint _e408 = prm(1u);
        write_sample(_e40, _e406, _e408, x_18, y_17, k_10, ((((_e404 & 4278190080u) | g_5) | (g_5 << 8u)) | (g_5 << 16u)));
        return;
    }
    float _e418 = ao_1;
    if ((_e418 >= 1.0)) {
        return;
    }
    const uint _e422 = prm(0u);
    const uint _e424 = prm(1u);
    const uint _e425 = read_sample(_e40, _e422, _e424, x_18, y_17, k_10);
    float3 rgb_7 = float3(float((_e425 & 255u)), float(((_e425 >> 8u) & 255u)), float(((_e425 >> 16u) & 255u)));
    float luma_1 = dot(rgb_7, float3(0.2126, 0.7152, 0.0722));
    float dark_1 = (smoothstep(4.0, 20.0, luma_1) * (1.0 - smoothstep(35.0, 90.0, luma_1)));
    float _e454 = ao_1;
    float occ_4 = (1.0 - _e454);
    float contact_1 = (1.0 - smoothstep(0.05, 0.3, occ_4));
    float shade_3 = (1.0 - (occ_4 * (1.0 + ((0.45 * dark_1) * contact_1))));
    uint3 out_rgb_1 = naga_f2u32(((rgb_7 * shade_3) + (0.5).xxx));
    uint o_5 = ((((_e425 & 4278190080u) | out_rgb_1.x) | (out_rgb_1.y << 8u)) | (out_rgb_1.z << 16u));
    if ((o_5 == _e425)) {
        return;
    }
    const uint _e489 = prm(0u);
    const uint _e491 = prm(1u);
    write_sample(_e40, _e489, _e491, x_18, y_17, k_10, o_5);
    return;
}

[numthreads(8, 8, 1)]
void light_water(uint3 gid_10 : SV_DispatchThreadID)
{
    bool local_33 = (bool)0;
    bool local_34 = (bool)0;
    float d = 0.0;
    float solid = 0.0;
    uint i_3 = 0u;
    bool local_35 = (bool)0;
    bool local_36 = (bool)0;
    bool local_37 = (bool)0;
    bool local_38 = (bool)0;
    float3 way = (float3)0;
    float t_1 = 0.0;
    float next = (float)0;
    float seen = 0.0;
    float2 cell_1 = (0.0).xx;
    bool sky = false;
    uint i_4 = 0u;
    bool local_39 = (bool)0;
    bool local_40 = (bool)0;
    float lo = (float)0;
    float hi = (float)0;
    uint j_5 = (uint)0;
    bool local_41 = (bool)0;
    bool local_42 = (bool)0;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    uint2 half_ = uint2(_e2, _e4);
    const uint _e7 = prm(13u);
    if ((_e7 == 0u)) {
        if ((gid_10.x < half_.x)) {
            local_33 = (gid_10.y < half_.y);
        } else {
            local_33 = false;
        }
        bool _e19 = local_33;
        if (_e19) {
            const float3 _e26 = gi_read(17u, gid_10.x, gid_10.y);
            const float3 _e30 = gi_read(18u, gid_10.x, gid_10.y);
            const float3 _e35 = gi_read(19u, gid_10.x, gid_10.y);
            const float3 _e40 = gi_read(20u, gid_10.x, gid_10.y);
            gi_store(21u, gid_10.x, gid_10.y, (0.25 * (((_e26 + _e30) + _e35) + _e40)));
        }
        return;
    }
    const uint _e46 = prm(7u);
    const uint _e47 = SCALE();
    if (!((gid_10.x >= (_e46 * _e47)))) {
        const uint _e55 = prm(8u);
        const uint _e56 = SCALE();
        local_34 = (gid_10.y >= (_e55 * _e56));
    } else {
        local_34 = true;
    }
    bool _e60 = local_34;
    if (_e60) {
        return;
    }
    const uint _e63 = SCALE();
    float2 px_2 = (float2(gid_10.xy) / (float(_e63)).xx);
    const uint _e69 = prm(54u);
    const uint _e75 = prm(55u);
    uint tile_1 = asuint(luz_map.Load(((_e69 + (naga_f2u32((px_2.y / 16.0)) * _e75)) + naga_f2u32((px_2.x / 16.0)))*4));
    const float _e87 = rexao_depth_at(gid_10.x, gid_10.y);
    uint2 loop_bound_32 = uint2(4294967295u, 4294967295u);
    bool loop_init_31 = true;
    while(true) {
        if (all(loop_bound_32 == uint2(0u, 0u))) { break; }
        loop_bound_32 -= uint2(loop_bound_32.y == 0u, 1u);
        if (!loop_init_31) {
            uint _e288 = i_3;
            i_3 = (_e288 + 1u);
        }
        loop_init_31 = false;
        uint _e94 = i_3;
        if ((_e94 < (tile_1 & 255u))) {
        } else {
            break;
        }
        {
            const uint _e99 = prm(56u);
            uint _e104 = i_3;
            uint _e107 = asuint(luz_map.Load(((tile_1 >> 8u) + _e104)*4));
            uint k_11 = (_e99 + (12u * _e107));
            uint _e112 = asuint(luz_map.Load(k_11*4));
            uint _e118 = asuint(luz_map.Load((k_11 + 1u)*4));
            uint _e124 = asuint(luz_map.Load((k_11 + 2u)*4));
            uint _e130 = asuint(luz_map.Load((k_11 + 3u)*4));
            float4 a_8 = float4(asfloat(_e112), asfloat(_e118), asfloat(_e124), asfloat(_e130));
            uint _e137 = asuint(luz_map.Load((k_11 + 4u)*4));
            uint _e143 = asuint(luz_map.Load((k_11 + 5u)*4));
            uint _e149 = asuint(luz_map.Load((k_11 + 6u)*4));
            uint _e155 = asuint(luz_map.Load((k_11 + 7u)*4));
            float4 b_6 = float4(asfloat(_e137), asfloat(_e143), asfloat(_e149), asfloat(_e155));
            uint _e162 = asuint(luz_map.Load((k_11 + 8u)*4));
            uint _e168 = asuint(luz_map.Load((k_11 + 9u)*4));
            uint _e174 = asuint(luz_map.Load((k_11 + 10u)*4));
            uint _e180 = asuint(luz_map.Load((k_11 + 11u)*4));
            float4 c_9 = float4(asfloat(_e162), asfloat(_e168), asfloat(_e174), asfloat(_e180));
            float area = (((b_6.x - a_8.x) * (c_9.y - a_8.y)) - ((b_6.y - a_8.y) * (c_9.x - a_8.x)));
            float u_4 = ((((px_2.x - a_8.x) * (c_9.y - a_8.y)) - ((px_2.y - a_8.y) * (c_9.x - a_8.x))) / area);
            float v_8 = ((((b_6.x - a_8.x) * (px_2.y - a_8.y)) - ((b_6.y - a_8.y) * (px_2.x - a_8.x))) / area);
            if (!((u_4 < 0.0))) {
                local_35 = (v_8 < 0.0);
            } else {
                local_35 = true;
            }
            bool _e238 = local_35;
            if (!(_e238)) {
                local_36 = ((u_4 + v_8) > 1.0);
            } else {
                local_36 = true;
            }
            bool _e246 = local_36;
            if (_e246) {
                continue;
            }
            float2 here = ((a_8.zw + ((b_6.zw - a_8.zw) * u_4)) + ((c_9.zw - a_8.zw) * v_8));
            float near_2 = (1.0 / max(here.x, 1e-6));
            if (!((_e87 <= 0.0))) {
                local_37 = (near_2 < ((_e87 * 1.003) + 0.02));
            } else {
                local_37 = true;
            }
            bool _e274 = local_37;
            if (_e274) {
                float _e275 = d;
                if (!((_e275 == 0.0))) {
                    float _e281 = d;
                    local_38 = (near_2 < _e281);
                } else {
                    local_38 = true;
                }
                bool _e284 = local_38;
                if (_e284) {
                    d = near_2;
                }
                float _e285 = solid;
                solid = max(_e285, here.y);
            }
        }
    }
    float _e291 = d;
    if ((_e291 <= 0.0)) {
        return;
    }
    const uint _e295 = prm(5u);
    const float _e298 = rexao_f(52u);
    const uint _e301 = prm(6u);
    const float _e304 = rexao_f(53u);
    const uint _e312 = SCALE();
    float2 off_1 = (((float2((float(_e295) + _e298), (float(_e301) + _e304)) + ((float2(gid_10.xy) + (0.5).xx) / (float(_e312)).xx)) - (0.5).xx) - (2048.0).xx);
    const float _e325 = rexao_f(20u);
    const float _e329 = rexao_f(62u);
    float _e333 = d;
    float3 start = (float3((off_1.x / _e325), (off_1.y / _e329), 1.0) * _e333);
    const float3 _e335 = luz_to_world(start);
    float3 look = normalize(_e335);
    const float _e338 = rexao_f(49u);
    const float _e340 = rexao_f(50u);
    const float _e342 = rexao_f(51u);
    const float3 _e344 = luz_to_world(start);
    float3 p_5 = (float3(_e338, _e340, _e342) + _e344);
    float _e346 = d;
    float calm = (0.1 / (1.0 + (0.03 * _e346)));
    const float _e354 = luz_ripple(p_5.xz);
    const float _e360 = luz_ripple((p_5.xz + float2(0.15, 0.0)));
    const float _e370 = luz_ripple((p_5.xz + float2(0.0, 0.15)));
    float3 up_3 = normalize(float3((((_e354 - _e360) * calm) * 4.0), 1.0, (((_e354 - _e370) * calm) * 4.0)));
    way = reflect(look, up_3);
    float _e382 = way.y;
    way.y = max(_e382, 0.02);
    float3 _e385 = way;
    const float3 _e386 = luz_to_view(_e385);
    float2 edge_1 = float2(half_);
    float _e390 = d;
    next = (0.15 + (0.01 * _e390));
    uint2 loop_bound_33 = uint2(4294967295u, 4294967295u);
    bool loop_init_32 = true;
    while(true) {
        if (all(loop_bound_33 == uint2(0u, 0u))) { break; }
        loop_bound_33 -= uint2(loop_bound_33.y == 0u, 1u);
        if (!loop_init_32) {
            uint _e501 = i_4;
            i_4 = (_e501 + 1u);
        }
        loop_init_32 = false;
        uint _e405 = i_4;
        if ((_e405 < 36u)) {
        } else {
            break;
        }
        {
            float last_3 = t_1;
            float _e409 = next;
            t_1 = _e409;
            float _e410 = t_1;
            next = ((_e410 * 1.17) + 0.05);
            float _e415 = t_1;
            float3 q_5 = (start + (_e386 * _e415));
            if ((q_5.z < 0.5)) {
                break;
            }
            const float2 _e421 = luz_cell_of(q_5);
            if (!(any((_e421 < (0.0).xx)))) {
                local_39 = any((_e421 >= edge_1));
            } else {
                local_39 = true;
            }
            bool _e432 = local_39;
            if (_e432) {
                sky = false;
                break;
            }
            cell_1 = _e421;
            const float _e439 = rexao_get(0u, naga_f2u32(_e421.x), naga_f2u32(_e421.y));
            sky = (_e439 <= 0.0);
            bool _e442 = sky;
            if (!(_e442)) {
                local_40 = (q_5.z < (_e439 + 0.03));
            } else {
                local_40 = true;
            }
            bool _e451 = local_40;
            if (_e451) {
                continue;
            }
            float _e454 = t_1;
            if (((q_5.z - _e439) > (1.0 + (1.5 * (_e454 - last_3))))) {
                continue;
            }
            lo = last_3;
            float _e462 = t_1;
            hi = _e462;
            j_5 = 0u;
            uint2 loop_bound_34 = uint2(4294967295u, 4294967295u);
            bool loop_init_33 = true;
            while(true) {
                if (all(loop_bound_34 == uint2(0u, 0u))) { break; }
                loop_bound_34 -= uint2(loop_bound_34.y == 0u, 1u);
                if (!loop_init_33) {
                    uint _e497 = j_5;
                    j_5 = (_e497 + 1u);
                }
                loop_init_33 = false;
                uint _e466 = j_5;
                if ((_e466 < 5u)) {
                } else {
                    break;
                }
                {
                    float _e469 = lo;
                    float _e470 = hi;
                    float mid_1 = (0.5 * (_e469 + _e470));
                    float3 m = (start + (_e386 * mid_1));
                    const float2 _e476 = luz_cell_of(m);
                    const float _e486 = rexao_get(0u, naga_f2u32(max(_e476.x, 0.0)), naga_f2u32(max(_e476.y, 0.0)));
                    if ((_e486 > 0.0)) {
                        local_41 = (m.z > (_e486 + 0.03));
                    } else {
                        local_41 = false;
                    }
                    bool _e496 = local_41;
                    if (_e496) {
                        hi = mid_1;
                        cell_1 = _e476;
                    } else {
                        lo = mid_1;
                    }
                }
            }
            seen = 1.0;
            break;
        }
    }
    float _e504 = seen;
    if ((_e504 == 0.0)) {
        bool _e509 = sky;
        local_42 = _e509;
    } else {
        local_42 = false;
    }
    bool _e511 = local_42;
    if (_e511) {
        seen = 0.8;
    }
    float2 _e513 = cell_1;
    float2 _e514 = cell_1;
    float2 border = (min(_e513, (edge_1 - _e514)) / edge_1);
    float _e518 = seen;
    float _e529 = solid;
    seen = (((_e518 * smoothstep(0.0, 0.12, border.x)) * smoothstep(0.0, 0.08, border.y)) * smoothstep(0.0, 0.5, _e529));
    float _e534 = seen;
    if ((_e534 <= 0.0)) {
        return;
    }
    float2 _e537 = cell_1;
    float2 a_9 = clamp((_e537 - (0.5).xx), (0.0).xx, (edge_1 - (1.001).xx));
    uint2 c0_ = naga_f2u32(a_9);
    uint2 c1_ = min((c0_ + (1u).xx), (half_ - (1u).xx));
    float2 f_3 = frac(a_9);
    const float3 _e559 = gi_read(21u, c0_.x, c0_.y);
    const float3 _e563 = gi_read(21u, c1_.x, c0_.y);
    const float3 _e569 = gi_read(21u, c0_.x, c1_.y);
    const float3 _e573 = gi_read(21u, c1_.x, c1_.y);
    float3 mirrored = lerp(lerp(_e559, _e563, f_3.x), lerp(_e569, _e573, f_3.x), f_3.y);
    float grazing = pow((1.0 - clamp(-(look.y), 0.0, 1.0)), 3.0);
    float _e587 = seen;
    const float _e594 = rexao_f(57u);
    float amount_2 = min(((_e587 * (0.35 + (0.45 * grazing))) * _e594), 0.95);
    uint plane_6 = ((17u + (gid_10.x & 1u)) + (2u * (gid_10.y & 1u)));
    const float3 _e615 = gi_read(plane_6, naga_div(gid_10.x, 2u), naga_div(gid_10.y, 2u));
    float bright = max(_e615.x, max(_e615.y, _e615.z));
    float3 c_10 = ((_e615 * (1.0 - ((0.6 * amount_2) * (1.0 - smoothstep(0.15, 0.5, bright))))) + ((((1.0).xxx - _e615) * mirrored) * amount_2));
    float _e641 = luz_p[31].y;
    if ((_e641 > 0.0)) {
        gi_store(plane_6, naga_div(gid_10.x, 2u), naga_div(gid_10.y, 2u), c_10);
    }
    const uint _e651 = prm(5u);
    const uint _e653 = SCALE();
    const uint _e657 = prm(6u);
    const uint _e659 = SCALE();
    const uint _e663 = SCALE();
    const uint _e665 = SCALE();
    const uint _e668 = SCALE();
    const uint2 _e671 = sample_at((_e651 + naga_div(gid_10.x, _e653)), (_e657 + naga_div(gid_10.y, _e659)), ((naga_mod(gid_10.y, _e663) * _e665) + naga_mod(gid_10.x, _e668)));
    const float _e675 = rexao_ign(gid_10.x, gid_10.y);
    float4 _e684 = picture.Load(int3(_e671, int(0)));
    lit_picture[_e671] = float4((c_10 + (((_e675 - 0.5) / 255.0)).xxx), _e684.w);
    return;
}

[numthreads(8, 8, 1)]
void light_dof(uint3 gid_11 : SV_DispatchThreadID)
{
    bool local_43 = (bool)0;
    float4 sum_2 = (float4)0;
    uint i_5 = 0u;
    bool local_44 = (bool)0;
    bool local_45 = (bool)0;
    bool local_46 = (bool)0;
    bool local_47 = (bool)0;
    float3 c_1 = (float3)0;
    float4 sum_3 = (0.0).xxxx;
    uint j_6 = 0u;

    const uint _e2 = prm(9u);
    const uint _e4 = prm(10u);
    uint2 half_1 = uint2(_e2, _e4);
    const uint _e7 = prm(13u);
    if ((_e7 < 2u)) {
        if (!((gid_11.x >= half_1.x))) {
            local_43 = (gid_11.y >= half_1.y);
        } else {
            local_43 = true;
        }
        bool _e20 = local_43;
        if (_e20) {
            return;
        }
        const uint _e22 = prm(13u);
        if ((_e22 == 0u)) {
            const float3 _e31 = gi_read(17u, gid_11.x, gid_11.y);
            const float3 _e35 = gi_read(18u, gid_11.x, gid_11.y);
            const float3 _e40 = gi_read(19u, gid_11.x, gid_11.y);
            const float3 _e45 = gi_read(20u, gid_11.x, gid_11.y);
            gi_store(21u, gid_11.x, gid_11.y, (0.25 * (((_e31 + _e35) + _e40) + _e45)));
            return;
        }
        const float _e52 = rexao_get(0u, gid_11.x, gid_11.y);
        const float _e53 = luz_blur_at(_e52);
        const float3 _e57 = gi_read(21u, gid_11.x, gid_11.y);
        sum_2 = float4(_e57, 1.0);
        if ((_e53 > 0.2)) {
            const float _e64 = rexao_f(62u);
            const float _e67 = rexao_f(20u);
            float2 radius_1 = float2(_e53, ((_e53 * _e64) / _e67));
            uint2 loop_bound_35 = uint2(4294967295u, 4294967295u);
            bool loop_init_34 = true;
            while(true) {
                if (all(loop_bound_35 == uint2(0u, 0u))) { break; }
                loop_bound_35 -= uint2(loop_bound_35.y == 0u, 1u);
                if (!loop_init_34) {
                    uint _e137 = i_5;
                    i_5 = (_e137 + 1u);
                }
                loop_init_34 = false;
                uint _e72 = i_5;
                if ((_e72 < 32u)) {
                } else {
                    break;
                }
                {
                    uint _e75 = i_5;
                    float r_4 = sqrt(((float(_e75) + 0.5) / 32.0));
                    uint _e82 = i_5;
                    float a_10 = (2.39996 * float(_e82));
                    uint2 q_6 = naga_f2u32(clamp(((float2(gid_11.xy) + ((radius_1 * r_4) * float2(cos(a_10), sin(a_10)))) + (0.5).xx), (0.0).xx, (float2(half_1) - (1.0).xx)));
                    const float _e108 = rexao_get(0u, q_6.x, q_6.y);
                    const float _e115 = luz_blur_at(_e108);
                    float w_10 = smoothstep(((r_4 * _e53) - 0.75), ((r_4 * _e53) + 0.75), (_e115 + 0.25));
                    float4 _e119 = sum_2;
                    const float3 _e123 = gi_read(21u, q_6.x, q_6.y);
                    if ((_e52 <= 0.0)) {
                        local_44 = (_e108 <= 0.0);
                    } else {
                        local_44 = false;
                    }
                    bool _e131 = local_44;
                    sum_2 = (_e119 + (float4((_e131 ? _e57 : _e123), 1.0) * w_10));
                }
            }
        }
        float4 _e143 = sum_2;
        float _e146 = sum_2.w;
        gi_store(22u, gid_11.x, gid_11.y, (_e143.xyz / (_e146).xxx));
        return;
    }
    const uint _e151 = prm(7u);
    const uint _e152 = SCALE();
    if (!((gid_11.x >= (_e151 * _e152)))) {
        const uint _e160 = prm(8u);
        const uint _e161 = SCALE();
        local_45 = (gid_11.y >= (_e160 * _e161));
    } else {
        local_45 = true;
    }
    bool _e165 = local_45;
    if (_e165) {
        return;
    }
    const float _e168 = rexao_depth_at(gid_11.x, gid_11.y);
    const float _e169 = luz_blur_at(_e168);
    const float3 _e187 = gi_read(((17u + (gid_11.x & 1u)) + (2u * (gid_11.y & 1u))), naga_div(gid_11.x, 2u), naga_div(gid_11.y, 2u));
    if (!((dot(_e187, (1.0).xxx) <= 0.0))) {
        float _e199 = luz_p[30].w;
        local_46 = (_e199 <= 0.0);
    } else {
        local_46 = true;
    }
    bool alone = local_46;
    if ((_e169 <= 0.2)) {
        local_47 = alone;
    } else {
        local_47 = false;
    }
    bool _e209 = local_47;
    if (_e209) {
        return;
    }
    c_1 = _e187;
    if ((_e169 > 0.2)) {
        float2 at_4 = max((((float2(gid_11.xy) + (0.5).xx) * 0.5) - (0.5).xx), (0.0).xx);
        uint2 a_11 = naga_f2u32(at_4);
        float2 f_4 = frac(at_4);
        uint2 loop_bound_36 = uint2(4294967295u, 4294967295u);
        bool loop_init_35 = true;
        while(true) {
            if (all(loop_bound_36 == uint2(0u, 0u))) { break; }
            loop_bound_36 -= uint2(loop_bound_36.y == 0u, 1u);
            if (!loop_init_35) {
                uint _e285 = j_6;
                j_6 = (_e285 + 1u);
            }
            loop_init_35 = false;
            uint _e233 = j_6;
            if ((_e233 < 4u)) {
            } else {
                break;
            }
            {
                uint _e236 = j_6;
                uint _e239 = j_6;
                uint2 o_6 = uint2((_e236 & 1u), (_e239 >> 1u));
                uint2 q_7 = min((a_11 + o_6), (half_1 - (1u).xx));
                const float _e251 = rexao_get(0u, q_7.x, q_7.y);
                const float _e252 = luz_blur_at(_e251);
                float near_3 = clamp((_e252 / _e169), 0.0, 1.0);
                float w_11 = (((((o_6.x == 1u) ? f_4.x : (1.0 - f_4.x)) * ((o_6.y == 1u) ? f_4.y : (1.0 - f_4.y))) * near_3) * near_3);
                float4 _e276 = sum_3;
                const float3 _e280 = gi_read(22u, q_7.x, q_7.y);
                sum_3 = (_e276 + (float4(_e280, 1.0) * w_11));
            }
        }
        float4 _e288 = sum_3;
        float _e291 = sum_3.w;
        float _e300 = sum_3.w;
        c_1 = lerp(_e187, (_e288.xyz / (max(_e291, 0.0001)).xxx), (smoothstep(0.2, 1.2, _e169) * smoothstep(0.0, 0.05, _e300)));
    }
    if (!(alone)) {
        float3 _e307 = c_1;
        const float3 _e308 = luz_specks(gid_11, _e168, _e307);
        c_1 = _e308;
    }
    float3 _e309 = c_1;
    const float _e312 = rexao_ign(gid_11.x, gid_11.y);
    c_1 = (_e309 + (((_e312 - 0.5) / 255.0)).xxx);
    const uint _e320 = prm(5u);
    const uint _e322 = SCALE();
    const uint _e326 = prm(6u);
    const uint _e328 = SCALE();
    const uint _e332 = SCALE();
    const uint _e334 = SCALE();
    const uint _e337 = SCALE();
    const uint2 _e340 = sample_at((_e320 + naga_div(gid_11.x, _e322)), (_e326 + naga_div(gid_11.y, _e328)), ((naga_mod(gid_11.y, _e332) * _e334) + naga_mod(gid_11.x, _e337)));
    float3 _e342 = c_1;
    float4 _e345 = picture.Load(int3(_e340, int(0)));
    lit_picture[_e340] = float4(_e342, _e345.w);
    return;
}
