#include "ecs/text.h"
#include <algorithm>
#include <cmath>
#include "core/types.h"

namespace neon::ecs {

std::string scene_text_key(std::string_view scene, std::string_view entity) {
    std::string key = "scene.";
    for (char c : scene) {
        if (c == ' ') c = '_';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
        key += c;
    }
    key += '.';
    key += entity;
    return key;
}

std::string shown_text(const TextRenderer& text, const Localization& translations) {
    for (const auto* key : {&text.key, &text.auto_key}) {
        if (key->empty()) continue;
        const auto found = translations.find(*key);
        if (found != translations.end()) return found->second;
    }
    return text.text;
}

TextLayout layout_text(const TextRenderer& text, const Localization& translations) {
    TextLayout result;
    const auto shown = shown_text(text, translations);
    if (shown.empty() || !std::isfinite(text.scale) || text.scale <= 0) return result;
    const f32 advance = 6 * text.scale;
    const f32 height = 8 * text.scale;
    const f32 limit = text.wrap > 0 ? std::max(advance, text.wrap) : INFINITY;
    const auto append = [&](std::string_view line) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r'))
            line.remove_suffix(1);
        const f32 width = advance * static_cast<f32>(line.size());
        result.lines.push_back({std::string(line), {}, width});
        result.size.x = std::max(result.size.x, width);
    };
    // Preserve UTF-8 boundaries. The built-in bitmap font uses a fallback glyph
    // for characters outside its ASCII repertoire.
    std::string cells;
    for (unsigned char ch : shown) {
        if ((ch & 0xc0) == 0x80) continue;
        if (ch == '\r') continue;
        cells += ch >= 128 ? '?' : ch == '\t' ? ' ' : static_cast<char>(ch);
    }
    std::string_view remaining = cells;
    while (true) {
        const auto newline = remaining.find('\n');
        auto line = remaining.substr(0, newline);
        const bool blank = line.empty();
        while (static_cast<f32>(line.size()) * advance > limit) {
            const auto count = std::max<std::size_t>(1, static_cast<std::size_t>(limit / advance));
            auto split = line.rfind(' ', count);
            if (split == 0 || split == std::string_view::npos) split = count;
            append(line.substr(0, split));
            line.remove_prefix(split);
            while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
        }
        if (!line.empty() || blank) append(line);
        if (newline == std::string_view::npos) break;
        remaining.remove_prefix(newline + 1);
    }
    result.size.y = height * static_cast<f32>(result.lines.size());
    result.at = text.offset - math::Vec2{text.pivot.x * result.size.x, text.pivot.y * result.size.y};
    const f32 factor = text.align == TextAlign::left ? 0 : text.align == TextAlign::center ? 0.5f : 1;
    f32 y = result.at.y;
    for (auto& line : result.lines) {
        line.position = {result.at.x + factor * (result.size.x - line.width), y};
        y += height;
    }
    const f32 outline = std::max(0.0f, text.outline);
    result.bounds_at = result.at - math::Vec2{outline, outline};
    result.bounds_size = result.size + math::Vec2{2 * outline, 2 * outline};
    return result;
}

} // namespace neon::ecs
