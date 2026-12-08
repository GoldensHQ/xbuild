#include "xbuild/apple.h"

extern "C" const char* xbuild_apple_platform(void) {
#if defined(_WIN32)
  return "Windows";
#elif defined(__linux__)
  return "Linux";
#else
  return "Unknown";
#endif
}

extern "C" const char* xbuild_apple_bundle_path(void) { return ""; }

extern "C" int xbuild_apple_class_exists(const char* name) {
  (void)name;
  return 0;
}

extern "C" void xbuild_apple_autoreleasepool_push(void) {}
extern "C" void xbuild_apple_autoreleasepool_pop(void) {}
