#include "ui/language.h"

#include "core/platform/fs.h"

#include <algorithm>

namespace neon {
namespace ui {

namespace {

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) ++a;
    usize b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

} // namespace

// ---------------------------------------------------------------- SubtitleStyle

json::Value SubtitleStyle::to_json() const {
    json::Value o(json::Type::Object);
    o["font_size"] = json::Value(static_cast<double>(font_size));
    o["color"] = json::Value(color);
    o["background"] = json::Value(background);
    o["position"] = json::Value(position);
    o["background_alpha"] = json::Value(static_cast<double>(background_alpha));
    o["bold"] = json::Value(bold);
    return o;
}

SubtitleStyle SubtitleStyle::from_json(const json::Value* value) {
    SubtitleStyle s;
    if (!value || !value->is_object()) return s;
    const json::Value& v = *value;
    s.font_size = static_cast<f32>(v["font_size"].as_number(s.font_size));
    const std::string c = v["color"].as_string();
    if (!c.empty()) s.color = c;
    const std::string b = v["background"].as_string();
    if (!b.empty()) s.background = b;
    const std::string p = v["position"].as_string();
    if (!p.empty()) s.position = p;
    s.background_alpha = static_cast<f32>(v["background_alpha"].as_number(s.background_alpha));
    s.bold = v["bold"].as_bool(true);
    return s;
}

// ---------------------------------------------------------------- LanguagePack

const std::string* LanguagePack::get(const std::string& key) const {
    const auto it = strings.find(key);
    return it == strings.end() ? nullptr : &it->second;
}

json::Value LanguagePack::to_json() const {
    json::Value strs(json::Type::Object);
    std::vector<std::string> keys;
    keys.reserve(strings.size());
    for (const auto& kv : strings) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    for (const auto& k : keys) strs[k] = json::Value(strings.at(k));
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.lang.v1");
    o["code"] = json::Value(code);
    o["name"] = json::Value(name);
    o["native_name"] = json::Value(native_name);
    o["rtl"] = json::Value(rtl);
    o["strings"] = std::move(strs);
    return o;
}

LanguagePack LanguagePack::from_json(const json::Value& v) {
    LanguagePack p;
    if (!v.is_object()) return p;
    p.code = v["code"].as_string();
    p.name = v["name"].as_string();
    p.native_name = v["native_name"].as_string();
    p.rtl = v["rtl"].as_bool(false);
    const auto& strs = v["strings"];
    if (strs.is_object()) {
        for (const auto& kv : strs.members()) {
            p.strings[kv.first] = kv.second.as_string();
        }
    }
    return p;
}

// ---------------------------------------------------------------- LanguageSystem

const LanguagePack* LanguageSystem::pack(const std::string& code) const {
    for (const auto& p : packs) {
        if (p.code == code) return &p;
    }
    return nullptr;
}

LanguagePack* LanguageSystem::pack(const std::string& code) {
    for (auto& p : packs) {
        if (p.code == code) return &p;
    }
    return nullptr;
}

bool LanguageSystem::set_language(const std::string& code) {
    if (pack(code)) {
        current = code;
        return true;
    }
    return false;
}

std::string LanguageSystem::text(const std::string& key) const {
    if (const LanguagePack* p = pack(current)) {
        if (const std::string* s = p->get(key)) {
            if (!s->empty()) return *s;
        }
    }
    if (fallback != current) {
        if (const LanguagePack* p = pack(fallback)) {
            if (const std::string* s = p->get(key)) {
                if (!s->empty()) return *s;
            }
        }
    }
    return key;
}

bool LanguageSystem::subtitle_for(const std::string& key, const std::string& fallback_text, json::Value& out) const {
    if (!subtitles_enabled) return false;
    std::string localized;
    if (trim(key).empty()) {
        localized = fallback_text;
    } else {
        const std::string t = text(key);
        localized = (t == key && !trim(fallback_text).empty()) ? fallback_text : t;
    }
    const LanguagePack* p = pack(current);
    out = json::Value(json::Type::Object);
    out["text"] = json::Value(localized);
    out["key"] = json::Value(key);
    out["language"] = json::Value(current);
    out["rtl"] = json::Value(p ? p->rtl : false);
    out["style"] = style.to_json();
    return true;
}

std::vector<std::string> LanguageSystem::missing_keys(const std::string& code) const {
    std::vector<std::string> missing;
    const LanguagePack* fb = pack(fallback);
    const LanguagePack* p = pack(code);
    if (fb && p) {
        for (const auto& kv : fb->strings) {
            const std::string* s = p->get(kv.first);
            if (!s || trim(*s).empty()) missing.push_back(kv.first);
        }
    }
    std::sort(missing.begin(), missing.end());
    return missing;
}

std::vector<std::string> LanguageSystem::validate() const {
    std::vector<std::string> issues;
    if (!pack(current)) issues.push_back("error: current language '" + current + "' has no pack");
    if (!pack(fallback)) issues.push_back("error: fallback language '" + fallback + "' has no pack");
    for (const auto& p : packs) {
        if (trim(p.code).empty()) issues.push_back("error: language pack with empty code");
    }
    return issues;
}

bool LanguageSystem::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

json::Value LanguageSystem::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.lang.v1");
    o["current"] = json::Value(current);
    o["fallback"] = json::Value(fallback);
    o["subtitles_enabled"] = json::Value(subtitles_enabled);
    o["style"] = style.to_json();
    json::Value arr(json::Type::Array);
    for (const auto& p : packs) arr.push_back(p.to_json());
    o["packs"] = std::move(arr);
    return o;
}

bool LanguageSystem::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "language system JSON must be an object";
        return false;
    }
    LanguageSystem d;
    const std::string cur = v["current"].as_string();
    current = cur.empty() ? d.current : cur;
    const std::string fb = v["fallback"].as_string();
    fallback = fb.empty() ? d.fallback : fb;
    subtitles_enabled = v["subtitles_enabled"].as_bool(true);
    const json::Value& style_v = v["style"];
    style = SubtitleStyle::from_json(style_v.is_object() ? &style_v : nullptr);
    std::vector<LanguagePack> parsed;
    const auto& arr = v["packs"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) parsed.push_back(LanguagePack::from_json(arr[i]));
    }
    if (!parsed.empty()) packs = std::move(parsed);
    return true;
}

bool LanguageSystem::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2) + "\n")) {
        if (error) *error = "could not write language system to '" + path + "'";
        return false;
    }
    return true;
}

bool LanguageSystem::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read language system from '" + path + "'";
        return false;
    }
    return from_json(json::parse(text), error);
}

LanguageSystem LanguageSystem::make_preset() {
    LanguageSystem sys;
    LanguagePack en;
    en.code = "en"; en.name = "English"; en.native_name = "English"; en.rtl = false;
    en.strings["intro.line1"] = "Every legend starts with a single step. Yours begins now.";
    en.strings["intro.title"] = "NEON ADVENTURE";
    en.strings["ui.skip"] = "Skip";
    en.strings["quest.rat_cellar.accepted"] = "Clear the cellar";
    LanguagePack fa;
    fa.code = "fa"; fa.name = "Persian";
    fa.native_name = "\xD9\x81\xD8\xA7\xD8\xB1\xD8\xB3\xDB\x8C"; // فارسی
    fa.rtl = true;
    fa.strings["intro.line1"] =
        "\xD9\x87\xD8\xB1 \xD8\xA7\xD9\x81\xD8\xB3\xD8\xA7\xD9\x86\xD9\x87\xE2\x80\x8C\xD8\xA7\xDB\x8C "
        "\xD8\xA8\xD8\xA7 \xDB\x8C\xDA\xA9 \xD9\x82\xD8\xAF\xD9\x85 \xD8\xB4\xD8\xB1\xD9\x88\xD8\xB9 "
        "\xD9\x85\xDB\x8C\xE2\x80\x8C\xD8\xB4\xD9\x88\xD8\xAF. \xD9\x82\xD8\xAF\xD9\x85 \xD8\xB4\xD9\x85\xD8\xA7 "
        "\xD9\x87\xD9\x85\xDB\x8C\xD9\x86 \xD8\xAD\xD8\xA7\xD9\x84\xD8\xA7 \xD8\xA7\xD8\xB3\xD8\xAA.";
    fa.strings["intro.title"] = "\xD9\x85\xD8\xA7\xD8\xAC\xD8\xB1\xD8\xA7\xD8\xAC\xD9\x88\xDB\x8C\xDB\x8C \xD9\x86\xD8\xA6\xD9\x88\xD9\x86";
    fa.strings["ui.skip"] = "\xD8\xB1\xD8\xAF \xDA\xA9\xD8\xB1\xD8\xAF\xD9\x86";
    fa.strings["quest.rat_cellar.accepted"] = "\xD8\xB2\xDB\x8C\xD8\xB1\xD8\xB2\xD9\x85\xDB\x8C\xD9\x86 \xD8\xB1\xD8\xA7 \xD9\xBE\xD8\xA7\xDA\xA9 \xDA\xA9\xD9\x86\xDB\x8C\xD8\xAF";
    sys.packs = {en, fa};
    return sys;
}

} // namespace ui
} // namespace neon
