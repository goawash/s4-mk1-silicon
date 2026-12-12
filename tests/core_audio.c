// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/audio/core_audio.c"
#include <assert.h>
#include <stdio.h>

int main(void) {
  Ring test = {0};
  ring = &test; // Use local storage so StartIO never opens a broker connection.
  Driver d = S4Factory(NULL, kAudioServerPlugInTypeUUID);
  assert(d && !(*d)->Initialize(d, &(AudioServerPlugInHostInterface){0}));
  UInt32 used;
  AudioObjectPropertyAddress addr = {kAudioDevicePropertyStreams,
                                     kAudioObjectPropertyScopeOutput, 0};
  ID stream;
  assert(!api.GetPropertyData(d, Device, 0, &addr, 0, NULL, sizeof stream,
                              &used, &stream));
  assert(stream == Output && used == sizeof stream);
  CFStringRef expected[] = {CFSTR("Master L"), CFSTR("Master R"),
                            CFSTR("Phones L"), CFSTR("Phones R")};
  for (unsigned i = 1; i <= 4; i++) {
    AudioObjectPropertyAddress channel = {kAudioObjectPropertyElementName,
                                          kAudioObjectPropertyScopeOutput, i};
    CFStringRef name = NULL;
    assert(api.HasProperty(d, Device, 0, &channel));
    assert(!api.GetPropertyData(d, Device, 0, &channel, 0, NULL, sizeof name,
                                &used, &name));
    assert(CFEqual(name, expected[i - 1]));
    CFRelease(name);
    channel.mScope = kAudioObjectPropertyScopeInput;
    assert(!api.HasProperty(d, Device, 0, &channel));
  }
  addr.mScope = kAudioObjectPropertyScopeInput;
  assert(!api.GetPropertyDataSize(d, Device, 0, &addr, 0, NULL, &used) &&
         !used);
  addr = (AudioObjectPropertyAddress){kAudioStreamPropertyVirtualFormat,
                                      kAudioObjectPropertyScopeGlobal, 0};
  AudioStreamBasicDescription fmt;
  assert(api.GetPropertyData(d, Output, 0, &addr, 0, NULL, 1, &used, &fmt) ==
         kAudioHardwareBadPropertySizeError);
  assert(!api.GetPropertyData(d, Output, 0, &addr, 0, NULL, sizeof fmt, &used,
                              &fmt));
  assert(fmt.mChannelsPerFrame == 4 && fmt.mSampleRate == 44100);
  assert(api.StartIO(d, Output, 1) == kAudioHardwareBadDeviceError);
  assert(!api.StartIO(d, Device, 1));
  assert(!api.StartIO(d, Device, 2));
  assert(!api.StopIO(d, Device, 2) && test.running && ring == &test);
  float frames[1024][4] = {0};
  for (unsigned i = 0; i < 1024; i++)
    frames[i][i % 4] = .125;
  assert(!api.DoIOOperation(d, Device, Output, 1,
                            kAudioServerPlugInIOOperationWriteMix, 1024,
                            &(AudioServerPlugInIOCycleInfo){0}, frames, NULL));
  Reader r = {.ring = ring};
  float out[44][4];
  pull(out, 44, &r);
  for (unsigned i = 0; i < 44; i++)
    assert(out[i][i % 4] > .124);
  assert(!api.StopIO(d, Device, 1) && !test.running && !ring);
  assert(api.StopIO(d, Device, 1) == kAudioHardwareIllegalOperationError);
  puts("Core Audio: routing, format and client lifecycle passed");
}
