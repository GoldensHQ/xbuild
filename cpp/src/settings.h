#pragma once

#include <string>

namespace xbuild {

/// Settings file (JSON object of string values).
std::string settings_file_path();

/// Directory holding SDKs installed through the settings.
std::string settings_sdk_dir();

/// Look up one key. Returns false when it is not set.
bool settings_get(const std::string& key, std::string& out);

/// Write one key. Returns false when the file cannot be written.
bool settings_set(const std::string& key, const std::string& value);

/// Remove one key. Returns false only on I/O errors.
bool settings_unset(const std::string& key);

}  // namespace xbuild
