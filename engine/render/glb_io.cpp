// =============================================================================
// NEON Engine - glTF 2.0 Binary (.glb) importer / exporter implementation
// =============================================================================
#include "render/glb_io.h"

#include "core/platform/fs.h"
#include "render/png_writer.h"
#include "serialization/json.h"
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace neon {
namespace render {
namespace {

// ---- low-level binary helpers ------------------------------------------------

u16 le16(const u8* p) {
    return static_cast<u16>(p[0]) | static_cast<u16>(static_cast<u16>(p[1]) << 8);
}
u32 le32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}
void put_le32(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v & 0xff));
    out.push_back(static_cast<u8>((v >> 8) & 0xff));
    out.push_back(static_cast<u8>((v >> 16) & 0xff));
    out.push_back(static_cast<u8>((v >> 24) & 0xff));
}
void put_f32(std::vector<u8>& out, f32 v) {
    u32 bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    std::memcpy(&bits, &v, sizeof(bits));
    put_le32(out, bits);
}
void put_u32(std::vector<u8>& out, u32 v) { put_le32(out, v); }
void put_u16(std::vector<u8>& out, u16 v) {
    out.push_back(static_cast<u8>(v & 0xff));
    out.push_back(static_cast<u8>((v >> 8) & 0xff));
}
void pad4(std::vector<u8>& out, u8 fill = 0) {
    while (out.size() % 4 != 0) out.push_back(fill);
}

int base64_digit(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool decode_base64(const std::string& text, std::vector<u8>& out) {
    const usize start = text.find(',');
    const std::string data = start == std::string::npos ? text : text.substr(start + 1);
    out.clear();
    int accum = 0, bits = 0;
    for (char c : data) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        const int d = base64_digit(c);
        if (d < 0) return false;
        accum = (accum << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<u8>((accum >> bits) & 0xff));
        }
    }
    return true;
}

std::vector<f32> vec_from_json(const json::Value& v, const std::vector<f32>& def) {
    if (!v.is_array() || v.size() != def.size()) return def;
    std::vector<f32> r(def.size());
    for (usize i = 0; i < def.size(); ++i) r[i] = static_cast<f32>(v[i].as_number(def[i]));
    return r;
}

u32 component_size(u32 component_type) {
    switch (component_type) {
        case 5120: case 5121: return 1; // BYTE, UNSIGNED_BYTE
        case 5122: case 5123: return 2; // SHORT, UNSIGNED_SHORT
        case 5125: case 5126: return 4; // UNSIGNED_INT, FLOAT
        default: return 0;
    }
}

u32 type_components(const std::string& type) {
    if (type == "SCALAR") return 1;
    if (type == "VEC2") return 2;
    if (type == "VEC3") return 3;
    if (type == "VEC4") return 4;
    if (type == "MAT2") return 4;
    if (type == "MAT3") return 9;
    if (type == "MAT4") return 16;
    return 0;
}

f32 read_component(const u8* p, u32 component_type, bool normalized) {
    switch (component_type) {
        case 5126: {
            f32 v = 0;
            std::memcpy(&v, p, 4);
            return v;
        }
        case 5120: {
            const i8 v = static_cast<i8>(*p);
            return normalized ? std::max(v / 127.0f, -1.0f) : static_cast<f32>(v);
        }
        case 5121: {
            const u8 v = *p;
            return normalized ? v / 255.0f : static_cast<f32>(v);
        }
        case 5122: {
            const i16 v = static_cast<i16>(le16(p));
            return normalized ? std::max(v / 32767.0f, -1.0f) : static_cast<f32>(v);
        }
        case 5123: {
            const u16 v = le16(p);
            return normalized ? v / 65535.0f : static_cast<f32>(v);
        }
        case 5125: return static_cast<f32>(le32(p));
        default: return 0.0f;
    }
}

math::Mat4 quaternion_to_mat(const std::array<f32, 4>& q) {
    const f32 x = q[0], y = q[1], z = q[2], w = q[3];
    const f32 len = std::sqrt(x * x + y * y + z * z + w * w);
    f32 nx = 0, ny = 0, nz = 0, nw = 1;
    if (len > 1e-8f) { nx = x / len; ny = y / len; nz = z / len; nw = w / len; }
    math::Mat4 r = math::Mat4::identity();
    r(0, 0) = 1 - 2 * (ny * ny + nz * nz);
    r(0, 1) = 2 * (nx * ny - nz * nw);
    r(0, 2) = 2 * (nx * nz + ny * nw);
    r(1, 0) = 2 * (nx * ny + nz * nw);
    r(1, 1) = 1 - 2 * (nx * nx + nz * nz);
    r(1, 2) = 2 * (ny * nz - nx * nw);
    r(2, 0) = 2 * (nx * nz - ny * nw);
    r(2, 1) = 2 * (ny * nz + nx * nw);
    r(2, 2) = 1 - 2 * (nx * nx + ny * ny);
    return r;
}

struct GlbError : std::runtime_error {
    explicit GlbError(const std::string& what) : std::runtime_error(what) {}
};

// ---- decoder -----------------------------------------------------------------

class Decoder {
public:
    Decoder(const std::vector<u8>& bytes, const std::string& base_dir, GlbDocument& out)
        : bytes_(bytes), base_dir_(base_dir), out_(out) {}

    void run() {
        if (bytes_.size() < 20 || std::memcmp(bytes_.data(), "glTF", 4) != 0)
            throw GlbError("invalid GLB magic");
        if (le32(bytes_.data() + 4) != 2) throw GlbError("only GLB version 2 is supported");
        const u32 declared = le32(bytes_.data() + 8);
        if (declared < 20 || declared > bytes_.size())
            throw GlbError("GLB declared length is invalid");

        usize offset = 12;
        bool have_json = false;
        std::vector<u8> bin_chunk;
        bool have_bin = false;
        while (offset < declared) {
            if (offset + 8 > declared) throw GlbError("truncated GLB chunk header");
            const u32 chunk_size = le32(bytes_.data() + offset);
            const u32 chunk_type = le32(bytes_.data() + offset + 4);
            offset += 8;
            if (chunk_size > declared - offset) throw GlbError("truncated GLB chunk");
            const u8* chunk = bytes_.data() + offset;
            if (!have_json) {
                if (chunk_type != 0x4E4F534Au) throw GlbError("GLB first chunk must be JSON");
                std::string text(reinterpret_cast<const char*>(chunk), chunk_size);
                std::string error;
                root_ = json::parse(text, &error);
                if (!error.empty()) throw GlbError("GLB JSON: " + error);
                have_json = true;
            } else if (chunk_type == 0x004E4942u && !have_bin) {
                bin_chunk.assign(chunk, chunk + chunk_size);
                have_bin = true;
            }
            offset += chunk_size;
        }
        if (!have_json) throw GlbError("GLB has no JSON chunk");
        if (!root_.is_object()) throw GlbError("glTF root must be an object");
        const auto& asset = root_["asset"];
        if (!asset.is_object() || asset["version"].as_string() != "2.0")
            throw GlbError("glTF asset.version must be 2.0");
        out_.generator = asset["generator"].as_string();

        const auto& buffers = root_["buffers"];
        out_.buffer_count = buffers.is_array() ? static_cast<u32>(buffers.size()) : 0;
        buffers_.resize(out_.buffer_count);
        for (u32 i = 0; i < out_.buffer_count; ++i) {
            const auto& b = buffers[i];
            if (!b.is_object()) throw GlbError("glTF buffer must be an object");
            const u64 byte_length = static_cast<u64>(b["byteLength"].as_number(-1));
            if (byte_length > 512ULL * 1024 * 1024) throw GlbError("glTF buffer too large");
            const std::string uri = b["uri"].as_string();
            if (uri.empty()) {
                if (i != 0 || !have_bin) throw GlbError("glTF buffer has no URI and no BIN chunk");
                if (byte_length > bin_chunk.size()) throw GlbError("BIN chunk smaller than buffer.byteLength");
                buffers_[i] = std::move(bin_chunk);
                buffers_[i].resize(static_cast<usize>(byte_length));
                have_bin = false;
            } else if (uri.rfind("data:", 0) == 0) {
                if (!decode_base64(uri, buffers_[i])) throw GlbError("invalid base64 buffer data URI");
                if (buffers_[i].size() < byte_length) throw GlbError("data URI smaller than buffer.byteLength");
                buffers_[i].resize(static_cast<usize>(byte_length));
            } else {
                const std::string path = base_dir_.empty() ? uri : fs::join(base_dir_, uri);
                if (!fs::read_file(path, buffers_[i])) throw GlbError("could not read buffer: " + path);
                if (buffers_[i].size() < byte_length) throw GlbError("external buffer smaller than byteLength");
                buffers_[i].resize(static_cast<usize>(byte_length));
            }
        }

        const auto& views = root_["bufferViews"];
        if (views.is_array()) {
            buffer_views_.resize(views.size());
            for (usize i = 0; i < views.size(); ++i) {
                const auto& v = views[i];
                if (!v.is_object()) throw GlbError("bufferView must be an object");
                const u32 buffer_index = v["buffer"].as_int(-1);
                if (buffer_index >= buffers_.size()) throw GlbError("bufferView.buffer out of range");
                const u64 offset_v = static_cast<u64>(v["byteOffset"].as_number(0));
                const u64 length_v = static_cast<u64>(v["byteLength"].as_number(-1));
                if (offset_v > buffers_[buffer_index].size() ||
                    length_v > buffers_[buffer_index].size() - offset_v)
                    throw GlbError("bufferView range out of bounds");
                buffer_views_[i].buffer = buffer_index;
                buffer_views_[i].offset = static_cast<usize>(offset_v);
                buffer_views_[i].length = static_cast<usize>(length_v);
                buffer_views_[i].stride = v["byteStride"].as_int(0);
            }
        }

        out_.scene_count = root_["scenes"].is_array() ? static_cast<u32>(root_["scenes"].size()) : 0;
        out_.node_count = root_["nodes"].is_array() ? static_cast<u32>(root_["nodes"].size()) : 0;
        out_.image_count = root_["images"].is_array() ? static_cast<u32>(root_["images"].size()) : 0;
        out_.animation_count = root_["animations"].is_array() ? static_cast<u32>(root_["animations"].size()) : 0;
        out_.material_count = root_["materials"].is_array() ? static_cast<u32>(root_["materials"].size()) : 0;

        parse_materials();
        load_material_textures();
        parse_skins_and_animations();
        std::vector<int> roots = scene_roots();
        for (int n : roots) visit_node(n, math::Mat4::identity(), 0, std::unordered_set<int>{});
        out_.mesh_count = static_cast<u32>(out_.meshes.size());
    }

private:
    struct BufferView { u32 buffer = 0; usize offset = 0; usize length = 0; u32 stride = 0; };

    const std::vector<u8>& bytes_;
    std::string base_dir_;
    GlbDocument& out_;
    json::Value root_;
    std::vector<std::vector<u8>> buffers_;
    std::vector<BufferView> buffer_views_;
    std::vector<Material> materials_;
    std::vector<int> material_base_texture_index_; // image index per material (-1 if none)
    std::vector<int> material_emissive_texture_index_;
    std::vector<int> material_normal_texture_index_;
    std::vector<f32> material_normal_scale_;
    std::vector<GlbTexture> decoded_images_; // lazily filled cache keyed by image index
    std::vector<bool> image_decoded_;

    void parse_materials() {
        const auto& array = root_["materials"];
        materials_.clear();
        if (!array.is_array()) return;
        for (usize i = 0; i < array.size(); ++i) {
            const auto& m = array[i];
            Material mat;
            if (!m.is_object()) { materials_.push_back(mat); continue; }
            const auto pbr = m["pbrMetallicRoughness"];
            if (pbr.is_object()) {
                const auto bc = vec_from_json(pbr["baseColorFactor"], {1, 1, 1, 1});
                mat.albedo = math::Vec3(bc[0], bc[1], bc[2]);
                mat.metallic = static_cast<f32>(pbr["metallicFactor"].as_number(1.0));
                mat.roughness = static_cast<f32>(pbr["roughnessFactor"].as_number(1.0));
            } else {
                mat.metallic = 0.0f;
                mat.roughness = 0.8f;
            }
            const auto em = vec_from_json(m["emissiveFactor"], {0, 0, 0});
            mat.emission = math::Vec3(em[0], em[1], em[2]);
            materials_.push_back(mat);
            int img_idx = -1;
            if (pbr.is_object() && pbr["baseColorTexture"].is_object()) {
                const int tex_index = pbr["baseColorTexture"]["index"].as_int(-1);
                const auto& textures = root_["textures"];
                if (textures.is_array() && tex_index >= 0 && static_cast<usize>(tex_index) < textures.size())
                    img_idx = textures[static_cast<usize>(tex_index)]["source"].as_int(-1);
            }
            material_base_texture_index_.push_back(img_idx);
            int em_img = -1;
            if (m["emissiveTexture"].is_object()) {
                const int et = m["emissiveTexture"]["index"].as_int(-1);
                const auto& textures = root_["textures"];
                if (textures.is_array() && et >= 0 && static_cast<usize>(et) < textures.size())
                    em_img = textures[static_cast<usize>(et)]["source"].as_int(-1);
            }
            material_emissive_texture_index_.push_back(em_img);
            int nrm_img = -1;
            if (m["normalTexture"].is_object()) {
                const int nt = m["normalTexture"]["index"].as_int(-1);
                const auto& textures = root_["textures"];
                if (textures.is_array() && nt >= 0 && static_cast<usize>(nt) < textures.size())
                    nrm_img = textures[static_cast<usize>(nt)]["source"].as_int(-1);
            }
            material_normal_texture_index_.push_back(nrm_img);
            material_normal_scale_.push_back(m["normalTexture"].is_object()
                ? static_cast<f32>(m["normalTexture"]["scale"].as_number(1.0)) : 1.0f);
            // KHR_materials_emissive_strength: boost HDR emission above 1.0.
            if (m["extensions"].is_object() &&
                m["extensions"]["KHR_materials_emissive_strength"].is_object()) {
                const f32 strength = static_cast<f32>(
                    m["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"].as_number(1.0));
                mat.emission = mat.emission * strength;
                materials_.back().emission = mat.emission;
            }
        }
    }

    void decode_image_into(int image_index, GlbTexture& out_tex) {
        const auto& images = root_["images"];
        if (!images.is_array() || image_index < 0 || static_cast<usize>(image_index) >= images.size()) return;
        const auto& img = images[static_cast<usize>(image_index)];
        std::vector<u8> bytes;
        const std::string uri = img["uri"].as_string();
        if (img.contains("bufferView")) {
            const int bv = img["bufferView"].as_int(-1);
            if (bv < 0 || static_cast<usize>(bv) >= buffer_views_.size()) return;
            const BufferView& v = buffer_views_[static_cast<usize>(bv)];
            if (v.offset + v.length > buffers_[v.buffer].size()) return;
            const auto& buf = buffers_[v.buffer];
            bytes.assign(buf.begin() + static_cast<usize>(v.offset), buf.begin() + static_cast<usize>(v.offset + v.length));
        } else if (uri.rfind("data:", 0) == 0) {
            if (!decode_base64(uri, bytes)) return;
        } else if (!uri.empty()) {
            const std::string path = base_dir_.empty() ? uri : fs::join(base_dir_, uri);
            if (!fs::read_file(path, bytes)) return;
        } else {
            return;
        }
        if (bytes.empty()) return;
        int w = 0, h = 0, channels = 0;
        stbi_uc* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
        if (!px || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
            if (px) stbi_image_free(px);
            return;
        }
        out_tex.width = static_cast<u32>(w);
        out_tex.height = static_cast<u32>(h);
        out_tex.rgba.assign(px, px + static_cast<usize>(w) * h * 4);
        stbi_image_free(px);
    }

    const GlbTexture& material_emissive_texture(int mat_index) {
        static const GlbTexture empty;
        if (mat_index < 0 || static_cast<usize>(mat_index) >= material_emissive_texture_index_.size()) return empty;
        const int img_idx = material_emissive_texture_index_[static_cast<usize>(mat_index)];
        if (img_idx < 0 || static_cast<usize>(img_idx) >= decoded_images_.size()) return empty;
        if (!image_decoded_[static_cast<usize>(img_idx)]) {
            image_decoded_[static_cast<usize>(img_idx)] = true;
            decode_image_into(img_idx, decoded_images_[static_cast<usize>(img_idx)]);
        }
        return decoded_images_[static_cast<usize>(img_idx)];
    }

    const GlbTexture& material_normal_texture(int mat_index) {
        static const GlbTexture empty;
        if (mat_index < 0 || static_cast<usize>(mat_index) >= material_normal_texture_index_.size()) return empty;
        const int img_idx = material_normal_texture_index_[static_cast<usize>(mat_index)];
        if (img_idx < 0 || static_cast<usize>(img_idx) >= decoded_images_.size()) return empty;
        if (!image_decoded_[static_cast<usize>(img_idx)]) {
            image_decoded_[static_cast<usize>(img_idx)] = true;
            decode_image_into(img_idx, decoded_images_[static_cast<usize>(img_idx)]);
        }
        return decoded_images_[static_cast<usize>(img_idx)];
    }

    void load_material_textures() {
        decoded_images_.resize(root_["images"].is_array() ? root_["images"].size() : 0);
        image_decoded_.assign(decoded_images_.size(), false);
    }

    const GlbTexture& material_texture(int mat_index) {
        static const GlbTexture empty;
        if (mat_index < 0 || static_cast<usize>(mat_index) >= material_base_texture_index_.size()) return empty;
        const int img_idx = material_base_texture_index_[static_cast<usize>(mat_index)];
        if (img_idx < 0 || static_cast<usize>(img_idx) >= decoded_images_.size()) return empty;
        if (!image_decoded_[static_cast<usize>(img_idx)]) {
            image_decoded_[static_cast<usize>(img_idx)] = true;
            decode_image_into(img_idx, decoded_images_[static_cast<usize>(img_idx)]);
        }
        return decoded_images_[static_cast<usize>(img_idx)];
    }

    std::vector<int> scene_roots() const {
        std::vector<int> roots;
        const auto& scenes = root_["scenes"];
        const int default_scene = root_["scene"].as_int(0);
        if (scenes.is_array() && default_scene >= 0 && static_cast<usize>(default_scene) < scenes.size()) {
            const auto& nodes = scenes[default_scene]["nodes"];
            if (nodes.is_array())
                for (usize i = 0; i < nodes.size(); ++i) roots.push_back(nodes[i].as_int(-1));
        } else {
            std::unordered_set<int> children;
            const auto& nodes = root_["nodes"];
            if (nodes.is_array()) {
                for (usize i = 0; i < nodes.size(); ++i) {
                    const auto& ch = nodes[i]["children"];
                    if (ch.is_array())
                        for (usize j = 0; j < ch.size(); ++j) children.insert(ch[j].as_int(-1));
                }
                for (usize i = 0; i < nodes.size(); ++i)
                    if (!children.count(static_cast<int>(i))) roots.push_back(static_cast<int>(i));
            }
        }
        return roots;
    }

    void parse_skins_and_animations() {
        const auto& nodes = root_["nodes"];
        const auto& skins = root_["skins"];
        std::unordered_map<int, int> node_to_joint;
        if (skins.is_array() && nodes.is_array()) {
            for (usize si = 0; si < skins.size(); ++si) {
                const auto& skin = skins[si];
                if (!skin.is_object()) continue;
                const auto& joints_arr = skin["joints"];
                if (!joints_arr.is_array() || joints_arr.empty()) continue;

                ecs::Skeleton skel;
                skel.name = skin["name"].as_string("skin_" + std::to_string(si));
                const usize jc = joints_arr.size();
                skel.joints.resize(jc);
                std::unordered_map<int, int> local_map;
                for (usize j = 0; j < jc; ++j) {
                    const int ni = joints_arr[j].as_int(-1);
                    if (ni < 0 || static_cast<usize>(ni) >= nodes.size()) continue;
                    local_map[ni] = static_cast<int>(j);
                    node_to_joint[ni] = static_cast<int>(j);
                    const auto& node = nodes[static_cast<usize>(ni)];
                    ecs::Joint& out_j = skel.joints[j];
                    out_j.name = node["name"].as_string("joint_" + std::to_string(j));
                    const auto t = vec_from_json(node["translation"], {0, 0, 0});
                    const auto r = vec_from_json(node["rotation"], {0, 0, 0, 1});
                    const auto s = vec_from_json(node["scale"], {1, 1, 1});
                    out_j.bind_local.translation = {t[0], t[1], t[2]};
                    out_j.bind_local.rotation = math::Quat(r[0], r[1], r[2], r[3]);
                    out_j.bind_local.scale = {s[0], s[1], s[2]};
                }
                for (const auto& kv : local_map) {
                    const auto& node = nodes[static_cast<usize>(kv.first)];
                    const auto& ch = node["children"];
                    if (!ch.is_array()) continue;
                    for (usize ci = 0; ci < ch.size(); ++ci) {
                        const auto it = local_map.find(ch[ci].as_int(-1));
                        if (it != local_map.end()) {
                            skel.joints[static_cast<usize>(it->second)].parent_index = kv.second;
                        }
                    }
                }
                const int ibm_acc = skin["inverseBindMatrices"].as_int(-1);
                if (ibm_acc >= 0) {
                    const auto& accessors = root_["accessors"];
                    if (accessors.is_array() && static_cast<usize>(ibm_acc) < accessors.size()) {
                        const auto& acc = accessors[static_cast<usize>(ibm_acc)];
                        const int bv_idx = acc["bufferView"].as_int(-1);
                        const u64 acc_off = static_cast<u64>(acc["byteOffset"].as_number(0));
                        const u32 count = static_cast<u32>(acc["count"].as_number(0));
                        if (bv_idx >= 0 && static_cast<usize>(bv_idx) < buffer_views_.size() &&
                            acc["type"].as_string() == "MAT4" && acc["componentType"].as_int(0) == 5126) {
                            const BufferView& bv = buffer_views_[static_cast<usize>(bv_idx)];
                            const auto& buf = buffers_[bv.buffer];
                            const usize lim = std::min<usize>(jc, count);
                            for (usize j = 0; j < lim; ++j) {
                                const u64 off = bv.offset + acc_off + j * 64ULL;
                                if (off + 64ULL <= buf.size()) {
                                    std::memcpy(skel.joints[j].inverse_bind.m, buf.data() + off, 64);
                                }
                            }
                        }
                    }
                }
                out_.skeletons.push_back(std::move(skel));
            }
        }

        const auto& anims = root_["animations"];
        if (!anims.is_array()) return;
        for (usize ai = 0; ai < anims.size(); ++ai) {
            const auto& anim = anims[ai];
            if (!anim.is_object()) continue;
            const auto& samplers = anim["samplers"];
            const auto& channels = anim["channels"];
            if (!samplers.is_array() || !channels.is_array()) continue;

            ecs::AnimationClip clip;
            clip.name = anim["name"].as_string("clip_" + std::to_string(ai));
            clip.looping = true;
            std::unordered_map<int, usize> ch_index_by_joint;

            for (usize ci = 0; ci < channels.size(); ++ci) {
                const auto& ch = channels[ci];
                const int si = ch["sampler"].as_int(-1);
                const auto& target = ch["target"];
                if (si < 0 || static_cast<usize>(si) >= samplers.size() || !target.is_object()) continue;
                const int node_idx = target["node"].as_int(-1);
                const std::string path = target["path"].as_string();
                const auto jit = node_to_joint.find(node_idx);
                if (jit == node_to_joint.end()) continue;
                const int joint_idx = jit->second;

                const auto& samp = samplers[static_cast<usize>(si)];
                std::vector<std::array<f32, 4>> times, vals;
                u32 tc = 0, vc = 0;
                read_accessor(samp["input"].as_int(-1), 1, times, tc);
                const u32 comps = (path == "rotation") ? 4u : 3u;
                if (path != "translation" && path != "rotation" && path != "scale") continue;
                read_accessor(samp["output"].as_int(-1), comps, vals, vc);
                const u32 n = std::min(tc, vc);
                if (n == 0) continue;

                usize idx = 0;
                auto it = ch_index_by_joint.find(joint_idx);
                if (it == ch_index_by_joint.end()) {
                    idx = clip.channels.size();
                    ch_index_by_joint[joint_idx] = idx;
                    ecs::AnimationChannel ac;
                    ac.joint_index = joint_idx;
                    clip.channels.push_back(std::move(ac));
                } else {
                    idx = it->second;
                }

                ecs::AnimationChannel& dst = clip.channels[idx];
                for (u32 k = 0; k < n; ++k) {
                    const f32 t = times[k][0];
                    clip.duration = std::max(clip.duration, t);
                    if (path == "translation") {
                        dst.translations.push_back({t, {vals[k][0], vals[k][1], vals[k][2]}});
                    } else if (path == "rotation") {
                        dst.rotations.push_back({t, math::Quat(vals[k][0], vals[k][1], vals[k][2], vals[k][3])});
                    } else {
                        dst.scales.push_back({t, {vals[k][0], vals[k][1], vals[k][2]}});
                    }
                }
            }
            if (!clip.channels.empty()) out_.animations.push_back(std::move(clip));
        }
    }

    math::Mat4 node_transform(const json::Value& node) const {
        if (node.contains("matrix")) {
            const auto m = vec_from_json(node["matrix"], std::vector<f32>(16, 0));
            math::Mat4 r;
            for (int i = 0; i < 16; ++i) r.m[i] = m[i];
            return r;
        }
        const auto t = vec_from_json(node["translation"], {0, 0, 0});
        const auto s = vec_from_json(node["scale"], {1, 1, 1});
        const auto q = vec_from_json(node["rotation"], {0, 0, 0, 1});
        return math::Mat4::translation(math::Vec3(t[0], t[1], t[2])) *
               quaternion_to_mat({q[0], q[1], q[2], q[3]}) *
               math::Mat4::scaling(math::Vec3(s[0], s[1], s[2]));
    }

    void visit_node(int index, const math::Mat4& parent, int depth, std::unordered_set<int> ancestors) {
        if (index < 0 || static_cast<u32>(index) >= out_.node_count) return;
        if (depth > 64 || ancestors.count(index)) return;
        ancestors.insert(index);
        const auto& nodes = root_["nodes"];
        const json::Value node = nodes[static_cast<usize>(index)];
        if (!node.is_object()) return;
        const math::Mat4 world = parent * node_transform(node);
        const int mesh_index = node["mesh"].as_int(-1);
        if (mesh_index >= 0) load_node_mesh(mesh_index, world, node["name"].as_string());
        const auto& children = node["children"];
        if (children.is_array()) {
            for (usize i = 0; i < children.size(); ++i)
                visit_node(children[i].as_int(-1), world, depth + 1, ancestors);
        }
    }

    // Read a glTF accessor into `count` float tuples of `components` entries.
    void read_accessor(int accessor_index, u32 expected_components,
                       std::vector<std::array<f32, 4>>& values, u32& count_out) {
        values.clear();
        count_out = 0;
        const auto& accessors = root_["accessors"];
        if (!accessors.is_array() || accessor_index < 0 ||
            static_cast<usize>(accessor_index) >= accessors.size())
            throw GlbError("accessor index out of range");
        const auto& acc = accessors[static_cast<usize>(accessor_index)];
        if (!acc.is_object()) throw GlbError("accessor must be an object");
        const u64 count = static_cast<u64>(acc["count"].as_number(-1));
        const u32 type_comps = type_components(acc["type"].as_string());
        const u32 comp_type = acc["componentType"].as_int(-1);
        const u32 comp_size = component_size(comp_type);
        const bool normalized = acc["normalized"].as_bool(false);
        if (comp_size == 0 || type_comps == 0 || count == 0 || count > 10000000ULL)
            throw GlbError("unsupported accessor format or count");
        if (expected_components != 0 && type_comps != expected_components)
            throw GlbError("accessor type does not match expected attribute size");

        const u64 elem_size = static_cast<u64>(comp_size) * type_comps;
        const int view_index = acc["bufferView"].as_int(-1);
        const u64 acc_offset = static_cast<u64>(acc["byteOffset"].as_number(0));
        std::vector<u8> dense;
        u64 stride = elem_size;

        if (view_index >= 0) {
            if (static_cast<usize>(view_index) >= buffer_views_.size())
                throw GlbError("accessor.bufferView out of range");
            const BufferView& view = buffer_views_[static_cast<usize>(view_index)];
            stride = view.stride > 0 ? static_cast<u64>(view.stride) : elem_size;
            if (stride < elem_size) throw GlbError("bufferView.byteStride smaller than element size");
            const u64 needed = (count - 1) * stride + elem_size;
            if (acc_offset > view.length || needed > view.length - acc_offset)
                throw GlbError("accessor range exceeds bufferView.byteLength");
            const u64 start = view.offset + acc_offset;
            const auto& buf = buffers_[view.buffer];
            if (start > buf.size() || needed > buf.size() - start)
                throw GlbError("accessor range exceeds buffer");
            dense.assign(buf.begin() + static_cast<usize>(start),
                         buf.begin() + static_cast<usize>(start + needed));
        } else if (acc.contains("sparse")) {
            dense.assign(static_cast<usize>(count * elem_size), 0);
        } else {
            throw GlbError("accessor has no bufferView");
        }

        // Sparse accessor overrides (glTF 2.0 spec 5.1.4).
        if (acc.contains("sparse")) {
            const auto sparse = acc["sparse"];
            if (!sparse.is_object()) throw GlbError("accessor.sparse must be an object");
            const u64 sparse_count = static_cast<u64>(sparse["count"].as_number(-1));
            const auto indices = sparse["indices"];
            const auto values = sparse["values"];
            if (!indices.is_object() || !values.is_object() || sparse_count > count)
                throw GlbError("invalid sparse accessor");
            const u32 idx_type = indices["componentType"].as_int(-1);
            const u32 idx_size = component_size(idx_type);
            if (idx_size == 0 || (idx_type != 5121 && idx_type != 5123 && idx_type != 5125))
                throw GlbError("invalid sparse index componentType");
            const int idx_view = indices["bufferView"].as_int(-1);
            const u64 idx_off = static_cast<u64>(indices["byteOffset"].as_number(0));
            const int val_view = values["bufferView"].as_int(-1);
            const u64 val_off = static_cast<u64>(values["byteOffset"].as_number(0));
            if (idx_view < 0 || static_cast<usize>(idx_view) >= buffer_views_.size() ||
                val_view < 0 || static_cast<usize>(val_view) >= buffer_views_.size())
                throw GlbError("sparse bufferView out of range");
            const BufferView& iv = buffer_views_[static_cast<usize>(idx_view)];
            const BufferView& vv = buffer_views_[static_cast<usize>(val_view)];
            const auto& ibuf = buffers_[iv.buffer];
            const auto& vbuf = buffers_[vv.buffer];
            if (iv.offset + idx_off + sparse_count * idx_size > ibuf.size() ||
                vv.offset + val_off + sparse_count * elem_size > vbuf.size())
                throw GlbError("sparse accessor range out of bounds");
            for (u64 s = 0; s < sparse_count; ++s) {
                const u8* ip = ibuf.data() + iv.offset + idx_off + s * idx_size;
                u64 dest = 0;
                if (idx_type == 5121) dest = *ip;
                else if (idx_type == 5123) dest = le16(ip);
                else dest = le32(ip);
                if (dest >= count) throw GlbError("sparse index out of range");
                const u8* vp = vbuf.data() + vv.offset + val_off + s * elem_size;
                std::memcpy(dense.data() + static_cast<usize>(dest * elem_size), vp,
                            static_cast<usize>(elem_size));
            }
        }

        values.resize(static_cast<usize>(count));
        for (u64 i = 0; i < count; ++i) {
            const u8* base = dense.data() + static_cast<usize>(i * stride);
            std::array<f32, 4> tuple{0, 0, 0, 1};
            for (u32 c = 0; c < type_comps; ++c)
                tuple[c] = read_component(base + c * comp_size, comp_type, normalized);
            values[static_cast<usize>(i)] = tuple;
        }
        count_out = static_cast<u32>(count);
    }

    void load_node_mesh(int mesh_index, const math::Mat4& world, const std::string& node_name) {
        const auto& meshes = root_["meshes"];
        if (!meshes.is_array() || mesh_index < 0 ||
            static_cast<usize>(mesh_index) >= meshes.size())
            throw GlbError("node.mesh out of range");
        const auto& mesh_def = meshes[static_cast<usize>(mesh_index)];
        const auto& primitives = mesh_def["primitives"];
        if (!primitives.is_array()) return;
        const std::string mesh_name = mesh_def["name"].as_string(node_name);

        for (usize p = 0; p < primitives.size(); ++p) {
            const auto& prim = primitives[p];
            if (!prim.is_object()) continue;
            const auto& attrs = prim["attributes"];
            if (!attrs.is_object() || !attrs.contains("POSITION")) continue;

            std::vector<std::array<f32, 4>> positions, normals, uvs, colors;
            u32 vcount = 0;
            read_accessor(attrs["POSITION"].as_int(-1), 3, positions, vcount);
            if (attrs.contains("NORMAL")) {
                u32 n = 0;
                read_accessor(attrs["NORMAL"].as_int(-1), 3, normals, n);
                if (n != vcount) normals.clear();
            }
            if (attrs.contains("TEXCOORD_0")) {
                u32 n = 0;
                read_accessor(attrs["TEXCOORD_0"].as_int(-1), 2, uvs, n);
                if (n != vcount) uvs.clear();
            }
            if (attrs.contains("COLOR_0")) {
                u32 n = 0;
                read_accessor(attrs["COLOR_0"].as_int(-1), 0, colors, n);
                if (n != vcount) colors.clear();
            }

            std::vector<u32> indices;
            if (prim.contains("indices")) {
                std::vector<std::array<f32, 4>> raw;
                u32 icount = 0;
                const auto& idx_acc = root_["accessors"][prim["indices"].as_int(-1)];
                const u32 comp = idx_acc["componentType"].as_int(5123);
                if (comp != 5121 && comp != 5123 && comp != 5125)
                    throw GlbError("unsupported index componentType");
                read_accessor(prim["indices"].as_int(-1), 1, raw, icount);
                indices.reserve(icount);
                for (u32 i = 0; i < icount; ++i) {
                    const u32 v = static_cast<u32>(raw[i][0]);
                    if (v >= vcount) throw GlbError("index out of range");
                    indices.push_back(v);
                }
            } else {
                indices.reserve(vcount);
                for (u32 i = 0; i < vcount; ++i) indices.push_back(i);
            }

            // Primitive mode: 4=TRIANGLES, 5=TRIANGLE_STRIP, 6=TRIANGLE_FAN
            const int mode = prim["mode"].as_int(4);
            std::vector<u32> tris;
            if (mode == 4) {
                tris = std::move(indices);
            } else if (mode == 5 && indices.size() >= 3) {
                for (usize i = 0; i + 2 < indices.size(); ++i) {
                    if (i & 1) { tris.push_back(indices[i + 1]); tris.push_back(indices[i]); tris.push_back(indices[i + 2]); }
                    else { tris.push_back(indices[i]); tris.push_back(indices[i + 1]); tris.push_back(indices[i + 2]); }
                }
            } else if (mode == 6 && indices.size() >= 3) {
                for (usize i = 1; i + 1 < indices.size(); ++i) {
                    tris.push_back(indices[0]); tris.push_back(indices[i]); tris.push_back(indices[i + 1]);
                }
            } else if (mode != 4) {
                throw GlbError("unsupported glTF primitive mode");
            }
            if (tris.size() < 3) continue;

            Mesh mesh;
            mesh.vertices.resize(vcount);
            for (u32 i = 0; i < vcount; ++i) {
                Vertex& v = mesh.vertices[i];
                v.position = world.transform_point(math::Vec3(positions[i][0], positions[i][1], positions[i][2]));
                if (!normals.empty())
                    v.normal = world.transform_dir(math::Vec3(normals[i][0], normals[i][1], normals[i][2])).normalized();
                else
                    v.normal = math::Vec3(0, 1, 0);
                if (!uvs.empty()) v.uv = math::Vec2(uvs[i][0], uvs[i][1]);
                if (!colors.empty()) {
                    const u32 c_n = colors[i].size() >= 3 ? 3 : static_cast<u32>(colors[i].size());
                    v.color = math::Vec3(c_n > 0 ? colors[i][0] : 1,
                                         c_n > 1 ? colors[i][1] : 1,
                                         c_n > 2 ? colors[i][2] : 1);
                }
                const math::Vec3 p = v.position;
                if (!out_.has_bounds) { out_.bounds_min = out_.bounds_max = p; out_.has_bounds = true; }
                else {
                    out_.bounds_min = math::Vec3(std::min(out_.bounds_min.x, p.x),
                                                 std::min(out_.bounds_min.y, p.y),
                                                 std::min(out_.bounds_min.z, p.z));
                    out_.bounds_max = math::Vec3(std::max(out_.bounds_max.x, p.x),
                                                 std::max(out_.bounds_max.y, p.y),
                                                 std::max(out_.bounds_max.z, p.z));
                }
            }
            mesh.indices = std::move(tris);

            if (normals.empty()) {
                std::vector<math::Vec3> accum(vcount, math::Vec3(0, 0, 0));
                for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
                    const auto& a = mesh.vertices[mesh.indices[i]].position;
                    const auto& b = mesh.vertices[mesh.indices[i + 1]].position;
                    const auto& c = mesh.vertices[mesh.indices[i + 2]].position;
                    const math::Vec3 fn = math::cross(b - a, c - a);
                    for (u32 j = 0; j < 3; ++j) accum[mesh.indices[i + j]] = accum[mesh.indices[i + j]] + fn;
                }
                for (u32 i = 0; i < vcount; ++i) mesh.vertices[i].normal = accum[i].normalized();
            }

            Material mat;
            const int mat_index = prim["material"].as_int(-1);
            if (mat_index >= 0 && static_cast<usize>(mat_index) < materials_.size())
                mat = materials_[static_cast<usize>(mat_index)];
            else
                mat = Material{math::Vec3(0.8f, 0.8f, 0.8f), 0.6f, 0.0f, math::Vec3(0, 0, 0)};
            const bool double_sided = mat_index >= 0 && static_cast<usize>(mat_index) < root_["materials"].size() &&
                                      root_["materials"][static_cast<usize>(mat_index)]["doubleSided"].as_bool(false);
            mesh.double_sided = double_sided;

            out_.vertex_count += vcount;
            out_.triangle_count += static_cast<u32>(mesh.indices.size() / 3);
            GlbMesh entry{std::move(mesh), mat, mesh_name};
            const int mat_i = prim["material"].as_int(-1);
            entry.base_color_texture = material_texture(mat_i);
            entry.emissive_texture = material_emissive_texture(mat_i);
            entry.normal_texture = material_normal_texture(mat_i);
            if (mat_i >= 0 && static_cast<usize>(mat_i) < material_normal_scale_.size())
                entry.normal_scale = material_normal_scale_[static_cast<usize>(mat_i)];
            if (entry.emissive_texture.valid()) entry.material.emission = mat.emission;
            if (!entry.emissive_texture.valid()) { /* emissive factor alone is fine */ }
            out_.meshes.push_back(std::move(entry));
        }
    }
};

} // namespace

bool decode_glb(const std::vector<u8>& bytes, GlbDocument& out,
                std::string* error, const std::string& base_dir) {
    out = GlbDocument{};
    try {
        Decoder decoder(bytes, base_dir, out);
        decoder.run();
        return true;
    } catch (const std::exception& e) {
        out = GlbDocument{};
        if (error) *error = e.what();
        return false;
    }
}

bool load_glb_file(const std::string& path, GlbDocument& out, std::string* error) {
    std::vector<u8> bytes;
    if (!fs::read_file(path, bytes)) {
        if (error) *error = "could not read GLB: " + path;
        return false;
    }
    return decode_glb(bytes, out, error, fs::dirname(fs::absolute(path)));
}

bool load_glb_mesh(const std::string& path, Mesh& mesh, Material* material, std::string* error) {
    GlbDocument doc;
    if (!load_glb_file(path, doc, error)) return false;
    if (doc.meshes.empty()) {
        if (error) *error = "GLB contains no renderable triangles: " + path;
        return false;
    }
    mesh = Mesh{};
    usize total_vertices = 0, total_indices = 0;
    for (const auto& m : doc.meshes) {
        total_vertices += m.mesh.vertices.size();
        total_indices += m.mesh.indices.size();
    }
    mesh.vertices.reserve(total_vertices);
    mesh.indices.reserve(total_indices);
    for (const auto& m : doc.meshes) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        for (const auto& v : m.mesh.vertices) mesh.vertices.push_back(v);
        for (u32 idx : m.mesh.indices) mesh.indices.push_back(base + idx);
    }
    if (material) *material = doc.meshes[0].material;
    return true;
}

bool encode_glb(const GlbDocument& doc, std::vector<u8>& out, std::string* error) {
    out.clear();
    try {
        std::vector<u8> bin;
        json::Value root(json::Type::Object);
        root["asset"]["version"] = json::Value("2.0");
        root["asset"]["generator"] = json::Value(doc.generator.empty() ? "NEON Engine GLB Exporter" : doc.generator);

        json::Value accessors(json::Type::Array);
        json::Value views(json::Type::Array);
        json::Value meshes(json::Type::Array);
        json::Value nodes(json::Type::Array);
        json::Value materials(json::Type::Array);
        json::Value images(json::Type::Array);
        json::Value textures(json::Type::Array);
        json::Value scene_nodes(json::Type::Array);
        bool needs_emissive_strength = false;

        auto add_view = [&](const u8* data, usize size, u32 target) -> int {
            pad4(bin);
            const int index = static_cast<int>(views.size());
            views[static_cast<usize>(index)]["buffer"] = json::Value(0);
            views[static_cast<usize>(index)]["byteOffset"] = json::Value(static_cast<int64_t>(bin.size()));
            views[static_cast<usize>(index)]["byteLength"] = json::Value(static_cast<int64_t>(size));
            if (target != 0) views[static_cast<usize>(index)]["target"] = json::Value(static_cast<int>(target));
            bin.insert(bin.end(), data, data + size);
            return index;
        };

        // Encode a GlbTexture as an embedded PNG image + sampler + texture, deduplicated.
        struct TexRef { int texture = -1; };
        std::unordered_map<const GlbTexture*, TexRef> tex_cache;
        auto add_texture = [&](const GlbTexture& tex) -> int {
            if (!tex.valid()) return -1;
            const auto found = tex_cache.find(&tex);
            if (found != tex_cache.end()) return found->second.texture;
            std::string png_error;
            std::vector<u8> png = encode_png(tex.width, tex.height, tex.rgba, &png_error);
            if (png.empty()) {
                throw GlbError("failed to encode texture PNG: " + png_error);
            }
            const int bv = add_view(png.data(), png.size(), 0);
            const int img_index = static_cast<int>(images.size());
            images[static_cast<usize>(img_index)]["bufferView"] = json::Value(bv);
            images[static_cast<usize>(img_index)]["mimeType"] = json::Value("image/png");
            const int tex_index = static_cast<int>(textures.size());
            textures[static_cast<usize>(tex_index)]["sampler"] = json::Value(0); // shared repeat sampler
            textures[static_cast<usize>(tex_index)]["source"] = json::Value(img_index);
            tex_cache[&tex] = TexRef{tex_index};
            return tex_index;
        };
        auto add_accessor = [&](int view, u32 count, u32 component_type,
                                const std::string& type, const std::vector<f32>* minv = nullptr,
                                const std::vector<f32>* maxv = nullptr) -> int {
            const int index = static_cast<int>(accessors.size());
            json::Value& a = accessors[static_cast<usize>(index)];
            a["bufferView"] = json::Value(view);
            a["componentType"] = json::Value(static_cast<int>(component_type));
            a["count"] = json::Value(static_cast<int64_t>(count));
            a["type"] = json::Value(type);
            if (minv && maxv) {
                json::Value mn(json::Type::Array), mx(json::Type::Array);
                for (f32 v : *minv) mn.push_back(json::Value(static_cast<double>(v)));
                for (f32 v : *maxv) mx.push_back(json::Value(static_cast<double>(v)));
                a["min"] = mn;
                a["max"] = mx;
            }
            return index;
        };

        for (usize m = 0; m < doc.meshes.size(); ++m) {
            const Mesh& mesh = doc.meshes[m].mesh;
            const Material& mat = doc.meshes[m].material;
            if (mesh.vertices.empty() || mesh.indices.size() < 3) continue;

            std::vector<u8> pos, nrm, uv, col;
            std::vector<f32> pmin{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
            std::vector<f32> pmax{-std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max()};
            for (const auto& v : mesh.vertices) {
                put_f32(pos, v.position.x); put_f32(pos, v.position.y); put_f32(pos, v.position.z);
                put_f32(nrm, v.normal.x); put_f32(nrm, v.normal.y); put_f32(nrm, v.normal.z);
                put_f32(uv, v.uv.x); put_f32(uv, v.uv.y);
                put_f32(col, v.color.x); put_f32(col, v.color.y); put_f32(col, v.color.z);
                pmin[0] = std::min(pmin[0], v.position.x);
                pmin[1] = std::min(pmin[1], v.position.y);
                pmin[2] = std::min(pmin[2], v.position.z);
                pmax[0] = std::max(pmax[0], v.position.x);
                pmax[1] = std::max(pmax[1], v.position.y);
                pmax[2] = std::max(pmax[2], v.position.z);
            }
            std::vector<u8> idx;
            const u32 vc = static_cast<u32>(mesh.vertices.size());
            const bool use_u16 = vc <= 65535;
            for (u32 i : mesh.indices) {
                if (use_u16) put_u16(idx, static_cast<u16>(i));
                else put_u32(idx, i);
            }

            const int pos_v = add_view(pos.data(), pos.size(), 34962);
            const int nrm_v = add_view(nrm.data(), nrm.size(), 34962);
            const int uv_v = add_view(uv.data(), uv.size(), 34962);
            const int col_v = add_view(col.data(), col.size(), 34962);
            const int idx_v = add_view(idx.data(), idx.size(), 34963);

            const int pos_a = add_accessor(pos_v, vc, 5126, "VEC3", &pmin, &pmax);
            const int nrm_a = add_accessor(nrm_v, vc, 5126, "VEC3");
            const int uv_a = add_accessor(uv_v, vc, 5126, "VEC2");
            const int col_a = add_accessor(col_v, vc, 5126, "VEC3");
            const int idx_a = add_accessor(idx_v, static_cast<u32>(mesh.indices.size()),
                                           use_u16 ? 5123 : 5125, "SCALAR");

            const int mat_index = static_cast<int>(materials.size());
            json::Value& mj = materials[static_cast<usize>(mat_index)];
            mj["name"] = json::Value(doc.meshes[m].name);
            mj["pbrMetallicRoughness"]["baseColorFactor"] = json::Value(json::Type::Array);
            for (int k = 0; k < 4; ++k) mj["pbrMetallicRoughness"]["baseColorFactor"][static_cast<usize>(k)] =
                json::Value(static_cast<double>(k < 3 ? mat.albedo[k] : 1.0f));
            mj["pbrMetallicRoughness"]["metallicFactor"] = json::Value(static_cast<double>(mat.metallic));
            mj["pbrMetallicRoughness"]["roughnessFactor"] = json::Value(static_cast<double>(mat.roughness));
            mj["emissiveFactor"] = json::Value(json::Type::Array);
            for (int k = 0; k < 3; ++k) mj["emissiveFactor"][static_cast<usize>(k)] =
                json::Value(static_cast<double>(mat.emission[k]));
            mj["doubleSided"] = json::Value(mesh.double_sided);

            const GlbMesh& gm = doc.meshes[m];
            const int bc_tex = add_texture(gm.base_color_texture);
            if (bc_tex >= 0) {
                mj["pbrMetallicRoughness"]["baseColorTexture"]["index"] = json::Value(bc_tex);
                // Neutral base color factor so the image shows its own colors.
                if (mat.albedo == math::Vec3(1.0f, 1.0f, 1.0f)) {
                    for (int k = 0; k < 3; ++k)
                        mj["pbrMetallicRoughness"]["baseColorFactor"][static_cast<usize>(k)] = json::Value(1.0);
                }
            }
            const int em_tex = add_texture(gm.emissive_texture);
            if (em_tex >= 0) {
                mj["emissiveTexture"]["index"] = json::Value(em_tex);
                const f32 em_len = std::max({mat.emission.x, mat.emission.y, mat.emission.z});
                if (em_len < 1e-4f) {
                    for (int k = 0; k < 3; ++k)
                        mj["emissiveFactor"][static_cast<usize>(k)] = json::Value(1.0);
                }
            }
            const int nrm_tex = add_texture(gm.normal_texture);
            if (nrm_tex >= 0) {
                mj["normalTexture"]["index"] = json::Value(nrm_tex);
                mj["normalTexture"]["scale"] = json::Value(static_cast<double>(gm.normal_scale));
            }
            const f32 max_em = std::max({mat.emission.x, mat.emission.y, mat.emission.z});
            if (max_em > 1.0f) {
                needs_emissive_strength = true;
                mj["emissiveFactor"][static_cast<usize>(0)] = json::Value(static_cast<double>(mat.emission.x / max_em));
                mj["emissiveFactor"][static_cast<usize>(1)] = json::Value(static_cast<double>(mat.emission.y / max_em));
                mj["emissiveFactor"][static_cast<usize>(2)] = json::Value(static_cast<double>(mat.emission.z / max_em));
                mj["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] =
                    json::Value(static_cast<double>(max_em));
            }

            const int mesh_index = static_cast<int>(meshes.size());
            json::Value& mdef = meshes[static_cast<usize>(mesh_index)];
            mdef["name"] = json::Value(doc.meshes[m].name);
            json::Value prim(json::Type::Object);
            prim["attributes"]["POSITION"] = json::Value(pos_a);
            prim["attributes"]["NORMAL"] = json::Value(nrm_a);
            prim["attributes"]["TEXCOORD_0"] = json::Value(uv_a);
            prim["attributes"]["COLOR_0"] = json::Value(col_a);
            prim["indices"] = json::Value(idx_a);
            prim["material"] = json::Value(mat_index);
            prim["mode"] = json::Value(4);
            mdef["primitives"].push_back(prim);

            const int node_index = static_cast<int>(nodes.size());
            nodes[static_cast<usize>(node_index)]["name"] = json::Value(doc.meshes[m].name);
            nodes[static_cast<usize>(node_index)]["mesh"] = json::Value(mesh_index);
            const math::Mat4 ident = math::Mat4::identity();
            bool non_identity = false;
            for (int k = 0; k < 16; ++k) if (std::abs(mesh.transform.m[k] - ident.m[k]) > 1e-7f) non_identity = true;
            if (non_identity) {
                json::Value mat_arr(json::Type::Array);
                for (int k = 0; k < 16; ++k) mat_arr.push_back(json::Value(static_cast<double>(mesh.transform.m[k])));
                nodes[static_cast<usize>(node_index)]["matrix"] = mat_arr;
            }
            scene_nodes.push_back(json::Value(node_index));
        }

        if (scene_nodes.empty()) {
            if (error) *error = "GLB document has no renderable meshes";
            return false;
        }
        if (textures.size() > 0) {
            json::Value samplers(json::Type::Array);
            samplers[0]["magFilter"] = json::Value(9729); // LINEAR
            samplers[0]["minFilter"] = json::Value(9987); // LINEAR_MIPMAP_LINEAR
            samplers[0]["wrapS"] = json::Value(10497);    // REPEAT
            samplers[0]["wrapT"] = json::Value(10497);
            root["samplers"] = samplers;
            root["images"] = images;
            root["textures"] = textures;
        }
        if (needs_emissive_strength) {
            root["extensionsUsed"] = json::Value(json::Type::Array);
            root["extensionsUsed"].push_back(json::Value("KHR_materials_emissive_strength"));
        }
        pad4(bin);
        root["scene"] = json::Value(0);
        root["scenes"] = json::Value(json::Type::Array);
        root["scenes"][0]["nodes"] = scene_nodes;
        root["nodes"] = nodes;
        root["meshes"] = meshes;
        root["materials"] = materials;
        root["accessors"] = accessors;
        root["bufferViews"] = views;
        root["buffers"] = json::Value(json::Type::Array);
        root["buffers"][0]["byteLength"] = json::Value(static_cast<int64_t>(bin.size()));

        std::string json_text = json::stringify(root);
        const usize json_pad = (4 - (json_text.size() % 4)) % 4;
        json_text.append(json_pad, ' ');
        const u32 total = 12 + 8 + static_cast<u32>(json_text.size()) + 8 + static_cast<u32>(bin.size());

        out.reserve(total);
        out.insert(out.end(), {'g', 'l', 'T', 'F'});
        put_le32(out, 2);
        put_le32(out, total);
        put_le32(out, static_cast<u32>(json_text.size()));
        put_le32(out, 0x4E4F534Au);
        out.insert(out.end(), json_text.begin(), json_text.end());
        put_le32(out, static_cast<u32>(bin.size()));
        put_le32(out, 0x004E4942u);
        out.insert(out.end(), bin.begin(), bin.end());
        return true;
    } catch (const std::exception& e) {
        out.clear();
        if (error) *error = e.what();
        return false;
    }
}

bool save_glb_file(const GlbDocument& doc, const std::string& path, std::string* error) {
    std::vector<u8> bytes;
    if (!encode_glb(doc, bytes, error)) return false;
    if (!fs::write_file(path, bytes)) {
        if (error) *error = "could not write GLB: " + path;
        return false;
    }
    return true;
}

} // namespace render
} // namespace neon
