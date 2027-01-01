// Zahlen der offiziellen Schnittstelle von iRacing (irsdk) für Boxenstopp und Chat.
#pragma once

#include <cstdint>

namespace vra {

// irsdk_BroadcastMsg
constexpr int kChatCommand = 8, kPitCommand = 9;
// irsdk_PitCommandMode
enum Pit : int { kPitClear = 0, kPitWindshield, kPitFuel, kPitLeftFront, kPitRightFront, kPitLeftRear, kPitRightRear,
                 kPitClearTires, kPitFastRepair, kPitClearWindshield, kPitClearFastRepair, kPitClearFuel };
// irsdk_PitSvFlags. Die Bits der Reifen stehen in derselben Reihenfolge wie ihre Befehle.
enum PitFlag : int32_t { kLeftTires = 0x01 | 0x04, kRightTires = 0x02 | 0x08, kFrontTires = 0x01 | 0x02, kRearTires = 0x04 | 0x08, kAllTires = 0x0F,
                         kFuelFill = 0x10, kWindshieldFlag = 0x20, kFastRepairFlag = 0x40 };
constexpr int kMostFuel = 500;  // Liter

}  // namespace vra
