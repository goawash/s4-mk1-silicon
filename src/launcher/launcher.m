// SPDX-License-Identifier: GPL-2.0-or-later
#include "../usb/s4usb.h"
#import "handshake.h"
#import "agent_copy.h"
#import <Cocoa/Cocoa.h>
#include <libproc.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static NSString *const stockBundle =
    @"/Library/Application Support/Native "
    @"Instruments/Hardware/NIHardwareAgent.app";
static NSString *const traktorID = @"com.native-instruments.Traktor";
static NSString *const tested = @"4.5.0 7";
static NSURL *sessionDirectory;
static NSString *logPath;
static NSTask *agent;
static NSRunningApplication *traktor;
static int lockFD = -1;

static NSString *version(NSBundle *bundle) {
  return [bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"]
             ?: @"?";
}

// Prefer installed releases to old copies registered on mounted backup volumes.
static NSBundle *discover(void) {
  NSFileManager *fm = NSFileManager.defaultManager;
  NSBundle *best = nil;
  for (NSString *base in @[
         @"/Applications/Native Instruments", @"/Applications",
         [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"]
       ]) {
    for (NSString *item in [fm contentsOfDirectoryAtPath:base error:nil]) {
      if (![item hasPrefix:@"Traktor"])
        continue;
      NSString *path = [base stringByAppendingPathComponent:item];
      NSArray *names = [item hasSuffix:@".app"]
                           ? @[ @"" ]
                           : [fm contentsOfDirectoryAtPath:path error:nil];
      for (NSString *name in names) {
        NSBundle *candidate = [NSBundle
            bundleWithPath:name.length
                               ? [path stringByAppendingPathComponent:name]
                               : path];
        if (![candidate.bundleIdentifier isEqual:traktorID] ||
            ![fm isExecutableFileAtPath:candidate.executablePath])
          continue;
        if (!best ||
            [version(candidate) compare:version(best)
                                options:NSNumericSearch] == NSOrderedDescending)
          best = candidate;
      }
    }
  }
  if (best)
    return best;
  NSURL *url = [NSWorkspace.sharedWorkspace
      URLForApplicationWithBundleIdentifier:traktorID];
  return url ? [NSBundle bundleWithURL:url] : nil;
}

static void stopAgent(void) {
  if (agent.running) {
    [agent terminate];
    for (int i = 0; i < 60 && agent.running; i++)
      usleep(50000);
    if (agent.running)
      kill(agent.processIdentifier, SIGKILL);
    [agent waitUntilExit];
  }
  agent = nil;
}

static BOOL prompt(NSString *title, NSString *message, NSString *action) {
  NSAlert *alert = [NSAlert new];
  alert.messageText = title;
  alert.informativeText = message;
  [alert addButtonWithTitle:action ?: @"OK"];
  if (action)
    [alert addButtonWithTitle:@"Cancel"];
  [NSApp activate];
  return [alert runModal] == NSAlertFirstButtonReturn;
}

static void fail(NSString *message) {
  stopAgent();
  prompt(@"S4 MK1 Launcher", message, nil);
  exit(1);
}

static NSString *readLog(void) {
  return [NSString stringWithContentsOfFile:logPath
                                   encoding:NSUTF8StringEncoding
                                      error:nil]
             ?: @"";
}

static BOOL stopStockAgent(void) {
  NSString *stock = [stockBundle stringByAppendingPathComponent:@"Contents/MacOS/NIHardwareAgent"];
  // Stop only this user's stock agent. Never terminate another local session.
  for (NSRunningApplication *app in
       [NSRunningApplication runningApplicationsWithBundleIdentifier:
                                 @"com.native-instruments.NIHardwareService"]) {
    char path[PROC_PIDPATHINFO_MAXSIZE];
    pid_t pid = app.processIdentifier;
    if (pid <= 1 || proc_pidpath(pid, path, sizeof path) <= 0)
      continue;
    if (![stock isEqual:@(path)])
      return NO;
    if (kill(pid, SIGTERM) != 0 && errno != ESRCH)
      return NO;
    for (int i = 0; i < 80 && kill(pid, 0) == 0; i++)
      usleep(50000);
    if (kill(pid, 0) == 0)
      return NO;
  }
  return YES;
}

static NSString *startAgent(NSString *exe, NSString *shim) {
  if (!stopStockAgent())
    return @"Quit Controller Editor and any other S4 session, then retry.";
  [NSFileManager.defaultManager removeItemAtPath:logPath error:nil];
  agent = [NSTask new];
  agent.executableURL = [NSURL fileURLWithPath:exe];
  agent.currentDirectoryURL = sessionDirectory;
  agent.standardOutput = NSFileHandle.fileHandleWithNullDevice;
  agent.standardError = NSFileHandle.fileHandleWithNullDevice;
  NSMutableDictionary *env = NSProcessInfo.processInfo.environment.mutableCopy;
  [env addEntriesFromDictionary:@{
    @"DYLD_INSERT_LIBRARIES" : shim,
    @"S4SHIM_LOG" : logPath,
    @"S4SHIM_SESSION_PARENT_PID" : @(getpid()).stringValue
  }];
  agent.environment = env;
  NSError *error = nil;
  if (![agent launchAndReturnError:&error])
    return error.localizedDescription;
  for (int i = 0; i < 150; i++)
    @autoreleasepool {
      NSString *log = readLog();
      if ([log containsString:@"No S4 will be presented."])
        return @"Disconnect the S4 USB cable and switch off the controller. "
               @"Wait five seconds, reconnect USB, switch on and click Retry.";
      if ([log containsString:@"broker unavailable"] ||
          [log containsString:@"usb audio startup failed"] ||
          [log containsString:@"usb audio stopped"])
        return @"S4 audio failed to start. Check the Core Audio installation "
               @"and reconnect the controller.";
      if (!agent.running)
        break;
      if (agentReady(log))
        return nil;
      usleep(100000);
    }
  return @"NIHardwareAgent could not start. Quit other NI apps and try again.";
}

@interface Session : NSObject <NSApplicationDelegate>
@end
@implementation Session
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender
                    hasVisibleWindows:(BOOL)visible {
  (void)sender;
  (void)visible;
  [traktor activateWithOptions:0];
  return NO;
}
- (void)applicationWillTerminate:(NSNotification *)note {
  (void)note;
  stopAgent();
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
  (void)note;
  NSBundle *target = discover();
  if (!target)
    fail(@"Install Traktor Pro using Native Access.");
  NSBundle *launcher = NSBundle.mainBundle;
  NSString *shim = [launcher.privateFrameworksPath
      stringByAppendingPathComponent:@"shim.dylib"];
  NSFileManager *fm = NSFileManager.defaultManager;
  NSURL *source = [NSURL fileURLWithPath:stockBundle];
  NSBundle *installed = [NSBundle bundleWithURL:source];
  if (!installed.executablePath || ![fm isExecutableFileAtPath:installed.executablePath]) {
    if (prompt(@"NIHardwareAgent is missing",
               @"Install Controller Editor for macOS from Native Instruments, "
               @"then reopen S4 MK1 Launcher. The 2.8.2 installer includes the agent.",
               @"Open NI Downloads")) {
      NSURL *downloads = [NSURL URLWithString:
          @"https://support.native-instruments.com/support/solutions/articles/"
          @"69000882238-native-instruments-drivers-other-files"];
      [NSWorkspace.sharedWorkspace openURL:downloads];
    }
    exit(1);
  }
  if (![fm fileExistsAtPath:shim])
    fail(@"The launcher is missing a required component. Run ./build.sh build "
         @"in the project folder and use the newly built app.");
  if (![fm fileExistsAtPath:
               @"/Library/Audio/Plug-Ins/HAL/S4MK1.driver/Contents/MacOS/S4"] ||
      ![fm fileExistsAtPath:@"/Library/LaunchDaemons/org.s4mk1.playback.plist"])
    fail(@"Run ./build.sh install from the project folder to install the "
         @"S4 Core Audio driver.");
  // Multiple copies share one session. Never write into the signed app.
  NSError *error = nil;
  NSURL *support = [fm URLForDirectory:NSApplicationSupportDirectory
                             inDomain:NSUserDomainMask
                    appropriateForURL:nil
                               create:YES
                                error:&error];
  sessionDirectory = [support URLByAppendingPathComponent:@"S4 MK1 Launcher"];
  if (!sessionDirectory ||
      ![fm createDirectoryAtURL:sessionDirectory
          withIntermediateDirectories:YES
                           attributes:nil
                                error:&error])
    fail(error.localizedDescription ?: @"Could not create the session folder.");
  logPath = [sessionDirectory URLByAppendingPathComponent:@"silicon.log"].path;
  NSURL *lock = [sessionDirectory URLByAppendingPathComponent:@"traktor-session.lock"];
  lockFD = open(lock.fileSystemRepresentation, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (lockFD < 0)
    fail(@"Could not open the session lock in Application Support.");
  if (flock(lockFD, LOCK_EX | LOCK_NB))
    fail(@"An S4 session is already running.");
  if ([NSRunningApplication runningApplicationsWithBundleIdentifier:traktorID]
          .count)
    fail(@"Quit Traktor with Command-Q first. Then open S4 MK1 Launcher so the "
         @"controller connects before Traktor starts.");
  NSString *ni = version(installed);
  if (![version(target) isEqual:tested] || ![ni isEqual:@"2.8.2"]) {
    NSString *pair =
        [NSString stringWithFormat:@"%@ / %@", version(target), ni];
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (![[defaults stringForKey:@"acceptedPair"] isEqual:pair]) {
      if (!prompt(@"Untested Traktor or agent version",
                  [NSString stringWithFormat:
                                @"%@\n\nTraktor %@ and NIHardwareAgent %@. "
                                @"Tested with Traktor 4.5.0 build 7 and agent "
                                @"2.8.2. Check controls and cue before a set.",
                                target.bundlePath, version(target), ni],
                  @"Launch Anyway"))
        exit(0);
      [defaults setObject:pair forKey:@"acceptedPair"];
    }
  }
  NSURL *copy = prepareAgentCopy(source, sessionDirectory, &error);
  if (!copy)
    fail(error.localizedDescription ?: @"Could not prepare NIHardwareAgent.");
  NSString *exe = [NSBundle bundleWithURL:copy].executablePath;
  if (!exe || ![fm isExecutableFileAtPath:exe])
    fail(@"The local NIHardwareAgent executable is missing.");
  BOOL retried = NO;
  for (;;) {
    NSString *problem = startAgent(exe, shim);
    if (!problem)
      break;
    stopAgent();
    NSString *log = readLog();
    if (!retried &&
        ([log containsString:@"read device info failed (0xe0004051)"] ||
         [log containsString:@"open interface and select alternate setting "
                             @"failed (0xe00002f0)"])) {
      retried = YES;
      IOReturn rc = s4usb_reconnect();
      [[NSString stringWithFormat:@"USB re-enumeration: %#x", rc]
          writeToURL:[sessionDirectory URLByAppendingPathComponent:@"reconnect.log"]
           atomically:YES
             encoding:NSUTF8StringEncoding
                error:nil];
      if (!rc) {
        [NSRunLoop.currentRunLoop
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:2]];
        continue;
      }
    }
    if (!prompt(@"S4 MK1 Launcher", problem, @"Retry"))
      exit(1);
  }
  NSWorkspaceOpenConfiguration *config =
      [NSWorkspaceOpenConfiguration configuration];
  [NSWorkspace.sharedWorkspace
      openApplicationAtURL:target.bundleURL
             configuration:config
         completionHandler:^(NSRunningApplication *app, NSError *error) {
           dispatch_async(dispatch_get_main_queue(), ^{
             if (!app)
               fail(error.localizedDescription ?: @"Could not open Traktor.");
             traktor = app;
             __block int ticks = 0;
             __block BOOL connected = NO;
             void (^poll)(NSTimer *) = ^(NSTimer *timer) {
               if (traktor.terminated) {
                 [timer invalidate];
                 stopAgent();
                 [NSApp terminate:nil];
                 return;
               }
               if (!agent.running)
                 fail(@"The S4 agent stopped. Quit Traktor and reopen S4 MK1 "
                      @"Launcher.");
               if (!connected && ticks < 60) {
                 connected = traktorConnected(readLog());
                 if (!connected && ++ticks == 60)
                   prompt(@"Controller connection unconfirmed",
                          @"Check controls and cue. The audio session will "
                          @"stay open until Traktor quits.",
                          nil);
               }
             };
             [NSTimer scheduledTimerWithTimeInterval:0.5
                                             repeats:YES
                                               block:poll];
           });
         }];
}
@end

int main(void) {
  @autoreleasepool {
    umask(0077);
    [NSApplication sharedApplication];
    __attribute__((objc_precise_lifetime)) Session *session = [Session new];
    NSApp.delegate = session;
    [NSApp run];
    return 0;
  }
}
