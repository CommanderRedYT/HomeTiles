#pragma once

#include "src/devices/hardware_io_profile.h"

namespace DeviceWaveshareS3TouchLCD7 {

// The panel, GT911 touch controller, CH422G expander and USB-C UART pins are
// reserved. No onboard GPIO is exposed as configurable hardware I/O.
inline constexpr Device::HardwareIoProfile kHardwareIoProfile =
    Device::kNoHardwareIoProfile;

}  // namespace DeviceWaveshareS3TouchLCD7
