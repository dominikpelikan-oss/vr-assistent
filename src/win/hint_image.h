// Tafel mit einer kurzen Anleitung, die in der Brille vor dem Fahrer schwebt.
#pragma once

#include "core/calibration.h"
#include "win/pad_image.h"

namespace vra {

constexpr float kHintWidth = 0.56f, kHintHeight = 0.16f;  // Meter
PadImage drawHint(Hint hint, int progress);

}  // namespace vra
