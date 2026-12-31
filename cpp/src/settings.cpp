#include "xbuild/settings.h"

#include "json.h"
#include "settings.h"
#include "xip.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

std::string env(const char* name) {
  const char* value = std::getenv(name);
  return value && *value ? std::string(value) : std::string();
}

std::string home_dir() {
  std::string home = env("HOME");
  if (home.empty()) home = env("USERPROFILE");
  return home;
}

std::string trim(std::string value) {
  size_t begin = value.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return std::string();
  size_t end = value.find_last_not_of(" \t\r\n");
  return value.substr(begin, end - begin + 1);
}

std::string json_escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (unsigned char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

std::string shell_quote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'') {
      out += "'\\''";
    } else {
      out += c;
    }
  }
  out += "'";
  return out;
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::string();
  std::ostringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

bool write_file_atomic(const fs::path& path, const std::string& contents) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  fs::path tmp = path;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << contents;
    if (!out) return false;
  }
  fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::map<std::string, std::string> load_settings() {
  std::map<std::string, std::string> values;
  std::string text = read_file(xbuild::settings_file_path());
  if (text.empty()) return values;
  xbuild::Json root;
  xbuild::JsonParser parser(std::move(text));
  if (!parser.parse(root) || root.type != xbuild::Json::Object) return values;
  for (const auto& entry : root.object) {
    if (entry.second.type == xbuild::Json::String) {
      values[entry.first] = entry.second.text;
    } else if (entry.second.type == xbuild::Json::Number) {
      std::ostringstream number;
      number << entry.second.number;
      values[entry.first] = number.str();
    } else if (entry.second.type == xbuild::Json::Bool) {
      values[entry.first] = entry.second.boolean ? "true" : "false";
    }
  }
  return values;
}

std::string serialize_settings(const std::map<std::string, std::string>& values) {
  if (values.empty()) return "{}\n";
  std::string out = "{\n";
  size_t index = 0;
  for (const auto& entry : values) {
    out += "  \"" + json_escape(entry.first) + "\": \"" + json_escape(entry.second) + "\"";
    out += ++index == values.size() ? "\n" : ",\n";
  }
  out += "}\n";
  return out;
}

bool save_settings(const std::map<std::string, std::string>& values) {
  return write_file_atomic(xbuild::settings_file_path(), serialize_settings(values));
}

void set_error(char* err, size_t errlen, const std::string& message) {
  if (!err || errlen == 0) return;
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

int run(const std::string& command) {
  int status = std::system(command.c_str());
  if (status == -1) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

std::string lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

// Compare two SDK names by the numeric version they contain ("iPhoneOS26.5.sdk"
// newer than "iPhoneOS18.0.sdk"), falling back to a plain string order.
bool newer_sdk(const std::string& a, const std::string& b) {
  auto version = [](const std::string& name) {
    std::vector<long> parts;
    std::string digits;
    bool started = false;
    for (size_t i = 0; i < name.size(); ++i) {
      char c = name[i];
      if (std::isdigit(static_cast<unsigned char>(c))) {
        digits += c;
        started = true;
      } else if (started) {
        parts.push_back(std::strtol(digits.c_str(), nullptr, 10));
        digits.clear();
        started = false;
        if (c == '.') {
          // keep collecting the next component
        } else {
          break;
        }
      }
    }
    if (!digits.empty()) parts.push_back(std::strtol(digits.c_str(), nullptr, 10));
    return parts;
  };
  std::vector<long> va = version(a), vb = version(b);
  if (va != vb) {
    size_t n = std::max(va.size(), vb.size());
    for (size_t i = 0; i < n; ++i) {
      long x = i < va.size() ? va[i] : 0;
      long y = i < vb.size() ? vb[i] : 0;
      if (x != y) return x > y;
    }
  }
  return a > b;
}

std::string sdk_key_for(const std::string& name) {
  std::string n = lower(name);
  if (n.rfind("iphoneos", 0) == 0) return "sdk.ios";
  if (n.rfind("appletvos", 0) == 0) return "sdk.tvos";
  if (n.rfind("watchos", 0) == 0) return "sdk.watchos";
  if (n.rfind("macosx", 0) == 0) return "sdk.macos";
  if (n.rfind("xros", 0) == 0) return "sdk.xros";
  if (n.rfind("iphonesimulator", 0) == 0) return "sdk.ios.simulator";
  if (n.rfind("appletvsimulator", 0) == 0) return "sdk.tvos.simulator";
  if (n.rfind("watchsimulator", 0) == 0) return "sdk.watchos.simulator";
  std::string key = "sdk.";
  for (char c : n) {
    if (c == '.') break;
    key += std::isalnum(static_cast<unsigned char>(c)) ? c : '-';
  }
  return key;
}

std::string platform_for(const std::string& name) {
  std::string n = lower(name);
  if (n.rfind("iphoneos", 0) == 0) return "ios";
  if (n.rfind("appletvos", 0) == 0) return "tvos";
  if (n.rfind("watchos", 0) == 0) return "watchos";
  if (n.rfind("macosx", 0) == 0) return "macos";
  if (n.rfind("xros", 0) == 0) return "xros";
  return "unknown";
}

std::vector<fs::path> find_sdk_dirs(const fs::path& root) {
  std::vector<fs::path> found;
  std::error_code ec;
  if (!fs::is_directory(root, ec)) return found;
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  for (; it != end && !ec; it.increment(ec)) {
    if (it->is_symlink(ec) || !it->is_directory(ec)) continue;
    if (it->path().extension() == ".sdk") {
      found.push_back(it->path());
      it.disable_recursion_pending();
    }
  }
  return found;
}

bool move_or_copy(const fs::path& from, const fs::path& to, std::error_code& ec) {
  fs::rename(from, to, ec);
  if (!ec) return true;
  ec.clear();
  fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
  if (ec) return false;
  fs::remove_all(from, ec);
  return true;
}

std::string json_array(const std::vector<std::string>& values) {
  std::string out = "[";
  for (size_t i = 0; i < values.size(); ++i) {
    if (i) out += ",";
    out += "\"" + json_escape(values[i]) + "\"";
  }
  out += "]";
  return out;
}

std::string installed_sdks_json() {
  std::map<std::string, std::string> values = load_settings();
  std::vector<std::string> names;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(xbuild::settings_sdk_dir(), ec)) {
    if (entry.is_directory(ec) && entry.path().extension() == ".sdk") {
      names.push_back(entry.path().filename().string());
    }
  }
  std::sort(names.begin(), names.end(), newer_sdk);
  std::string out = "[";
  for (size_t i = 0; i < names.size(); ++i) {
    if (i) out += ",";
    fs::path path = fs::path(xbuild::settings_sdk_dir()) / names[i];
    std::string key = sdk_key_for(names[i]);
    std::string configured = values.count(key) ? values[key] : std::string();
    out += "{\"name\":\"" + json_escape(names[i]) + "\",\"platform\":\"" +
           platform_for(names[i]) + "\",\"path\":\"" + json_escape(path.string()) +
           "\",\"key\":\"" + json_escape(key) + "\",\"active\":" +
           (configured == path.string() ? "true" : "false") + "}";
  }
  out += "]";
  return out;
}

}  // namespace

namespace xbuild {

std::string settings_file_path() {
  std::string override_dir = env("XBUILD_SETTINGS_DIR");
  if (!override_dir.empty()) return (fs::path(override_dir) / "settings.json").string();
#if defined(__APPLE__)
  std::string appleHome = home_dir();
  if (!appleHome.empty()) {
    return (fs::path(appleHome) / "Library/Application Support/xbuild/settings.json").string();
  }
#elif defined(_WIN32)
  std::string appdata = env("APPDATA");
  if (!appdata.empty()) return (fs::path(appdata) / "xbuild/settings.json").string();
#endif
  std::string xdg = env("XDG_CONFIG_HOME");
  if (!xdg.empty()) return (fs::path(xdg) / "xbuild/settings.json").string();
  std::string home = home_dir();
  if (!home.empty()) return (fs::path(home) / ".config/xbuild/settings.json").string();
  return (fs::temp_directory_path() / "xbuild-settings.json").string();
}

std::string settings_signing_dir() {
  std::string override_dir = env("XBUILD_SIGNING_DIR");
  if (!override_dir.empty()) return override_dir;
#if defined(__APPLE__)
  std::string appleHome = home_dir();
  if (!appleHome.empty()) {
    return (fs::path(appleHome) / "Library/Application Support/xbuild/signing").string();
  }
#elif defined(_WIN32)
  std::string local = env("LOCALAPPDATA");
  if (!local.empty()) return (fs::path(local) / "xbuild/signing").string();
#endif
  std::string xdg = env("XDG_DATA_HOME");
  if (!xdg.empty()) return (fs::path(xdg) / "xbuild/signing").string();
  std::string home = home_dir();
  if (!home.empty()) return (fs::path(home) / ".local/share/xbuild/signing").string();
  return (fs::temp_directory_path() / "xbuild-signing").string();
}

std::string settings_sdk_dir() {
  std::string override_dir = env("XBUILD_SDK_DIR");
  if (!override_dir.empty()) return override_dir;
#if defined(__APPLE__)
  std::string appleHome = home_dir();
  if (!appleHome.empty()) {
    return (fs::path(appleHome) / "Library/Application Support/xbuild/SDKs").string();
  }
#elif defined(_WIN32)
  std::string local = env("LOCALAPPDATA");
  if (!local.empty()) return (fs::path(local) / "xbuild/SDKs").string();
#endif
  std::string xdg = env("XDG_DATA_HOME");
  if (!xdg.empty()) return (fs::path(xdg) / "xbuild/sdks").string();
  std::string home = home_dir();
  if (!home.empty()) return (fs::path(home) / ".local/share/xbuild/sdks").string();
  return (fs::temp_directory_path() / "xbuild-sdks").string();
}

bool settings_get(const std::string& key, std::string& out) {
  std::map<std::string, std::string> values = load_settings();
  auto it = values.find(key);
  if (it == values.end() || it->second.empty()) return false;
  out = it->second;
  return true;
}

bool settings_set(const std::string& key, const std::string& value) {
  if (key.empty()) return false;
  std::map<std::string, std::string> values = load_settings();
  values[key] = value;
  return save_settings(values);
}

bool settings_unset(const std::string& key) {
  std::map<std::string, std::string> values = load_settings();
  if (!values.erase(key)) return true;
  return save_settings(values);
}

}  // namespace xbuild

extern "C" const char* xbuild_settings_path(void) {
  static std::string path = xbuild::settings_file_path();
  return path.c_str();
}

extern "C" const char* xbuild_settings_sdk_dir(void) {
  static std::string dir = xbuild::settings_sdk_dir();
  return dir.c_str();
}

extern "C" const char* xbuild_settings_signing_dir(void) {
  static std::string dir = xbuild::settings_signing_dir();
  return dir.c_str();
}

extern "C" char* xbuild_settings_json(void) {
  std::string out = serialize_settings(load_settings());
  char* result = static_cast<char*>(std::malloc(out.size() + 1));
  if (!result) return nullptr;
  std::memcpy(result, out.c_str(), out.size() + 1);
  return result;
}

extern "C" int xbuild_settings_get(const char* key, char* buf, size_t buflen) {
  if (!key || !buf || buflen == 0) return -1;
  std::string value;
  if (!xbuild::settings_get(key, value)) return -1;
  if (value.size() + 1 > buflen) return -1;
  std::memcpy(buf, value.c_str(), value.size() + 1);
  return static_cast<int>(value.size());
}

extern "C" int xbuild_settings_set(const char* key, const char* value) {
  if (!key || !value) return -1;
  return xbuild::settings_set(key, value) ? 0 : -2;
}

extern "C" int xbuild_settings_unset(const char* key) {
  if (!key) return -1;
  return xbuild::settings_unset(key) ? 0 : -2;
}

extern "C" char* xbuild_sdk_extract_json(const char* archive, char* err, size_t errlen) {
  if (!archive || !*archive) {
    set_error(err, errlen, "missing SDK archive path");
    return nullptr;
  }
  fs::path source = fs::absolute(archive);
  std::error_code ec;
  if (!fs::exists(source, ec)) {
    set_error(err, errlen, "no such file or directory: " + source.string());
    return nullptr;
  }

  fs::path sdkDir = xbuild::settings_sdk_dir();
  fs::create_directories(sdkDir, ec);
  // Extract inside the SDK directory, not /tmp: a full Xcode XIP is larger than
  // the usual tmpfs, and keeping work on the destination filesystem also turns
  // the final install into a rename instead of a copy.
  fs::path work = sdkDir / (".xbuild-sdk-extract-" + std::to_string(::getpid()));
  fs::remove_all(work, ec);
  fs::create_directories(work, ec);

  std::vector<fs::path> candidates;
  std::string name = source.filename().string();
  std::string lowered = lower(name);

  auto cleanup = [&]() {
    std::error_code ignored;
    fs::remove_all(work, ignored);
  };

  if (fs::is_directory(source, ec)) {
    if (source.extension() == ".sdk") {
      candidates.push_back(source);
    } else {
      candidates = find_sdk_dirs(source);
    }
  } else if (source.extension() == ".xip" || lowered.size() > 4 &&
                                                      lowered.compare(lowered.size() - 4, 4, ".xip") == 0) {
#if defined(__APPLE__)
    std::string cmd = "/usr/bin/xip --expand " + shell_quote(source.string()) + " --output " +
                      shell_quote(work.string());
    if (run(cmd) != 0) {
      // Older xip releases expand in place; retry with the working directory set.
      std::string fallback = "cd " + shell_quote(work.string()) + " && /usr/bin/xip --expand " +
                             shell_quote(source.string());
      if (run(fallback) != 0) {
        cleanup();
        set_error(err, errlen, "xip could not expand " + source.string());
        return nullptr;
      }
    }
#elif defined(XBUILD_HAVE_XIP_EXTRACTOR)
    std::string extract_error;
    if (!xbuild::extract_xip(source, work, extract_error)) {
      cleanup();
      set_error(err, errlen,
                "could not expand " + source.string() + ": " + extract_error);
      return nullptr;
    }
#else
    cleanup();
    set_error(err, errlen,
              ".xip archives need Apple's xip tool (macOS); extract the archive first and pass "
              "the .sdk directory");
    return nullptr;
#endif
    candidates = find_sdk_dirs(work);
  } else if (lowered.size() > 4 && lowered.compare(lowered.size() - 4, 4, ".zip") == 0) {
#if defined(__APPLE__)
    std::string cmd = "/usr/bin/ditto -x -k " + shell_quote(source.string()) + " " +
                      shell_quote(work.string());
#else
    std::string cmd = "unzip -q -o " + shell_quote(source.string()) + " -d " +
                      shell_quote(work.string());
#endif
    if (run(cmd) != 0) {
      cleanup();
      set_error(err, errlen, "could not unzip " + source.string());
      return nullptr;
    }
    candidates = find_sdk_dirs(work);
  } else {
    std::string cmd = "tar -xf " + shell_quote(source.string()) + " -C " + shell_quote(work.string());
    if (run(cmd) != 0) {
      cleanup();
      set_error(err, errlen,
                "unsupported SDK archive (use .xip, .zip or .tar.*): " + source.string());
      return nullptr;
    }
    candidates = find_sdk_dirs(work);
  }

  if (candidates.empty()) {
    cleanup();
    set_error(err, errlen, "no .sdk directory found in " + source.string());
    return nullptr;
  }

  // Install the newest build of each platform and record it in settings.
  std::map<std::string, fs::path> newest;
  for (const fs::path& candidate : candidates) {
    std::string sdkName = candidate.filename().string();
    std::string key = sdk_key_for(sdkName);
    auto it = newest.find(key);
    if (it == newest.end() || newer_sdk(sdkName, it->second.filename().string())) {
      newest[key] = candidate;
    }
  }

  std::vector<std::string> installed;
  std::string active;
  std::string activeKey;
  for (const auto& entry : newest) {
    const std::string& key = entry.first;
    fs::path candidate = entry.second;
    fs::path target = sdkDir / candidate.filename();
    if (fs::exists(target, ec)) {
      fs::remove_all(target, ec);
    }
    if (fs::is_directory(candidate, ec)) {
      std::error_code moveError;
      bool moved = false;
      if (lower(candidate.string()).rfind(lower(work.string()), 0) == 0) {
        moved = move_or_copy(candidate, target, moveError);
      } else {
        moveError.clear();
        fs::create_directory_symlink(candidate, target, moveError);
        moved = !moveError;
      }
      if (!moved) {
        set_error(err, errlen, "could not install " + candidate.string());
        cleanup();
        return nullptr;
      }
    }
    // Keep the newest SDK of a platform active when an older one is added.
    std::string configured;
    std::string configuredName;
    if (xbuild::settings_get(key, configured)) {
      configuredName = fs::path(configured).filename().string();
    }
    bool replacesActive = configuredName.empty() || !fs::exists(configured, ec) ||
                          !newer_sdk(configuredName, target.filename().string());
    if (replacesActive && !xbuild::settings_set(key, target.string())) {
      set_error(err, errlen, "could not write " + xbuild::settings_file_path());
      cleanup();
      return nullptr;
    }
    installed.push_back(target.string());
    if (key == "sdk.ios") activeKey = key;
  }
  cleanup();

  if (!xbuild::settings_get("sdk.ios", active) && !installed.empty()) {
    active = installed.front();
  }
  if (activeKey.empty() && !newest.empty()) activeKey = newest.begin()->first;

  std::string out = "{\"installed\":" + json_array(installed) + ",\"active\":\"" +
                    json_escape(active) + "\",\"key\":\"" + json_escape(activeKey) +
                    "\",\"sdkDir\":\"" + json_escape(sdkDir.string()) + "\"}";
  char* result = static_cast<char*>(std::malloc(out.size() + 1));
  if (!result) {
    set_error(err, errlen, "out of memory");
    return nullptr;
  }
  std::memcpy(result, out.c_str(), out.size() + 1);
  return result;
}

extern "C" char* xbuild_sdk_list_json(void) {
  std::string out = installed_sdks_json();
  char* result = static_cast<char*>(std::malloc(out.size() + 1));
  if (!result) return nullptr;
  std::memcpy(result, out.c_str(), out.size() + 1);
  return result;
}
