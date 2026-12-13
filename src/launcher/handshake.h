// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#import <Foundation/Foundation.h>
#include "../shim/port_events.h"

static inline BOOL agentReady(NSString *log) {
  return [log containsString:@"usb audio: HAL connected"] &&
         [log containsString:@AGENT_READY_EVENT];
}

static inline BOOL traktorConnected(NSString *log) {
  return [log containsString:@TRAKTOR_CONNECTED_EVENT];
}
