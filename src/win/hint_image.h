// Tafel mit einer kurzen Anleitung, die in der Brille vor dem Fahrer schwebt.
#pragma once

#include <string_view>

#include "core/calibration.h"
#include "win/layer_info.h"
#include "win/pad_image.h"

namespace vra {

constexpr float kHintWidth = 0.56f, kHintHeight = 0.16f;  // Meter
PadImage drawHint(Hint hint, int progress);

// Schmales Schild für die Sprachsteuerung.
constexpr float kNoticeWidth = 0.42f, kNoticeHeight = 0.066f;
PadImage drawNotice(VoiceNotice kind, std::string_view text);

}  // namespace vra
