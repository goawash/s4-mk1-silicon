// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/audio/ring_buffer.h"
#include <assert.h>
#include <stdio.h>

static void boundaries(void) {
  Ring ring = {.running = 1, .head = Capacity - 1, .tail = Capacity - 1};
  Reader reader = {.ring = &ring};
  float in[Prime][4] = {{1}, {0, 1}}, out[44][4] = {{1}};
  push(&ring, in, Prime - 1);
  pull(out, 44, &reader);
  assert(!reader.primed && !out[0][0] && ring.tail == Capacity - 1);
  push(&ring, in, 1);
  pull(out, 44, &reader);
  assert(reader.primed && out[0][0] == 1 && out[1][1] > .99);

  ring.tail = ring.head - 1;
  pull(out, 44, &reader);
  assert(!reader.primed && ring.underruns == 1 && !out[0][0]);
  ring.head = ring.tail + Capacity;
  uint64_t full = ring.head;
  push(&ring, in, 1);
  assert(ring.head == full && ring.overruns == 1);
  pull(out, 44, &reader);
  assert(ring.tail == full && !reader.phase && !reader.correction);
}

static void drift(int ppm) {
  Ring ring = {.running = 1};
  Reader reader = {.ring = &ring};
  float in[256][4], out[50][4];
  for (unsigned i = 0; i < 256; i++)
    for (unsigned ch = 0; ch < 4; ch++)
      in[i][ch] = .125f * (ch + 1);

  double due = Prime;
  for (unsigned ms = 0; ms < 3600000; ms++) {
    due += 44.1 * (1 + ppm / 1e6);
    while (due >= 256) {
      push(&ring, in, 256);
      due -= 256;
    }
    // Bursty USB clock averaging 4410 frames per 100 ms.
    unsigned slot = ms % 100;
    unsigned n = slot < 95 ? 44 : slot == 95 ? 30 : 50;
    pull(out, n, &reader);
    assert(out[0][0] == .125 && out[n - 1][3] == .5);
  }
  assert(!ring.overruns && !ring.underruns);
  ring.running = 0;
  pull(out, 44, &reader);
  assert(!out[0][0] && ring.head == ring.tail);
}

int main(void) {
  boundaries();
  drift(-400);
  drift(0);
  drift(400);
  puts("Ring buffer: boundaries and 3 simulated hours of drift passed");
}
