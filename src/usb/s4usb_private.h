// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "s4usb.h"
#include <IOKit/usb/IOUSBLib.h>

struct S4Usb {
  IOUSBDeviceInterface **device;
  IOUSBInterfaceInterface190 **interface;
  // Pipe references by endpoint number.
  UInt8 pipe_in[16];
  UInt8 pipe_out[16];
  S4Identity identity;
};
