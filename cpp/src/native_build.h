#pragma once

#include <cstddef>

/// Build an .xcodeproj without Xcode: parse the project, compile Swift/ObjC/C
/// with the installed command-line toolchain and the iOS SDK, and assemble the
/// app bundle. Writes a diagnostic into `err` on failure.
int xbuild_xcodeproj_build_native(const char* projectPath, const char* configuration,
                                  const char* sdk, const char* derivedData,
                                  char* err, size_t errlen);

/// Build a XcodeGen project.yml without Xcode or the xcodegen binary. Parses
/// the spec, expands sources/resources, and uses the same native toolchain
/// path as the .xcodeproj builder.
int xbuild_xcodegen_build_native(const char* specPath, const char* configuration,
                                 const char* sdk, const char* derivedData,
                                 char* err, size_t errlen);
