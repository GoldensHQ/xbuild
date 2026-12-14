#ifndef XBUILD_SIMPLEIDEVICE_API_H
#define XBUILD_SIMPLEIDEVICE_API_H

#include <cstddef>
#include <string>

// Minimal mirror of the simpleidevice C ABI. The library is loaded at runtime
// (dlopen) so xbuild builds and runs without the device stack installed. Keep
// the layouts below in sync with the headers in vendor/simpleidevice/include.

struct sid_device;
struct sid_device_list;
struct sid_instproxy;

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
  int (*instproxy_new)(sid_device *, sid_instproxy **) = nullptr;
  void (*instproxy_free)(sid_instproxy *) = nullptr;
  int (*install_package)(sid_instproxy *, const char *, sid_log_cb, void *) = nullptr;
  int (*upgrade_package)(sid_instproxy *, const char *, sid_log_cb, void *) = nullptr;

  // zsign.h
  int (*zsign_sign)(const char *, const char *, const sid_zsign_options *) = nullptr;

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
