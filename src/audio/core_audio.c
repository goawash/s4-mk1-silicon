// SPDX-License-Identifier: GPL-2.0-or-later
#include "shared_memory.h"
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CFPlugInCOM.h>
#include <mach/mach_time.h>
#include <math.h>

typedef AudioServerPlugInDriverRef Driver;
typedef AudioObjectID ID;
typedef const AudioObjectPropertyAddress *Address;
typedef const AudioServerPlugInClientInfo *Client;
typedef const AudioServerPlugInIOCycleInfo *Cycle;
enum {
  Plugin = kAudioObjectPlugInObject,
  Device = 2,
  Output = 3,
  Period = 256
};
#define UID CFSTR("org.s4mk1.audio.output")
static Ring *ring;
static _Atomic unsigned refs = 1, clients;
static _Atomic UInt64 anchor;
static double ticks;
static AudioServerPlugInDriverInterface api;
static AudioServerPlugInDriverInterface *instance = &api;

static HRESULT query(void *d, REFIID uuid, LPVOID *out) {
  if (!out)
    return E_POINTER;
  *out = NULL;
  CFUUIDRef id = CFUUIDCreateFromUUIDBytes(NULL, uuid);
  if (CFEqual(id, IUnknownUUID) ||
      CFEqual(id, kAudioServerPlugInDriverInterfaceUUID)) {
    *out = &instance;
    refs++;
  }
  CFRelease(id);
  return *out ? S_OK : E_NOINTERFACE;
}
static ULONG retain(void *d) { return ++refs; }
static ULONG release(void *d) { return --refs; }
void *S4Factory(CFAllocatorRef a, CFUUIDRef type) {
  return CFEqual(type, kAudioServerPlugInTypeUUID) ? &instance : NULL;
}
static OSStatus init(Driver d, AudioServerPlugInHostRef host) {
  mach_timebase_info_data_t tb;
  mach_timebase_info(&tb);
  ticks = 1e9 * tb.denom / tb.numer / 44100.0;
  anchor = mach_absolute_time();
  return 0;
}
static OSStatus create(Driver d, CFDictionaryRef dict, Client c, ID *out) {
  return kAudioHardwareUnsupportedOperationError;
}
static OSStatus destroy(Driver d, ID id) {
  return kAudioHardwareUnsupportedOperationError;
}
static OSStatus client(Driver d, ID id, Client c) {
  return id == Device ? 0 : kAudioHardwareBadDeviceError;
}
static OSStatus change(Driver d, ID id, UInt64 action, void *info) {
  return kAudioHardwareUnsupportedOperationError;
}

// Use one property table for discovery, size queries and reads.
static OSStatus property(ID id, Address a, UInt32 qs, const void *q, UInt32 cap,
                         UInt32 *used, void *out) {
  if (!a || !used || id < Plugin || id > Output)
    return kAudioHardwareBadObjectError;
  *used = 0;
  int input = a->mScope == kAudioObjectPropertyScopeInput;

#define VALUE(T, ...)                                                          \
  do {                                                                         \
    T v = __VA_ARGS__;                                                         \
    *used = sizeof v;                                                          \
    if (out) {                                                                 \
      if (cap < sizeof v)                                                      \
        return kAudioHardwareBadPropertySizeError;                             \
      memcpy(out, &v, sizeof v);                                               \
    }                                                                          \
    return 0;                                                                  \
  } while (0)
#define NUM(x) VALUE(UInt32, x)
#define STR(x) VALUE(CFStringRef, x)
  UInt32 sel = a->mSelector;
  if (a->mElement != kAudioObjectPropertyElementMain) {
    if (id != Device || input || a->mElement > 4)
      return kAudioHardwareUnknownPropertyError;
    bool phones = a->mElement > 2, left = a->mElement & 1;
    switch (sel) {
    case kAudioObjectPropertyElementName:
      if (phones)
        STR(left ? CFSTR("Phones L") : CFSTR("Phones R"));
      STR(left ? CFSTR("Master L") : CFSTR("Master R"));
    case kAudioObjectPropertyElementCategoryName:
      STR(phones ? CFSTR("Phones") : CFSTR("Master"));
    case kAudioObjectPropertyElementNumberName:
      STR(left ? CFSTR("L") : CFSTR("R"));
    default:
      return kAudioHardwareUnknownPropertyError;
    }
  }
  switch (sel) {
  case kAudioObjectPropertyBaseClass:
    NUM(kAudioObjectClassID);
  case kAudioObjectPropertyClass:
    NUM(id == Plugin   ? kAudioPlugInClassID
        : id == Device ? kAudioDeviceClassID
                       : kAudioStreamClassID);
  case kAudioObjectPropertyOwner:
    NUM(id - 1);
  case kAudioObjectPropertyManufacturer:
    STR(CFSTR("S4 MK1 Project"));
  case kAudioObjectPropertyName:
    STR(id == Output ? CFSTR("Master / Monitor")
                     : CFSTR("Traktor Kontrol S4 MK1"));
  case kAudioObjectPropertyOwnedObjects:
    if (id == Output || (id == Device && input))
      return 0;
    NUM(id + 1);
  }
  if (id == Plugin)
    switch (sel) {
    case kAudioPlugInPropertyDeviceList:
      NUM(Device);
    case kAudioPlugInPropertyTranslateUIDToDevice:
      if (out && (qs != sizeof(CFStringRef) || !q))
        return kAudioHardwareBadPropertySizeError;
      NUM(out && *(CFStringRef *)q && CFEqual(*(CFStringRef *)q, UID)
              ? Device
              : kAudioObjectUnknown);
    case kAudioPlugInPropertyResourceBundle:
      STR(CFSTR(""));
    case kAudioPlugInPropertyBoxList:
    case kAudioPlugInPropertyClockDeviceList:
      return 0;
    }
  if (id == Device)
    switch (sel) {
    case kAudioDevicePropertyDeviceUID:
      STR(UID);
    case kAudioDevicePropertyModelUID:
      STR(CFSTR("org.s4mk1.audio"));
    case kAudioDevicePropertyTransportType:
      NUM(kAudioDeviceTransportTypeUSB);
    case kAudioDevicePropertyRelatedDevices:
      NUM(Device);
    case kAudioDevicePropertyClockDomain:
      NUM(0);
    case kAudioDevicePropertyDeviceIsAlive:
      NUM(1);
    case kAudioDevicePropertyDeviceIsRunning:
      NUM(clients != 0);
    case kAudioDevicePropertyDeviceCanBeDefaultDevice:
    case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
      NUM(0);
    case kAudioDevicePropertyLatency:
      NUM(input ? 0 : 1297);
    case kAudioDevicePropertySafetyOffset:
      NUM(0);
    case kAudioDevicePropertyStreams:
      if (input)
        return 0;
      NUM(Output);
    case kAudioObjectPropertyControlList:
      return 0;
    case kAudioDevicePropertyNominalSampleRate:
      VALUE(Float64, 44100);
    case kAudioDevicePropertyAvailableNominalSampleRates:
      VALUE(AudioValueRange, {44100, 44100});
    case kAudioDevicePropertyIsHidden:
      NUM(0);
    case kAudioDevicePropertyZeroTimeStampPeriod:
      NUM(Period);
    case kAudioDevicePropertyPreferredChannelsForStereo: {
      if (input)
        break;
      UInt32 pair[] = {1, 2};
      *used = sizeof pair;
      if (out) {
        if (cap < sizeof pair)
          return kAudioHardwareBadPropertySizeError;
        memcpy(out, pair, sizeof pair);
      }
      return 0;
    }
    }
  if (id == Output) {
    AudioStreamBasicDescription fmt = {44100,
                                       kAudioFormatLinearPCM,
                                       kAudioFormatFlagsNativeFloatPacked,
                                       16,
                                       1,
                                       16,
                                       4,
                                       32,
                                       0};
    switch (sel) {
    case kAudioStreamPropertyIsActive:
      NUM(1);
    case kAudioStreamPropertyDirection:
      NUM(0);
    case kAudioStreamPropertyTerminalType:
      NUM(kAudioStreamTerminalTypeLine);
    case kAudioStreamPropertyStartingChannel:
      NUM(1);
    case kAudioStreamPropertyLatency:
      NUM(0);
    case kAudioStreamPropertyVirtualFormat:
    case kAudioStreamPropertyPhysicalFormat:
      VALUE(AudioStreamBasicDescription, fmt);
    case kAudioStreamPropertyAvailableVirtualFormats:
    case kAudioStreamPropertyAvailablePhysicalFormats:
      VALUE(AudioStreamRangedDescription, {fmt, {44100, 44100}});
    }
  }
  return kAudioHardwareUnknownPropertyError;
}

static Boolean has(Driver d, ID id, pid_t pid, Address a) {
  UInt32 size;
  return !property(id, a, 0, NULL, 0, &size, NULL);
}
static OSStatus writable(Driver d, ID id, pid_t pid, Address a, Boolean *out) {
  *out = false;
  return has(d, id, pid, a) ? 0 : kAudioHardwareUnknownPropertyError;
}
static OSStatus size(Driver d, ID id, pid_t pid, Address a, UInt32 qs,
                     const void *q, UInt32 *n) {
  return property(id, a, qs, q, 0, n, NULL);
}
static OSStatus get(Driver d, ID id, pid_t pid, Address a, UInt32 qs,
                    const void *q, UInt32 cap, UInt32 *n, void *out) {
  return property(id, a, qs, q, cap, n, out);
}
static OSStatus set(Driver d, ID id, pid_t pid, Address a, UInt32 qs,
                    const void *q, UInt32 cap, const void *data) {
  return kAudioHardwareUnsupportedOperationError;
}
static OSStatus start(Driver d, ID id, UInt32 c) {
  if (id != Device)
    return kAudioHardwareBadDeviceError;
  if (!ring)
    ring = connect_ring();
  if (!ring)
    return kAudioHardwareUnspecifiedError;
  if (!clients++) {
    anchor = mach_absolute_time();
    ring->running = 1;
  }
  return 0;
}
static OSStatus stop(Driver d, ID id, UInt32 c) {
  if (id != Device || !clients)
    return kAudioHardwareIllegalOperationError;
  if (!--clients) {
    ring->running = 0;
    disconnect_ring(ring);
    ring = NULL;
  }
  return 0;
}
static OSStatus stamp(Driver d, ID id, UInt32 c, Float64 *sample, UInt64 *host,
                      UInt64 *seed) {
  UInt64 base = anchor;
  *sample = floor((mach_absolute_time() - base) / (ticks * Period)) * Period;
  *host = base + (UInt64)(*sample * ticks);
  *seed = base;
  return 0;
}
static OSStatus will(Driver d, ID id, UInt32 c, UInt32 op, Boolean *yes,
                     Boolean *inplace) {
  *yes = op == kAudioServerPlugInIOOperationWriteMix;
  *inplace = true;
  return 0;
}
static OSStatus boundary(Driver d, ID id, UInt32 c, UInt32 op, UInt32 n,
                         Cycle cycle) {
  return 0;
}
static OSStatus io(Driver d, ID id, ID stream, UInt32 c, UInt32 op, UInt32 n,
                   Cycle cycle, void *buf, void *secondary) {
  if (id != Device || stream != Output || !buf || !ring)
    return kAudioHardwareIllegalOperationError;
  if (op == kAudioServerPlugInIOOperationWriteMix && ring->running)
    push(ring, buf, n);
  return 0;
}
static AudioServerPlugInDriverInterface api = {
    NULL,   query,  retain, release, init,     create, destroy, client,
    client, change, change, has,     writable, size,   get,     set,
    start,  stop,   stamp,  will,    boundary, io,     boundary};
