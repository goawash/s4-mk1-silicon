// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#import <Foundation/Foundation.h>

// A port creation attempt can return a null pointer. Only a nonzero
// address confirms that the agent obtained the port.
static inline BOOL hasPort(NSString *log, NSString *pattern) {
  return log.length &&
         [log rangeOfString:pattern options:NSRegularExpressionSearch].location !=
             NSNotFound;
}

static inline BOOL agentReady(NSString *log) {
  return [log containsString:@"usb audio: HAL connected"] &&
         hasPort(log, @"NIHWMainHandler[)] -> 0x0*[1-9a-fA-F]");
}

static inline BOOL traktorConnected(NSString *log) {
  return hasPort(log, @"NIHWSBAFF[0-9A-Fa-f]+Notification[)] -> 0x0*[1-9a-fA-F]");
}
