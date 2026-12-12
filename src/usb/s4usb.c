// SPDX-License-Identifier: GPL-2.0-or-later

#include "s4usb.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S4_VENDOR_ID 0x17cc
#define S4_PRODUCT_ID 0xbaff
#define STREAMING_ALTERNATE_SETTING 1
#define WRITE_TIMEOUT_MS 200

enum {
  kEpCommand = 1,
  kEpControls = 4,
  kEpLeds = 8,
};

#include "s4usb_private.h"

static void *plugin_interface(io_service_t service, CFUUIDRef plugin_type,
                              CFUUIDRef interface_id) {
  IOCFPlugInInterface **plugin = NULL;
  SInt32 score = 0;
  if (IOCreatePlugInInterfaceForService(service, plugin_type,
                                        kIOCFPlugInInterfaceID, &plugin,
                                        &score) != kIOReturnSuccess ||
      !plugin)
    return NULL;
  void *interface = NULL;
  (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(interface_id),
                            (LPVOID *)&interface);
  (*plugin)->Release(plugin);
  return interface;
}

static io_service_t find_device(void) {
  CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
  int vendor = S4_VENDOR_ID, product = S4_PRODUCT_ID;
  CFNumberRef vendor_ref = CFNumberCreate(NULL, kCFNumberIntType, &vendor);
  CFNumberRef product_ref = CFNumberCreate(NULL, kCFNumberIntType, &product);
  CFDictionarySetValue(match, CFSTR("idVendor"), vendor_ref);
  CFDictionarySetValue(match, CFSTR("idProduct"), product_ref);
  CFRelease(vendor_ref);
  CFRelease(product_ref);
  return IOServiceGetMatchingService(kIOMainPortDefault, match);
}

IOReturn s4usb_reconnect(void) {
  io_service_t service = find_device();
  if (!service) return kIOReturnNotFound;
  IOUSBDeviceInterface187 **device = plugin_interface(
      service, kIOUSBDeviceUserClientTypeID, kIOUSBDeviceInterfaceID187);
  IOObjectRelease(service);
  if (!device) return kIOReturnNoResources;
  IOReturn rc = (*device)->USBDeviceOpen(device);
  if (!rc) {
    rc = (*device)->USBDeviceReEnumerate(device, 0);
    if (rc) (*device)->USBDeviceClose(device);
  }
  (*device)->Release(device);
  return rc;
}

static void copy_string_property(io_service_t service, CFStringRef key,
                                 char *out, size_t size) {
  out[0] = 0;
  CFTypeRef value = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
  if (!value) return;
  if (CFGetTypeID(value) == CFStringGetTypeID())
    CFStringGetCString(value, out, size, kCFStringEncodingUTF8);
  CFRelease(value);
}

static IOReturn open_interface(S4Usb *usb) {
  IOUSBFindInterfaceRequest request = {
      kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
      kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare};
  io_iterator_t iterator = 0;
  IOReturn code =
      (*usb->device)->CreateInterfaceIterator(usb->device, &request, &iterator);
  if (code != kIOReturnSuccess) return code;
  io_service_t service = IOIteratorNext(iterator);
  IOObjectRelease(iterator);
  if (!service) return kIOReturnNotFound;

  usb->interface =
      plugin_interface(service, kIOUSBInterfaceUserClientTypeID,
                       kIOUSBInterfaceInterfaceID190);
  IOObjectRelease(service);
  if (!usb->interface) return kIOReturnNoResources;

  code = (*usb->interface)->USBInterfaceOpen(usb->interface);
  if (code != kIOReturnSuccess) return code;
  code = (*usb->interface)
             ->SetAlternateInterface(usb->interface,
                                     STREAMING_ALTERNATE_SETTING);
  if (code != kIOReturnSuccess) return code;

  UInt8 count = 0;
  (*usb->interface)->GetNumEndpoints(usb->interface, &count);
  for (UInt8 ref = 1; ref <= count; ref++) {
    UInt8 direction, number, type, interval;
    UInt16 max_packet;
    if ((*usb->interface)
            ->GetPipeProperties(usb->interface, ref, &direction, &number,
                                &type, &max_packet, &interval))
      continue;
    if (direction == kUSBIn)
      usb->pipe_in[number & 15] = ref;
    else
      usb->pipe_out[number & 15] = ref;
  }
  return kIOReturnSuccess;
}

static IOReturn read_device_spec(S4Usb *usb) {
  IOReturn code = s4usb_send_command(usb, kS4CmdGetDeviceInfo, NULL, 0);
  if (code != kIOReturnSuccess) return code;
  uint8_t reply[kS4CommandPacketSize];
  uint32_t size = sizeof reply;
  code = s4usb_read_reply(usb, reply, &size, 1000);
  if (code != kIOReturnSuccess) return code;
  if (size < 1 + kS4DeviceSpecSize || reply[0] != kS4CmdGetDeviceInfo)
    return kIOReturnUnformattedMedia;
  memcpy(usb->identity.spec, reply + 1, kS4DeviceSpecSize);
  return kIOReturnSuccess;
}

S4Usb *s4usb_open(char *error, size_t error_size) {
  const char *step = "find S4 MK1 on USB";
  IOReturn code = kIOReturnNotFound;
  S4Usb *usb = calloc(1, sizeof *usb);

  io_service_t service = find_device();
  if (!service) goto failed;
  usb->identity.vendor_id = S4_VENDOR_ID;
  usb->identity.product_id = S4_PRODUCT_ID;
  copy_string_property(service, CFSTR("USB Serial Number"),
                       usb->identity.serial, sizeof usb->identity.serial);
  copy_string_property(service, CFSTR("USB Product Name"),
                       usb->identity.product, sizeof usb->identity.product);
  copy_string_property(service, CFSTR("USB Vendor Name"), usb->identity.vendor,
                       sizeof usb->identity.vendor);

  step = "create device plug-in";
  usb->device = plugin_interface(service, kIOUSBDeviceUserClientTypeID,
                                 kIOUSBDeviceInterfaceID);
  IOObjectRelease(service);
  code = kIOReturnNoResources;
  if (!usb->device) goto failed;

  step = "open device";
  code = (*usb->device)->USBDeviceOpen(usb->device);
  if (code != kIOReturnSuccess) goto failed;

  IOUSBConfigurationDescriptorPtr configuration;
  step = "read configuration descriptor";
  code = (*usb->device)
             ->GetConfigurationDescriptorPtr(usb->device, 0,
                                             &configuration);
  if (code != kIOReturnSuccess) goto failed;

  step = "set configuration";
  code = (*usb->device)
             ->SetConfiguration(usb->device,
                                configuration->bConfigurationValue);
  if (code != kIOReturnSuccess) goto failed;

  step = "open interface and select alternate setting";
  code = open_interface(usb);
  if (code != kIOReturnSuccess) goto failed;

  step = "read device info";
  code = read_device_spec(usb);
  if (code != kIOReturnSuccess) goto failed;
  return usb;

failed:
  snprintf(error, error_size, "%s failed (%#x)", step, code);
  s4usb_close(usb);
  return NULL;
}

void s4usb_close(S4Usb *usb) {
  if (!usb) return;
  if (usb->interface) {
    (*usb->interface)->USBInterfaceClose(usb->interface);
    (*usb->interface)->Release(usb->interface);
  }
  if (usb->device) {
    (*usb->device)->USBDeviceClose(usb->device);
    (*usb->device)->Release(usb->device);
  }
  free(usb);
}

const S4Identity *s4usb_identity(const S4Usb *usb) { return &usb->identity; }

static IOReturn read_pipe(S4Usb *usb, UInt8 pipe, uint8_t *data,
                          uint32_t *size, uint32_t timeout_ms) {
  UInt32 length = *size;
  IOReturn code =
      timeout_ms
          ? (*usb->interface)
                ->ReadPipeTO(usb->interface, pipe, data, &length, timeout_ms,
                             timeout_ms)
          : (*usb->interface)->ReadPipe(usb->interface, pipe, data, &length);
  *size = length;
  return code;
}

IOReturn s4usb_send_command(S4Usb *usb, uint8_t command, const void *payload,
                            size_t size) {
  uint8_t packet[kS4CommandPacketSize];
  if (size > sizeof packet - 1) return kIOReturnBadArgument;
  packet[0] = command;
  if (size) memcpy(packet + 1, payload, size);
  return (*usb->interface)
      ->WritePipeTO(usb->interface, usb->pipe_out[kEpCommand], packet,
                    (UInt32)size + 1, WRITE_TIMEOUT_MS, WRITE_TIMEOUT_MS);
}

IOReturn s4usb_read_reply(S4Usb *usb, uint8_t *packet, uint32_t *size,
                          uint32_t timeout_ms) {
  return read_pipe(usb, usb->pipe_in[kEpCommand], packet, size, timeout_ms);
}

IOReturn s4usb_read_controls(S4Usb *usb, uint8_t *blocks, uint32_t *size,
                             uint32_t timeout_ms) {
  return read_pipe(usb, usb->pipe_in[kEpControls], blocks, size, timeout_ms);
}

IOReturn s4usb_write_leds(S4Usb *usb, const void *pairs, uint32_t size) {
  UInt8 pipe = usb->pipe_out[kEpLeds];
  IOReturn code = kIOReturnError;
  // The device now and then lets an LED write time out. The original driver
  // resets the pipe in that case; here the write is also repeated once.
  for (int attempt = 0; attempt < 2; attempt++) {
    code = (*usb->interface)
               ->WritePipeTO(usb->interface, pipe, (void *)pairs, size,
                             WRITE_TIMEOUT_MS, WRITE_TIMEOUT_MS);
    if (code != kIOUSBTransactionTimeout && code != kIOUSBPipeStalled) break;
    (*usb->interface)->ClearPipeStallBothEnds(usb->interface, pipe);
  }
  return code;
}
