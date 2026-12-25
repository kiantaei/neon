// =============================================================================
// NEON Engine - procedural PBR texture & normal-map generator
// =============================================================================
// Synthesizes tileable RGBA8 albedo textures, matching tangent-space normal
// maps (from a dedicated height field via Sobel gradients) and HDR emissive
// masks entirely in code. Textures use glTF UV conventions (row 0 = v=0 top).
// =============================================================================
#pragma once

#include "render/glb_io.h"

namespace neon {
namespace render {

enum class TexStyle {
    Asphalt,             // fine aggregate + cracks
    RoadStraight,        // asphalt + yellow centre dashes + white edge lines
    RoadCrosswalk,       // zebra crossing stripes
    Sidewalk,            // concrete paving slabs with joints
    Grass,               // layered grass blades
    Brick,               // running-bond red brick + mortar
    BrickBrown,          // warm brown brick
    Concrete,            // architectural concrete panels
    Stone,               // polished marble veining
    GlassTowerBlue,      // blue curtain-wall glass grid
    GlassTowerTeal,      // teal curtain-wall glass grid
    GlassTowerBronze,    // warm bronze curtain-wall glass grid
    BuildingWindows,     // residential facade with window frames
    BuildingArtDeco,     // pastel art-deco hotel facade with vertical piers
    ShopFront,           // storefront glass + striped awning + signage band
    Roof,                // tar & gravel roof membrane
    WaterRipples,        // water surface pattern
    CarPaintFlake,       // near-white metallic flake sheen (tinted by material)
    PoliceLivery,        // white door panel, blue stripe and POLICE stencil
    TaxiLivery,          // yellow cab checker stripe
    CarbonWeave,         // carbon-fibre twill
    TireRubber,          // tyre tread grooves
    RimSpokes,           // alloy rim spoke disc
    NeonBillboardA,      // cyan / magenta synthwave neon billboard
    NeonBillboardB,      // hot pink / amber neon billboard
    NeonBillboardC,      // sunset palm & grid billboard artwork
    NeonBillboardD,      // turquoise / violet nightclub billboard
    HazardStripes,       // yellow/black chevrons for stunt ramps
    WoodPlanks,          // boardwalk timber planks
    Sand,                // beach sand grain
    ContainerRed,        // corrugated container ribs
    ContainerBlue,
    ContainerTeal,
    HelipadMarking,      // H circle on dark tarmac
    // Emissive masks (mostly black with lit regions) -----------------------
    GlassTowerLit,       // lit offices for GlassTower* (use matching seed)
    ResidentialLit,      // warm lit windows for BuildingWindows
    ArtDecoLit,          // warm lit windows for BuildingArtDeco
    ShopFrontEmissive,   // glowing storefront neon & interior
    LampGlowWhite        // uniform bright warm light emitter
};

// Albedo / base RGBA8 texture (`size` is width and height, power of two recommended).
GlbTexture make_texture(TexStyle style, u32 size = 256, u32 seed = 7,
                        math::Vec3 tint = math::Vec3(1.0f, 1.0f, 1.0f));

// Tangent-space normal map derived from the style's material height field.
GlbTexture make_normal_texture(TexStyle style, u32 size = 256, f32 strength = 3.0f,
                               u32 seed = 7);

struct PbrTextureSet {
    GlbTexture albedo;
    GlbTexture normal;
    GlbTexture emissive;
};

// Convenience: build albedo + matching normal map (+ optional emissive mask).
PbrTextureSet make_pbr_texture_set(TexStyle style, u32 size = 256,
                                  f32 normal_strength = 3.0f, u32 seed = 7,
                                  math::Vec3 tint = math::Vec3(1.0f, 1.0f, 1.0f),
                                  TexStyle emissive_style = TexStyle::LampGlowWhite,
                                  bool with_emissive = false);

// Mean linear-space colour of a texture (handy for tints and tests).
math::Vec3 texture_average_rgb(const GlbTexture& tex);

} // namespace render
} // namespace neon
