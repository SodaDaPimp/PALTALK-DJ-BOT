#include "png.h"

#include <cstdint>

#include "util.h"

namespace pal {

static uint32_t crc_table[256];
static bool crc_ready = false;

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t n) {
    if (!crc_ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
        crc_ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = crc_table[(crc ^ data[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

static void put32(std::string& s, uint32_t v) {
    s += (char)(v >> 24); s += (char)(v >> 16); s += (char)(v >> 8); s += (char)v;
}

static void chunk(std::string& out, const char* type, const std::string& data) {
    put32(out, (uint32_t)data.size());
    std::string body = std::string(type, 4) + data;
    out += body;
    put32(out, crc32_update(0, (const uint8_t*)body.data(), body.size()));
}

std::string png_bytes(const Image& img) {
    std::string out = "\x89PNG\r\n\x1a\n";
    std::string ihdr;
    put32(ihdr, (uint32_t)img.w); put32(ihdr, (uint32_t)img.h);
    ihdr += (char)8; ihdr += (char)2; ihdr += (char)0; ihdr += (char)0; ihdr += (char)0;   // 8-bit RGB
    chunk(out, "IHDR", ihdr);

    std::string raw;
    raw.reserve((size_t)img.h * ((size_t)img.w * 3 + 1));
    for (int y = 0; y < img.h; ++y) {
        raw += (char)0;                                          // filter: none
        raw.append((const char*)img.px(0, y), (size_t)img.w * 3);
    }
    std::string z = "\x78\x01";                                  // zlib header, no compression
    size_t pos = 0;
    do {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n >= raw.size();
        z += (char)(last ? 1 : 0);
        z += (char)(n & 255); z += (char)(n >> 8);
        z += (char)(~n & 255); z += (char)((~n >> 8) & 255);
        z.append(raw, pos, n);
        pos += n;
    } while (pos < raw.size());
    uint32_t a = 1, b = 0;
    for (unsigned char c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    put32(z, (b << 16) | a);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", "");
    return out;
}

bool save_png(const Image& img, const std::string& path) {
    if (img.w <= 0 || img.h <= 0) return false;
    return write_file(path, png_bytes(img));
}

}  // namespace pal
