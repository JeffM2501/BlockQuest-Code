#pragma once
// CPU rendering of a UI DrawList (Stage 6B): every UI quad is axis-aligned, so drawing is a blit
// with straight alpha. Used for offline screenshots (`--ui-screenshot`), the icon contact sheet and
// tests, so screens can be checked without a GPU or a window.
#include "bq/ui/Ui.h"

#include <filesystem>
#include <vector>

namespace bq::ui
{

struct SoftImage
{
    i32 width = 0, height = 0;
    std::vector<u8> rgba; // straight alpha
};

// `background` fills the image first (RGBA).
SoftImage rasterize(const DrawList& list, const Atlas& atlas, i32 width, i32 height, Color background = 0x203040FF);
bool writePng(const SoftImage& img, const std::filesystem::path& path);

} // namespace bq::ui
