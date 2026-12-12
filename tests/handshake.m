// SPDX-License-Identifier: GPL-2.0-or-later
#import "../src/launcher/handshake.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  @autoreleasepool {
    NSString *audio = @"usb audio: HAL connected\n";
    NSString *port = @"CFMessagePortCreateLocal(NIHWMainHandler) -> 0x0001\n";
    assert(!agentReady(audio));
    assert(!agentReady(port));
    assert(!agentReady([audio stringByAppendingString:@"NIHWMainHandler) -> 0x000"]));
    NSString *ready = [audio stringByAppendingString:port];
    assert(agentReady(ready) && !traktorConnected(ready));
    assert(!traktorConnected(nil));
    assert(!traktorConnected(@"NIHWSBAFFA1Notification) -> 0x0"));
    assert(!traktorConnected(@"NIHWSFFFFA1Notification) -> 0x1"));
    assert(traktorConnected([ready stringByAppendingString:
        @"CFMessagePortCreateRemote(NIHWSBAFFA1Notification) -> 0x00a0"]));
    puts("Launcher: audio readiness, null ports and Traktor handshake passed");
  }
}
