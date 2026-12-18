#pragma once

#include "scroll/Session.h"

namespace snap::scroll {

bool similar(const Pixel* a, const Pixel* b, int width, int height, const Alignment& bounds);
Match align(const Pixel* a, const Pixel* b, int width, int height, const Alignment& bounds);

} // namespace snap::scroll
