#include "xbuild/core.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Installing an app is done by simpleidevice (the ideviceinstaller staging
// path: .ipa/.app -> AFC PublicStaging -> installation_proxy). The library is
// loaded at runtime so xbuild still builds and runs without a device stack.
#if defined(__APPLE__)
#define XBUILD_DLOPEN 1
#define XBUILD_LIB_NAMES                                                        \
  {                                                                             \
    "libimobiledevice-1.0.dylib", "/usr/local/lib/libimobiledevice-1.0.dylib", \
        "/opt/homebrew/lib/libimobiledevice-1.0.dylib",                         \
        "/opt/local/lib/libimobiledevice-1.0.dylib"                             \
  }
#elif defined(__linux__)
#define XBUILD_DLOPEN 1
#define XBUILD_LIB_NAMES {"libimobiledevice-1.0.so.0", "libimobiledevice-1.0.so"}
#endif

#ifdef XBUILD_DLOPEN
#include <dlfcn.h>

namespace {

typedef struct sid_device sid_device_t;
typedef struct sid_instproxy sid_instproxy_t;
typedef void (*sid_log_cb_t)(int level, const char *message, void *user);

struct DeviceInstallAPI {
  void *handle = nullptr;
  int (*device_new)(sid_device_t **device, const char *udid, int connection) = nullptr;
  void (*device_free)(sid_device_t *device) = nullptr;
  int (*instproxy_new)(sid_device_t *device, sid_instproxy_t **proxy) = nullptr;
  void (*instproxy_free)(sid_instproxy_t *proxy) = nullptr;
  int (*install_package)(sid_instproxy_t *proxy, const char *path,
                         sid_log_cb_t log, void *user) = nullptr;
  int (*upgrade_package)(sid_instproxy_t *proxy, const char *path,
                         sid_log_cb_t log, void *user) = nullptr;
  const char *(*last_error)(void) = nullptr;
  const char *(*strerror)(int error) = nullptr;

  bool load(const char *name) {
    handle = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
      return false;
    }
    device_new = reinterpret_cast<decltype(device_new)>(dlsym(handle, "sid_device_new"));
    device_free = reinterpret_cast<decltype(device_free)>(dlsym(handle, "sid_device_free"));
    instproxy_new = reinterpret_cast<decltype(instproxy_new)>(dlsym(handle, "sid_instproxy_new"));
    instproxy_free =
        reinterpret_cast<decltype(instproxy_free)>(dlsym(handle, "sid_instproxy_free"));
    install_package = reinterpret_cast<decltype(install_package)>(
        dlsym(handle, "sid_instproxy_install_package"));
    upgrade_package = reinterpret_cast<decltype(upgrade_package)>(
        dlsym(handle, "sid_instproxy_upgrade_package"));
    last_error = reinterpret_cast<decltype(last_error)>(dlsym(handle, "sid_last_error"));
    strerror = reinterpret_cast<decltype(strerror)>(dlsym(handle, "sid_strerror"));

    // Stock libimobiledevice has no sid_* API; only simpleidevice can install.
    if (device_new && device_free && instproxy_new && instproxy_free &&
        install_package && upgrade_package && last_error) {
      return true;
    }
    dlclose(handle);
    handle = nullptr;
    return false;
  }

  ~DeviceInstallAPI() {
    if (handle) {
      dlclose(handle);
    }
  }
};

DeviceInstallAPI *load_device_api() {
  // Heap-allocated so the handle stays open for the process lifetime; a stack
  // instance would be closed by its destructor when returned by value.
  DeviceInstallAPI *loaded = new DeviceInstallAPI();
  if (const char *override_path = std::getenv("XBUILD_DEVICE_LIB")) {
    if (loaded->load(override_path)) {
      return loaded;
    }
  }
  const char *names[] = XBUILD_LIB_NAMES;
  for (const char *name : names) {
    if (loaded->load(name)) {
      return loaded;
    }
  }
  if (const char *home = std::getenv("HOME")) {
    std::string local = std::string(home) +
                        "/simpleidevice/build/src/.libs/libimobiledevice-1.0.dylib";
    if (loaded->load(local.c_str())) {
      return loaded;
    }
  }
  return loaded;
}

DeviceInstallAPI &device_api() {
  static DeviceInstallAPI *api = load_device_api();
  return *api;
}

void progress_log(int level, const char *message, void *) {
  if (level <= 2 && message) {
    std::fprintf(stderr, "%s\n", message);
  }
}

void write_error(char *err, size_t errlen, const std::string &message) {
  if (!err || errlen == 0) {
    return;
  }
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

}  // namespace
#endif

extern "C" int xbuild_device_install(const char *udid, const char *app_path,
                                     char *err, size_t errlen) {
  if (!udid || !*udid) {
    write_error(err, errlen, "missing device UDID");
    return -1;
  }
  if (!app_path || !*app_path) {
    write_error(err, errlen, "missing app path");
    return -1;
  }

#ifndef XBUILD_DLOPEN
  write_error(err, errlen, "device install is not supported on this platform");
  return -1;
#else
  DeviceInstallAPI &api = device_api();
  if (!api.handle) {
    write_error(err, errlen,
                "simpleidevice not found: install libimobiledevice-1.0 from "
                "simpleidevice, or point XBUILD_DEVICE_LIB at its dylib");
    return -1;
  }

  sid_device_t *device = nullptr;
  if (api.device_new(&device, udid, 0) != 0 || !device) {
    write_error(err, errlen,
                api.last_error && api.last_error()[0] ? api.last_error()
                                                      : "could not open the device");
    return -1;
  }

  sid_instproxy_t *proxy = nullptr;
  if (api.instproxy_new(device, &proxy) != 0 || !proxy) {
    write_error(err, errlen,
                api.last_error && api.last_error()[0]
                    ? api.last_error()
                    : "could not open installation_proxy");
    api.device_free(device);
    return -1;
  }

  int status = api.install_package(proxy, app_path, progress_log, nullptr);
  if (status != 0) {
    write_error(err, errlen,
                api.last_error && api.last_error()[0] ? api.last_error()
                                                      : "installation failed");
  }

  api.instproxy_free(proxy);
  api.device_free(device);
  return status;
#endif
}
