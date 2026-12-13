// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <string.h>

#define AGENT_READY_EVENT "agent: main port ready"
#define TRAKTOR_CONNECTED_EVENT "agent: S4 notification port ready"

// Device-specific port names stay in memory. Emit only fixed status messages.
static inline const char *portEvent(CFStringRef name, bool connected) {
  if (!connected || !name)
    return NULL;
  if (CFEqual(name, CFSTR("NIHWMainHandler")))
    return AGENT_READY_EVENT;

  char text[128];
  const char prefix[] = "NIHWSBAFF";
  if (!CFStringGetCString(name, text, sizeof text, kCFStringEncodingASCII) ||
      strncmp(text, prefix, sizeof prefix - 1))
    return NULL;
  const char *id = text + sizeof prefix - 1;
  size_t digits = strspn(id, "0123456789abcdefABCDEF");
  if (digits && !strcmp(id + digits, "Notification"))
    return TRAKTOR_CONNECTED_EVENT;
  return NULL;
}
