// =============================================================================
// NEON Engine - procedural PBR texture & normal-map generator (implementation)
// =============================================================================
#include "render/procedural_texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace neon {
namespace render {
namespace {

constexpr f32 PI = 3.14159265358979323846f;

f32 clamp01(f32 v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
f32 mixf(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
math::Vec3 mix3(const math::Vec3& a, const math::Vec3& b, f32 t) {
    return {mixf(a.x, b.x, t), mixf(a.y, b.y, t), mixf(a.z, b.z, t)};
}

u32 hash_u32(u32 x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

f32 hash2(u32 x, u32 y, u32 seed) {
    return static_cast<f32>(hash_u32(x * 374761393u + y * 668265263u + seed * 1442695041u) & 0xFFFFFFu) /
           static_cast<f32>(0x1000000u);
}

// Periodic value noise so every texture tiles seamlessly in both axes.
f32 vnoise(f32 u, f32 v, u32 period, u32 seed) {
    const f32 fx = u * static_cast<f32>(period);
    const f32 fy = v * static_cast<f32>(period);
    const i32 x0 = static_cast<i32>(std::floor(fx));
    const i32 y0 = static_cast<i32>(std::floor(fy));
    const f32 tx = fx - std::floor(fx);
    const f32 ty = fy - std::floor(fy);
    const f32 sx = tx * tx * (3.0f - 2.0f * tx);
    const f32 sy = ty * ty * (3.0f - 2.0f * ty);
    const u32 p = period;
    const u32 ix0 = static_cast<u32>((x0 % static_cast<i32>(p) + static_cast<i32>(p)) % static_cast<i32>(p));
    const u32 iy0 = static_cast<u32>((y0 % static_cast<i32>(p) + static_cast<i32>(p)) % static_cast<i32>(p));
    const u32 ix1 = (ix0 + 1u) % p;
    const u32 iy1 = (iy0 + 1u) % p;
    const f32 a = hash2(ix0, iy0, seed);
    const f32 b = hash2(ix1, iy0, seed);
    const f32 c = hash2(ix0, iy1, seed);
    const f32 d = hash2(ix1, iy1, seed);
    return mixf(mixf(a, b, sx), mixf(c, d, sx), sy);
}

f32 fbm_tile(f32 u, f32 v, u32 base_period, u32 octaves, u32 seed) {
    f32 sum = 0.0f, amp = 0.5f, norm = 0.0f;
    u32 period = base_period;
    for (u32 i = 0; i < octaves; ++i) {
        sum += vnoise(u, v, period, seed + i * 101u) * amp;
        norm += amp;
        amp *= 0.5f;
        period *= 2u;
    }
    return sum / std::max(norm, 1e-5f);
}

// 5x7 compact bitmap font for procedural signage textures.
const u8* glyph5x7(char ch) {
    static const std::array<u8, 7> blank{0,0,0,0,0,0,0};
    static const std::array<u8, 7> A{14,17,17,31,17,17,17}, B{30,17,17,30,17,17,30},
        C{14,17,16,16,16,17,14}, D{30,17,17,17,17,17,30}, E{31,16,16,30,16,16,31},
        F{31,16,16,30,16,16,16}, G{14,17,16,23,17,17,15}, H{17,17,17,31,17,17,17},
        I{14,4,4,4,4,4,14}, J{7,2,2,2,2,18,12}, K{17,18,20,24,20,18,17},
        L{16,16,16,16,16,16,31}, M{17,27,21,21,17,17,17}, N{17,25,21,19,17,17,17},
        O{14,17,17,17,17,17,14}, P{30,17,17,30,16,16,16}, Q{14,17,17,17,21,18,13},
        R{30,17,17,30,20,18,17}, S{15,16,16,14,1,1,30}, T{31,4,4,4,4,4,4},
        U{17,17,17,17,17,17,14}, V{17,17,17,17,17,10,4}, W{17,17,17,21,21,21,10},
        X{17,17,10,4,10,17,17}, Y{17,17,10,4,4,4,4}, Z{31,1,2,4,8,16,31},
        D0{14,17,19,21,25,17,14}, D1{4,12,4,4,4,4,14}, D2{14,17,1,6,8,16,31},
        D3{30,1,1,14,1,1,30}, D4{2,6,10,18,31,2,2}, D5{31,16,30,1,1,17,14},
        D6{6,8,16,30,17,17,14}, D7{31,1,2,4,8,8,8}, D8{14,17,17,14,17,17,14},
        D9{14,17,17,15,1,2,12}, DASH{0,0,0,31,0,0,0};
    switch (ch) {
        case 'A': return A.data(); case 'B': return B.data(); case 'C': return C.data();
        case 'D': return D.data(); case 'E': return E.data(); case 'F': return F.data();
        case 'G': return G.data(); case 'H': return H.data(); case 'I': return I.data();
        case 'J': return J.data(); case 'K': return K.data(); case 'L': return L.data();
        case 'M': return M.data(); case 'N': return N.data(); case 'O': return O.data();
        case 'P': return P.data(); case 'Q': return Q.data(); case 'R': return R.data();
        case 'S': return S.data(); case 'T': return T.data(); case 'U': return U.data();
        case 'V': return V.data(); case 'W': return W.data(); case 'X': return X.data();
        case 'Y': return Y.data(); case 'Z': return Z.data();
        case '0': return D0.data(); case '1': return D1.data(); case '2': return D2.data();
        case '3': return D3.data(); case '4': return D4.data(); case '5': return D5.data();
        case '6': return D6.data(); case '7': return D7.data(); case '8': return D8.data();
        case '9': return D9.data(); case '-': return DASH.data();
        default: return blank.data();
    }
}

void draw_text(std::vector<u8>& rgba, u32 size, u32 x0, u32 y0, u32 scale,
               const std::string& text, const math::Vec3& col) {
    u32 cursor = x0;
    for (char ch : text) {
        const u8* g = glyph5x7(ch);
        for (u32 row = 0; row < 7; ++row) {
            for (u32 cx = 0; cx < 5; ++cx) {
                if (!(g[row] & (1u << (4u - cx)))) continue;
                for (u32 sy = 0; sy < scale; ++sy) {
                    for (u32 sx = 0; sx < scale; ++sx) {
                        const u32 px = (cursor + cx * scale + sx) % size;
                        const u32 py = (y0 + row * scale + sy) % size;
                        u8* p = &rgba[(py * size + px) * 4];
                        p[0] = static_cast<u8>(clamp01(col.x) * 255.0f);
                        p[1] = static_cast<u8>(clamp01(col.y) * 255.0f);
                        p[2] = static_cast<u8>(clamp01(col.z) * 255.0f);
                    }
                }
            }
        }
        cursor += 6u * scale;
    }
}

void put_px(std::vector<u8>& rgba, u32 size, u32 x, u32 y, const math::Vec3& c, f32 a = 1.0f) {
    x = ((x % size) + size) % size;
    y = ((y % size) + size) % size;
    u8* p = &rgba[(y * size + x) * 4];
    for (int k = 0; k < 3; ++k) {
        const f32 old = p[k] / 255.0f;
        p[k] = static_cast<u8>(clamp01(mixf(old, c[static_cast<usize>(k)], a)) * 255.0f);
    }
}

// Tileable material height field in [0,1] (independent from painted colour).
f32 height_at(TexStyle style, f32 u, f32 v, u32 seed) {
    switch (style) {
        case TexStyle::Asphalt:
        case TexStyle::RoadStraight:
        case TexStyle::RoadCrosswalk:
            return fbm_tile(u, v, 32, 3, seed) * 0.8f + hash2(static_cast<u32>(u * 512), static_cast<u32>(v * 512), seed) * 0.2f;
        case TexStyle::Sidewalk: {
            const f32 gu = u * 4.0f, gv = v * 4.0f;
            const f32 fu = gu - std::floor(gu), fv = gv - std::floor(gv);
            const f32 joint = (fu < 0.035f || fu > 0.965f || fv < 0.035f || fv > 0.965f) ? 0.2f : 1.0f;
            return joint * (0.8f + 0.2f * fbm_tile(u, v, 32, 2, seed));
        }
        case TexStyle::Brick:
        case TexStyle::BrickBrown: {
            const f32 rows = 16.0f, cols = 8.0f;
            const f32 ry = v * rows;
            const u32 row = static_cast<u32>(ry);
            const f32 shift = (row & 1u) ? 0.5f : 0.0f;
            const f32 fx = (u * cols + shift) - std::floor(u * cols + shift);
            const f32 fy = ry - row;
            const bool mortar = fx < 0.045f || fx > 0.955f || fy < 0.08f || fy > 0.92f;
            return mortar ? 0.15f : 0.85f + 0.15f * fbm_tile(u, v, 64, 2, seed);
        }
        case TexStyle::Concrete:
            return 0.7f + 0.3f * fbm_tile(u, v, 16, 4, seed);
        case TexStyle::Stone:
            return 0.85f + 0.15f * fbm_tile(u, v, 8, 3, seed);
        case TexStyle::GlassTowerBlue:
        case TexStyle::GlassTowerTeal:
        case TexStyle::GlassTowerBronze: {
            const f32 fu = (u * 8.0f) - std::floor(u * 8.0f);
            const f32 fv = (v * 8.0f) - std::floor(v * 8.0f);
            return (fu < 0.06f || fv < 0.08f) ? 0.2f : 0.95f;
        }
        case TexStyle::BuildingWindows:
        case TexStyle::BuildingArtDeco: {
            const f32 fu = (u * 6.0f) - std::floor(u * 6.0f);
            const f32 fv = (v * 4.0f) - std::floor(v * 4.0f);
            const bool win = fu > 0.22f && fu < 0.78f && fv > 0.24f && fv < 0.78f;
            return win ? 0.25f : 0.9f;
        }
        case TexStyle::ShopFront: {
            const f32 fv = v;
            return (fv < 0.22f) ? 0.85f : 0.35f;
        }
        case TexStyle::TireRubber: {
            const f32 fu = (u * 12.0f) - std::floor(u * 12.0f);
            return fu < 0.25f ? 0.25f : 0.95f;
        }
        case TexStyle::ContainerRed:
        case TexStyle::ContainerBlue:
        case TexStyle::ContainerTeal: {
            return 0.5f + 0.5f * std::sin(u * 32.0f * 2.0f * PI / 2.0f);
        }
        case TexStyle::WoodPlanks: {
            const f32 fv = (v * 8.0f) - std::floor(v * 8.0f);
            const f32 seam = (fv < 0.06f || fv > 0.94f) ? 0.2f : 1.0f;
            return seam * (0.7f + 0.3f * fbm_tile(u, v * 8.0f, 32, 2, seed));
        }
        default:
            return 0.5f + 0.5f * (fbm_tile(u, v, 16, 3, seed) - 0.5f);
    }
}

math::Vec3 albedo_at(TexStyle style, f32 u, f32 v, u32 seed, math::Vec3 tint, const std::vector<u8>* overlay) {
    (void)overlay;
    const f32 n1 = fbm_tile(u, v, 16, 4, seed);
    const f32 n2 = fbm_tile(u, v, 64, 2, seed + 17u);
    switch (style) {
        case TexStyle::Asphalt: {
            const f32 base = 0.10f + 0.09f * n1 + 0.05f * (n2 - 0.5f);
            const f32 crack = std::fabs(vnoise(u * 2.0f, v * 2.0f, 24, seed + 5u) - 0.5f) < 0.012f ? 0.45f : 1.0f;
            return math::Vec3(base, base * 1.02f, base * 1.1f) * (crack);
        }
        case TexStyle::RoadStraight: {
            const f32 base = 0.095f + 0.075f * n1;
            math::Vec3 c(base, base * 1.02f, base * 1.1f);
            // v axis runs along the road direction; u across the road width [0,1].
            // Double yellow centre lines at u=0.485 / 0.515, dashed white lane lines at u=0.25 / 0.75.
            const float du_c = std::min(std::fabs(u - 0.485f), std::fabs(u - 0.515f));
            if (du_c < 0.008f) c = math::Vec3(0.85f, 0.62f, 0.08f) * (0.75f + 0.25f * n2);
            const float du_l = std::min(std::fabs(u - 0.25f), std::fabs(u - 0.75f));
            if (du_l < 0.006f && (v * 4.0f - std::floor(v * 4.0f)) < 0.52f)
                c = math::Vec3(0.82f, 0.84f, 0.86f) * (0.75f + 0.25f * n2);
            if (u < 0.025f || u > 0.975f) c = math::Vec3(0.78f, 0.80f, 0.82f) * (0.8f + 0.2f * n2);
            return c;
        }
        case TexStyle::RoadCrosswalk: {
            const f32 base = 0.10f + 0.06f * n1;
            math::Vec3 c(base, base, base * 1.05f);
            const f32 stripe = (u * 10.0f) - std::floor(u * 10.0f);
            if (stripe < 0.55f && v > 0.08f && v < 0.92f) {
                const f32 wear = 0.65f + 0.35f * n2;
                c = math::Vec3(0.86f, 0.87f, 0.88f) * wear;
            }
            return c;
        }
        case TexStyle::Sidewalk: {
            const f32 h = height_at(TexStyle::Sidewalk, u, v, seed);
            const f32 slab_tint = hash2(static_cast<u32>(u * 4), static_cast<u32>(v * 4), seed) * 0.08f;
            const f32 val = (h < 0.5f ? 0.24f : 0.42f) + slab_tint + (n1 - 0.5f) * 0.08f;
            return math::Vec3(val, val * 1.01f, val * 1.04f);
        }
        case TexStyle::Grass: {
            const f32 blade = hash2(static_cast<u32>(u * 512), static_cast<u32>(v * 512), seed + 3u);
            return mix3(math::Vec3(0.08f, 0.24f, 0.06f), math::Vec3(0.24f, 0.46f, 0.11f), n1 * 0.7f + blade * 0.3f);
        }
        case TexStyle::Brick:
        case TexStyle::BrickBrown: {
            const f32 rows = 16.0f, cols = 8.0f;
            const f32 ry = v * rows;
            const u32 row = static_cast<u32>(ry);
            const f32 shift = (row & 1u) ? 0.5f : 0.0f;
            const f32 bx = std::floor(u * cols + shift);
            const f32 fx = (u * cols + shift) - bx;
            const f32 fy = ry - row;
            const bool mortar = fx < 0.045f || fx > 0.955f || fy < 0.08f || fy > 0.92f;
            if (mortar) return math::Vec3(0.36f, 0.35f, 0.33f) * (0.8f + 0.2f * n2);
            const f32 br = hash2(static_cast<u32>(bx), row, seed);
            math::Vec3 c = style == TexStyle::Brick
                ? mix3(math::Vec3(0.36f, 0.12f, 0.09f), math::Vec3(0.58f, 0.24f, 0.16f), br)
                : mix3(math::Vec3(0.26f, 0.16f, 0.11f), math::Vec3(0.44f, 0.29f, 0.19f), br);
            return c * (0.85f + 0.3f * n2);
        }
        case TexStyle::Concrete: {
            const f32 p = 0.32f + 0.16f * n1;
            const f32 fu = (u * 4.0f) - std::floor(u * 4.0f);
            const f32 fv = (v * 4.0f) - std::floor(v * 4.0f);
            const f32 line = (fu < 0.012f || fv < 0.012f) ? 0.78f : 1.0f;
            return math::Vec3(p, p * 1.01f, p * 1.04f) * line;
        }
        case TexStyle::Stone: {
            const f32 vein = std::pow(1.0f - std::fabs(n1 - 0.5f) * 4.0f, 8.0f);
            return mix3(math::Vec3(0.62f, 0.63f, 0.66f), math::Vec3(0.34f, 0.36f, 0.40f), clamp01(vein * 0.5f));
        }
        case TexStyle::GlassTowerBlue:
        case TexStyle::GlassTowerTeal:
        case TexStyle::GlassTowerBronze: {
            const f32 fu = (u * 8.0f) - std::floor(u * 8.0f);
            const f32 fv = (v * 8.0f) - std::floor(v * 8.0f);
            if (fu < 0.06f || fv < 0.08f) return math::Vec3(0.06f, 0.07f, 0.09f); // dark mullion frame
            const u32 cx = static_cast<u32>(u * 8.0f), cy = static_cast<u32>(v * 8.0f);
            const f32 tint_var = hash2(cx, cy, seed) * 0.25f;
            math::Vec3 g = style == TexStyle::GlassTowerBlue ? math::Vec3(0.10f, 0.22f, 0.36f)
                         : style == TexStyle::GlassTowerTeal ? math::Vec3(0.08f, 0.26f, 0.28f)
                                                             : math::Vec3(0.28f, 0.20f, 0.12f);
            const f32 horizon_sheen = 0.15f * std::sin((u + v * 0.3f) * 2.0f * PI);
            return g * (0.85f + tint_var + horizon_sheen);
        }
        case TexStyle::BuildingWindows:
        case TexStyle::BuildingArtDeco: {
            const f32 cols = style == TexStyle::BuildingWindows ? 6.0f : 6.0f;
            const f32 rows = 4.0f;
            const f32 fu = (u * cols) - std::floor(u * cols);
            const f32 fv = (v * rows) - std::floor(v * rows);
            math::Vec3 wall = style == TexStyle::BuildingWindows
                ? math::Vec3(0.42f, 0.36f, 0.30f) * (0.8f + 0.4f * n1)
                : math::Vec3(0.66f, 0.58f, 0.56f) * (0.88f + 0.24f * n1);
            if (style == TexStyle::BuildingArtDeco && (fu < 0.12f || fu > 0.88f))
                wall = wall * 1.12f; // vertical pastel piers
            const bool win = fu > 0.22f && fu < 0.78f && fv > 0.24f && fv < 0.78f;
            if (win) {
                const u32 cx = static_cast<u32>(u * cols), cy = static_cast<u32>(v * rows);
                const f32 r = hash2(cx, cy, seed);
                const f32 glass = 0.09f + 0.08f * fv;
                math::Vec3 gc(glass * 0.9f, glass * 1.05f, glass * 1.3f);
                if (r > 0.72f) gc = math::Vec3(0.55f, 0.44f, 0.24f) * (0.5f + 0.4f * r); // pre-lit warm interior tint
                // Window sill highlight.
                return gc;
            }
            if (fv > 0.18f && fv <= 0.24f && fu > 0.18f && fu < 0.82f)
                return wall * 1.22f; // sill ledge
            return wall;
        }
        case TexStyle::ShopFront: {
            // v = 0 top signage band [0..0.2], awning [0.2..0.32], glass [0.32..0.95]
            if (v < 0.20f) {
                const math::Vec3 band = tint.x > 2.0f ? tint : math::Vec3(0.08f, 0.09f, 0.13f);
                return band;
            }
            if (v < 0.30f) {
                const f32 st = (u * 16.0f) - std::floor(u * 16.0f);
                return st < 0.5f ? tint : math::Vec3(0.90f, 0.90f, 0.88f);
            }
            const f32 fu = (u * 4.0f) - std::floor(u * 4.0f);
            if (fu < 0.05f || v > 0.94f) return math::Vec3(0.12f, 0.12f, 0.14f);
            const f32 g = 0.08f + 0.10f * v + 0.05f * n1;
            return math::Vec3(g * 0.8f, g * 1.05f, g * 1.2f);
        }
        case TexStyle::Roof: {
            const f32 r = 0.14f + 0.10f * n2 + 0.05f * n1;
            return math::Vec3(r, r * 1.02f, r * 1.05f);
        }
        case TexStyle::WaterRipples: {
            const f32 w = std::sin((u * 8.0f + n1 * 2.0f) * 2.0f * PI) * 0.5f +
                          std::cos((v * 6.0f - n2 * 2.0f) * 2.0f * PI) * 0.5f;
            return math::Vec3(0.04f + 0.02f * w, 0.16f + 0.05f * w, 0.24f + 0.06f * w);
        }
        case TexStyle::CarPaintFlake: {
            const f32 flake = hash2(static_cast<u32>(u * 256), static_cast<u32>(v * 256), seed);
            const f32 s = 0.92f + 0.08f * n1 + (flake > 0.96f ? 0.12f : 0.0f);
            return math::Vec3(s, s, s);
        }
        case TexStyle::PoliceLivery: {
            // White body panel with bold blue belt stripe + POLICE text.
            math::Vec3 c(0.90f, 0.92f, 0.95f);
            if (v > 0.42f && v < 0.66f) c = math::Vec3(0.04f, 0.12f, 0.38f);
            if (v >= 0.64f && v < 0.67f) c = math::Vec3(0.10f, 0.45f, 0.95f);
            return c;
        }
        case TexStyle::TaxiLivery: {
            math::Vec3 c(0.95f, 0.72f, 0.05f);
            if (v > 0.44f && v < 0.60f) {
                const u32 check = (static_cast<u32>(u * 32) + (v > 0.52f ? 1u : 0u)) % 2u;
                c = check ? math::Vec3(0.05f, 0.05f, 0.06f) : math::Vec3(0.95f, 0.95f, 0.95f);
            }
            return c;
        }
        case TexStyle::CarbonWeave: {
            const f32 fu = (u * 32.0f) - std::floor(u * 32.0f);
            const f32 fv = (v * 32.0f) - std::floor(v * 32.0f);
            const bool a = (static_cast<u32>(u * 32) % 2u) == (static_cast<u32>(v * 32) % 2u);
            const f32 sheen = a ? (0.4f + 0.6f * fu) : (0.4f + 0.6f * fv);
            const f32 val = 0.05f + 0.07f * sheen;
            return math::Vec3(val, val, val * 1.05f);
        }
        case TexStyle::TireRubber: {
            const f32 h = height_at(TexStyle::TireRubber, u, v, seed);
            const f32 r = 0.035f + 0.05f * h;
            return math::Vec3(r, r, r * 1.05f);
        }
        case TexStyle::RimSpokes: {
            const f32 du = u - 0.5f, dv = v - 0.5f;
            const f32 r = std::sqrt(du * du + dv * dv) * 2.0f;
            if (r > 0.95f) return math::Vec3(0.75f, 0.77f, 0.80f);
            if (r < 0.2f) return math::Vec3(0.28f, 0.30f, 0.34f);
            const f32 ang = std::atan2(dv, du);
            const f32 spoke = std::fabs(std::sin(ang * 5.0f));
            return spoke > 0.32f ? math::Vec3(0.78f, 0.80f, 0.84f) : math::Vec3(0.12f, 0.13f, 0.15f);
        }
        case TexStyle::NeonBillboardA:
        case TexStyle::NeonBillboardB:
        case TexStyle::NeonBillboardC:
        case TexStyle::NeonBillboardD: {
            math::Vec3 bg(0.03f, 0.04f, 0.09f);
            math::Vec3 c1(0.1f, 0.9f, 1.0f), c2(1.0f, 0.2f, 0.7f);
            if (style == TexStyle::NeonBillboardB) { c1 = {1.0f, 0.22f, 0.45f}; c2 = {1.0f, 0.7f, 0.15f}; }
            if (style == TexStyle::NeonBillboardD) { c1 = {0.45f, 0.3f, 1.0f}; c2 = {0.15f, 0.95f, 0.75f}; }
            // Synthwave sun / horizon disc in middle.
            const f32 cx = u - 0.5f, cy = v - 0.46f;
            const f32 r = std::sqrt(cx * cx * 2.2f + cy * cy * 2.2f);
            math::Vec3 col = bg;
            if (r < 0.34f && style != TexStyle::NeonBillboardC) {
                const f32 band = std::sin(v * 90.0f);
                if (!(v > 0.46f && band > 0.1f))
                    col = mix3(c2, c1, clamp01((v - 0.12f) * 2.5f)) * 0.95f;
            }
            // Perspective grid floor.
            if (v > 0.68f) {
                const f32 gv = (v - 0.68f) * 3.1f;
                const f32 line_v = gv > 0.0f ? std::fabs(std::sin(0.35f / gv * 6.0f)) : 0.0f;
                const f32 grid_u = std::fabs(std::sin((u - 0.5f) / std::max(0.08f, v - 0.60f) * 12.0f));
                if (line_v > 0.93f || grid_u > 0.94f) col = mix3(col, c1 * 0.9f, 0.85f);
            }
            // Neon border.
            if (u < 0.022f || u > 0.978f || v < 0.03f || v > 0.97f) col = c1;
            return col;
        }
        case TexStyle::HazardStripes: {
            const f32 s = ((u + v * 1.5f) * 8.0f) - std::floor((u + v * 1.5f) * 8.0f);
            return s < 0.5f ? math::Vec3(0.95f, 0.72f, 0.04f) : math::Vec3(0.07f, 0.07f, 0.08f);
        }
        case TexStyle::WoodPlanks: {
            const f32 h = height_at(TexStyle::WoodPlanks, u, v, seed);
            const f32 plank = hash2(0, static_cast<u32>(v * 8), seed);
            const math::Vec3 wood = mix3(math::Vec3(0.24f, 0.15f, 0.08f), math::Vec3(0.42f, 0.28f, 0.15f), plank);
            return h < 0.4f ? wood * 0.35f : wood * (0.8f + 0.4f * n2);
        }
        case TexStyle::Sand: {
            const f32 s = 0.55f + 0.15f * n1 + (n2 > 0.75f ? 0.12f : 0.0f);
            return math::Vec3(s, s * 0.88f, s * 0.64f);
        }
        case TexStyle::ContainerRed:
        case TexStyle::ContainerBlue:
        case TexStyle::ContainerTeal: {
            const f32 rib = 0.78f + 0.22f * height_at(TexStyle::ContainerRed, u, v, seed);
            math::Vec3 c = style == TexStyle::ContainerRed ? math::Vec3(0.52f, 0.10f, 0.08f)
                         : style == TexStyle::ContainerBlue ? math::Vec3(0.07f, 0.20f, 0.48f)
                                                            : math::Vec3(0.06f, 0.38f, 0.36f);
            return c * rib * (0.85f + 0.3f * n1);
        }
        case TexStyle::HelipadMarking: {
            const f32 du = u - 0.5f, dv = v - 0.5f;
            const f32 r = std::sqrt(du * du + dv * dv) * 2.0f;
            math::Vec3 c = math::Vec3(0.12f, 0.13f, 0.14f) * (0.85f + 0.3f * n1);
            if (std::fabs(r - 0.82f) < 0.035f) c = math::Vec3(0.95f, 0.78f, 0.08f);
            if (r < 0.45f) {
                // H letter: two vertical bars + crossbar
                if ((du > -0.18f && du < -0.08f || du > 0.08f && du < 0.18f) && std::fabs(dv) < 0.24f) c = {0.95f, 0.95f, 0.92f};
                if (std::fabs(dv) < 0.04f && std::fabs(du) < 0.18f) c = {0.95f, 0.95f, 0.92f};
            }
            return c;
        }
        case TexStyle::GlassTowerLit: {
            const f32 fu = (u * 8.0f) - std::floor(u * 8.0f);
            const f32 fv = (v * 8.0f) - std::floor(v * 8.0f);
            if (fu < 0.08f || fv < 0.10f) return math::Vec3(0, 0, 0);
            const u32 cx = static_cast<u32>(u * 8.0f), cy = static_cast<u32>(v * 8.0f);
            const f32 r = hash2(cx, cy, seed + 77u);
            if (r < 0.42f) return math::Vec3(0, 0, 0);
            math::Vec3 warm = r > 0.82f ? math::Vec3(0.65f, 0.88f, 1.0f) : math::Vec3(1.0f, 0.78f, 0.42f);
            return warm * (0.55f + 0.45f * r);
        }
        case TexStyle::ResidentialLit:
        case TexStyle::ArtDecoLit: {
            const f32 fu = (u * 6.0f) - std::floor(u * 6.0f);
            const f32 fv = (v * 4.0f) - std::floor(v * 4.0f);
            const bool win = fu > 0.24f && fu < 0.76f && fv > 0.26f && fv < 0.76f;
            if (!win) return math::Vec3(0, 0, 0);
            const u32 cx = static_cast<u32>(u * 6.0f), cy = static_cast<u32>(v * 4.0f);
            const f32 r = hash2(cx, cy, seed + 91u);
            if (r < 0.62f) return math::Vec3(0, 0, 0);
            return math::Vec3(1.0f, 0.74f, 0.36f) * (0.45f + 0.55f * r);
        }
        case TexStyle::ShopFrontEmissive: {
            if (v < 0.16f) {
                // Neon tube border + glow lettering region in the sign band.
                if (v < 0.02f || v > 0.135f) return tint;
                return tint * 0.22f;
            }
            if (v > 0.34f && v < 0.94f) {
                const f32 fu = (u * 4.0f) - std::floor(u * 4.0f);
                if (fu < 0.06f) return math::Vec3(0, 0, 0);
                return math::Vec3(0.85f, 0.76f, 0.52f) * 0.38f; // warm interior spill
            }
            return math::Vec3(0, 0, 0);
        }
        case TexStyle::LampGlowWhite:
        default:
            return math::Vec3(1.0f, 1.0f, 1.0f);
    }
}

bool is_emissive_only(TexStyle s) {
    return s == TexStyle::GlassTowerLit || s == TexStyle::ResidentialLit ||
           s == TexStyle::ArtDecoLit || s == TexStyle::ShopFrontEmissive;
}

} // namespace

GlbTexture make_texture(TexStyle style, u32 size, u32 seed, math::Vec3 tint) {
    size = std::clamp(size, 16u, 1024u);
    GlbTexture tex;
    tex.width = size;
    tex.height = size;
    tex.rgba.assign(static_cast<usize>(size) * size * 4, 255);
    for (u32 y = 0; y < size; ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(size);
        for (u32 x = 0; x < size; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(size);
            math::Vec3 c = albedo_at(style, u, v, seed, tint, nullptr);
            if (style != TexStyle::ShopFront &&
                style != TexStyle::NeonBillboardA && style != TexStyle::NeonBillboardB &&
                style != TexStyle::NeonBillboardC && style != TexStyle::NeonBillboardD)
                c = c * tint;
            u8* p = &tex.rgba[(y * size + x) * 4];
            p[0] = static_cast<u8>(clamp01(c.x) * 255.0f);
            p[1] = static_cast<u8>(clamp01(c.y) * 255.0f);
            p[2] = static_cast<u8>(clamp01(c.z) * 255.0f);
            p[3] = 255;
        }
    }

    // Post overlays (text / stencils) in texture space.
    if (style == TexStyle::PoliceLivery) {
        draw_text(tex.rgba, size, size * 14u / 100u, size * 46u / 100u,
                  std::max(1u, size / 64u), "POLICE", math::Vec3(0.96f, 0.97f, 1.0f));
    } else if (style == TexStyle::TaxiLivery) {
        draw_text(tex.rgba, size, size * 30u / 100u, size * 47u / 100u,
                  std::max(1u, size / 80u), "TAXI", math::Vec3(0.08f, 0.07f, 0.05f));
    } else if (style == TexStyle::NeonBillboardA) {
        draw_text(tex.rgba, size, size * 16u / 100u, size * 36u / 100u,
                  std::max(2u, size / 40u), "NEON", math::Vec3(0.85f, 1.0f, 1.0f));
        draw_text(tex.rgba, size, size * 20u / 100u, size * 52u / 100u,
                  std::max(1u, size / 64u), "CITY", math::Vec3(1.0f, 0.6f, 0.95f));
    } else if (style == TexStyle::NeonBillboardB) {
        draw_text(tex.rgba, size, size * 14u / 100u, size * 35u / 100u,
                  std::max(2u, size / 44u), "TURBO", math::Vec3(1.0f, 0.92f, 0.55f));
        draw_text(tex.rgba, size, size * 30u / 100u, size * 53u / 100u,
                  std::max(1u, size / 64u), "24H", math::Vec3(1.0f, 0.55f, 0.7f));
    } else if (style == TexStyle::NeonBillboardC) {
        draw_text(tex.rgba, size, size * 10u / 100u, size * 34u / 100u,
                  std::max(2u, size / 44u), "VICE", math::Vec3(0.45f, 1.0f, 1.0f));
        draw_text(tex.rgba, size, size * 12u / 100u, size * 52u / 100u,
                  std::max(1u, size / 64u), "BEACH", math::Vec3(1.0f, 0.8f, 0.35f));
    } else if (style == TexStyle::NeonBillboardD) {
        draw_text(tex.rgba, size, size * 18u / 100u, size * 36u / 100u,
                  std::max(2u, size / 44u), "CLUB", math::Vec3(0.6f, 1.0f, 0.9f));
        draw_text(tex.rgba, size, size * 12u / 100u, size * 53u / 100u,
                  std::max(1u, size / 64u), "NOVA", math::Vec3(1.0f, 0.45f, 0.95f));
    } else if (style == TexStyle::ShopFront && tint.x <= 2.0f) {
        draw_text(tex.rgba, size, size * 20u / 100u, size * 3u / 100u,
                  std::max(1u, size / 52u), "SHOP", math::Vec3(1.0f, 0.92f, 0.65f));
    }
    return tex;
}

GlbTexture make_normal_texture(TexStyle style, u32 size, f32 strength, u32 seed) {
    size = std::clamp(size, 16u, 1024u);
    GlbTexture tex;
    tex.width = size;
    tex.height = size;
    tex.rgba.assign(static_cast<usize>(size) * size * 4, 255);
    std::vector<f32> h(static_cast<usize>(size) * size, 0.5f);
    for (u32 y = 0; y < size; ++y)
        for (u32 x = 0; x < size; ++x)
            h[y * size + x] = height_at(style, (x + 0.5f) / size, (y + 0.5f) / size, seed);
    auto sample = [&](i32 x, i32 y) -> f32 {
        const i32 xs = ((x % static_cast<i32>(size)) + static_cast<i32>(size)) % static_cast<i32>(size);
        const i32 ys = ((y % static_cast<i32>(size)) + static_cast<i32>(size)) % static_cast<i32>(size);
        return h[static_cast<usize>(ys) * size + static_cast<usize>(xs)];
    };
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const f32 tl = sample(static_cast<i32>(x) - 1, static_cast<i32>(y) - 1);
            const f32 t  = sample(static_cast<i32>(x),     static_cast<i32>(y) - 1);
            const f32 tr = sample(static_cast<i32>(x) + 1, static_cast<i32>(y) - 1);
            const f32 l  = sample(static_cast<i32>(x) - 1, static_cast<i32>(y));
            const f32 r  = sample(static_cast<i32>(x) + 1, static_cast<i32>(y));
            const f32 bl = sample(static_cast<i32>(x) - 1, static_cast<i32>(y) + 1);
            const f32 b  = sample(static_cast<i32>(x),     static_cast<i32>(y) + 1);
            const f32 br = sample(static_cast<i32>(x) + 1, static_cast<i32>(y) + 1);
            const f32 dx = (tr + 2.0f * r + br) - (tl + 2.0f * l + bl);
            const f32 dy = (bl + 2.0f * b + br) - (tl + 2.0f * t + tr);
            // Tangent space with +Y up (OpenGL convention; glTF UV v flipped at sample time).
            math::Vec3 n = math::Vec3(-dx * strength, dy * strength, 1.0f).normalized();
            u8* p = &tex.rgba[(y * size + x) * 4];
            p[0] = static_cast<u8>((n.x * 0.5f + 0.5f) * 255.0f);
            p[1] = static_cast<u8>((n.y * 0.5f + 0.5f) * 255.0f);
            p[2] = static_cast<u8>((n.z * 0.5f + 0.5f) * 255.0f);
            p[3] = 255;
        }
    }
    return tex;
}

PbrTextureSet make_pbr_texture_set(TexStyle style, u32 size, f32 normal_strength, u32 seed,
                                  math::Vec3 tint, TexStyle emissive_style, bool with_emissive) {
    PbrTextureSet set;
    set.albedo = make_texture(style, size, seed, tint);
    if (!is_emissive_only(style))
        set.normal = make_normal_texture(style, size, normal_strength, seed);
    if (with_emissive) {
        const math::Vec3 em_tint = emissive_style == TexStyle::ShopFrontEmissive ? tint : math::Vec3(1.0f, 1.0f, 1.0f);
        set.emissive = make_texture(emissive_style, size, seed, em_tint);
    }
    return set;
}

math::Vec3 texture_average_rgb(const GlbTexture& tex) {
    if (!tex.valid()) return math::Vec3(1.0f, 1.0f, 1.0f);
    double r = 0, g = 0, b = 0;
    const usize n = static_cast<usize>(tex.width) * tex.height;
    for (usize i = 0; i < n; ++i) {
        r += tex.rgba[i * 4 + 0];
        g += tex.rgba[i * 4 + 1];
        b += tex.rgba[i * 4 + 2];
    }
    const double inv = 1.0 / (static_cast<double>(n) * 255.0);
    return math::Vec3(static_cast<f32>(r * inv), static_cast<f32>(g * inv), static_cast<f32>(b * inv));
}

} // namespace render
} // namespace neon
