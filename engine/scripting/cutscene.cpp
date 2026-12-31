#include "scripting/cutscene.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace neon {
namespace scripting {

namespace {

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    usize b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }

void read3(const json::Value& v, const char* key, f32 out[3], const f32 def[3]) {
    out[0] = def[0]; out[1] = def[1]; out[2] = def[2];
    const auto& a = v[key];
    if (a.is_array()) {
        for (usize i = 0; i < a.size() && i < 3; ++i) out[i] = static_cast<f32>(a[i].as_number(out[i]));
    }
}

json::Value arr3(const f32 v[3]) {
    json::Value a(json::Type::Array);
    for (int i = 0; i < 3; ++i) a.push_back(json::Value(static_cast<double>(v[i])));
    return a;
}

bool sample_camera_keys(const std::vector<CameraKey>& keys, f32 clip_start, f32 t, CameraKey& out) {
    if (keys.empty()) return false;
    std::vector<const CameraKey*> sorted;
    for (const auto& k : keys) sorted.push_back(&k);
    std::sort(sorted.begin(), sorted.end(), [](const CameraKey* a, const CameraKey* b) { return a->time < b->time; });
    const f32 local_t = t - clip_start;
    if (local_t <= sorted.front()->time) { out = *sorted.front(); return true; }
    for (usize i = 0; i + 1 < sorted.size(); ++i) {
        const CameraKey* a = sorted[i];
        const CameraKey* b = sorted[i + 1];
        if (local_t >= a->time && local_t <= b->time) {
            const f32 span = (b->time - a->time) > 1e-6f ? (b->time - a->time) : 1e-6f;
            const f32 k = clampf((local_t - a->time) / span, 0.0f, 1.0f);
            out.time = local_t;
            for (int c = 0; c < 3; ++c) {
                out.position[c] = a->position[c] + (b->position[c] - a->position[c]) * k;
                out.look_at[c] = a->look_at[c] + (b->look_at[c] - a->look_at[c]) * k;
            }
            out.fov = a->fov + (b->fov - a->fov) * k;
            return true;
        }
    }
    out = *sorted.back();
    return true;
}

} // namespace

// ---------------------------------------------------------------- CameraKey

json::Value CameraKey::to_json() const {
    json::Value o(json::Type::Object);
    o["time"] = json::Value(static_cast<double>(time));
    o["position"] = arr3(position);
    o["look_at"] = arr3(look_at);
    o["fov"] = json::Value(static_cast<double>(fov));
    return o;
}

CameraKey CameraKey::from_json(const json::Value& v) {
    CameraKey k;
    if (!v.is_object()) return k;
    k.time = static_cast<f32>(v["time"].as_number(0.0));
    const f32 dp[3] = {0.0f, 2.0f, 6.0f};
    const f32 dl[3] = {0.0f, 1.0f, 0.0f};
    read3(v, "position", k.position, dp);
    read3(v, "look_at", k.look_at, dl);
    k.fov = static_cast<f32>(v["fov"].as_number(55.0));
    return k;
}

// ---------------------------------------------------------------- CutsceneClip

json::Value CutsceneClip::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["kind"] = json::Value(kind);
    o["start"] = json::Value(static_cast<double>(start));
    o["duration"] = json::Value(static_cast<double>(duration));
    json::Value keys(json::Type::Array);
    for (const auto& k : camera_keys) keys.push_back(k.to_json());
    o["camera_keys"] = std::move(keys);
    o["actor"] = json::Value(actor);
    o["offset"] = arr3(offset);
    o["text"] = json::Value(text);
    o["speaker"] = json::Value(speaker);
    o["sound"] = json::Value(sound);
    o["subtitle_key"] = json::Value(subtitle_key);
    o["letterbox"] = json::Value(static_cast<double>(letterbox));
    o["fade_alpha"] = json::Value(static_cast<double>(fade_alpha));
    o["title"] = json::Value(title);
    return o;
}

CutsceneClip CutsceneClip::from_json(const json::Value& v) {
    CutsceneClip c;
    if (!v.is_object()) return c;
    c.id = v["id"].as_string();
    const std::string kind = v["kind"].as_string();
    c.kind = kind.empty() ? "camera" : kind;
    c.start = static_cast<f32>(v["start"].as_number(0.0));
    c.duration = static_cast<f32>(v["duration"].as_number(3.0));
    const auto& keys = v["camera_keys"];
    if (keys.is_array()) {
        for (usize i = 0; i < keys.size(); ++i) c.camera_keys.push_back(CameraKey::from_json(keys[i]));
    }
    c.actor = v["actor"].as_string();
    const f32 dz[3] = {0.0f, 0.0f, 0.0f};
    read3(v, "offset", c.offset, dz);
    c.text = v["text"].as_string();
    c.speaker = v["speaker"].as_string();
    c.sound = v["sound"].as_string();
    c.subtitle_key = v["subtitle_key"].as_string();
    c.letterbox = static_cast<f32>(v["letterbox"].as_number(0.12));
    c.fade_alpha = static_cast<f32>(v["fade_alpha"].as_number(0.0));
    c.title = v["title"].as_string();
    return c;
}

// ---------------------------------------------------------------- Cutscene

f32 Cutscene::total_duration() const {
    if (duration > 0.0f) return duration;
    f32 total = 0.0f;
    for (const auto& c : clips) total = std::max(total, c.end());
    return total;
}

std::vector<std::string> Cutscene::validate() const {
    std::vector<std::string> issues;
    if (trim(id).empty()) issues.push_back("warning: cutscene has no id");
    if (clips.empty()) issues.push_back("warning: cutscene has no clips");
    std::unordered_set<std::string> seen;
    for (const auto& c : clips) {
        if (trim(c.id).empty()) {
            issues.push_back("error: clip with empty id");
            continue;
        }
        if (!seen.insert(c.id).second) issues.push_back("error: duplicate clip id '" + c.id + "'");
        if (c.duration < 0.0f) issues.push_back("error: clip '" + c.id + "' has negative duration");
        if (c.kind == "camera" && c.camera_keys.empty()) {
            issues.push_back("warning: camera clip '" + c.id + "' has no camera keys");
        } else if (c.kind == "dialogue" && trim(c.text).empty() && trim(c.subtitle_key).empty()) {
            issues.push_back("warning: dialogue clip '" + c.id + "' has no text");
        } else if (c.kind != "camera" && c.kind != "closeup" && c.kind != "dialogue" &&
                   c.kind != "letterbox" && c.kind != "fade" && c.kind != "title") {
            issues.push_back("warning: clip '" + c.id + "' has unknown kind '" + c.kind + "'");
        }
    }
    return issues;
}

bool Cutscene::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

CutsceneSample Cutscene::sample(f32 t_in) const {
    const f32 total = total_duration();
    const f32 t = clampf(t_in, 0.0f, total > 0.0f ? total : 0.0f);
    CutsceneSample s;
    s.time = t;
    if (fade_in > 0.0f && t < fade_in) s.fade_alpha = clampf(1.0f - t / fade_in, 0.0f, 1.0f);
    if (fade_out > 0.0f && total > 0.0f && t > total - fade_out) {
        s.fade_alpha = std::max(s.fade_alpha, clampf((t - (total - fade_out)) / fade_out, 0.0f, 1.0f));
    }
    for (const auto& clip : clips) {
        if (t < clip.start || t > clip.end()) continue;
        const f32 local = clip.duration > 0.0f ? clampf((t - clip.start) / clip.duration, 0.0f, 1.0f) : 0.0f;
        if (clip.kind == "camera" || clip.kind == "closeup") {
            CameraKey key;
            if (sample_camera_keys(clip.camera_keys, clip.start, t, key)) {
                for (int c = 0; c < 3; ++c) {
                    s.camera_position[c] = key.position[c];
                    s.camera_look_at[c] = key.look_at[c];
                }
                s.fov = key.fov;
            }
            s.active_clip = clip.id;
            s.active_kind = clip.kind;
        } else if (clip.kind == "letterbox") {
            const f32 edge = clampf(std::min(0.2f, std::min(local, 1.0f - local)) / 0.2f, 0.0f, 1.0f);
            s.letterbox = clampf(clip.letterbox, 0.0f, 1.0f) * edge;
        } else if (clip.kind == "fade") {
            s.fade_alpha = std::max(s.fade_alpha, clampf(clip.fade_alpha, 0.0f, 1.0f));
        } else if (clip.kind == "dialogue") {
            s.dialogue_text = clip.text;
            s.dialogue_speaker = clip.speaker;
            s.dialogue_sound = clip.sound;
            s.active_clip = clip.id;
            s.active_kind = clip.kind;
        } else if (clip.kind == "title") {
            s.title = clip.title;
        }
    }
    return s;
}

json::Value Cutscene::sample_json(f32 t) const {
    const CutsceneSample s = sample(t);
    json::Value o(json::Type::Object);
    o["time"] = json::Value(static_cast<double>(s.time));
    o["total"] = json::Value(static_cast<double>(total_duration()));
    o["camera_position"] = arr3(s.camera_position);
    o["camera_look_at"] = arr3(s.camera_look_at);
    o["fov"] = json::Value(static_cast<double>(s.fov));
    o["letterbox"] = json::Value(static_cast<double>(s.letterbox));
    o["fade_alpha"] = json::Value(static_cast<double>(s.fade_alpha));
    o["active_clip"] = json::Value(s.active_clip);
    o["active_kind"] = json::Value(s.active_kind);
    o["dialogue_text"] = json::Value(s.dialogue_text);
    o["dialogue_speaker"] = json::Value(s.dialogue_speaker);
    o["dialogue_sound"] = json::Value(s.dialogue_sound);
    o["title"] = json::Value(s.title);
    o["skippable"] = json::Value(skippable);
    o["skip_label"] = json::Value(skip_label);
    return o;
}

json::Value Cutscene::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.cutscene.v1");
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["duration"] = json::Value(static_cast<double>(duration));
    o["skippable"] = json::Value(skippable);
    o["skip_label"] = json::Value(skip_label);
    o["skip_position"] = json::Value(skip_position);
    o["fade_in"] = json::Value(static_cast<double>(fade_in));
    o["fade_out"] = json::Value(static_cast<double>(fade_out));
    json::Value arr(json::Type::Array);
    for (const auto& c : clips) arr.push_back(c.to_json());
    o["clips"] = std::move(arr);
    return o;
}

bool Cutscene::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "cutscene JSON must be an object";
        return false;
    }
    id = v["id"].as_string();
    title = v["title"].as_string();
    duration = static_cast<f32>(v["duration"].as_number(0.0));
    skippable = v["skippable"].as_bool(true);
    const std::string label = v["skip_label"].as_string();
    skip_label = label.empty() ? "Skip" : label;
    const std::string pos = v["skip_position"].as_string();
    skip_position = pos.empty() ? "bottom-right" : pos;
    fade_in = static_cast<f32>(v["fade_in"].as_number(0.0));
    fade_out = static_cast<f32>(v["fade_out"].as_number(0.0));
    clips.clear();
    const auto& arr = v["clips"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) clips.push_back(CutsceneClip::from_json(arr[i]));
    }
    return true;
}

bool Cutscene::save(const std::string& path, std::string* error) const {
    const std::string text = json::stringify(to_json(), 2) + "\n";
    if (!fs::write_file(path, text)) {
        if (error) *error = "could not write cutscene to '" + path + "'";
        return false;
    }
    return true;
}

bool Cutscene::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read cutscene from '" + path + "'";
        return false;
    }
    const json::Value v = json::parse(text);
    return from_json(v, error);
}

Cutscene Cutscene::make_preset(const std::string& name) {
    Cutscene cs;
    if (name == "quest_ending") {
        cs.id = "quest_ending";
        cs.title = "Quest Ending";
    }
    CutsceneClip push;
    push.id = "push_in";
    push.kind = "camera";
    push.start = 0.0f;
    push.duration = 4.0f;
    CameraKey k0; k0.time = 0.0f; k0.position[0] = -6.0f; k0.position[1] = 3.0f; k0.position[2] = 9.0f;
    k0.look_at[0] = 0.0f; k0.look_at[1] = 1.2f; k0.look_at[2] = 0.0f; k0.fov = 60.0f;
    CameraKey k1; k1.time = 4.0f; k1.position[0] = -1.5f; k1.position[1] = 1.8f; k1.position[2] = 3.2f;
    k1.look_at[0] = 0.0f; k1.look_at[1] = 1.4f; k1.look_at[2] = 0.0f; k1.fov = 45.0f;
    push.camera_keys = {k0, k1};
    CutsceneClip bars;
    bars.id = "bars"; bars.kind = "letterbox"; bars.start = 0.0f; bars.duration = 10.0f; bars.letterbox = 0.14f;
    CutsceneClip line;
    line.id = "line1"; line.kind = "dialogue"; line.start = 4.0f; line.duration = 3.5f;
    line.actor = "guide";
    line.text = "Every legend starts with a single step. Yours begins now.";
    line.speaker = "Guide";
    line.sound = "assets/sounds/intro_line.wav";
    line.subtitle_key = "intro.line1";
    CutsceneClip title;
    title.id = "title_card"; title.kind = "title"; title.start = 7.5f; title.duration = 2.5f;
    title.title = (name == "quest_ending") ? "QUEST COMPLETE" : "NEON ADVENTURE";
    CutsceneClip out;
    out.id = "out"; out.kind = "fade"; out.start = 9.5f; out.duration = 0.5f; out.fade_alpha = 1.0f;
    cs.clips = {push, bars, line, title, out};
    return cs;
}

} // namespace scripting
} // namespace neon
