// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/audio/usb_playback.c"
#include <assert.h>
#include <stdio.h>

// Only the audio format request is allowed. No USB library is linked.
static unsigned requests, replies;
static uint8_t response;

IOReturn s4usb_send_command(S4Usb *usb, uint8_t command, const void *payload,
                            size_t size) {
  const uint8_t expected[] = {0, 2, 160, 0, 1};
  assert(usb && command == 9 && size == sizeof expected);
  assert(!memcmp(payload, expected, size));
  requests++;
  return 0;
}

IOReturn s4usb_read_reply(S4Usb *usb, uint8_t *packet, uint32_t *size,
                          uint32_t timeout_ms) {
  assert(usb && *size >= 2 && timeout_ms);
  packet[0] = ++replies == 1 ? 0 : response;
  packet[1] = 1;
  *size = 2;
  return 0;
}

static void negotiation(void) {
  S4Usb usb = {0};
  assert(audio_prepare(&usb) == kIOReturnUnsupported && !requests);
  usb.identity.spec[7] = usb.identity.spec[8] = 4;
  usb.identity.spec[13] = 3;
  usb.pipe_in[2] = 1;
  usb.pipe_out[6] = 2;
  response = 9;
  assert(!audio_prepare(&usb) && requests == 1 && replies == 2);
  response = replies = 0;
  assert(audio_prepare(&usb) == kIOReturnTimeout && replies == 4);
}

static void packets(void) {
  Transfer output = {0}, source = {0};
  Ring ring = {.running = 1};
  Reader reader = {.ring = &ring};
  prepare_output(&output, NULL, &reader);
  for (unsigned i = 0; i < 44 * FrameBytes; i++)
    assert(output.bytes[i] == (i % 4 == 3 ? i / 4 % 4 : 0));

  for (unsigned n = 0; n <= 80; n++) {
    for (unsigned i = 0; i < Packets; i++)
      source.packets[i].frActCount = FrameBytes * (n / 8 + (i < n % 8));
    prepare_output(&output, &source, &reader);
    unsigned total = 0;
    for (unsigned i = 0; i < Packets; i++) {
      unsigned length = output.packets[i].frReqCount;
      assert(length <= MaxPacket && length % FrameBytes == 0);
      total += length;
    }
    assert(total == n * FrameBytes);
  }

  float frames[Prime][4] = {{2, -2, .5, NAN}};
  push(&ring, frames, Prime);
  prepare_output(&output, &source, &reader);
  const uint8_t expected[] = {0x7f, 0xff, 0xff, 0, 0x80, 0, 1, 1,
                              0x40, 0, 0, 2,       0, 0, 0, 3};
  assert(!memcmp(output.bytes, expected, sizeof expected));
}

static void malformed_input(unsigned length, uint8_t tag) {
  Stream stream = {.pending = 1};
  Transfer input = {.stream = &stream, .input = true, .index = 2};
  input.packets[0].frActCount = length;
  for (unsigned i = 3; i < MaxPacket; i += 4)
    input.bytes[i] = (i / 4) % 4;
  input.bytes[3] = tag;
  complete(&input, kIOReturnSuccess, NULL);
  assert(stream.error == kIOReturnBadMedia && !stream.pending);
}

int main(void) {
  negotiation();
  packets();
  malformed_input(15, 0);
  malformed_input(MaxPacket + FrameBytes, 0);
  malformed_input(FrameBytes, 1);
  malformed_input(FrameBytes, 0x80);
  puts("USB playback: format, packet sizes, 24-bit samples and tags passed");
}
