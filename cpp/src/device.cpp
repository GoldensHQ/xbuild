#include "xbuild/core.h"

#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

// simpleidevice/libimobiledevice is loaded at runtime so the backend builds and
// runs even when the device stack is not installed. This is the native bridge
// point: the C ABI of libimobiledevice is consumed directly, no shim process.
#if defined(__APPLE__)
#define XBUILD_DLOPEN 1
#define XBUILD_LIB_NAMES {"libimobiledevice-1.0.dylib", "/usr/local/lib/libimobiledevice-1.0.dylib", "/opt/homebrew/lib/libimobiledevice-1.0.dylib"}
#elif defined(__linux__)
#define XBUILD_DLOPEN 1
#define XBUILD_LIB_NAMES {"libimobiledevice-1.0.so.0", "libimobiledevice-1.0.so"}
#endif

#ifdef XBUILD_DLOPEN
#include <dlfcn.h>

namespace {

using get_device_list_fn = int (*)(char***, int*);
using free_device_list_fn = int (*)(char**);

struct DeviceAPI {
  void* handle = nullptr;
  get_device_list_fn get_device_list = nullptr;
  free_device_list_fn free_device_list = nullptr;

  DeviceAPI() {
    const char* names[] = XBUILD_LIB_NAMES;
    for (const char* name : names) {
      handle = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
      if (handle) break;
    }
    if (handle) {
      get_device_list = reinterpret_cast<get_device_list_fn>(dlsym(handle, "idevice_get_device_list"));
      free_device_list = reinterpret_cast<free_device_list_fn>(dlsym(handle, "idevice_device_list_free"));
    }
  }

  ~DeviceAPI() {
    if (handle) dlclose(handle);
  }
};

DeviceAPI& device_api() {
  static DeviceAPI api;
  return api;
}

}  // namespace
#endif

extern "C" char* xbuild_device_list_json(void) {
  std::ostringstream out;
  out << "[";
#ifdef XBUILD_DLOPEN
  DeviceAPI& api = device_api();
  if (api.get_device_list && api.free_device_list) {
    char** devices = nullptr;
    int count = 0;
    if (api.get_device_list(&devices, &count) == 0 && devices) {
      for (int i = 0; i < count; ++i) {
        if (i) out << ",";
        out << "{\"udid\":\"" << (devices[i] ? devices[i] : "") << "\"}";
      }
      api.free_device_list(devices);
    }
  }
#endif
  out << "]";
  return ::strdup(out.str().c_str());
}
