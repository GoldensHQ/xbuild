#include "xbuild/security.h"

#include "simpleidevice_api.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace {

void write_error(char *err, size_t errlen, const std::string &message) {
  if (!err || errlen == 0) {
    return;
  }
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

bool has_value(const char *value) { return value && *value; }

// zsign signs an .app folder in place when the output path is empty. For an
// .ipa it needs a separate output archive, which we then move into place.
std::string temporary_ipa(const std::string &path) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return path + ".xbuild-" + std::to_string(stamp) + ".ipa";
}

}  // namespace

extern "C" int xbuild_app_sign(const char *app_path, const char *p12_path,
                               const char *password,
                               const char *provisioning_profile, char *err,
                               size_t errlen) {
  if (!has_value(app_path)) {
    write_error(err, errlen, "missing .app or .ipa path");
    return -1;
  }

  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.zsign_sign) {
    write_error(err, errlen,
                "simpleidevice signing (sid_zsign_sign) not found: build "
                "simpleidevice with zsign support, or point XBUILD_DEVICE_LIB "
                "at its dylib");
    return -1;
  }

  const bool adhoc = !has_value(p12_path) && !has_value(provisioning_profile);
  if (!adhoc && !has_value(p12_path)) {
    write_error(err, errlen, "missing --p12 identity (or pass --adhoc)");
    return -1;
  }
  // zsign always needs a provisioning profile for identity signing: it takes
  // the team id and entitlements from the profile.
  if (!adhoc && !has_value(provisioning_profile)) {
    write_error(err, errlen,
                "identity signing needs a provisioning profile (--profile); "
                "pass --adhoc to sign without one");
    return -1;
  }

  std::error_code ec;
  const bool is_dir = fs::is_directory(app_path, ec);
  ec.clear();
  const bool is_file = fs::is_regular_file(app_path, ec);
  if (!is_dir && !is_file) {
    write_error(err, errlen, std::string(app_path) + " is not an .app bundle or .ipa");
    return -1;
  }

  sid_zsign_options options{};
  options.pkey_file = has_value(p12_path) ? p12_path : nullptr;
  options.password = has_value(password) ? password : "";
  options.prov_file = has_value(provisioning_profile) ? provisioning_profile : nullptr;
  options.adhoc = adhoc ? 1 : 0;
  options.sha256_only = 1;

  std::string output;
  if (is_dir) {
    // Empty output path: sign the folder in place.
    output.clear();
  } else {
    output = temporary_ipa(app_path);
  }

  int status = sid.zsign_sign(app_path, output.c_str(), &options);
  if (status != 0) {
    write_error(err, errlen, sid.error());
    return status;
  }

  if (!output.empty()) {
    fs::remove(app_path, ec);
    if (ec) {
      write_error(err, errlen, "could not replace " + std::string(app_path) + ": " + ec.message());
      return -1;
    }
    fs::rename(output, app_path, ec);
    if (ec) {
      write_error(err, errlen, "could not move signed IPA into place: " + ec.message());
      return -1;
    }
  }
  return 0;
}

extern "C" int xbuild_app_sign_identity(const char *app_path, const char *cert_path,
                                         const char *key_path, const char *password,
                                         const char *provisioning_profile,
                                         const char *bundle_id, char *err,
                                         size_t errlen) {
  if (!has_value(app_path)) {
    write_error(err, errlen, "missing .app or .ipa path");
    return -1;
  }
  if (!has_value(cert_path) || !has_value(key_path)) {
    write_error(err, errlen, "missing certificate or private key");
    return -1;
  }
  if (!has_value(provisioning_profile)) {
    write_error(err, errlen, "missing provisioning profile");
    return -1;
  }

  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.zsign_sign) {
    write_error(err, errlen,
                "simpleidevice signing (sid_zsign_sign) not found");
    return -1;
  }

  std::error_code ec;
  const bool is_dir = fs::is_directory(app_path, ec);
  ec.clear();
  const bool is_file = fs::is_regular_file(app_path, ec);
  if (!is_dir && !is_file) {
    write_error(err, errlen, std::string(app_path) + " is not an .app bundle or .ipa");
    return -1;
  }

  sid_zsign_options options{};
  options.cert_file = cert_path;
  options.pkey_file = key_path;
  options.prov_file = provisioning_profile;
  options.password = has_value(password) ? password : "";
  options.bundle_id = has_value(bundle_id) ? bundle_id : nullptr;
  options.adhoc = 0;
  options.sha256_only = 1;

  std::string output;
  if (is_dir) {
    output.clear();
  } else {
    output = temporary_ipa(app_path);
  }

  int status = sid.zsign_sign(app_path, output.c_str(), &options);
  if (status != 0) {
    write_error(err, errlen, sid.error());
    return status;
  }

  if (!output.empty()) {
    fs::remove(app_path, ec);
    if (ec) {
      write_error(err, errlen, "could not replace " + std::string(app_path) + ": " + ec.message());
      return -1;
    }
    fs::rename(output, app_path, ec);
    if (ec) {
      write_error(err, errlen, "could not move signed IPA into place: " + ec.message());
      return -1;
    }
  }
  return 0;
}

extern "C" int xbuild_security_store(const char *service, const char *account,
                                     const char *secret) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.keyring_set || !has_value(service) || !has_value(account) || !secret) {
    return -2;
  }
  return sid.keyring_set(service, account, secret) == 0 ? 0 : -2;
}

extern "C" int xbuild_security_load(const char *service, const char *account,
                                    char *buf, size_t buflen) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.keyring_get || !has_value(service) || !has_value(account) || !buf ||
      buflen == 0) {
    return -1;
  }
  char *value = nullptr;
  if (sid.keyring_get(service, account, &value) != 0 || !value) {
    return -2;
  }
  const size_t length = std::strlen(value);
  const size_t n = length < buflen - 1 ? length : buflen - 1;
  std::memcpy(buf, value, n);
  buf[n] = '\0';
  if (sid.keyring_free_string) {
    sid.keyring_free_string(value);
  } else {
    std::free(value);
  }
  return static_cast<int>(n);
}

extern "C" int xbuild_security_delete(const char *service, const char *account) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.keyring_delete || !has_value(service) || !has_value(account)) {
    return -2;
  }
  return sid.keyring_delete(service, account) == 0 ? 0 : -2;
}

extern "C" int xbuild_security_constant_time_eq(const void *a, const void *b, size_t len) {
  if (!a || !b) {
    return 0;
  }
  const volatile unsigned char *left = static_cast<const volatile unsigned char *>(a);
  const volatile unsigned char *right = static_cast<const volatile unsigned char *>(b);
  unsigned char diff = 0;
  for (size_t i = 0; i < len; ++i) {
    diff |= left[i] ^ right[i];
  }
  return diff == 0 ? 1 : 0;
}

extern "C" const char *xbuild_security_backend(void) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  const char *backend = sid.keyring_backend ? sid.keyring_backend() : nullptr;
  return backend && *backend ? backend : "unavailable";
}
