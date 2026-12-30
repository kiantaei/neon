// =============================================================================
// NEON Engine - binary serialization (little-endian, length-prefixed strings)
// =============================================================================
#pragma once

#include "core/math/mat.h"
#include "core/math/vec.h"
#include "core/types.h"

#include <string>
#include <vector>

namespace neon {
namespace binary {

class ByteWriter {
public:
    void reserve(usize n) { buf_.reserve(n); }
    void write_u8(u8 v);
    void write_u16(u16 v);
    void write_u32(u32 v);
    void write_u64(u64 v);
    void write_i32(i32 v) { write_u32(static_cast<u32>(v)); }
    void write_i64(i64 v) { write_u64(static_cast<u64>(v)); }
    void write_f32(f32 v);
    void write_f64(f64 v);
    void write_bool(bool v) { write_u8(v ? 1 : 0); }
    void write_string(const std::string& s); // u32 length + bytes
    void write_bytes(const void* data, usize n);
    void write_vec3(const math::Vec3& v);
    void write_vec4(const math::Vec4& v);
    void write_mat4(const math::Mat4& m);

    const std::vector<u8>& data() const { return buf_; }
    std::vector<u8> take() { return std::move(buf_); }

private:
    std::vector<u8> buf_;
};

class ByteReader {
public:
    explicit ByteReader(const std::vector<u8>& data, usize off = 0)
        : data_(data), off_(off), valid_(off <= data.size()) {}

    bool remaining() const { return valid_ && off_ < data_.size(); }
    bool ok() const { return valid_; }
    usize offset() const { return off_; }
    usize available() const {
        return valid_ && off_ <= data_.size() ? data_.size() - off_ : 0;
    }

    u8 read_u8();
    u16 read_u16();
    u32 read_u32();
    u64 read_u64();
    i32 read_i32() { return static_cast<i32>(read_u32()); }
    i64 read_i64() { return static_cast<i64>(read_u64()); }
    f32 read_f32();
    f64 read_f64();
    bool read_bool() { return read_u8() != 0; }
    std::string read_string();
    void read_bytes(void* dst, usize n);

    void seek(usize off);

private:
    bool require(usize n);

    const std::vector<u8>& data_;
    usize off_;
    bool valid_ = true;
};

// Magic + version header used by cooked asset files.
struct AssetHeader {
    char magic[4] = {'N', 'E', 'O', 'N'};
    u32 version = 1;
    u32 payload_size = 0;
};
void write_header(ByteWriter& w, u32 payload_size);
bool read_header(ByteReader& r, u32& payload_size);

} // namespace binary
} // namespace neon
