#ifndef XBUILD_APPLE_H
#define XBUILD_APPLE_H

#ifdef __cplusplus
extern "C" {
#endif

/// Apple platform name, or the host platform on non-Apple builds.
const char* xbuild_apple_platform(void);

/// Main bundle path. Empty on non-Apple builds.
const char* xbuild_apple_bundle_path(void);

/// Whether an Objective-C class is registered (used for optional device
/// frameworks that are loaded dynamically).
int xbuild_apple_class_exists(const char* name);

/// Autorelease pool management for code that crosses the C ABI.
void xbuild_apple_autoreleasepool_push(void);
void xbuild_apple_autoreleasepool_pop(void);

#ifdef __cplusplus
}
#endif

#endif
