// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#import <Foundation/Foundation.h>

// Call under the per-user session lock. Only the staged copy is re-signed.
NSURL *prepareAgentCopy(NSURL *source, NSURL *directory, NSError **error);
