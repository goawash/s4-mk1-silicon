// SPDX-License-Identifier: GPL-2.0-or-later

// A library injected into a re-signed copy of NIHardwareAgent.
// It stands in for the kernel driver of the Traktor Kontrol S4 MK1 by
// answering the agent's IOKit calls from inside the agent process.

#include "../usb/s4usb.h"
#include "../audio/usb_playback.h"
#include "../audio/shared_memory.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define INTERPOSE(replacement, original)                                      \
  __attribute__((used)) static const struct {                                 \
    const void *replacement_fn;                                               \
    const void *original_fn;                                                  \
  } interpose_##original __attribute__((section("__DATA,__interpose"))) = {   \
      (const void *)&replacement, (const void *)&original}

// ---------------------------------------------------------------- logging

static void logf_(const char *format, ...) {
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  static FILE *file;
  va_list args;
  va_start(args, format);
  pthread_mutex_lock(&lock);
  if (!file) {
    const char *path = getenv("S4SHIM_LOG");
    file = path ? fopen(path, "w") : NULL;
    if (!file) file = stderr;
    setvbuf(file, NULL, _IOLBF, 0);
  }
  vfprintf(file, format, args);
  fputc('\n', file);
  pthread_mutex_unlock(&lock);
  va_end(args);
}

static void describe(CFTypeRef value, char *out, size_t size) {
  out[0] = 0;
  if (!value) {
    strlcpy(out, "(null)", size);
    return;
  }
  CFStringRef text = CFGetTypeID(value) == CFStringGetTypeID()
                         ? CFRetain(value)
                         : CFCopyDescription(value);
  CFStringGetCString(text, out, size, kCFStringEncodingUTF8);
  CFRelease(text);
  for (char *c = out; *c; c++)
    if (*c == '\n') *c = ' ';
}

// ---------------------------------------------------------------- state

#define S4_DRIVER_CLASS "com_caiaq_driver_TraktorKontrolS4_NIUSBAudioDevice"
#define SHARED_MEMORY_SIZE 0x10000
#define DEVICE_INFO_SIZE 110
#define TIMESTAMP_SIZE 8
#define USER_DATA_TIMEOUT_MS 1000

// Selectors of the original user client.
enum {
  kSelWriteIO = 2,
  kSelGetDeviceInfo = 3,
  kSelSetAutoMessage = 5,
  kSelSetLEDs = 6,
  kSelSetThresholds = 10,
  kSelSetDirectMonitoringMode = 13,
  kSelGetDirectMonitoringMode = 14,
  kSelGetChannelGain = 16,
  kSelGetDeviceSpec = 18,
  kSelReadUserData = 19,
  kSelWriteUserData = 20,
};

typedef enum {
  kStreamMidi,
  kStreamAnalog,
  kStreamDigital,
  kStreamErp,
  kStreamEncoder,
  kStreamCount,
} StreamKind;

static const char *const kStreamNames[kStreamCount] = {
    "midi", "analog", "digital", "erp", "encoder"};

// One input stream the agent subscribed to: the driver writes each packet
// into the agent's buffer and then fires the agent's async callback.
typedef struct {
  bool registered;
  bool timestamped;
  mach_port_t wake_port;
  uint64_t reference[kOSAsyncRef64Count];
  uint8_t *buffer;
  uint64_t size;
} Stream;

static bool present_driver;  // answer for the S4 driver
static S4Usb *usb;
static const S4Identity *identity;

static mach_port_t driver_service;
static mach_port_t driver_connect;
static io_iterator_t match_iterator;
static bool service_delivered;

static pthread_mutex_t stream_lock = PTHREAD_MUTEX_INITIALIZER;
static Stream streams[kStreamCount];

static pthread_mutex_t user_data_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t user_data_arrived = PTHREAD_COND_INITIALIZER;
static uint8_t user_data[kS4UserDataSize];
static bool user_data_ready;

// A fresh receive right gives a port name that cannot collide with a real
// IOKit object in this task.
static mach_port_t new_handle(void) {
  mach_port_t name = MACH_PORT_NULL;
  mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &name);
  return name;
}

static bool is_driver(mach_port_t object) {
  return present_driver && object != MACH_PORT_NULL &&
         (object == driver_service || object == driver_connect);
}

// ---------------------------------------------------------------- streams

// The message the kernel sends for IOUserClient::sendAsyncResult64 with no
// arguments. The agent's run loop turns it into a call of its callback.
typedef struct {
  mach_msg_header_t header;
  mach_msg_size_t content_size;
  natural_t type;
  uint64_t reference[kOSAsyncRef64Count];
  IOReturn result;
  uint32_t padding;
} AsyncCompletionMessage;
_Static_assert(sizeof(AsyncCompletionMessage) == 104, "kernel message layout");

static void notify_agent(Stream *stream) {
  AsyncCompletionMessage message = {
      .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
                 .msgh_size = sizeof message,
                 .msgh_remote_port = stream->wake_port,
                 .msgh_id = kOSNotificationMessageID},
      .content_size = sizeof(IOReturn),
      .type = kIOAsyncCompletionNotificationType,
      .result = kIOReturnSuccess,
  };
  memcpy(message.reference, stream->reference, sizeof message.reference);
  kern_return_t result =
      mach_msg(&message.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
               sizeof message, 0, MACH_PORT_NULL, 50, MACH_PORT_NULL);
  if (result != KERN_SUCCESS)
    logf_("notify %s stream failed: %#x", kStreamNames[stream - streams],
          result);
}

static void write_timestamp(uint8_t *out) {
  static mach_timebase_info_data_t timebase;
  if (!timebase.denom) mach_timebase_info(&timebase);
  uint64_t nanos = mach_absolute_time() * timebase.numer / timebase.denom;
  uint32_t seconds = (uint32_t)(nanos / 1000000000ull);
  uint32_t remainder = (uint32_t)(nanos % 1000000000ull);
  memcpy(out, &seconds, 4);
  memcpy(out + 4, &remainder, 4);
}

static void deliver(StreamKind kind, const uint8_t *data, size_t length) {
  Stream *stream = &streams[kind];
  pthread_mutex_lock(&stream_lock);
  if (stream->registered) {
    size_t offset = 0;
    if (stream->timestamped && stream->size >= TIMESTAMP_SIZE) {
      write_timestamp(stream->buffer);
      offset = TIMESTAMP_SIZE;
    }
    size_t room = stream->size - offset;
    memcpy(stream->buffer + offset, data, length < room ? length : room);
    notify_agent(stream);
  }
  pthread_mutex_unlock(&stream_lock);
}

static kern_return_t register_stream(uint32_t selector, mach_port_t wake_port,
                                     const uint64_t *reference,
                                     uint32_t reference_count,
                                     const uint64_t *input,
                                     uint32_t input_count) {
  static const struct {
    StreamKind kind;
    bool timestamped;
  } kBySelector[] = {
      [0] = {kStreamMidi, false},   [1] = {kStreamAnalog, false},
      [2] = {kStreamDigital, false}, [3] = {kStreamErp, false},
      [6] = {kStreamMidi, true},    [7] = {kStreamAnalog, true},
      [8] = {kStreamDigital, true}, [9] = {kStreamErp, true},
      [11] = {kStreamEncoder, true},
  };
  bool known = selector <= 11 && selector != 4 && selector != 5 &&
               selector != 10;
  if (!known || input_count < 2 || reference_count > kOSAsyncRef64Count)
    return KERN_SUCCESS;

  Stream *stream = &streams[kBySelector[selector].kind];
  pthread_mutex_lock(&stream_lock);
  memset(stream, 0, sizeof *stream);
  stream->timestamped = kBySelector[selector].timestamped;
  stream->wake_port = wake_port;
  memcpy(stream->reference, reference, reference_count * sizeof(uint64_t));
  stream->buffer = (uint8_t *)input[0];
  stream->size = input[1];
  stream->registered = true;
  pthread_mutex_unlock(&stream_lock);
  return KERN_SUCCESS;
}

// ---------------------------------------------------------------- USB side

typedef struct {
  uint8_t blocks[8 * kS4ControlBlockSize];
  unsigned seen;
} ControlState;

// USB transfers can contain only part of a stream. Retain the last value of
// each block so the agent still gets complete digital and analog packets.
static void dispatch_controls(ControlState *state, const uint8_t *data,
                              size_t length) {
  enum { kDigitalBlocks = 0x03, kAnalogBlocks = 0xfc };
  unsigned updated = 0;
  while (length >= kS4ControlBlockSize) {
    unsigned id = data[0] << 8 | data[1];
    if (id >= sizeof state->blocks / kS4ControlBlockSize) break;
    memcpy(state->blocks + id * kS4ControlBlockSize, data,
           kS4ControlBlockSize);
    updated |= 1u << id;
    data += kS4ControlBlockSize;
    length -= kS4ControlBlockSize;
  }
  state->seen |= updated;
  if ((updated & kDigitalBlocks) &&
      (state->seen & kDigitalBlocks) == kDigitalBlocks) {
    size_t size = 2 * kS4ControlBlockSize;
    deliver(kStreamDigital, state->blocks, size);
  }
  if ((updated & kAnalogBlocks) &&
      (state->seen & kAnalogBlocks) == kAnalogBlocks) {
    deliver(kStreamAnalog, state->blocks + 2 * kS4ControlBlockSize,
            6 * kS4ControlBlockSize);
  }
}

static void *controls_thread(void *unused) {
  (void)unused;
  ControlState state = {0};
  for (;;) {
    uint8_t buffer[kS4ControlTransferSize];
    uint32_t size = sizeof buffer;
    IOReturn code = s4usb_read_controls(usb, buffer, &size, 0);
    if (code != kIOReturnSuccess) {
      logf_("usb controls read failed: %#x, bridge stopped", code);
      return NULL;
    }
    dispatch_controls(&state, buffer, size);
  }
}

static void *replies_thread(void *unused) {
  (void)unused;
  for (;;) {
    uint8_t packet[kS4CommandPacketSize];
    uint32_t size = sizeof packet;
    IOReturn code = s4usb_read_reply(usb, packet, &size, 0);
    if (code != kIOReturnSuccess) {
      logf_("usb reply read failed: %#x", code);
      return NULL;
    }
    if (size == 0) continue;
    if (packet[0] == kS4CmdReadUserData && size > kS4UserDataSize) {
      pthread_mutex_lock(&user_data_lock);
      memcpy(user_data, packet + 1, kS4UserDataSize);
      user_data_ready = true;
      pthread_cond_signal(&user_data_arrived);
      pthread_mutex_unlock(&user_data_lock);
    }
  }
}

static kern_return_t read_user_data(uint8_t slot, void *out, size_t capacity) {
  if (!out || capacity < kS4UserDataSize) return kIOReturnBadArgument;
  memset(out, 0, capacity);

  struct timespec deadline;
  clock_gettime(CLOCK_REALTIME, &deadline);
  deadline.tv_sec += USER_DATA_TIMEOUT_MS / 1000;

  kern_return_t result = kIOReturnTimeout;
  pthread_mutex_lock(&user_data_lock);
  user_data_ready = false;
  if (s4usb_send_command(usb, kS4CmdReadUserData, &slot, 1) ==
      kIOReturnSuccess) {
    while (!user_data_ready &&
           pthread_cond_timedwait(&user_data_arrived, &user_data_lock,
                                  &deadline) == 0) {
    }
    if (user_data_ready) {
      memcpy(out, user_data, kS4UserDataSize);
      result = KERN_SUCCESS;
    }
  }
  pthread_mutex_unlock(&user_data_lock);
  return result;
}

// ---------------------------------------------------------------- driver

static CFNumberRef number(int value) {
  return CFNumberCreate(NULL, kCFNumberIntType, &value);
}

static CFTypeRef driver_property(CFStringRef key) {
  if (CFEqual(key, CFSTR("idVendor"))) return number(identity->vendor_id);
  if (CFEqual(key, CFSTR("idProduct"))) return number(identity->product_id);
  if (CFEqual(key, CFSTR("IOClass"))) return CFSTR(S4_DRIVER_CLASS);
  if (CFEqual(key, CFSTR("driverVersion"))) return CFSTR("2.8.0");
  return NULL;
}

static void fill_device_info(uint8_t *info) {
  memset(info, 0, DEVICE_INFO_SIZE);
  memcpy(info + 0x00, &identity->vendor_id, 2);
  memcpy(info + 0x02, &identity->product_id, 2);
  strlcpy((char *)info + 0x04, identity->serial, 33);
  strlcpy((char *)info + 0x25, identity->product, 33);
  strlcpy((char *)info + 0x46, identity->vendor, 33);
  info[0x68] = identity->spec[0]; // firmware version, low byte
  info[0x69] = identity->spec[1];
  info[0x6a] = identity->spec[2];  // hardware subtype
  info[0x6c] = identity->spec[12]; // MIDI inputs
  info[0x6d] = identity->spec[11]; // MIDI outputs
}

static kern_return_t forward(IOReturn code, const char *what) {
  if (code != kIOReturnSuccess) logf_("usb %s failed: %#x", what, code);
  return code;
}

static kern_return_t driver_call(uint32_t selector, const uint64_t *input,
                                 uint32_t input_count, const void *input_struct,
                                 size_t input_struct_size, uint64_t *output,
                                 uint32_t *output_count, void *output_struct,
                                 size_t *output_struct_size) {
  size_t capacity = output_struct_size ? *output_struct_size : 0;
  uint64_t first = input_count > 0 ? input[0] : 0;
  // Several methods pass the payload size as the first scalar.
  size_t payload = first && first <= input_struct_size ? first
                                                       : input_struct_size;
  switch (selector) {
  case kSelGetDeviceInfo:
    if (!output_struct || capacity < DEVICE_INFO_SIZE)
      return kIOReturnBadArgument;
    fill_device_info(output_struct);
    return KERN_SUCCESS;
  case kSelGetDeviceSpec:
    if (!output_struct || capacity < kS4DeviceSpecSize)
      return kIOReturnBadArgument;
    memcpy(output_struct, identity->spec, kS4DeviceSpecSize);
    return KERN_SUCCESS;
  case kSelReadUserData:
    return read_user_data((uint8_t)first, output_struct, capacity);
  case kSelGetDirectMonitoringMode:
  case kSelGetChannelGain:
    if (output && output_count && *output_count > 0) {
      output[0] = 0;
      *output_count = 1;
    }
    return KERN_SUCCESS;
  case kSelSetAutoMessage: {
    if (input_count < 3) return kIOReturnBadArgument;
    const uint8_t values[] = {(uint8_t)input[0], (uint8_t)input[1],
                              (uint8_t)input[2]};
    return forward(s4usb_send_command(usb, kS4CmdAutoMessage, values,
                                      sizeof values),
                   "auto message");
  }
  case kSelSetLEDs:
    if (!input_struct) return kIOReturnBadArgument;
    return forward(s4usb_write_leds(usb, input_struct, (uint32_t)payload),
                   "LED write");
  case kSelWriteIO:
    return forward(
        s4usb_send_command(usb, kS4CmdWriteIO, input_struct, payload),
        "write IO");
  case kSelSetThresholds:
    return forward(
        s4usb_send_command(usb, kS4CmdSetThresholds, input_struct, payload),
        "thresholds");
  case kSelSetDirectMonitoringMode: {
    uint8_t mode = (uint8_t)first;
    return forward(
        s4usb_send_command(usb, kS4CmdSetDirectMonitoring, &mode, 1),
        "direct monitoring");
  }
  case kSelWriteUserData:
    // Would change settings stored in the device.
    logf_("write user data ignored");
    return KERN_SUCCESS;
  default:
    return KERN_SUCCESS;
  }
}

// ---------------------------------------------------------------- hooks

static kern_return_t shim_IOServiceAddMatchingNotification(
    IONotificationPortRef port, const io_name_t type, CFDictionaryRef matching,
    IOServiceMatchingCallback callback, void *context,
    io_iterator_t *notification) {
  CFStringRef class_name =
      CFDictionaryGetValue(matching, CFSTR("IOProviderClass"));
  bool wants_s4 = present_driver && class_name &&
                  CFEqual(class_name, CFSTR(S4_DRIVER_CLASS)) &&
                  strcmp(type, kIOFirstMatchNotification) == 0;
  // The real call consumes the dictionary, so nothing reads it after this.
  kern_return_t result = IOServiceAddMatchingNotification(
      port, type, matching, callback, context, notification);
  if (wants_s4 && result == KERN_SUCCESS && notification) {
    logf_("agent subscribed to the S4 driver class");
    match_iterator = *notification;
  }
  return result;
}
INTERPOSE(shim_IOServiceAddMatchingNotification,
          IOServiceAddMatchingNotification);

static io_object_t shim_IOIteratorNext(io_iterator_t iterator) {
  if (present_driver && iterator == match_iterator && !service_delivered) {
    service_delivered = true;
    logf_("S4 driver handed to the agent");
    return driver_service;
  }
  return IOIteratorNext(iterator);
}
INTERPOSE(shim_IOIteratorNext, IOIteratorNext);

static boolean_t shim_IOObjectConformsTo(io_object_t object,
                                         const io_name_t class_name) {
  if (is_driver(object))
    return strcmp(class_name, S4_DRIVER_CLASS) == 0 ||
           strcmp(class_name, "IOService") == 0;
  return IOObjectConformsTo(object, class_name);
}
INTERPOSE(shim_IOObjectConformsTo, IOObjectConformsTo);

static kern_return_t shim_IOObjectGetClass(io_object_t object,
                                           io_name_t class_name) {
  if (is_driver(object)) {
    strlcpy(class_name, S4_DRIVER_CLASS, sizeof(io_name_t));
    return KERN_SUCCESS;
  }
  return IOObjectGetClass(object, class_name);
}
INTERPOSE(shim_IOObjectGetClass, IOObjectGetClass);

static kern_return_t shim_IOObjectRetain(io_object_t object) {
  return is_driver(object) ? KERN_SUCCESS : IOObjectRetain(object);
}
INTERPOSE(shim_IOObjectRetain, IOObjectRetain);

static kern_return_t shim_IOObjectRelease(io_object_t object) {
  return is_driver(object) ? KERN_SUCCESS : IOObjectRelease(object);
}
INTERPOSE(shim_IOObjectRelease, IOObjectRelease);

static kern_return_t shim_IORegistryEntryCreateIterator(
    io_registry_entry_t entry, const io_name_t plane, IOOptionBits options,
    io_iterator_t *iterator) {
  if (is_driver(entry)) {
    logf_("driver: registry iterator requested (%s), not supported", plane);
    return kIOReturnUnsupported;
  }
  return IORegistryEntryCreateIterator(entry, plane, options, iterator);
}
INTERPOSE(shim_IORegistryEntryCreateIterator, IORegistryEntryCreateIterator);

static CFTypeRef shim_IORegistryEntryCreateCFProperty(
    io_registry_entry_t entry, CFStringRef key, CFAllocatorRef allocator,
    IOOptionBits options) {
  if (is_driver(entry)) return driver_property(key);
  return IORegistryEntryCreateCFProperty(entry, key, allocator, options);
}
INTERPOSE(shim_IORegistryEntryCreateCFProperty,
          IORegistryEntryCreateCFProperty);

static CFTypeRef shim_IORegistryEntrySearchCFProperty(
    io_registry_entry_t entry, const io_name_t plane, CFStringRef key,
    CFAllocatorRef allocator, IOOptionBits options) {
  if (is_driver(entry)) return driver_property(key);
  return IORegistryEntrySearchCFProperty(entry, plane, key, allocator,
                                         options);
}
INTERPOSE(shim_IORegistryEntrySearchCFProperty,
          IORegistryEntrySearchCFProperty);

static kern_return_t shim_IORegistryEntryCreateCFProperties(
    io_registry_entry_t entry, CFMutableDictionaryRef *properties,
    CFAllocatorRef allocator, IOOptionBits options) {
  if (is_driver(entry)) {
    logf_("driver: all properties requested, returning none");
    *properties = CFDictionaryCreateMutable(NULL, 0,
                                            &kCFTypeDictionaryKeyCallBacks,
                                            &kCFTypeDictionaryValueCallBacks);
    return KERN_SUCCESS;
  }
  return IORegistryEntryCreateCFProperties(entry, properties, allocator, options);
}
INTERPOSE(shim_IORegistryEntryCreateCFProperties,
          IORegistryEntryCreateCFProperties);

static kern_return_t shim_IOServiceOpen(io_service_t service, task_port_t task,
                                        uint32_t type, io_connect_t *connect) {
  if (is_driver(service)) {
    *connect = driver_connect;
    logf_("driver: opened by the agent (type %u)", type);
    return KERN_SUCCESS;
  }
  return IOServiceOpen(service, task, type, connect);
}
INTERPOSE(shim_IOServiceOpen, IOServiceOpen);

static kern_return_t shim_IOServiceClose(io_connect_t connect) {
  if (is_driver(connect)) {
    logf_("driver: closed by the agent");
    return KERN_SUCCESS;
  }
  return IOServiceClose(connect);
}
INTERPOSE(shim_IOServiceClose, IOServiceClose);

static kern_return_t shim_IOConnectCallMethod(
    mach_port_t connect, uint32_t selector, const uint64_t *input,
    uint32_t input_count, const void *input_struct, size_t input_struct_size,
    uint64_t *output, uint32_t *output_count, void *output_struct,
    size_t *output_struct_size) {
  if (!is_driver(connect))
    return IOConnectCallMethod(connect, selector, input, input_count,
                               input_struct, input_struct_size, output,
                               output_count, output_struct,
                               output_struct_size);
  return driver_call(selector, input, input_count, input_struct,
                     input_struct ? input_struct_size : 0, output,
                     output_count, output_struct, output_struct_size);
}
INTERPOSE(shim_IOConnectCallMethod, IOConnectCallMethod);

static kern_return_t shim_IOConnectCallScalarMethod(
    mach_port_t connect, uint32_t selector, const uint64_t *input,
    uint32_t input_count, uint64_t *output, uint32_t *output_count) {
  return shim_IOConnectCallMethod(connect, selector, input, input_count, NULL,
                                  0, output, output_count, NULL, NULL);
}
INTERPOSE(shim_IOConnectCallScalarMethod, IOConnectCallScalarMethod);

static kern_return_t shim_IOConnectCallStructMethod(
    mach_port_t connect, uint32_t selector, const void *input_struct,
    size_t input_struct_size, void *output_struct,
    size_t *output_struct_size) {
  return shim_IOConnectCallMethod(connect, selector, NULL, 0, input_struct,
                                  input_struct_size, NULL, NULL, output_struct,
                                  output_struct_size);
}
INTERPOSE(shim_IOConnectCallStructMethod, IOConnectCallStructMethod);

static kern_return_t shim_IOConnectCallAsyncScalarMethod(
    mach_port_t connect, uint32_t selector, mach_port_t wake_port,
    uint64_t *reference, uint32_t reference_count, const uint64_t *input,
    uint32_t input_count, uint64_t *output, uint32_t *output_count) {
  if (!is_driver(connect))
    return IOConnectCallAsyncScalarMethod(connect, selector, wake_port,
                                          reference, reference_count, input,
                                          input_count, output, output_count);
  logf_("driver: stream sel=%u registered, buffer %llu bytes", selector,
        input_count > 1 ? input[1] : 0);
  return register_stream(selector, wake_port, reference, reference_count,
                         input, input_count);
}
INTERPOSE(shim_IOConnectCallAsyncScalarMethod, IOConnectCallAsyncScalarMethod);

static kern_return_t shim_IOConnectMapMemory(
    io_connect_t connect, uint32_t type, task_port_t task,
    mach_vm_address_t *address, mach_vm_size_t *size, IOOptionBits options) {
  if (!is_driver(connect))
    return IOConnectMapMemory(connect, type, task, address, size, options);
  kern_return_t result = mach_vm_allocate(mach_task_self(), address,
                                          SHARED_MEMORY_SIZE,
                                          VM_FLAGS_ANYWHERE);
  *size = SHARED_MEMORY_SIZE;
  logf_("driver: shared memory type %u mapped -> %#x", type, result);
  return result;
}
INTERPOSE(shim_IOConnectMapMemory, IOConnectMapMemory);

static CFMessagePortRef shim_CFMessagePortCreateLocal(
    CFAllocatorRef allocator, CFStringRef name, CFMessagePortCallBack callback,
    CFMessagePortContext *context, Boolean *should_free) {
  char text[128];
  describe(name, text, sizeof text);
  CFMessagePortRef port =
      CFMessagePortCreateLocal(allocator, name, callback, context, should_free);
  logf_("CFMessagePortCreateLocal(%s) -> %p", text, port);
  return port;
}
INTERPOSE(shim_CFMessagePortCreateLocal, CFMessagePortCreateLocal);

static CFMessagePortRef shim_CFMessagePortCreateRemote(CFAllocatorRef allocator,
                                                      CFStringRef name) {
  char text[128];
  describe(name, text, sizeof text);
  CFMessagePortRef port = CFMessagePortCreateRemote(allocator, name);
  logf_("CFMessagePortCreateRemote(%s) -> %p", text, port);
  return port;
}
INTERPOSE(shim_CFMessagePortCreateRemote, CFMessagePortCreateRemote);

// ---------------------------------------------------------------- start

static pid_t session_parent;

static void *watch_session_parent(void *unused) {
  (void)unused;
  while (getppid() == session_parent) sleep(1);
  _exit(0);
}

static void start_thread(void *(*entry)(void *)) {
  pthread_t thread;
  int error = pthread_create(&thread, NULL, entry, NULL);
  if (error) {
    logf_("could not start session thread: %s", strerror(error));
    _exit(1);
  }
  pthread_detach(thread);
}

static void start_session_watchdog(void) {
  const char *parent = getenv("S4SHIM_SESSION_PARENT_PID");
  if (!parent) _exit(1);

  char *end;
  long expected = strtol(parent, &end, 10);
  session_parent = getppid();
  if (end == parent || *end || expected <= 1 || expected != session_parent)
    _exit(1);

  start_thread(watch_session_parent);
}

static void drain_audio(int sig) {
  (void)sig;
  audio_request_stop();
}

static void *audio_thread(void *unused) {
  (void)unused;
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  Ring *ring = connect_ring();
  if (!ring) {
    logf_("usb audio: broker unavailable");
    return NULL;
  }
  Reader reader = {.ring = ring};
  ring->tail = ring->head;
  signal(SIGTERM, drain_audio);
  logf_("usb audio: HAL connected");
  IOReturn rc = audio_run(usb, &reader);
  logf_("usb audio stopped: %#x", rc);
  if (!rc) _exit(0);
  return NULL;
}

__attribute__((constructor)) static void shim_loaded(void) {
  start_session_watchdog();
  char error[128];
  usb = s4usb_open(error, sizeof error);
  if (!usb) {
    logf_("usb: %s. No S4 will be presented.", error);
    return;
  }
  identity = s4usb_identity(usb);

  // AUDIO_PARAMS must consume its own reply before the EP1 reader starts.
  IOReturn rc = audio_prepare(usb);
  if (rc) {
    logf_("usb audio startup failed, prepare=%#x", rc);
    return;
  }
  start_thread(audio_thread);
  start_thread(controls_thread);
  start_thread(replies_thread);
  driver_service = new_handle();
  driver_connect = new_handle();
  present_driver = true;
}
