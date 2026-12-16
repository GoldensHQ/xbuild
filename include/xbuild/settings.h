#ifndef XBUILD_SETTINGS_H
#define XBUILD_SETTINGS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Path of the settings file
/// (macOS: ~/Library/Application Support/xbuild/settings.json,
///  Linux: $XDG_CONFIG_HOME/xbuild/settings.json or ~/.config/xbuild/settings.json,
///  Windows: %APPDATA%/xbuild/settings.json).
const char* xbuild_settings_path(void);

/// Directory that holds SDKs installed with `xbuild sdk install`.
const char* xbuild_settings_sdk_dir(void);

/// Directory that holds signing materials (certificates/keys/profiles).
/// Defaults to a per-user data directory; override with XBUILD_SIGNING_DIR.
const char* xbuild_settings_signing_dir(void);

/// The whole settings document as a newly allocated JSON object.
/// Free with xbuild_free_string.
char* xbuild_settings_json(void);

/// Read one setting into `buf` (NUL terminated). Returns its length, or < 0
/// when the key is missing or the buffer is too small.
int xbuild_settings_get(const char* key, char* buf, size_t buflen);

/// Write one setting. Returns 0 on success.
int xbuild_settings_set(const char* key, const char* value);

/// Remove one setting (missing keys are not an error). Returns 0 on success.
int xbuild_settings_unset(const char* key);

/// Extract an SDK archive (.xip, .zip, .tar/.tar.gz/.tar.xz/.tar.bz2) into the
/// managed SDK directory and record it in settings (for example
/// `sdk.ios` for an iPhoneOS SDK). A path to an existing `.sdk` directory is
/// linked instead of copied. Returns a newly allocated JSON object describing
/// what was installed, or NULL on failure with a diagnostic in `err`.
char* xbuild_sdk_extract_json(const char* archive, char* err, size_t errlen);

/// SDKs installed in the managed SDK directory, as a newly allocated JSON
/// array. Free with xbuild_free_string.
char* xbuild_sdk_list_json(void);

#ifdef __cplusplus
}
#endif

#endif
