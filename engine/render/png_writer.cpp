// =============================================================================
// NEON Engine - PNG encoder implementation (zlib stream with stored deflate
// blocks, per-chunk CRC32, Adler32 over the raw image data)
// =============================================================================
#include "render/png_writer.h"

#include "core/platform/fs.h"

#include <cstdio>
#include <cstring>

namespace neon {
namespace render {

namespace {

// ---- CRC32 (PNG polynomial) ------------------------------------------------------

struct Crc32Table {
    u32 table[256];

    Crc32Table() {
        for (u32 n = 0; n < 256; ++n) {
            u32 c = n;
            for (u32 k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
    }
};

u32 crc32_update(const Crc32Table& crc, u32 state, const u8* data, usize length) {
    u32 c = state;
    for (usize i = 0; i < length; ++i)
        c = crc.table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c;
}

// ---- Adler32 (zlib checksum) ------------------------------------------------------

void adler32_update(u32& a, u32& b, const u8* data, usize length) {
    usize pos = 0;
    while (pos < length) {
        const usize chunk = std::min<usize>(length - pos, 5552);
        for (usize i = 0; i < chunk; ++i) {
            a += data[pos + i];
            b += a;
        }
        a %= 65521u;
        b %= 65521u;
        pos += chunk;
    }
}

// ---- Big-endian helpers ---------------------------------------------------------------

void push_u32_be(std::vector<u8>& out, u32 value) {
    out.push_back(static_cast<u8>(value >> 24));
    out.push_back(static_cast<u8>(value >> 16));
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value));
}

void write_u32_be(u8* dst, u32 value) {
    dst[0] = static_cast<u8>(value >> 24);
    dst[1] = static_cast<u8>(value >> 16);
    dst[2] = static_cast<u8>(value >> 8);
    dst[3] = static_cast<u8>(value);
}

// Append a PNG chunk: length + type + data + CRC32(type + data).
void push_chunk(std::vector<u8>& out, const char* type, const u8* data, usize size,
                const Crc32Table& crc) {
    push_u32_be(out, static_cast<u32>(size));
    const u8* type_bytes = reinterpret_cast<const u8*>(type);
    out.insert(out.end(), type_bytes, type_bytes + 4);
    if (size > 0) out.insert(out.end(), data, data + size);
    u32 c = 0xFFFFFFFFu;
    c = crc32_update(crc, c, type_bytes, 4);
    if (size > 0) c = crc32_update(crc, c, data, size);
    push_u32_be(out, c ^ 0xFFFFFFFFu);
}

} // namespace

std::vector<u8> encode_png(u32 width, u32 height, const std::vector<u8>& rgba_pixels,
                           std::string* error) {
    if (width == 0 || height == 0) {
        if (error) *error = "png encoding requires non-zero dimensions";
        return {};
    }
    if (rgba_pixels.size() != static_cast<usize>(width) * height * 4) {
        if (error) *error = "pixel buffer size does not match width x height x 4";
        return {};
    }

    const Crc32Table crc;
    const usize stride = static_cast<usize>(width) * 4;
    const usize raw_size = (stride + 1) * static_cast<usize>(height);
    const usize block_count = (raw_size + 65534) / 65535;
    const usize idat_size = 2 + raw_size + block_count * 5 + 4;

    std::vector<u8> png;
    png.reserve(8 + (12 + 13) + (12 + idat_size) + 12);
    static const u8 signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), signature, signature + 8);

    // IHDR: width, height, bit depth 8, color type 6 (RGBA), deflate, adaptive
    // filtering, no interlace.
    u8 ihdr[13];
    write_u32_be(ihdr, width);
    write_u32_be(ihdr + 4, height);
    ihdr[8] = 8;
    ihdr[9] = 6;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    push_chunk(png, "IHDR", ihdr, sizeof(ihdr), crc);

    // Stream IDAT (zlib header + stored deflate blocks over filter-0 scanlines +
    // Adler32) directly into `png` so peak RAM stays ~1x the image size.
    const usize idat_len_pos = png.size();
    push_u32_be(png, static_cast<u32>(idat_size));
    static const u8 idat_tag[4] = {'I', 'D', 'A', 'T'};
    png.insert(png.end(), idat_tag, idat_tag + 4);
    u32 idat_crc = crc32_update(crc, 0xFFFFFFFFu, idat_tag, 4);

    const u8 zlib_hdr[2] = {0x08, 0x1D}; // CMF: deflate 32K, FLG: fastest, valid
    png.insert(png.end(), zlib_hdr, zlib_hdr + 2);
    idat_crc = crc32_update(crc, idat_crc, zlib_hdr, 2);

    u32 adler_a = 1, adler_b = 0;
    const usize row_raw_len = stride + 1;
    usize cursor = 0;
    while (cursor < raw_size) {
        const usize block_length = std::min<usize>(raw_size - cursor, 65535);
        const bool final_block = cursor + block_length >= raw_size;
        const u16 length = static_cast<u16>(block_length);
        const u16 nlength = static_cast<u16>(~length);
        const u8 block_hdr[5] = {
            static_cast<u8>(final_block ? 1 : 0),
            static_cast<u8>(length & 0xFF),
            static_cast<u8>(length >> 8),
            static_cast<u8>(nlength & 0xFF),
            static_cast<u8>(nlength >> 8),
        };
        png.insert(png.end(), block_hdr, block_hdr + 5);
        idat_crc = crc32_update(crc, idat_crc, block_hdr, 5);

        usize remaining = block_length;
        usize stream_pos = cursor;
        while (remaining > 0) {
            const usize row = stream_pos / row_raw_len;
            const usize col = stream_pos % row_raw_len;
            if (col == 0) {
                const u8 filter = 0;
                png.push_back(filter);
                idat_crc = crc32_update(crc, idat_crc, &filter, 1);
                adler32_update(adler_a, adler_b, &filter, 1);
                ++stream_pos;
                --remaining;
            } else {
                const usize row_avail = row_raw_len - col;
                const usize take = std::min(remaining, row_avail);
                const u8* src = rgba_pixels.data() + row * stride + (col - 1);
                png.insert(png.end(), src, src + take);
                idat_crc = crc32_update(crc, idat_crc, src, take);
                adler32_update(adler_a, adler_b, src, take);
                stream_pos += take;
                remaining -= take;
            }
        }
        cursor += block_length;
    }

    u8 adler_bytes[4];
    write_u32_be(adler_bytes, (adler_b << 16) | adler_a);
    png.insert(png.end(), adler_bytes, adler_bytes + 4);
    idat_crc = crc32_update(crc, idat_crc, adler_bytes, 4);
    write_u32_be(png.data() + idat_len_pos, static_cast<u32>(idat_size));
    push_u32_be(png, idat_crc ^ 0xFFFFFFFFu);

    push_chunk(png, "IEND", nullptr, 0, crc);
    return png;
}

bool write_png_file(const std::string& path, u32 width, u32 height,
                    const std::vector<u8>& rgba_pixels, std::string* error) {
    const std::vector<u8> png = encode_png(width, height, rgba_pixels, error);
    if (png.empty()) {
        if (error && error->empty()) *error = "png encoding produced no bytes";
        return false;
    }
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        if (error) *error = "cannot open output file: " + path;
        return false;
    }
    const usize written = std::fwrite(png.data(), 1, png.size(), file);
    const bool ok = written == png.size();
    std::fclose(file);
    if (!ok && error) *error = "short write to " + path;
    return ok;
}

} // namespace render
} // namespace neon
