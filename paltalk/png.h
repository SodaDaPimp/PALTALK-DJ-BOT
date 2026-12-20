// png.h - writes a picture as a PNG file (uncompressed, so it needs no library).
#pragma once
#include <string>

#include "menupic.h"

namespace pal {
std::string png_bytes(const Image& img);
bool save_png(const Image& img, const std::string& path);
}  // namespace pal
