#ifndef XBUILD_SIMPLEIDEVICE_API_H
#define XBUILD_SIMPLEIDEVICE_API_H

#include <cstddef>
#include <string>

#ifdef XBUILD_SIMPLEIDEVICE_STATIC
#include <simpleidevice/apple_id.h>
#include <simpleidevice/common.h>
#include <simpleidevice/debugserver.h>
#include <simpleidevice/developer.h>
#include <simpleidevice/device.h>
#include <simpleidevice/installation_proxy.h>
#include <simpleidevice/keyring.h>
#include <simpleidevice/tunnel.h>
#include <simpleidevice/zsign.h>

extern "C" {
#include <libimobiledevice/libimobiledevice.h>
}
#else
#include <plist/plist.h>

#include "../../vendor/simpleidevice/include/simpleidevice/common.h"
#include "../../vendor/simpleidevice/include/simpleidevice/apple_id.h"
#include "../../vendor/simpleidevice/include/simpleidevice/developer.h"

// Minimal mirror of the simpleidevice C ABI. The library is loaded at runtime
// (dlopen) so xbuild builds and runs without the device stack installed. Keep
// the layouts below in sync with the headers in vendor/simpleidevice/include.

struct sid_device;
struct sid_device_list;
struct sid_instproxy;
struct sid_tunnel;
struct sid_debugserver;

struct sid_zsign_options {
  const char *cert_file;
  const char *pkey_file;
  const char *prov_file;
  const char *password;
  int adhoc;
  const char *bundle_id;
  const char *bundle_version;
  const char *display_name;
  const char *entitlements_file;
  const char *temp_folder;
  int sha256_only;
  int legacy_sha1;
};
#endif

using sid_log_cb = void (*)(int level, const char *message, void *user);

namespace xbuild {

class SimpleIDeviceAPI {
 public:
  void *handle = nullptr;

  // common.h
  const char *(*version)(void) = nullptr;
  const char *(*strerror)(int) = nullptr;
  const char *(*last_error)(void) = nullptr;

  // device.h
  int (*device_list_new)(sid_device_list **) = nullptr;
  void (*device_list_free)(sid_device_list *) = nullptr;
  std::size_t (*device_list_count)(const sid_device_list *) = nullptr;
  int (*device_list_get)(const sid_device_list *, std::size_t, const char **,
                         int *) = nullptr;

  // libimobiledevice.h (fallback for builds without the high-level API)
  int (*get_device_list)(char ***, int *) = nullptr;
  int (*free_device_list)(char **) = nullptr;

  // device.h / installation_proxy.h
  int (*device_new)(sid_device **, const char *, int) = nullptr;
  void (*device_free)(sid_device *) = nullptr;
  int (*device_get_value)(sid_device *, const char *, const char *, plist_t *) = nullptr;
  int (*device_new_rsd)(sid_tunnel *, sid_device **) = nullptr;
  int (*tunnel_create_core_device)(sid_device *, sid_tunnel **) = nullptr;
  void (*tunnel_free)(sid_tunnel *) = nullptr;
  int (*instproxy_new)(sid_device *, sid_instproxy **) = nullptr;
  void (*instproxy_free)(sid_instproxy *) = nullptr;
  int (*install_package)(sid_instproxy *, const char *, sid_log_cb, void *) = nullptr;
  int (*upgrade_package)(sid_instproxy *, const char *, sid_log_cb, void *) = nullptr;
  int (*instproxy_get_path)(sid_instproxy *, const char *, char **) = nullptr;
  int (*instproxy_lookup)(sid_instproxy *, const char *const *, plist_t *) = nullptr;
  int (*debugserver_new)(sid_device *, sid_debugserver **) = nullptr;
  int (*debugserver_new_service)(sid_device *, const char *, sid_debugserver **) = nullptr;
  void (*debugserver_free)(sid_debugserver *) = nullptr;
  int (*debugserver_send_command)(sid_debugserver *, const char *, const char *const *, size_t, char **) = nullptr;
  int (*debugserver_set_argv)(sid_debugserver *, const char *const *, size_t, char **) = nullptr;
  int (*debugserver_set_environment)(sid_debugserver *, const char *, char **) = nullptr;
  int (*debugserver_set_ack_mode)(sid_debugserver *, int) = nullptr;
  void (*free_string)(void *) = nullptr;

  // zsign.h
  int (*zsign_sign)(const char *, const char *, const sid_zsign_options *) = nullptr;

  // apple_id.h / anisette
  int (*anisette_new)(sid_anisette **) = nullptr;
  void (*anisette_free)(sid_anisette *) = nullptr;
  int (*anisette_set_state_path)(sid_anisette *, const char *) = nullptr;
  int (*anisette_set_urls)(sid_anisette *, const char *const *, size_t) = nullptr;
  int (*anisette_get_client_info)(sid_anisette *, char **, char **) = nullptr;
  int (*anisette_get_headers)(sid_anisette *, plist_t *) = nullptr;
  int (*anisette_fetch_servers)(sid_anisette_server **, size_t *) = nullptr;
  void (*anisette_servers_free)(sid_anisette_server *, size_t) = nullptr;

  // apple_id.h
  int (*apple_id_new)(sid_apple_id **, const char *, sid_anisette *,
                      sid_two_factor_callback_t, void *) = nullptr;
  void (*apple_id_free)(sid_apple_id *) = nullptr;
  int (*apple_id_login)(sid_apple_id *, const char *) = nullptr;
  int (*apple_id_get_app_token)(sid_apple_id *, const char *, char **) = nullptr;
  int (*apple_id_get_spd)(sid_apple_id *, plist_t *) = nullptr;

  // developer.h
  int (*developer_new)(sid_developer **, const char *, const char *,
                       sid_anisette *) = nullptr;
  int (*developer_new_from_apple_id)(sid_developer **, sid_apple_id *) = nullptr;
  void (*developer_free)(sid_developer *) = nullptr;
  int (*developer_list_teams)(sid_developer *, plist_t *) = nullptr;
  int (*developer_register_device)(sid_developer *, const char *, const char *,
                                  const char *, const char *) = nullptr;
  int (*developer_create_certificate)(sid_developer *, const char *, const char *,
                                     char **, char **) = nullptr;
  int (*developer_list_certificates)(sid_developer *, const char *, plist_t *) = nullptr;
  int (*developer_revoke_certificate)(sid_developer *, const char *,
                                      const char *) = nullptr;
  int (*developer_ensure_app_id)(sid_developer *, const char *, const char *,
                                 const char *, char **) = nullptr;
  int (*developer_download_profile)(sid_developer *, const char *, const char *,
                                   char **, size_t *) = nullptr;
  void (*developer_free_string)(char *) = nullptr;

  // keyring.h
  int (*keyring_available)(void) = nullptr;
  const char *(*keyring_backend)(void) = nullptr;
  int (*keyring_set)(const char *, const char *, const char *) = nullptr;
  int (*keyring_get)(const char *, const char *, char **) = nullptr;
  void (*keyring_free_string)(char *) = nullptr;
  int (*keyring_delete)(const char *, const char *) = nullptr;

  ~SimpleIDeviceAPI();

  // Tries one library name, resolving every symbol this module knows about.
  bool load(const char *name);

  bool installed() const { return handle != nullptr; }

  // Best human-readable description of the last failure.
  std::string error() const;
};

// Process-wide library handle. The first call loads the library; later calls
// return the same instance so every bridge uses the same ABI.
SimpleIDeviceAPI &simpleidevice();

}  // namespace xbuild

#endif  // XBUILD_SIMPLEIDEVICE_API_H
