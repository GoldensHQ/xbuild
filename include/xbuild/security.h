#ifndef XBUILD_SECURITY_H
#define XBUILD_SECURITY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Store a secret in the system keyring provided by simpleidevice.
/// Returns 0 on success.
int xbuild_security_store(const char* service, const char* account,
                          const char* secret);

/// Load a secret into `buf` (NUL terminated) from simpleidevice's keyring.
/// Returns the length, or < 0 on failure.
int xbuild_security_load(const char* service, const char* account,
                         char* buf, size_t buflen);

/// Delete a secret from simpleidevice's keyring. Returns 0 on success.
int xbuild_security_delete(const char* service, const char* account);

/// Constant-time comparison. Returns 1 when equal.
int xbuild_security_constant_time_eq(const void* a, const void* b, size_t len);

/// Keyring backend used by simpleidevice ("libsecret", "keychain", "wincred")
/// or "unavailable" when this build has no backend.
const char* xbuild_security_backend(void);

/// Signs the .app bundle or .ipa at `app_path` in place using simpleidevice's
/// zsign engine. `p12_path` is opened with `password`; when a provisioning
/// profile is given it is embedded and its entitlements are applied. With both
/// `p12_path` and `provisioning_profile` NULL an ad-hoc signature is produced.
/// Returns 0 on success and writes a diagnostic into `err` on failure.
int xbuild_app_sign(const char* app_path, const char* p12_path,
                    const char* password, const char* provisioning_profile,
                    char* err, size_t errlen);

/// Sign using a separate certificate (PEM) and private key (PEM) instead of a
/// PKCS#12 bundle. Used by the free-account (Apple ID) flow.
int xbuild_app_sign_identity(const char *app_path, const char *cert_path,
                          const char *key_path, const char *password,
                          const char *provisioning_profile,
                          const char *bundle_id, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
