#pragma once

#include <cstddef>
#include <string>

/// Compile a .xcstrings string catalog into the bundle's language folders:
/// `<lang>.lproj/<catalog>.strings` and, for plural variations,
/// `<lang>.lproj/<catalog>.stringsdict`.
int xbuild_compile_string_catalog(const std::string& catalogPath,
                                  const std::string& bundleDir,
                                  char* err, size_t errlen);
