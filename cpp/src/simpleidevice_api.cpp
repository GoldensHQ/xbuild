#include "simpleidevice_api.h"

#include <cstdlib>
#include <string>

#if defined(__APPLE__) || defined(__linux__)
#define XBUILD_DLOPEN 1
#include <dlfcn.h>
#endif

namespace xbuild {
namespace {

#ifdef XBUILD_DLOPEN
const char *const kLibraryNames[] = {
#if defined(__APPLE__)
    "libimobiledevice-1.0.dylib",
    "/usr/local/lib/libimobiledevice-1.0.dylib",
    "/opt/homebrew/lib/libimobiledevice-1.0.dylib",
    "/opt/local/lib/libimobiledevice-1.0.dylib",
#else
    "libimobiledevice-1.0.so.0",
    "libimobiledevice-1.0.so",
#endif
};

template <typename T>
T symbol(void *handle, const char *name) {
  return reinterpret_cast<T>(dlsym(handle, name));
}
#endif

}  // namespace

SimpleIDeviceAPI::~SimpleIDeviceAPI() {
#ifdef XBUILD_DLOPEN
  if (handle) {
    dlclose(handle);
  }
#endif
}

#ifdef XBUILD_DLOPEN
bool SimpleIDeviceAPI::load(const char *name) {
  void *candidate = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
  if (!candidate) {
    return false;
  }

  SimpleIDeviceAPI resolved;
  resolved.handle = candidate;
  resolved.version = symbol<decltype(version)>(candidate, "sid_version");
  resolved.strerror = symbol<decltype(strerror)>(candidate, "sid_strerror");
  resolved.last_error = symbol<decltype(last_error)>(candidate, "sid_last_error");

  resolved.device_list_new =
      symbol<decltype(device_list_new)>(candidate, "sid_device_list_new");
  resolved.device_list_free =
      symbol<decltype(device_list_free)>(candidate, "sid_device_list_free");
  resolved.device_list_count =
      symbol<decltype(device_list_count)>(candidate, "sid_device_list_count");
  resolved.device_list_get =
      symbol<decltype(device_list_get)>(candidate, "sid_device_list_get");

  resolved.get_device_list =
      symbol<decltype(get_device_list)>(candidate, "idevice_get_device_list");
  resolved.free_device_list =
      symbol<decltype(free_device_list)>(candidate, "idevice_device_list_free");

  resolved.device_new = symbol<decltype(device_new)>(candidate, "sid_device_new");
  resolved.device_free = symbol<decltype(device_free)>(candidate, "sid_device_free");
  resolved.instproxy_new =
      symbol<decltype(instproxy_new)>(candidate, "sid_instproxy_new");
  resolved.instproxy_free =
      symbol<decltype(instproxy_free)>(candidate, "sid_instproxy_free");
  resolved.install_package = symbol<decltype(install_package)>(
      candidate, "sid_instproxy_install_package");
  resolved.upgrade_package = symbol<decltype(upgrade_package)>(
      candidate, "sid_instproxy_upgrade_package");

  resolved.zsign_sign = symbol<decltype(zsign_sign)>(candidate, "sid_zsign_sign");

  resolved.keyring_available =
      symbol<decltype(keyring_available)>(candidate, "sid_keyring_available");
  resolved.keyring_backend =
      symbol<decltype(keyring_backend)>(candidate, "sid_keyring_backend");
  resolved.keyring_set = symbol<decltype(keyring_set)>(candidate, "sid_keyring_set");
  resolved.keyring_get = symbol<decltype(keyring_get)>(candidate, "sid_keyring_get");
  resolved.keyring_free_string =
      symbol<decltype(keyring_free_string)>(candidate, "sid_keyring_free_string");
  resolved.keyring_delete =
      symbol<decltype(keyring_delete)>(candidate, "sid_keyring_delete");

  *this = resolved;
  // The copy owns the handle now; do not let the temporary close it.
  resolved.handle = nullptr;
  return true;
}
#else
bool SimpleIDeviceAPI::load(const char *) { return false; }
#endif

std::string SimpleIDeviceAPI::error() const {
  if (last_error && last_error()[0]) {
    return last_error();
  }
  return "simpleidevice call failed";
}

SimpleIDeviceAPI &simpleidevice() {
  // Heap allocated: the dlopen handle must outlive the process, a local static
  // destroyed at exit would close the library while other statics still use it.
  static SimpleIDeviceAPI *api = [] {
    SimpleIDeviceAPI *loaded = new SimpleIDeviceAPI();
#ifdef XBUILD_DLOPEN
    if (const char *override = std::getenv("XBUILD_DEVICE_LIB")) {
      if (loaded->load(override)) {
        return loaded;
      }
    }
    for (const char *name : kLibraryNames) {
      if (loaded->load(name)) {
        return loaded;
      }
    }
    if (const char *home = std::getenv("HOME")) {
      std::string local = std::string(home) +
#if defined(__APPLE__)
                          "/simpleidevice/build/src/.libs/libimobiledevice-1.0.dylib";
#else
                          "/simpleidevice/build/src/.libs/libimobiledevice-1.0.so";
#endif
      loaded->load(local.c_str());
    }
#endif
    return loaded;
  }();
  return *api;
}

}  // namespace xbuild
