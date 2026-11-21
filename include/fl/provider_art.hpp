#pragma once
#include "fl/provider_presentation.hpp"

namespace fl::provider
{
// The surface is top-down premultiplied BGRA, with at least width * height pixels.
void DrawStatusPortrait(uint32_t *pixels, int width, int height, RECT mark, StatusIcon icon);
void DrawStatusFrame(uint32_t *pixels, int width, int height, RECT mark, StatusIcon icon, const StatusFrame &frame);
} // namespace fl::provider
