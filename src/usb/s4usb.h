// SPDX-License-Identifier: GPL-2.0-or-later

// USB access to a Traktor Kontrol S4 MK1 from user space through IOUSBLib.

#pragma once

#include <IOKit/IOReturn.h>
#include <stddef.h>
#include <stdint.h>

enum {
  kS4CmdGetDeviceInfo = 0x01,
  kS4CmdWriteIO = 0x05,
  kS4CmdAutoMessage = 0x0b,
  kS4CmdSetDirectMonitoring = 0x0e,
  kS4CmdSetThresholds = 0x0f,
  kS4CmdReadUserData = 0x14,
};

enum {
  kS4DeviceSpecSize = 14,
  kS4UserDataSize = 33,
  kS4CommandPacketSize = 64,
  kS4ControlBlockSize = 16,
  kS4ControlTransferSize = 512,
};

typedef struct S4Usb S4Usb;

typedef struct {
  uint16_t vendor_id;
  uint16_t product_id;
  char serial[33];
  char product[33];
  char vendor[33];
  // The hardware's reply to GET_DEVICE_INFO, without the command byte.
  uint8_t spec[kS4DeviceSpecSize];
} S4Identity;

// Opens the first S4 MK1 found, selects the streaming alternate setting and
// reads the device info. Returns NULL and fills `error` on failure.
S4Usb *s4usb_open(char *error, size_t error_size);
void s4usb_close(S4Usb *usb);

const S4Identity *s4usb_identity(const S4Usb *usb);

// Command channel (endpoint 1). A packet is [command][payload].
IOReturn s4usb_send_command(S4Usb *usb, uint8_t command, const void *payload,
                            size_t size);
// timeout_ms 0 blocks until a packet arrives.
IOReturn s4usb_read_reply(S4Usb *usb, uint8_t *packet, uint32_t *size,
                          uint32_t timeout_ms);

// Controller reports (endpoint 4): a sequence of 16-byte blocks.
IOReturn s4usb_read_controls(S4Usb *usb, uint8_t *blocks, uint32_t *size,
                             uint32_t timeout_ms);

// LEDs (endpoint 8): [index][brightness 0-31] pairs.
IOReturn s4usb_write_leds(S4Usb *usb, const void *pairs, uint32_t size);

// Re-enumerate the first MK1 after the previous session has ended.
IOReturn s4usb_reconnect(void);
