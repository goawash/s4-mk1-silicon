// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "ring_buffer.h"
#include <dispatch/dispatch.h>
#include <sys/mman.h>
#include <xpc/xpc.h>
#define SERVICE "org.s4mk1.playback"

// Keep the XPC connection for the lifetime of the mapping. The broker
// exits when the last user disconnects. Never call from an audio callback.
static xpc_connection_t lease;
static inline void disconnect_ring(Ring *r) {
  if (!lease)
    return;
  munmap(r, sizeof *r);
  xpc_connection_cancel(lease);
  xpc_release(lease);
  lease = NULL;
}
static inline Ring *connect_ring(void) {
  xpc_connection_t c = xpc_connection_create_mach_service(
      SERVICE, NULL, XPC_CONNECTION_MACH_SERVICE_PRIVILEGED);
  xpc_connection_set_event_handler(c, ^(xpc_object_t event) {
    (void)event;
  });
  xpc_connection_resume(c);
  xpc_object_t req = xpc_dictionary_create(NULL, NULL, 0);
  xpc_object_t response = xpc_connection_send_message_with_reply_sync(c, req);
  Ring *ring = NULL;
  if (xpc_get_type(response) == XPC_TYPE_DICTIONARY) {
    xpc_object_t mem = xpc_dictionary_get_value(response, "audio");
    void *ptr = NULL;
    if (mem && xpc_get_type(mem) == XPC_TYPE_SHMEM &&
        xpc_shmem_map(mem, &ptr) >= sizeof(Ring))
      ring = ptr;
  }
  xpc_release(response);
  xpc_release(req);
  if (ring)
    lease = c;
  else
    xpc_release(c);
  return ring;
}
