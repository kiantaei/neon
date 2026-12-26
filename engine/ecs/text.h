#pragma once

#include "core/math/vec.h"
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace neon::ecs {

using Localization = std::map<std::string, std::string, std::less<>>;
enum class TextAlign { left, center, right };

struct TextRenderer {
    std::string text, key, auto_key;
    math::Vec2 offset{}, pivot{};
    f32 wrap = 0;
    f32 scale = 1;
    f32 outline = 0;
    TextAlign align = TextAlign::center;
    math::Vec4 color{1, 1, 1, 1};
};

struct TextLine {
    std::string text;
    math::Vec2 position;
    f32 width;
};

struct TextLayout {
    std::vector<TextLine> lines;
    math::Vec2 at{}, size{};
    math::Vec2 bounds_at{}, bounds_size{};
};

std::string scene_text_key(std::string_view scene, std::string_view entity);
std::string shown_text(const TextRenderer& text, const Localization& translations);
// NEON's HUD font uses 6 pixels of advance and 8 pixels of line height.
TextLayout layout_text(const TextRenderer& text, const Localization& translations);

} // namespace neon::ecs
