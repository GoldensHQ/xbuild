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
  resolved.device_get_value =
      symbol<decltype(device_get_value)>(candidate, "sid_device_get_value");
  resolved.device_new_rsd =
      symbol<decltype(device_new_rsd)>(candidate, "sid_device_new_rsd");
  resolved.tunnel_create_core_device = symbol<decltype(tunnel_create_core_device)>(
      candidate, "sid_tunnel_create_core_device");
  resolved.tunnel_free = symbol<decltype(tunnel_free)>(candidate, "sid_tunnel_free");
  resolved.instproxy_new =
      symbol<decltype(instproxy_new)>(candidate, "sid_instproxy_new");
  resolved.instproxy_free =
      symbol<decltype(instproxy_free)>(candidate, "sid_instproxy_free");
  resolved.install_package = symbol<decltype(install_package)>(
      candidate, "sid_instproxy_install_package");
  resolved.upgrade_package = symbol<decltype(upgrade_package)>(
      candidate, "sid_instproxy_upgrade_package");
  resolved.instproxy_get_path =
      symbol<decltype(instproxy_get_path)>(candidate, "sid_instproxy_get_path");
  resolved.instproxy_lookup =
      symbol<decltype(instproxy_lookup)>(candidate, "sid_instproxy_lookup");
  resolved.debugserver_new =
      symbol<decltype(debugserver_new)>(candidate, "sid_debugserver_new");
  resolved.debugserver_new_service = symbol<decltype(debugserver_new_service)>(
      candidate, "sid_debugserver_new_service");
  resolved.debugserver_free =
      symbol<decltype(debugserver_free)>(candidate, "sid_debugserver_free");
  resolved.debugserver_send_command = symbol<decltype(debugserver_send_command)>(
      candidate, "sid_debugserver_send_command");
  resolved.debugserver_set_argv = symbol<decltype(debugserver_set_argv)>(
      candidate, "sid_debugserver_set_argv");
  resolved.debugserver_set_environment = symbol<decltype(debugserver_set_environment)>(
      candidate, "sid_debugserver_set_environment");
  resolved.debugserver_set_ack_mode = symbol<decltype(debugserver_set_ack_mode)>(
      candidate, "sid_debugserver_set_ack_mode");
  resolved.free_string = symbol<decltype(free_string)>(candidate, "sid_free");

  resolved.zsign_sign = symbol<decltype(zsign_sign)>(candidate, "sid_zsign_sign");

  resolved.anisette_new = symbol<decltype(anisette_new)>(candidate, "sid_anisette_new");
  resolved.anisette_free = symbol<decltype(anisette_free)>(candidate, "sid_anisette_free");
  resolved.anisette_set_state_path =
      symbol<decltype(anisette_set_state_path)>(candidate, "sid_anisette_set_state_path");
  resolved.anisette_set_urls =
      symbol<decltype(anisette_set_urls)>(candidate, "sid_anisette_set_urls");
  resolved.anisette_get_client_info =
      symbol<decltype(anisette_get_client_info)>(candidate, "sid_anisette_get_client_info");
  resolved.anisette_get_headers =
      symbol<decltype(anisette_get_headers)>(candidate, "sid_anisette_get_headers");
  resolved.anisette_fetch_servers =
      symbol<decltype(anisette_fetch_servers)>(candidate, "sid_anisette_fetch_servers");
  resolved.anisette_servers_free =
      symbol<decltype(anisette_servers_free)>(candidate, "sid_anisette_servers_free");

  resolved.apple_id_new = symbol<decltype(apple_id_new)>(candidate, "sid_apple_id_new");
  resolved.apple_id_free = symbol<decltype(apple_id_free)>(candidate, "sid_apple_id_free");
  resolved.apple_id_login = symbol<decltype(apple_id_login)>(candidate, "sid_apple_id_login");
  resolved.apple_id_get_app_token =
      symbol<decltype(apple_id_get_app_token)>(candidate, "sid_apple_id_get_app_token");
  resolved.apple_id_get_spd = symbol<decltype(apple_id_get_spd)>(candidate, "sid_apple_id_get_spd");

  resolved.developer_new = symbol<decltype(developer_new)>(candidate, "sid_developer_new");
  resolved.developer_new_from_apple_id =
      symbol<decltype(developer_new_from_apple_id)>(candidate, "sid_developer_new_from_apple_id");
  resolved.developer_free = symbol<decltype(developer_free)>(candidate, "sid_developer_free");
  resolved.developer_list_teams =
      symbol<decltype(developer_list_teams)>(candidate, "sid_developer_list_teams");
  resolved.developer_register_device =
      symbol<decltype(developer_register_device)>(candidate, "sid_developer_register_device");
  resolved.developer_create_certificate =
      symbol<decltype(developer_create_certificate)>(candidate, "sid_developer_create_certificate");
  resolved.developer_ensure_app_id =
      symbol<decltype(developer_ensure_app_id)>(candidate, "sid_developer_ensure_app_id");
  resolved.developer_download_profile =
      symbol<decltype(developer_download_profile)>(candidate, "sid_developer_download_profile");
  resolved.developer_free_string =
      symbol<decltype(developer_free_string)>(candidate, "sid_developer_free_string");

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

  // Reject libraries that predate the Apple ID / Developer Portal API: a
  // usable simpleidevice build must provide anisette support.
  if (!resolved.version || !resolved.anisette_new || !resolved.apple_id_new ||
      !resolved.developer_new_from_apple_id) {
    dlclose(candidate);
    return false;
  }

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
      const char *relativePaths[] = {
#if defined(__APPLE__)
        "/simpleidevice/build/src/.libs/libimobiledevice-1.0.dylib",
        "/projects/simpleidevice/src/.libs/libimobiledevice-1.0.dylib",
        "/projects/simpleidevice/build/src/.libs/libimobiledevice-1.0.dylib"
#else
        "/simpleidevice/build/src/.libs/libimobiledevice-1.0.so",
        "/projects/simpleidevice/src/.libs/libimobiledevice-1.0.so",
        "/projects/simpleidevice/build/src/.libs/libimobiledevice-1.0.so"
#endif
      };
      for (const char *relative : relativePaths) {
        std::string local = std::string(home) + relative;
        if (loaded->load(local.c_str())) break;
      }
    }
#endif
    return loaded;
  }();
  return *api;
}

}  // namespace xbuild
