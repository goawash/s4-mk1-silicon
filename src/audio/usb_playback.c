// SPDX-License-Identifier: GPL-2.0-or-later
#include "usb_playback.h"
#include "../usb/s4usb_private.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>

static _Atomic bool stopping;
void audio_request_stop(void) { atomic_store(&stopping, true); }

// One transfer per millisecond, eight high-speed USB microframes.
enum { Packets = 8, FrameBytes = 16, MaxPacket = 160, Lead = 12, Depth = 12, Slots = 32 };
typedef struct Stream Stream;
typedef struct {
  Stream *stream;
  IOUSBIsocFrame packets[Packets];
  uint8_t bytes[Packets * MaxPacket];
  uint64_t index;
  bool input, pending;
} Transfer;

struct Stream {
  S4Usb *usb;
  Transfer reads[Slots], writes[Slots];
  UInt64 start;
  unsigned pending;
  IOReturn error;
  Reader *reader;
};

IOReturn audio_prepare(S4Usb *u) {
  const uint8_t *spec = u->identity.spec;
  if (spec[7] != 4 || spec[8] != 4 || spec[13] != 3 || !u->pipe_in[2] ||
      !u->pipe_out[6])
    return kIOReturnUnsupported;
  // 44100 Hz, 24 bits, (floor(44100/8000)+5)*16 bytes, enable.
  const uint8_t params[] = {0, 2, 160, 0, 1};
  IOReturn rc = s4usb_send_command(u, 0x09, params, sizeof params);
  for (int i = 0; !rc && i < 4; i++) {
    uint8_t reply[64];
    uint32_t size = sizeof reply;
    rc = s4usb_read_reply(u, reply, &size, 250);
    if (!rc && size >= 2 && reply[0] == 9)
      return reply[1] == 1 ? 0 : kIOReturnUnsupported;
  }
  return rc ?: kIOReturnTimeout;
}

static void complete(void *, IOReturn, void *);

// Follow the capture clock. Prime the first writes with silence.
static void prepare_output(Transfer *t, const Transfer *source, Reader *reader) {
  float samples[Packets * MaxPacket / FrameBytes][4] = {0};
  unsigned frames = 44;
  if (source) {
    frames = 0;
    for (unsigned i = 0; i < Packets; i++)
      frames += source->packets[i].frActCount / FrameBytes;
    pull(samples, frames, reader);
  }

  // Spread bursty capture packets evenly over one millisecond.
  for (unsigned i = 0; i < Packets; i++) {
    unsigned count = (i + 1) * frames / Packets - i * frames / Packets;
    t->packets[i] = (IOUSBIsocFrame){.frReqCount = count * FrameBytes};
  }

  // Mode 3 stores each signed 24-bit sample big-endian with a channel tag.
  uint8_t *p = t->bytes;
  for (unsigned f = 0; f < frames; f++) {
    for (unsigned ch = 0; ch < 4; ch++) {
      float x = samples[f][ch];
      uint32_t v =
          isfinite(x) ? (int32_t)lrintf(fmaxf(-1, fminf(1, x)) * 8388607) : 0;
      *p++ = v >> 16;
      *p++ = v >> 8;
      *p++ = v;
      *p++ = ch;
    }
  }
}

static void queue(Stream *s, bool input, uint64_t index, Transfer *source) {
  if (stopping || s->error)
    return;
  Transfer *t = &(input ? s->reads : s->writes)[index % Slots];
  if (t->pending) {
    s->error = kIOReturnBusy;
    return;
  }
  t->stream = s;
  t->index = index;
  t->input = input;
  if (input) {
    for (unsigned i = 0; i < Packets; i++)
      t->packets[i] = (IOUSBIsocFrame){.frReqCount = MaxPacket};
  } else {
    prepare_output(t, source, s->reader);
  }
  S4Usb *u = s->usb;
  IOUSBInterfaceInterface190 **it = u->interface;
  IOReturn rc =
      (input ? (*it)->ReadIsochPipeAsync : (*it)->WriteIsochPipeAsync)(
          it, input ? u->pipe_in[2] : u->pipe_out[6], t->bytes,
          s->start + index, Packets, t->packets, complete, t);
  if (rc) {
    s->error = rc;
    return;
  }
  t->pending = true;
  s->pending++;
}

static void complete(void *ref, IOReturn rc, void *unused) {
  (void)unused;
  Transfer *t = ref;
  Stream *s = t->stream;
  t->pending = false;
  s->pending--;
  if (s->error)
    return;
  if (t->input && rc == kIOReturnUnderrun)
    rc = 0;
  if (rc) {
    s->error = rc;
    return;
  }
  for (unsigned i = 0; i < Packets; i++) {
    IOUSBIsocFrame p = t->packets[i];
    if (p.frStatus && !(t->input && p.frStatus == kIOReturnUnderrun)) {
      s->error = p.frStatus;
      return;
    }
    if (!t->input) {
      if (p.frActCount != p.frReqCount) {
        s->error = kIOReturnUnderrun;
        return;
      }
      continue;
    }
    if (p.frActCount % FrameBytes || p.frActCount > MaxPacket) {
      s->error = kIOReturnBadMedia;
      return;
    }
    if (t->index < 2)
      continue;
    for (unsigned j = 3; j < p.frActCount; j += 4) {
      unsigned tag = t->bytes[i * MaxPacket + j];
      if (tag != (j / 4) % 4) {
        s->error = kIOReturnBadMedia;
        return;
      }
    }
  }
  if (!t->input)
    return;
  queue(s, false, t->index + Lead, t);
  queue(s, true, t->index + Depth, NULL);
}

IOReturn audio_run(S4Usb *u, Reader *reader) {
  Stream *s = calloc(1, sizeof *s);
  if (!s)
    return kIOReturnNoMemory;
  s->usb = u;
  s->reader = reader;
  IOUSBInterfaceInterface190 **it = u->interface;
  CFRunLoopSourceRef source = NULL;
  IOReturn rc = (*it)->CreateInterfaceAsyncEventSource(it, &source);
  if (rc) {
    free(s);
    return rc;
  }
  CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
  AbsoluteTime at;
  s->error = (*it)->GetBusFrameNumber(it, &s->start, &at);
  s->start += 20;
  for (unsigned i = 0; i < Lead; i++)
    queue(s, false, i, NULL);
  for (unsigned i = 0; i < Depth; i++)
    queue(s, true, i, NULL);
  while (s->pending && !s->error)
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, .05, true);
  if (s->pending) {
    (*it)->AbortPipe(it, u->pipe_in[2]);
    (*it)->AbortPipe(it, u->pipe_out[6]);
    double end = CFAbsoluteTimeGetCurrent() + .5;
    while (s->pending && CFAbsoluteTimeGetCurrent() < end)
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, .02, true);
  }
  CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
  CFRelease(source);
  rc = s->error;
  // A cancelled transfer can still reference its storage until process exit.
  if (!s->pending)
    free(s);
  return rc;
}
