#pragma once
// Pictures that Cairo does not read (it reads PNG only): JPEG, GIF (its first frame) and BMP, for ImageMobject.
#include <cstdint>
#include <string>
#include <vector>

namespace mc {

struct RasterImage {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;  // straight alpha, rows from the top
};

// Decodes the bytes of a file, pixel for pixel as Pillow does (JPEG: the arithmetic of libjpeg). Throws std::runtime_error with the reason.
RasterImage decode_image(const std::string& bytes);

}  // namespace mc
