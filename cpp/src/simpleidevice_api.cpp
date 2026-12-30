#include "simpleidevice_api.h"

#include <cstdlib>
#include <string>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#define XBUILD_DLOPEN 1
#include <dlfcn.h>
#endif

namespace xbuild {
namespace {

#ifdef XBUILD_DLOPEN
// Newer simpleidevice versions ship libsimpleidevice-1.0. Keep the historical
// libimobiledevice-1.0 names as well for older checkouts and installations.
const char *const kVendoredLibraryFiles[] = {
#if defined(__APPLE__)
    "libsimpleidevice-1.0.dylib",
    "libimobiledevice-1.0.dylib",
#else
    "libsimpleidevice-1.0.so.6",
    "libsimpleidevice-1.0.so",
    "libimobiledevice-1.0.so.0",
    "libimobiledevice-1.0.so",
#endif
};

const char *const kLibraryNames[] = {
#if defined(__APPLE__)
    "libsimpleidevice-1.0.dylib",
    "/usr/local/lib/libsimpleidevice-1.0.dylib",
    "/opt/homebrew/lib/libsimpleidevice-1.0.dylib",
    "/opt/local/lib/libsimpleidevice-1.0.dylib",
    "libimobiledevice-1.0.dylib",
    "/usr/local/lib/libimobiledevice-1.0.dylib",
    "/opt/homebrew/lib/libimobiledevice-1.0.dylib",
    "/opt/local/lib/libimobiledevice-1.0.dylib",
#else
    "libsimpleidevice-1.0.so.6",
    "libsimpleidevice-1.0.so",
    "/usr/local/lib/libsimpleidevice-1.0.so.6",
    "/usr/local/lib/libsimpleidevice-1.0.so",
    "libimobiledevice-1.0.so.0",
    "libimobiledevice-1.0.so",
    "/usr/local/lib/libimobiledevice-1.0.so.0",
    "/usr/local/lib/libimobiledevice-1.0.so",
#endif
};

// Returns the directory that contains the running xbuild executable.
std::string executable_dir() {
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void *>(&executable_dir), &info) ||
      !info.dli_fname) {
    return {};
  }
  std::string path(info.dli_fname);
  const auto slash = path.find_last_of('/');
  if (slash == std::string::npos) {
    return {};
  }
  return path.substr(0, slash);
}

// Adds the vendored simpleidevice build, which is required for the sid_* API.
// A stock libimobiledevice from the system does not export those symbols.
void add_vendored_candidates(std::vector<std::string> &candidates) {
  const std::string directory = "/vendor/simpleidevice/src/.libs/";
  const std::string base = executable_dir();
  if (!base.empty()) {
    for (const char *relative : {"", "/..", "/../..", "/../../.."}) {
      for (const char *file : kVendoredLibraryFiles) {
        candidates.push_back(base + relative + directory + file);
      }
    }
  }
  for (const char *file : kVendoredLibraryFiles) {
    candidates.push_back(std::string(".") + directory + file);
  }
#ifdef XBUILD_SOURCE_DIR
  for (const char *file : kVendoredLibraryFiles) {
    candidates.push_back(std::string(XBUILD_SOURCE_DIR) + directory + file);
  }
#endif
}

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
  resolved.developer_list_certificates =
      symbol<decltype(developer_list_certificates)>(candidate,
                                                    "sid_developer_list_certificates");
  resolved.developer_revoke_certificate =
      symbol<decltype(developer_revoke_certificate)>(candidate,
                                                     "sid_developer_revoke_certificate");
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

#ifdef XBUILD_SIMPLEIDEVICE_STATIC
namespace {

SimpleIDeviceAPI *static_simpleidevice() {
  static SimpleIDeviceAPI *api = [] {
    SimpleIDeviceAPI *a = new SimpleIDeviceAPI();
#define XBUILD_SID_BIND(field, symbol) \
  a->field = reinterpret_cast<decltype(a->field)>(&symbol)
    XBUILD_SID_BIND(version, sid_version);
    XBUILD_SID_BIND(strerror, sid_strerror);
    XBUILD_SID_BIND(last_error, sid_last_error);
    XBUILD_SID_BIND(device_list_new, sid_device_list_new);
    XBUILD_SID_BIND(device_list_free, sid_device_list_free);
    XBUILD_SID_BIND(device_list_count, sid_device_list_count);
    XBUILD_SID_BIND(device_list_get, sid_device_list_get);
    XBUILD_SID_BIND(get_device_list, idevice_get_device_list);
    XBUILD_SID_BIND(free_device_list, idevice_device_list_free);
    XBUILD_SID_BIND(device_new, sid_device_new);
    XBUILD_SID_BIND(device_free, sid_device_free);
    XBUILD_SID_BIND(device_get_value, sid_device_get_value);
    XBUILD_SID_BIND(device_new_rsd, sid_device_new_rsd);
    XBUILD_SID_BIND(tunnel_create_core_device, sid_tunnel_create_core_device);
    XBUILD_SID_BIND(tunnel_free, sid_tunnel_free);
    XBUILD_SID_BIND(instproxy_new, sid_instproxy_new);
    XBUILD_SID_BIND(instproxy_free, sid_instproxy_free);
    XBUILD_SID_BIND(install_package, sid_instproxy_install_package);
    XBUILD_SID_BIND(upgrade_package, sid_instproxy_upgrade_package);
    XBUILD_SID_BIND(instproxy_get_path, sid_instproxy_get_path);
    XBUILD_SID_BIND(instproxy_lookup, sid_instproxy_lookup);
    XBUILD_SID_BIND(debugserver_new, sid_debugserver_new);
    XBUILD_SID_BIND(debugserver_new_service, sid_debugserver_new_service);
    XBUILD_SID_BIND(debugserver_free, sid_debugserver_free);
    XBUILD_SID_BIND(debugserver_send_command, sid_debugserver_send_command);
    XBUILD_SID_BIND(debugserver_set_argv, sid_debugserver_set_argv);
    XBUILD_SID_BIND(debugserver_set_environment, sid_debugserver_set_environment);
    XBUILD_SID_BIND(debugserver_set_ack_mode, sid_debugserver_set_ack_mode);
    XBUILD_SID_BIND(free_string, sid_free);
    XBUILD_SID_BIND(zsign_sign, sid_zsign_sign);
    XBUILD_SID_BIND(anisette_new, sid_anisette_new);
    XBUILD_SID_BIND(anisette_free, sid_anisette_free);
    XBUILD_SID_BIND(anisette_set_state_path, sid_anisette_set_state_path);
    XBUILD_SID_BIND(anisette_set_urls, sid_anisette_set_urls);
    XBUILD_SID_BIND(anisette_get_client_info, sid_anisette_get_client_info);
    XBUILD_SID_BIND(anisette_get_headers, sid_anisette_get_headers);
    XBUILD_SID_BIND(anisette_fetch_servers, sid_anisette_fetch_servers);
    XBUILD_SID_BIND(anisette_servers_free, sid_anisette_servers_free);
    XBUILD_SID_BIND(apple_id_new, sid_apple_id_new);
    XBUILD_SID_BIND(apple_id_free, sid_apple_id_free);
    XBUILD_SID_BIND(apple_id_login, sid_apple_id_login);
    XBUILD_SID_BIND(apple_id_get_app_token, sid_apple_id_get_app_token);
    XBUILD_SID_BIND(apple_id_get_spd, sid_apple_id_get_spd);
    XBUILD_SID_BIND(developer_new, sid_developer_new);
    XBUILD_SID_BIND(developer_new_from_apple_id, sid_developer_new_from_apple_id);
    XBUILD_SID_BIND(developer_free, sid_developer_free);
    XBUILD_SID_BIND(developer_list_teams, sid_developer_list_teams);
    XBUILD_SID_BIND(developer_register_device, sid_developer_register_device);
    XBUILD_SID_BIND(developer_create_certificate, sid_developer_create_certificate);
    XBUILD_SID_BIND(developer_list_certificates, sid_developer_list_certificates);
    XBUILD_SID_BIND(developer_revoke_certificate, sid_developer_revoke_certificate);
    XBUILD_SID_BIND(developer_ensure_app_id, sid_developer_ensure_app_id);
    XBUILD_SID_BIND(developer_download_profile, sid_developer_download_profile);
    XBUILD_SID_BIND(developer_free_string, sid_developer_free_string);
    XBUILD_SID_BIND(keyring_available, sid_keyring_available);
    XBUILD_SID_BIND(keyring_backend, sid_keyring_backend);
    XBUILD_SID_BIND(keyring_set, sid_keyring_set);
    XBUILD_SID_BIND(keyring_get, sid_keyring_get);
    XBUILD_SID_BIND(keyring_free_string, sid_keyring_free_string);
    XBUILD_SID_BIND(keyring_delete, sid_keyring_delete);
#undef XBUILD_SID_BIND
    return a;
  }();
  return api;
}

}  // namespace

SimpleIDeviceAPI &simpleidevice() { return *static_simpleidevice(); }
#else
SimpleIDeviceAPI &simpleidevice() {
  // Heap allocated: the dlopen handle must outlive the process, a local static
  // destroyed at exit would close the library while other statics still use it.
  static SimpleIDeviceAPI *api = [] {
    SimpleIDeviceAPI *loaded = new SimpleIDeviceAPI();
#ifdef XBUILD_DLOPEN
    std::vector<std::string> candidates;
    if (const char *override = std::getenv("XBUILD_DEVICE_LIB")) {
      candidates.push_back(override);
    }
    add_vendored_candidates(candidates);
    for (const char *name : kLibraryNames) {
      candidates.push_back(name);
    }
    for (const std::string &candidate : candidates) {
      if (loaded->load(candidate.c_str())) {
        return loaded;
      }
    }
    if (const char *home = std::getenv("HOME")) {
      const char *relativeDirectories[] = {
        "/simpleidevice/build/src/.libs",
        "/projects/simpleidevice/src/.libs",
        "/projects/simpleidevice/build/src/.libs"
      };
      bool loaded_from_home = false;
      for (const char *directory : relativeDirectories) {
        for (const char *file : kVendoredLibraryFiles) {
          std::string local =
              std::string(home) + directory + "/" + file;
          if (loaded->load(local.c_str())) {
            loaded_from_home = true;
            break;
          }
        }
        if (loaded_from_home) break;
      }
    }
#endif
    return loaded;
  }();
  return *api;
}
#endif

}  // namespace xbuild
