#ifndef XBUILD_CORE_H
#define XBUILD_CORE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Backend version, owned by the library.
const char* xbuild_core_version(void);

/// Host platform name ("macOS", "iOS", "Linux", "Windows").
const char* xbuild_core_platform(void);

/// Inspect an .xcodeproj, SwiftPM package, or Cargo workspace.
/// Returns a newly allocated JSON string. Free with xbuild_free_string.
char* xbuild_project_inspect_json(const char* path);

/// Create a minimal SwiftUI Hello World project (`project.yml` plus a Swift
/// source) at `path`. Returns a newly allocated JSON object listing what was
/// written, or NULL on failure with a diagnostic in `err`.
char* xbuild_project_new_json(const char* path, const char* name, char* err,
                              size_t errlen);

/// Build a project. Writes a diagnostic into `err` on failure.
/// `sdk`, `destination` and `derived_data` may be NULL for defaults.
/// Returns 0 on success.
int xbuild_project_build(const char* path, const char* configuration,
                         const char* sdk, const char* destination,
                         const char* derived_data, char* err, size_t errlen);

/// Connected devices as a newly allocated JSON array. Free with xbuild_free_string.
char* xbuild_device_list_json(void);

/// Install a signed .ipa or .app at `app_path` onto the device identified by
/// `udid`, staging it through simpleidevice (AFC PublicStaging) and
/// installation_proxy. Returns 0 on success and writes a diagnostic into
/// `err` on failure.
int xbuild_device_install(const char* udid, const char* app_path,
                          char* err, size_t errlen);

/// Launch an installed app on the device identified by `udid` and detach.
/// Uses the RSD debug proxy on iOS 17+ and classic debugserver on older iOS.
/// Returns 0 on success and writes a diagnostic into `err` on failure.
int xbuild_device_launch(const char* udid, const char* bundle_id,
                         const char* const* app_args, size_t app_argc,
                         char* err, size_t errlen);

/// Free a string returned by this library.
void xbuild_free_string(char* value);

#ifdef __cplusplus
}
#endif

#endif
