#pragma once

#include <filesystem>
#include <string>

namespace xbuild {

bool extract_xip(const std::filesystem::path& archive,
                 const std::filesystem::path& destination,
                 std::string& error);

}  // namespace xbuild
