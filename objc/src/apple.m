#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/objc-api.h>
#import <TargetConditionals.h>

#include "xbuild/apple.h"

#include <string.h>

// Declared in libobjc but not always exported through the SDK headers.
extern void* objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void* pool);

static char g_bundle_path[4096];

const char* xbuild_apple_platform(void) {
#if TARGET_OS_IPHONE
  return "iOS";
#elif TARGET_OS_MACCATALYST
  return "macOS (Catalyst)";
#elif TARGET_OS_OSX
  return "macOS";
#else
  return "Apple";
#endif
}

const char* xbuild_apple_bundle_path(void) {
  const char* path = [[[NSBundle mainBundle] bundlePath] UTF8String];
  if (!path) return "";
  strncpy(g_bundle_path, path, sizeof(g_bundle_path) - 1);
  g_bundle_path[sizeof(g_bundle_path) - 1] = '\0';
  return g_bundle_path;
}

int xbuild_apple_class_exists(const char* name) {
  if (!name) return 0;
  return objc_getClass(name) != nil ? 1 : 0;
}

static void* g_pool = NULL;

void xbuild_apple_autoreleasepool_push(void) {
  g_pool = objc_autoreleasePoolPush();
}

void xbuild_apple_autoreleasepool_pop(void) {
  if (g_pool) {
    objc_autoreleasePoolPop(g_pool);
    g_pool = NULL;
  }
}
