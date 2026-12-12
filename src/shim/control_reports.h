// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "../usb/s4usb.h"
#include <string.h>

enum { kDigitalBlocks = 0x03, kAnalogBlocks = 0xfc };

typedef struct {
  uint8_t blocks[8 * kS4ControlBlockSize];
  unsigned seen;
} ControlState;

// USB transfers can contain only part of a stream. Retain the last value of
// each block so the agent still gets complete digital and analog packets.
static inline unsigned update_controls(ControlState *state, const uint8_t *data,
                                       size_t length) {
  unsigned updated = 0;
  while (length >= kS4ControlBlockSize) {
    unsigned id = data[0] << 8 | data[1];
    if (id >= sizeof state->blocks / kS4ControlBlockSize) break;
    memcpy(state->blocks + id * kS4ControlBlockSize, data,
           kS4ControlBlockSize);
    updated |= 1u << id;
    data += kS4ControlBlockSize;
    length -= kS4ControlBlockSize;
  }
  state->seen |= updated;
  unsigned ready = 0;
  if ((state->seen & kDigitalBlocks) == kDigitalBlocks)
    ready |= kDigitalBlocks;
  if ((state->seen & kAnalogBlocks) == kAnalogBlocks)
    ready |= kAnalogBlocks;
  return updated & ready;
}
