// SPDX-License-Identifier: GPL-2.0-or-later
#import "../src/launcher/handshake.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  @autoreleasepool {
    assert(!portEvent(NULL, true));
    assert(!portEvent(CFSTR("NIHWMainHandler"), false));
    assert(!portEvent(CFSTR("NIHWSBAFFA1Notification"), false));
    assert(!portEvent(CFSTR("NIHWSFFFFA1Notification"), true));
    assert(!portEvent(CFSTR("NIHWSBAFFNotification"), true));
    assert(!portEvent(CFSTR("NIHWSBAFFxyzNotification"), true));

    const char *mainPort = portEvent(CFSTR("NIHWMainHandler"), true);
    assert(mainPort && !strcmp(mainPort, "agent: main port ready"));
    NSString *audio = @"usb audio: HAL connected\n";
    assert(!agentReady(audio) && !agentReady(@(mainPort)));
    NSString *ready = [audio stringByAppendingString:@(mainPort)];
    assert(agentReady(ready) && !traktorConnected(ready));
    assert(!traktorConnected(nil));

    const char *first = portEvent(CFSTR("NIHWSBAFFA1Notification"), true);
    const char *second = portEvent(CFSTR("NIHWSBAFFb023Notification"), true);
    assert(first && second && !strcmp(first, second));
    assert(!strcmp(first, "agent: S4 notification port ready"));
    assert(traktorConnected([ready stringByAppendingFormat:@"\n%s", first]));
    puts("Launcher: audio readiness, anonymous port events and handshake passed");
  }
}
