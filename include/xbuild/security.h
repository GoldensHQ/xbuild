#ifndef XBUILD_SECURITY_H
#define XBUILD_SECURITY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Store a secret. Returns 0 on success.
int xbuild_security_store(const char* service, const char* account,
                          const char* secret);

/// Load a secret into `buf` (NUL terminated). Returns the length, or < 0.
int xbuild_security_load(const char* service, const char* account,
                         char* buf, size_t buflen);

/// Delete a secret. Returns 0 on success.
int xbuild_security_delete(const char* service, const char* account);

/// Constant-time comparison. Returns 1 when equal.
int xbuild_security_constant_time_eq(const void* a, const void* b, size_t len);

/// Name of the backing store ("macos-keychain" or "file-0600").
const char* xbuild_security_backend(void);

/// Signs the .app at `app_path` in place with the PKCS#12 identity at
/// `p12_path` (opened with `password`). When `provisioning_profile` is not
/// NULL it is embedded as `embedded.mobileprovision` and its entitlements are
/// applied to the main bundle. Returns 0 on success and writes a diagnostic
/// into `err` on failure.
int xbuild_app_sign(const char* app_path, const char* p12_path,
                    const char* password, const char* provisioning_profile,
                    char* err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
