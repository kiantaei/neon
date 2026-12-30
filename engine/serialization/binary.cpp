#include "serialization/binary.h"

#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace neon {
namespace binary {
namespace {

void put_le32(std::vector<u8>& bytes, u32 value) {
    u8 tmp[4];
    if constexpr (std::endian::native == std::endian::little) {
        std::memcpy(tmp, &value, 4);
    } else {
        for (int i = 0; i < 4; ++i)
            tmp[i] = static_cast<u8>((value >> (8 * i)) & 0xFF);
    }
    bytes.insert(bytes.end(), tmp, tmp + 4);
}

void put_le64(std::vector<u8>& bytes, u64 value) {
    u8 tmp[8];
    if constexpr (std::endian::native == std::endian::little) {
        std::memcpy(tmp, &value, 8);
    } else {
        for (int i = 0; i < 8; ++i)
            tmp[i] = static_cast<u8>((value >> (8 * i)) & 0xFF);
    }
    bytes.insert(bytes.end(), tmp, tmp + 8);
}

u32 get_le32(const std::vector<u8>& bytes, usize offset) {
    u32 value = 0;
    for (int i = 0; i < 4; ++i)
        value |= static_cast<u32>(bytes[offset + i]) << (8 * i);
    return value;
}

u64 get_le64(const std::vector<u8>& bytes, usize offset) {
    u64 value = 0;
    for (int i = 0; i < 8; ++i)
        value |= static_cast<u64>(bytes[offset + i]) << (8 * i);
    return value;
}

} // namespace

void ByteWriter::write_u8(u8 value) { buf_.push_back(value); }

void ByteWriter::write_u16(u16 value) {
    buf_.push_back(static_cast<u8>(value & 0xFF));
    buf_.push_back(static_cast<u8>((value >> 8) & 0xFF));
}

void ByteWriter::write_u32(u32 value) { put_le32(buf_, value); }
void ByteWriter::write_u64(u64 value) { put_le64(buf_, value); }

void ByteWriter::write_f32(f32 value) {
    u32 bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    write_u32(bits);
}

void ByteWriter::write_f64(f64 value) {
    u64 bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    write_u64(bits);
}

void ByteWriter::write_string(const std::string& value) {
    if (value.size() > std::numeric_limits<u32>::max())
        throw std::length_error("string is too large for binary format");
    write_u32(static_cast<u32>(value.size()));
    buf_.insert(buf_.end(), value.begin(), value.end());
}

void ByteWriter::write_bytes(const void* data, usize size) {
    if (size == 0) return;
    if (!data) throw std::invalid_argument("cannot write bytes from a null pointer");
    const auto* first = static_cast<const u8*>(data);
    buf_.insert(buf_.end(), first, first + size);
}

void ByteWriter::write_vec3(const math::Vec3& value) {
    write_f32(value.x);
    write_f32(value.y);
    write_f32(value.z);
}

void ByteWriter::write_vec4(const math::Vec4& value) {
    write_f32(value.x);
    write_f32(value.y);
    write_f32(value.z);
    write_f32(value.w);
}

void ByteWriter::write_mat4(const math::Mat4& value) {
    for (float element : value.m) write_f32(element);
}

bool ByteReader::require(usize size) {
    if (!valid_ || size > available()) {
        valid_ = false;
        return false;
    }
    return true;
}

u8 ByteReader::read_u8() {
    if (!require(1)) return 0;
    return data_[off_++];
}

u16 ByteReader::read_u16() {
    if (!require(2)) return 0;
    const u16 value = static_cast<u16>(data_[off_]) |
                      static_cast<u16>(static_cast<u16>(data_[off_ + 1]) << 8);
    off_ += 2;
    return value;
}

u32 ByteReader::read_u32() {
    if (!require(4)) return 0;
    const u32 value = get_le32(data_, off_);
    off_ += 4;
    return value;
}

u64 ByteReader::read_u64() {
    if (!require(8)) return 0;
    const u64 value = get_le64(data_, off_);
    off_ += 8;
    return value;
}

f32 ByteReader::read_f32() {
    const u32 bits = read_u32();
    if (!valid_) return 0;
    f32 value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

f64 ByteReader::read_f64() {
    const u64 bits = read_u64();
    if (!valid_) return 0;
    f64 value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::string ByteReader::read_string() {
    const u32 size = read_u32();
    if (!valid_) return {};
    if (!require(size)) return {};
    std::string result(reinterpret_cast<const char*>(data_.data() + off_), size);
    off_ += size;
    return result;
}

void ByteReader::read_bytes(void* destination, usize size) {
    if (size == 0) return;
    if (!destination || !require(size)) {
        valid_ = false;
        return;
    }
    std::memcpy(destination, data_.data() + off_, size);
    off_ += size;
}

void ByteReader::seek(usize offset) {
    off_ = offset;
    valid_ = offset <= data_.size();
}

void write_header(ByteWriter& writer, u32 payload_size) {
    writer.write_u8('N');
    writer.write_u8('E');
    writer.write_u8('O');
    writer.write_u8('N');
    writer.write_u32(1);
    writer.write_u32(payload_size);
}

bool read_header(ByteReader& reader, u32& payload_size) {
    if (reader.available() < 12) return false;
    const usize start = reader.offset();
    char magic[4] = {};
    reader.read_bytes(magic, 4);
    const u32 version = reader.read_u32();
    const u32 size = reader.read_u32();
    if (!reader.ok() || magic[0] != 'N' || magic[1] != 'E' || magic[2] != 'O' ||
        magic[3] != 'N' || version != 1) {
        reader.seek(start);
        return false;
    }
    payload_size = size;
    return true;
}

} // namespace binary
} // namespace neon
