// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

// One producer in HAL and one consumer in the agent. Both use interleaved
// Float32. Keep all indexing bounded even if the peer supplies a bad cursor.
enum { Capacity = 16384, Prime = 1024 };
typedef struct {
  _Atomic uint64_t head, tail, overruns, underruns, heartbeat;
  _Atomic unsigned running;
  float data[Capacity][4];
} Ring;

typedef struct {
  Ring *ring;
  int primed;
  double phase, correction;
} Reader;

static inline void push(Ring *r, const float (*in)[4], unsigned n) {
  uint64_t h = atomic_load(&r->head), available = h - atomic_load(&r->tail);
  if (n > Capacity || available > Capacity - n) {
    r->overruns++;
    return;
  }
  for (unsigned i = 0; i < n; i++)
    memcpy(r->data[(h + i) % Capacity], in[i], sizeof in[i]);
  atomic_store(&r->head, h + n);
}

static inline void pull(float (*out)[4], unsigned n, Reader *reader) {
  Ring *r = reader->ring;
  uint64_t t = atomic_load(&r->tail), h = atomic_load(&r->head), fill = h - t;
  memset(out, 0, n * sizeof *out);
  if (!r->running || fill > 4096) {
    r->tail = h;
    reader->primed = 0;
    reader->phase = reader->correction = 0;
    return;
  }
  if (!reader->primed && fill < Prime)
    return;
  // Smooth the bursty USB clock. Limit rate correction to +/- 0.3%.
  reader->correction += .005 * ((fill - 768.0) * .0000076 - reader->correction);
  double step =
      1 + __builtin_fmin(.003, __builtin_fmax(-.003, reader->correction));
  if (fill < n * step + 2) {
    if (reader->primed)
      r->underruns++;
    reader->primed = 0;
    reader->phase = 0;
    return;
  }
  reader->primed = 1;
  for (unsigned i = 0; i < n; i++) {
    for (unsigned ch = 0; ch < 4; ch++) {
      float a = r->data[t % Capacity][ch], b = r->data[(t + 1) % Capacity][ch];
      out[i][ch] = a + (b - a) * reader->phase;
    }
    reader->phase += step;
    unsigned advance = reader->phase;
    t += advance;
    reader->phase -= advance;
  }
  atomic_store(&r->tail, t);
}
