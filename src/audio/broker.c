// SPDX-License-Identifier: GPL-2.0-or-later
// launchd runs this broker as the installing user. It never opens USB.
#include "shared_memory.h"
#include <pwd.h>
#include <unistd.h>

// All handlers run on the main queue.
static unsigned peers;
static void check_idle(void) {
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC),
                 dispatch_get_main_queue(), ^{
                   if (!peers)
                     _exit(0);
                 });
}

int main(void) {
  struct passwd *audio = getpwnam("_coreaudiod");
  if (!audio || getuid() == 0)
    return 1;
  uid_t hal = audio->pw_uid, owner = getuid();
  size_t size =
      (sizeof(Ring) + getpagesize() - 1) & ~(size_t)(getpagesize() - 1);
  void *area =
      mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
  if (area == MAP_FAILED)
    return 1;
  xpc_object_t mem = xpc_shmem_create(area, size);
  if (!mem)
    return 1;
  xpc_connection_t listener = xpc_connection_create_mach_service(
      SERVICE, dispatch_get_main_queue(), XPC_CONNECTION_MACH_SERVICE_LISTENER);
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) != XPC_TYPE_CONNECTION)
      return;
    peers++;
    xpc_connection_set_target_queue(peer, dispatch_get_main_queue());
    xpc_connection_set_event_handler(peer, ^(xpc_object_t msg) {
      if (msg == XPC_ERROR_CONNECTION_INVALID) {
        if (!--peers)
          check_idle();
        return;
      }
      if (xpc_get_type(msg) != XPC_TYPE_DICTIONARY)
        return;
      xpc_object_t reply = xpc_dictionary_create_reply(msg);
      if (!reply)
        return;
      uid_t uid = xpc_connection_get_euid(peer);
      if (uid == owner || uid == hal)
        xpc_dictionary_set_value(reply, "audio", mem);
      xpc_connection_send_message(peer, reply);
      xpc_release(reply);
    });
    xpc_connection_resume(peer);
  });
  xpc_connection_resume(listener);
  check_idle();
  dispatch_main();
}
