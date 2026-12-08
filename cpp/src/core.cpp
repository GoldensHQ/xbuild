#include "xbuild/core.h"

#include <cstdlib>
#include <cstring>
#include <string>

#ifndef XBUILD_VERSION
#define XBUILD_VERSION "0.1.0"
#endif

extern "C" const char* xbuild_core_version(void) { return XBUILD_VERSION; }

extern "C" const char* xbuild_core_platform(void) {
#if defined(__APPLE__)
  return "macOS";
#elif defined(_WIN32)
  return "Windows";
#elif defined(__linux__)
  return "Linux";
#else
  return "Unknown";
#endif
}

extern "C" void xbuild_free_string(char* value) { std::free(value); }
