// SPDX-License-Identifier: GPL-2.0-or-later
#import "agent_copy.h"
#import <Security/Security.h>
#include <stdio.h>

// A signing hash changes with the executable and its sealed resources,
// including updates that keep the same marketing version.
static NSData *signingHash(NSURL *url, SecRequirementRef requirement) {
  SecStaticCodeRef code = NULL;
  if (SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags,
                                  &code) != errSecSuccess)
    return nil;
  CFDictionaryRef info = NULL;
  if (SecStaticCodeCheckValidity(code, kSecCSStrictValidate, requirement) ==
      errSecSuccess)
    SecCodeCopySigningInformation(code, kSecCSSigningInformation, &info);
  CFRelease(code);
  NSDictionary *details = CFBridgingRelease(info);
  return details[(__bridge NSString *)kSecCodeInfoUnique];
}

static NSData *originalHash(NSURL *url) {
  SecRequirementRef ni = NULL;
  OSStatus status = SecRequirementCreateWithString(
      CFSTR("anchor apple generic and certificate leaf[subject.OU] = \"83K5EG6Z9V\" "
            "and identifier \"com.native-instruments.NIHardwareService\""),
      kSecCSDefaultFlags, &ni);
  if (status != errSecSuccess)
    return nil;
  NSData *hash = signingHash(url, ni);
  CFRelease(ni);
  return hash;
}

static NSURL *failure(NSError **error, NSString *message) {
  if (error)
    *error = [NSError errorWithDomain:@"org.s4mk1.silicon" code:1
                            userInfo:@{NSLocalizedDescriptionKey: message}];
  return nil;
}

NSURL *prepareAgentCopy(NSURL *source, NSURL *directory, NSError **error) {
  NSFileManager *fm = NSFileManager.defaultManager;
  NSString *name = @"NIHardwareAgent.app";
  NSData *original = originalHash(source);
  if (!original)
    return failure(error, @"Could not verify the Native Instruments signature. "
                          @"Reinstall NIHardwareAgent from Native Instruments.");
  NSURL *cache = [directory URLByAppendingPathComponent:@"Agent" isDirectory:YES];
  NSURL *helper = [cache URLByAppendingPathComponent:name isDirectory:YES];
  NSDictionary *saved = [NSDictionary dictionaryWithContentsOfURL:
      [cache URLByAppendingPathComponent:@"signatures.plist"]];
  if ([original isEqual:saved[@"original"]] &&
      [signingHash(helper, NULL) isEqual:saved[@"local"]])
    return helper;

  NSURL *stage = [directory URLByAppendingPathComponent:NSUUID.UUID.UUIDString];
  if (![fm createDirectoryAtURL:stage withIntermediateDirectories:NO
                     attributes:nil error:error])
    return nil;
  @try {
    NSURL *copy = [stage URLByAppendingPathComponent:name isDirectory:YES];
    if (![fm copyItemAtURL:source toURL:copy error:error])
      return nil;
    if (![original isEqual:originalHash(copy)])
      return failure(error, @"NIHardwareAgent changed during setup. Please try again.");

    NSTask *sign = [NSTask new];
    sign.executableURL = [NSURL fileURLWithPath:@"/usr/bin/codesign"];
    sign.arguments = @[@"--force", @"--sign", @"-", copy.path];
    sign.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (![sign launchAndReturnError:error])
      return nil;
    [sign waitUntilExit];
    NSData *local = signingHash(copy, NULL);
    if (sign.terminationStatus || !local)
      return failure(error, @"Could not sign the private copy of NIHardwareAgent.");

    NSDictionary *hashes = @{@"original": original, @"local": local};
    if (![hashes writeToURL:[stage URLByAppendingPathComponent:@"signatures.plist"]
                      error:error])
      return nil;

    // Publish the verified app and its metadata together, keeping the previous
    // copy intact if any preparation step fails.
    unsigned flags = [fm fileExistsAtPath:cache.path] ? RENAME_SWAP : RENAME_EXCL;
    if (renamex_np(stage.fileSystemRepresentation, cache.fileSystemRepresentation,
                   flags))
      return failure(error, @"Could not save NIHardwareAgent in Application Support.");
    return helper;
  } @finally {
    [fm removeItemAtURL:stage error:nil];
  }
}
