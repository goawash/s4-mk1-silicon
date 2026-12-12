// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "../usb/s4usb.h"
#include "ring_buffer.h"

IOReturn audio_prepare(S4Usb *usb);
IOReturn audio_run(S4Usb *usb, Reader *reader);
void audio_request_stop(void);
