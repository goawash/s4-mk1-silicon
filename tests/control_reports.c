// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/shim/control_reports.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  ControlState state = {0};
  uint8_t blocks[8][kS4ControlBlockSize] = {0};
  for (unsigned i = 0; i < 8; i++) {
    blocks[i][1] = i;
    blocks[i][2] = 100 + i;
  }

  // Partial and out-of-order reports must not publish incomplete controls.
  assert(!update_controls(&state, blocks[1], sizeof blocks[1]));
  assert(!update_controls(&state, blocks[0], sizeof blocks[0] - 1));
  assert(!update_controls(&state, blocks[3], 5 * sizeof blocks[3]));
  assert(update_controls(&state, blocks[0], sizeof blocks[0]) == 1);
  assert(update_controls(&state, blocks[2], sizeof blocks[2]) == 4);
  assert(!memcmp(state.blocks, blocks, sizeof blocks));

  blocks[5][2] = 42;
  assert(update_controls(&state, blocks[5], sizeof blocks[5]) == (1u << 5));
  assert(!memcmp(state.blocks, blocks, sizeof blocks));
  uint8_t invalid[kS4ControlBlockSize] = {0, 8};
  assert(!update_controls(&state, invalid, sizeof invalid));
  assert(!memcmp(state.blocks, blocks, sizeof blocks));
  assert(update_controls(&state, blocks[0], sizeof blocks) == 0xff);
  puts("Controls: split reports, cached state and invalid blocks passed");
}
