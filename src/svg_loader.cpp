#include "svg_loader.h"

#include "raylib.h"

#undef BLACK
#undef RED
#undef GREEN
#undef YELLOW
#undef BLUE

#define NANOSVG_IMPLEMENTATION
#include "nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg/nanosvgrast.h"

#include <algorithm>
#include <vector>

Texture2D loadSvgTexture(const std::string &path, int size) {
    Texture2D texture{};
    if (size <= 0) return texture;
    NSVGimage *svg = nsvgParseFromFile(path.c_str(), "px", 96.0f);
    if (!svg || svg->width <= 0 || svg->height <= 0) {
        if (svg) nsvgDelete(svg);
        return texture;
    }
    NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
    if (!rasterizer) {
        nsvgDelete(svg);
        return texture;
    }
    const float scale = std::min(size / svg->width, size / svg->height);
    const float offsetX = (size - svg->width * scale) * 0.5f;
    const float offsetY = (size - svg->height * scale) * 0.5f;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(size) * size * 4, 0);
    nsvgRasterize(rasterizer, svg, offsetX, offsetY, scale, pixels.data(), size, size, size * 4);
    Image image{pixels.data(), size, size, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    texture = LoadTextureFromImage(image);
    nsvgDeleteRasterizer(rasterizer);
    nsvgDelete(svg);
    return texture;
}
