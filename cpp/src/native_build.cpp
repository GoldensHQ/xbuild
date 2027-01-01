// Native .xcodeproj build path: no Xcode.app, no xcodebuild.
//
// Parses the old-style property list that Xcode writes as project.pbxproj,
// merges project and target build settings, then compiles Swift/Objective-C/C
// with the command-line toolchain against the chosen iOS SDK and assembles the
// product bundle. It supports the constructs Henge uses: application and app
// extension targets, source/resource/shell-script phases, framework and
// library search paths, bridging headers and target dependencies.

#include "native_build.h"

#include "json.h"
#include "settings.h"
#include "string_catalog.h"
#include "yaml.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

struct Val {
  enum Type { String, Dict, Array } type = String;
  std::string text;
  std::map<std::string, Val> dict;
  std::vector<Val> array;
};

struct Parser {
  const std::string& src;
  size_t pos = 0;
  explicit Parser(const std::string& s) : src(s) {}

  void skip() {
    for (;;) {
      while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
      if (pos + 1 < src.size() && src[pos] == '/' && src[pos + 1] == '*') {
        pos += 2;
        while (pos + 1 < src.size() && !(src[pos] == '*' && src[pos + 1] == '/')) ++pos;
        pos += 2;
        continue;
      }
      if (pos + 1 < src.size() && src[pos] == '/' && src[pos + 1] == '/') {
        while (pos < src.size() && src[pos] != '\n') ++pos;
        continue;
      }
      break;
    }
  }

  bool eof() const { return pos >= src.size(); }

  std::string bare() {
    size_t start = pos;
    while (pos < src.size()) {
      char c = src[pos];
      if (std::isspace(static_cast<unsigned char>(c)) || c == ',' || c == ';' ||
          c == '=' || c == '(' || c == ')' || c == '{' || c == '}')
        break;
      ++pos;
    }
    return src.substr(start, pos - start);
  }

  std::string quoted() {
    ++pos;  // opening quote
    std::string out;
    while (pos < src.size() && src[pos] != '"') {
      if (src[pos] == '\\' && pos + 1 < src.size()) {
        ++pos;
        switch (src[pos]) {
          case 'n': out += '\n'; break;
          case 't': out += '\t'; break;
          case 'r': out += '\r'; break;
          default: out += src[pos]; break;
        }
        ++pos;
      } else {
        out += src[pos++];
      }
    }
    if (pos < src.size()) ++pos;  // closing quote
    return out;
  }

  bool expect(char c) {
    skip();
    if (pos < src.size() && src[pos] == c) {
      ++pos;
      return true;
    }
    return false;
  }

  Val value() {
    skip();
    Val v;
    if (pos < src.size() && src[pos] == '{') {
      ++pos;
      v.type = Val::Dict;
      for (;;) {
        skip();
        if (pos >= src.size() || src[pos] == '}') break;
        std::string key = (src[pos] == '"') ? quoted() : bare();
        if (!expect('=')) break;
        v.dict[key] = value();
        expect(';');
      }
      expect('}');
      return v;
    }
    if (pos < src.size() && src[pos] == '(') {
      ++pos;
      v.type = Val::Array;
      for (;;) {
        skip();
        if (pos >= src.size() || src[pos] == ')') break;
        v.array.push_back(value());
        skip();
        if (pos < src.size() && src[pos] == ',') ++pos;
      }
      expect(')');
      return v;
    }
    if (pos < src.size() && src[pos] == '"') {
      v.text = quoted();
      return v;
    }
    v.text = bare();
    return v;
  }
};

const Val* member(const Val& v, const std::string& key) {
  if (v.type != Val::Dict) return nullptr;
  auto it = v.dict.find(key);
  return it == v.dict.end() ? nullptr : &it->second;
}

std::string str(const Val* v) {
  return v && v->type == Val::String ? v->text : std::string();
}

std::string quote(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') out += "'\\''";
    else out += c;
  }
  out += "'";
  return out;
}

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write_file(const fs::path& p, const std::string& data) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << data;
}

bool has(const std::string& s, const std::string& needle) {
  return s.find(needle) != std::string::npos;
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
  if (from.empty()) return;
  size_t at = 0;
  while ((at = s.find(from, at)) != std::string::npos) {
    s.replace(at, from.size(), to);
    at += to.size();
  }
}

using Settings = std::map<std::string, std::vector<std::string>>;

std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) out += sep;
    out += v[i];
  }
  return out;
}

std::string expand(std::string s, const Settings& settings,
                   const std::map<std::string, std::string>& builtins) {
  for (int round = 0; round < 12 && has(s, "$("); ++round) {
    size_t start = s.find("$(");
    size_t end = s.find(')', start);
    if (end == std::string::npos) break;
    std::string name = s.substr(start + 2, end - start - 2);
    std::string value;
    if (name == "inherited") {
      value = "";
    } else {
      auto b = builtins.find(name);
      if (b != builtins.end()) {
        value = b->second;
      } else {
        auto it = settings.find(name);
        if (it != settings.end() && !it->second.empty()) {
          value = join(it->second, " ");
        }
      }
    }
    s.replace(start, end - start + 1, value);
  }
  return s;
}

std::vector<std::string> values(const Settings& s, const std::string& key,
                                const std::map<std::string, std::string>& builtins) {
  std::vector<std::string> out;
  auto it = s.find(key);
  if (it == s.end()) return out;
  for (const auto& v : it->second) out.push_back(expand(v, s, builtins));
  return out;
}

std::string scalar(const Settings& s, const std::string& key,
                   const std::map<std::string, std::string>& builtins) {
  auto v = values(s, key, builtins);
  return v.empty() ? std::string() : v.front();
}

bool is_yes(const Settings& s, const std::string& key,
            const std::map<std::string, std::string>& b) {
  std::string v = scalar(s, key, b);
  return v == "YES" || v == "1" || v == "true";
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string strip_quotes(std::string s) {
  s = trim(s);
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
  return s;
}

std::vector<std::string> resolve_paths(const std::vector<std::string>& in, const fs::path& base) {
  std::vector<std::string> out;
  for (const auto& raw : in) {
    std::string p = strip_quotes(raw);
    if (p.empty()) continue;
    fs::path path(p);
    if (path.is_relative()) path = base / path;
    if (path.extension() == ".xcframework") {
      fs::path slice = path / "ios-arm64";
      if (fs::exists(slice)) path = slice;
    }
    out.push_back(path.string());
    // A search path such as "deps" may hold .xcframework bundles; add their
    // iOS slices so swiftc can find the module and the linker the binary.
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
      for (const auto& entry : fs::directory_iterator(path, ec)) {
        if (entry.path().extension() != ".xcframework") continue;
        fs::path slice = entry.path() / "ios-arm64";
        if (fs::exists(slice)) out.push_back(slice.string());
      }
    }
  }
  return out;
}

int run(const std::string& command, const fs::path& cwd) {
  std::string full = "cd " + quote(cwd.string()) + " && " + command;
  return std::system(full.c_str());
}

struct Project {
  fs::path bundle;
  fs::path dir;
  Val root;
  const Val* objects = nullptr;
  std::string projectId;
  const Val* project = nullptr;
  std::string language = "en";
  std::string mainGroup;
  std::map<std::string, fs::path> filePaths;
  std::vector<std::string> targetIds;
  Settings projectSettings;
  // Project-level `packages:` entries: package name -> directory on disk.
  std::map<std::string, fs::path> packages;
};

void walk_group(const Val& objects, const std::string& id, const fs::path& base,
                std::map<std::string, fs::path>& paths, std::set<std::string>& seen) {
  if (!seen.insert(id).second) return;
  const Val* obj = member(objects, id);
  if (!obj) return;
  std::string isa = str(member(*obj, "isa"));
  std::string path = str(member(*obj, "path"));
  std::string tree = str(member(*obj, "sourceTree"));
  fs::path here = base;
  if (!path.empty()) {
    if (path[0] == '/') here = path;
    else if (tree == "SOURCE_ROOT") here = base / path;
    else here = base / path;
  }
  if (isa == "PBXFileReference") {
    paths[id] = here;
    return;
  }
  const Val* children = member(*obj, "children");
  if (children && children->type == Val::Array) {
    for (const auto& child : children->array) {
      if (child.type == Val::String) walk_group(objects, child.text, here, paths, seen);
    }
  }
}

Settings load_settings(const Val& objects, const std::string& listId,
                       const std::string& configuration,
                       const Settings& inherited) {
  Settings out = inherited;
  const Val* list = member(objects, listId);
  if (!list) return out;
  const Val* configs = member(*list, "buildConfigurations");
  if (!configs) return out;
  const Val* chosen = nullptr;
  for (const auto& c : configs->array) {
    const Val* cfg = member(objects, c.text);
    if (cfg && str(member(*cfg, "name")) == configuration) chosen = cfg;
  }
  if (!chosen && !configs->array.empty()) chosen = member(objects, configs->array.front().text);
  if (!chosen) return out;
  const Val* settings = member(*chosen, "buildSettings");
  if (!settings || settings->type != Val::Dict) return out;
  for (const auto& kv : settings->dict) {
    std::vector<std::string> vals;
    if (kv.second.type == Val::Array) {
      for (const auto& item : kv.second.array) {
        if (item.type == Val::String) vals.push_back(item.text);
      }
    } else if (kv.second.type == Val::String) {
      vals.push_back(kv.second.text);
    }
    out[kv.first] = vals;
  }
  return out;
}

std::string darwin_sdk_bundle() {
  if (const char* env = std::getenv("XBUILD_DARWIN_SDK")) {
    if (env && *env && fs::exists(env)) return std::string(env);
  }
  const char* cfg = std::getenv("XDG_CONFIG_HOME");
  fs::path base;
  if (cfg && *cfg) base = fs::path(cfg) / "swiftpm";
  else if (const char* home = std::getenv("HOME")) base = fs::path(home) / ".swiftpm";
  else return std::string();
  for (const char* name : {"darwin.artifactbundle", "darwin.xtoolsdk"}) {
    fs::path bundle = base / "swift-sdks" / name;
    if (fs::exists(bundle / "swift-sdk.json")) return bundle.string();
  }
  return std::string();
}

// Swift stdlib that matches the iPhoneOS SDK. On Linux the SDK alone has no
// compiler-compatible stdlib, so builds take it from the Darwin SDK bundle
// (xtool's swift-sdk directory) when one is installed.
std::string swift_resource_dir() {
  std::string bundle = darwin_sdk_bundle();
  if (bundle.empty()) {
    // Common xtool location.
    if (const char* home = std::getenv("HOME")) {
      fs::path fallback = fs::path(home) / ".swiftpm" / "swift-sdks" / "darwin.xtoolsdk";
      if (fs::exists(fallback / "swift-sdk.json")) bundle = fallback.string();
    }
  }
  if (bundle.empty()) return std::string();
  fs::path rd = fs::path(bundle) / "Developer" / "Toolchains" /
                "XcodeDefault.xctoolchain" / "usr" / "lib" / "swift";
  if (!fs::exists(rd)) return std::string();
  return rd.string();
}

// Links Mach-O for iOS on a Linux host. The SDK is built for arm64e/arm64e.x1
// symbol tables, which older LLD builds reject, so the newest ld64.lld that is
// installed is picked instead of whichever one happens to be on PATH first.
std::string find_ld64() {
  std::vector<std::string> candidates;
  if (const char* env = std::getenv("XBUILD_LD64")) {
    if (*env) candidates.push_back(env);
  }
  std::string bundle = darwin_sdk_bundle();
  if (!bundle.empty()) candidates.push_back(bundle + "/toolset/bin/ld64.lld");
  // Locations used by scripts/prepare-xbuild.sh when no Darwin SDK bundle is
  // present (user-local install).
  if (const char* home = std::getenv("HOME")) {
    candidates.push_back(std::string(home) + "/.local/bin/ld64.lld");
    candidates.push_back(std::string(home) + "/.local/share/xbuild/bin/ld64.lld");
  }
  candidates.push_back("/usr/bin/ld64.lld");
  candidates.push_back("/usr/local/bin/ld64.lld");
  std::string best;
  int bestMajor = 0;
  for (const auto& candidate : candidates) {
    std::error_code ec;
    if (!fs::exists(candidate, ec)) continue;
    FILE* pipe = popen((quote(candidate) + " --version 2>/dev/null").c_str(), "r");
    if (!pipe) continue;
    std::string output;
    char buffer[256];
    while (fgets(buffer, sizeof(buffer), pipe)) output += buffer;
    pclose(pipe);
    size_t at = output.find("LLD ");
    int major = at == std::string::npos ? 0 : std::atoi(output.c_str() + at + 4);
    if (major > bestMajor) {
      bestMajor = major;
      best = candidate;
    }
  }
  return best;
}

void prepare_toolchain() {
  std::string bundle = darwin_sdk_bundle();
  if (bundle.empty()) return;
  fs::path toolset = fs::path(bundle) / "toolset" / "bin";
  if (!fs::exists(toolset)) return;
  const char* path = std::getenv("PATH");
  std::string newpath = toolset.string();
  if (path && *path) newpath += ":" + std::string(path);
  setenv("PATH", newpath.c_str(), 1);
  if (!std::getenv("XBUILD_TOOLCHAIN")) setenv("XBUILD_TOOLCHAIN", toolset.string().c_str(), 0);
  fs::path platforms = fs::path(bundle) / "Developer" / "Platforms";
  if (fs::exists(platforms) && !std::getenv("XCODE_EXTRA_PLATFORM_FOLDERS"))
    setenv("XCODE_EXTRA_PLATFORM_FOLDERS", platforms.string().c_str(), 0);
}

std::string find_sdk(const std::string& requested, const fs::path& cwd) {
  if (!requested.empty()) {
    fs::path p(requested);
    if (fs::exists(p)) return fs::absolute(p).string();
  }
  if (const char* env = std::getenv("XBUILD_SDK")) {
    if (*env && fs::exists(env)) return fs::absolute(env).string();
  }
  // SDKs installed with `xbuild sdk install` are recorded in settings.
  std::string configured;
  if (xbuild::settings_get("sdk.ios", configured) && !configured.empty() &&
      fs::exists(configured)) {
    return fs::absolute(configured).string();
  }
  // xtool's Darwin SDK bundle (Linux/WSL): parse swift-sdk.json the same way
  // xtool does instead of relying on xcrun.
  std::string bundle = darwin_sdk_bundle();
  if (!bundle.empty()) {
    std::string src = read_file(fs::path(bundle) / "swift-sdk.json");
    xbuild::Json j;
    xbuild::JsonParser parser(std::move(src));
    if (parser.parse(j)) {
      const xbuild::Json* triples = j.get("targetTriples");
      if (triples && triples->type == xbuild::Json::Object) {
        const xbuild::Json* t = triples->get("arm64-apple-ios");
        if (t && t->type == xbuild::Json::Object) {
          const xbuild::Json* sdkRoot = t->get("sdkRootPath");
          if (sdkRoot && sdkRoot->type == xbuild::Json::String) {
            fs::path p = fs::path(bundle) / sdkRoot->text;
            if (fs::exists(p)) return fs::absolute(p).string();
          }
        }
      }
    }
  }
  FILE* f = popen("xcrun --sdk iphoneos --show-sdk-path 2>/dev/null", "r");
  if (f) {
    char buf[4096] = {0};
    if (fgets(buf, sizeof(buf), f)) {
      std::string s = trim(buf);
      if (!s.empty() && fs::exists(s)) {
        pclose(f);
        return s;
      }
    }
    pclose(f);
  }
  return std::string();
}

std::string find_tool(const std::string& name) {
  if (const char* env = std::getenv("XBUILD_TOOLCHAIN")) {
    fs::path p = fs::path(env) / name;
    if (fs::exists(p)) return p.string();
    p = fs::path(env) / "usr" / "bin" / name;
    if (fs::exists(p)) return p.string();
  }
  const char* path = std::getenv("PATH");
  if (!path) return name;
  std::stringstream ss(path);
  std::string dir;
  while (std::getline(ss, dir, ':')) {
    fs::path p = fs::path(dir) / name;
    if (fs::exists(p)) return p.string();
  }
  return name;
}

// The Clang importer resolves builtin headers (stddef.h, stdarg.h, ...) from
// the Clang resource directory. xtool's Swift SDK bundle ships the Darwin
// Swift stdlib and Clang runtime libraries, but not Clang's include/ tree, so
// pointing swiftc at its resource dir makes the importer fall back to the
// SDK's own headers (whose recursive include order breaks _types.h). Use the
// host Clang toolchain's resource dir for those builtin headers instead.
std::string host_clang_resource_dir() {
  static bool cached = false;
  static std::string result;
  if (cached) return result;
  cached = true;
  std::string clang = find_tool("clang");
  if (clang.empty()) return result;
  FILE* pipe = popen((quote(clang) + " --print-resource-dir 2>/dev/null").c_str(), "r");
  if (!pipe) return result;
  std::string output;
  char buffer[1024];
  while (fgets(buffer, sizeof(buffer), pipe)) output += buffer;
  if (pclose(pipe) != 0) return result;
  while (!output.empty() &&
         (output.back() == '\n' || output.back() == '\r' || output.back() == ' '))
    output.pop_back();
  if (output.empty()) return result;
  std::error_code ec;
  if (fs::exists(fs::path(output) / "include" / "stddef.h", ec)) result = output;
  return result;
}

std::string module_name(const std::string& product) {
  std::string out;
  for (char c : product) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out += c;
    else out += '_';
  }
  if (out.empty() || std::isdigit(static_cast<unsigned char>(out[0]))) out = "_" + out;
  return out;
}

void copy_tree(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::remove_all(to, ec);
  fs::create_directories(to.parent_path(), ec);
  fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
}

// What a target's local SwiftPM packages contribute to its compile and link
// lines. Filled by build_swift_packages() (swift_package.inc).
struct PackageLink {
  std::vector<std::string> includeDirs;   // -I: compiled module directories
  std::vector<fs::path> archives;         // static libraries to link
  std::vector<std::string> frameworkDirs; // -F: slices that hold .framework
  std::vector<std::string> frameworks;    // -framework names
  std::vector<fs::path> frameworkBundles; // copied into <app>/Frameworks
};

struct Target {
  std::string id;
  std::string name;
  std::string productType;
  std::string productPath;
  Settings settings;
  std::vector<fs::path> sources;
  std::vector<fs::path> resources;
  std::vector<std::string> frameworks;
  std::vector<std::pair<std::string, std::string>> preScripts;
  std::vector<std::pair<std::string, std::string>> postScripts;
  // `dependencies: - package: X, product: Y` entries, as (package, product).
  std::vector<std::pair<std::string, std::string>> packageProducts;
  std::vector<std::string> dependencies;
  std::map<std::string, std::string> builtins;
  std::string module;
  fs::path output;
  fs::path executable;
};

int build_target(Project& p, Target& t, const std::string& configuration,
                 const std::string& sdk, const fs::path& products,
                 const fs::path& intermediates, std::vector<std::string>& built,
                 char* err, size_t errlen);

bool build_swift_packages(const Target& target, const Project& project,
                          const std::string& triple, const std::string& sdk,
                          const std::string& configuration, const fs::path& intermediates,
                          PackageLink& link, char* err, size_t errlen);

int run_script(const std::string& name, const std::string& body, const Project& p,
               const Target& t, const std::string& configuration) {
  fs::path tmp = t.output.parent_path() / "Scripts" / (name + ".sh");
  // Xcode expands build-setting references in shell-script phases before
  // executing them; do the same so XcodeGen scripts see $(TARGET_NAME) etc.
  std::string script = expand(body, t.settings, t.builtins);
  if (!has(script, "#!/")) script = "#!/bin/sh\n" + script;
  write_file(tmp, script);
  chmod(tmp.c_str(), 0755);
  std::string product = t.productPath.empty() ? t.name : t.productPath;
  std::string cmd = "env"
                    " SRCROOT=" + quote(p.dir.string()) +
                    " PROJECT_DIR=" + quote(p.dir.string()) +
                    " TARGET_NAME=" + quote(t.name) +
                    " PROJECT_NAME=" + quote(t.builtins.at("PROJECT_NAME")) +
                    " CONFIGURATION=" + quote(configuration) +
                    " PRODUCT_NAME=" + quote(t.builtins.at("PRODUCT_NAME")) +
                    " PRODUCT_BUNDLE_IDENTIFIER=" + quote(t.builtins.at("PRODUCT_BUNDLE_IDENTIFIER")) +
                    " TARGET_BUILD_DIR=" + quote(t.output.parent_path().string()) +
                    " BUILT_PRODUCTS_DIR=" + quote(t.output.parent_path().string()) +
                    " UNLOCALIZED_RESOURCES_FOLDER_PATH=" + quote(product) +
                    " FRAMEWORKS_FOLDER_PATH=" + quote(product + "/Frameworks") +
                    " PLATFORM_NAME=iphoneos EFFECTIVE_PLATFORM_NAME=-iphoneos"
                    " CODE_SIGNING_ALLOWED=NO EXPANDED_CODE_SIGN_IDENTITY=" +
                    " PATH=" + quote(std::getenv("PATH") ? std::getenv("PATH") : "") +
                    " /bin/sh " + quote(tmp.string());
  return run(cmd, p.dir);
}

int build_target(Project& p, Target& t, const std::string& configuration,
                 const std::string& sdk, const fs::path& products,
                 const fs::path& intermediates, std::vector<std::string>& built,
                 char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return 1;
  };

  if (std::find(built.begin(), built.end(), t.id) != built.end()) return 0;

  fs::path objdir = intermediates / (t.name + ".build") / "Objects-normal" / "arm64";
  fs::create_directories(objdir);

  for (const auto& dep : t.dependencies) {
    // Dependencies are built by the caller in order.
    (void)dep;
  }

  if (t.productPath.empty()) return fail("target " + t.name + " has no product");
  const bool isLibraryTarget = t.productType.find("library") != std::string::npos;
  fs::path bundle = products / t.productPath;
  if (isLibraryTarget) {
    fs::create_directories(products);
    bundle = products;
  } else {
    fs::create_directories(bundle);
  }
  t.output = bundle;
  std::string executableName = scalar(t.settings, "EXECUTABLE_NAME", t.builtins);
  if (executableName.empty()) executableName = scalar(t.settings, "PRODUCT_NAME", t.builtins);
  if (executableName.empty()) executableName = t.name;
  t.executable = isLibraryTarget ? products / t.productPath : bundle / executableName;

  // Build cache: skip targets whose product is newer than all of their inputs.
  if (!std::getenv("XBUILD_NO_CACHE")) {
    if (fs::exists(t.executable)) {
      struct stat productStat;
      if (stat(t.executable.c_str(), &productStat) == 0) {
        bool stale = false;
        for (const auto& src : t.sources) {
          struct stat srcStat;
          if (stat(src.c_str(), &srcStat) == 0 && srcStat.st_mtime > productStat.st_mtime)
            stale = true;
        }
        for (const auto& res : t.resources) {
          struct stat resStat;
          if (stat(res.c_str(), &resStat) == 0 && resStat.st_mtime > productStat.st_mtime)
            stale = true;
        }
        if (!t.sources.empty() && !stale) {
          std::fprintf(stdout, "cache hit: %s\n", t.name.c_str());
          built.push_back(t.id);
          return 0;
        }
      }
    }
  }

  for (const auto& s : t.preScripts) {
    if (run_script(s.first, s.second, p, t, configuration) != 0)
      return fail("pre-build script failed: " + s.first);
  }

  std::string deployment = scalar(t.settings, "IPHONEOS_DEPLOYMENT_TARGET", t.builtins);
  if (deployment.empty()) deployment = "17.0";
  std::string triple = "arm64-apple-ios" + deployment;
  std::string clang = find_tool("clang");
  std::string swiftc = find_tool("swiftc");
  std::string swiftResourceDir = swift_resource_dir();
  fs::path swiftModuleCache = intermediates / "SwiftModuleCache";
  fs::create_directories(swiftModuleCache);

  std::vector<std::string> headers = resolve_paths(values(t.settings, "HEADER_SEARCH_PATHS", t.builtins), p.dir);
  std::vector<std::string> libraryPaths = resolve_paths(values(t.settings, "LIBRARY_SEARCH_PATHS", t.builtins), p.dir);
  std::vector<std::string> frameworkPaths = resolve_paths(values(t.settings, "FRAMEWORK_SEARCH_PATHS", t.builtins), p.dir);
  std::vector<std::string> ldflags = values(t.settings, "OTHER_LDFLAGS", t.builtins);
  std::vector<std::string> definitions = values(t.settings, "GCC_PREPROCESSOR_DEFINITIONS", t.builtins);
  std::string bridging = scalar(t.settings, "SWIFT_OBJC_BRIDGING_HEADER", t.builtins);
  std::string extensionOnly = scalar(t.settings, "APPLICATION_EXTENSION_API_ONLY", t.builtins);

  PackageLink packages;
  if (!t.packageProducts.empty()) {
    if (!build_swift_packages(t, p, triple, sdk, configuration, intermediates, packages, err,
                              errlen)) {
      return 1;
    }
  }

  std::vector<fs::path> swiftSources;
  std::vector<fs::path> clangSources;
  for (const auto& src : t.sources) {
    std::string ext = src.extension().string();
    if (ext == ".swift") swiftSources.push_back(src);
    else clangSources.push_back(src);
  }

  std::vector<fs::path> objects;
  for (size_t i = 0; i < clangSources.size(); ++i) {
    const auto& src = clangSources[i];
    fs::path obj = objdir / (src.stem().string() + "-" + std::to_string(i) + ".o");
    std::string cmd = quote(clang) + " -target " + quote(triple) + " -isysroot " + quote(sdk) +
                      " -arch arm64 -g -O2 -fmodules -fobjc-arc";
    if (src.extension() == ".S" || src.extension() == ".s") cmd += " -x assembler-with-cpp";
    if (src.extension() == ".m" || src.extension() == ".mm") cmd += " -fobjc-arc";
    for (const auto& h : headers) cmd += " -I" + quote(h);
    for (const auto& d : definitions) {
      std::string def = strip_quotes(d);
      if (!def.empty()) cmd += " -D" + quote(def);
    }
    cmd += " -c " + quote(src.string()) + " -o " + quote(obj.string());
    int status = run(cmd, p.dir);
    if (status != 0) return fail("compile failed: " + src.string());
    objects.push_back(obj);
  }

  if (!swiftSources.empty()) {
    fs::path swiftObj = objdir / "SwiftModule.o";
    std::string cmd = quote(swiftc) + " -target " + quote(triple) + " -sdk " + quote(sdk) +
                      " -module-name " + quote(t.module) + " -swift-version 5 -g" +
                      " -whole-module-optimization -c" +
                      " -Xfrontend -interface-compiler-version -Xfrontend 6.4.4" +
                      " -Xfrontend -enable-cross-import-overlays" +
                      " -I " + quote(sdk + "/usr/lib/swift/shims") +
                      " -module-cache-path " + quote(swiftModuleCache.string()) +
                      " -external-plugin-path " + quote(std::string(getenv("HOME") ? getenv("HOME") : "") + "/.local/share/xbuild/oam-plugins") + "#" + quote(std::string(getenv("HOME") ? getenv("HOME") : "") + "/.local/share/xbuild/oam-plugins/OpenAppleMacrosServer");
#if !defined(__APPLE__)
    cmd += " -use-ld=lld";
    if (!swiftResourceDir.empty()) {
      cmd += " -resource-dir " + quote(swiftResourceDir);
      std::string clangResourceDir = host_clang_resource_dir();
      if (!clangResourceDir.empty())
        cmd += " -Xcc -resource-dir -Xcc " + quote(clangResourceDir);
    }
#endif
    bool hasMainFile = false;
    for (const auto& src : swiftSources) {
      if (src.filename() == "main.swift") hasMainFile = true;
    }
    // App, extension and framework targets use @main; only command-line
    // tools with a main.swift keep top-level code semantics.
    if (!hasMainFile && t.productType.find("tool") == std::string::npos) {
      cmd += " -parse-as-library";
    }
    if (t.productType.find("framework") != std::string::npos) {
      fs::path modules = bundle / "Modules" / (t.module + ".swiftmodule");
      fs::create_directories(modules);
      cmd += " -emit-module -emit-module-path " +
             quote((modules / "arm64-apple-ios.swiftmodule").string());
    }
    if (!bridging.empty()) cmd += " -import-objc-header " + quote(bridging);
    for (const auto& h : headers) cmd += " -Xcc -I -Xcc " + quote(h);
    for (const auto& f : frameworkPaths) cmd += " -F" + quote(f);
    for (const auto& f : packages.frameworkDirs) cmd += " -F" + quote(f);
    for (const auto& inc : packages.includeDirs) cmd += " -I " + quote(inc);
    std::string opt = scalar(t.settings, "SWIFT_OPTIMIZATION_LEVEL", t.builtins);
    if (!opt.empty()) cmd += " " + quote(opt);
    std::string conditions = scalar(t.settings, "SWIFT_ACTIVE_COMPILATION_CONDITIONS", t.builtins);
    if (!conditions.empty()) {
      std::stringstream ss(conditions);
      std::string item;
      while (ss >> item) cmd += " -D" + quote(item);
    }
    if (extensionOnly == "YES") cmd += " -application-extension";
    for (const auto& src : swiftSources) cmd += " " + quote(src.string());
    cmd += " -o " + quote(swiftObj.string());
    if (std::getenv("XBUILD_DEBUG_PACKAGES")) {
      std::fprintf(stderr, "xbuild: swiftc %s\n", cmd.c_str());
    }
    if (run(cmd, p.dir) != 0) return fail("Swift compile failed for " + t.name);
    objects.push_back(swiftObj);
  }

  if (objects.empty()) return fail("target " + t.name + " has no sources");

  bool isFramework = t.productType.find("framework") != std::string::npos;
  bool isDynamicLibrary = t.productType.find("library.dynamic") != std::string::npos;
  bool isStaticLibrary = t.productType.find("library.static") != std::string::npos;
  std::string link = quote(swiftc) + " -target " + quote(triple) + " -sdk " + quote(sdk);
#if !defined(__APPLE__)
  if (!swiftResourceDir.empty()) link += " -resource-dir " + quote(swiftResourceDir);
  std::string linker = find_ld64();
  if (!linker.empty()) {
    // With an explicit linker path the driver does not pass the Mach-O target
    // flags itself, so they are spelled out here.
    link += " -use-ld=" + quote(linker) +
            " -Xlinker -arch -Xlinker arm64" +
            " -Xlinker -platform_version -Xlinker ios -Xlinker " + quote(deployment) +
            " -Xlinker " + quote(deployment);
  } else {
    link += " -use-ld=lld";
  }
  // Static C/C++ archives (e.g. simpleidevice, zsign) reference the C++
  // runtime; link libc++ and libc++abi for every cross-linked darwin target.
  link += " -Xlinker -lc++ -Xlinker -lc++abi";
#endif
  if (isFramework || isDynamicLibrary) link += " -emit-library";
  if (isStaticLibrary) link += " -emit-library -static";
  if (isFramework) {
    link += " -Xlinker -install_name -Xlinker " +
            quote("@rpath/" + t.productPath + "/" + executableName);
  }
  link += " -o " + quote(t.executable.string());
  for (const auto& obj : objects) link += " " + quote(obj.string());
  for (const auto& l : libraryPaths) link += " -L" + quote(l);
  for (const auto& f : frameworkPaths) link += " -F" + quote(f);
  for (const auto& f : t.frameworks) link += " -framework " + quote(f);
  for (const auto& f : packages.frameworkDirs) link += " -F" + quote(f);
  for (const auto& f : packages.frameworks) link += " -framework " + quote(f);
  for (const auto& archive : packages.archives) link += " " + quote(archive.string());
  for (const auto& flag : ldflags) {
    if (flag == "-ObjC") link += " -Xlinker -ObjC";
    else if (flag.empty()) continue;
    else link += " " + quote(flag);
  }
  for (const auto& r : values(t.settings, "LD_RUNPATH_SEARCH_PATHS", t.builtins)) {
    std::string path = strip_quotes(r);
    if (!path.empty()) link += " -Xlinker -rpath -Xlinker " + quote(path);
  }
  if (extensionOnly == "YES") link += " -Xlinker -e -Xlinker _NSExtensionMain";
  if (run(link, p.dir) != 0) return fail("link failed for " + t.name);

  // Info.plist and resources are bundle products only; libraries are bare
  // archives or dylibs in the products directory.
  std::string plistPath = isLibraryTarget ? std::string()
                                          : scalar(t.settings, "INFOPLIST_FILE", t.builtins);
  if (!plistPath.empty()) {
    fs::path src = p.dir / plistPath;
    if (fs::exists(src)) {
      std::string plist = read_file(src);
      for (const auto& kv : t.builtins) {
        replace_all(plist, "$(" + kv.first + ")", kv.second);
      }
      std::string bundleId = scalar(t.settings, "PRODUCT_BUNDLE_IDENTIFIER", t.builtins);
      replace_all(plist, "$(PRODUCT_BUNDLE_IDENTIFIER)", bundleId);
      replace_all(plist, "$(EXECUTABLE_NAME)", executableName);
      replace_all(plist, "$(PRODUCT_MODULE_NAME)", t.module);
      replace_all(plist, "$(DEVELOPMENT_LANGUAGE)", p.language);
      write_file(bundle / "Info.plist", plist);
    }
  }

  // Resources. String catalogs are compiled natively. Asset catalogs and
  // Icon Composer documents go through the coreui-car-backed helper so the
  // bundle gets a real Assets.car and home-screen icons.
  std::string python = std::getenv("XBUILD_PYTHON") ? std::getenv("XBUILD_PYTHON") : "python3";
  std::string helper;
  if (const char* env = std::getenv("XBUILD_RESOURCE_HELPER")) helper = env;
#ifdef XBUILD_SCRIPT_DIR
  if (helper.empty()) helper = std::string(XBUILD_SCRIPT_DIR) + "/compile_xcassets.py";
#endif

  bool hasIcon = false;
  bool compiledCatalog = false;
  if (!isLibraryTarget) {
    for (const auto& res : t.resources) {
      if (res.extension() == ".icon") hasIcon = true;
    }
  }
  if (!isLibraryTarget) for (const auto& res : t.resources) {
    std::string ext = res.extension().string();
    if (ext == ".xcstrings") {
      if (xbuild_compile_string_catalog(res.string(), bundle.string(), err, errlen) != 0)
        return 1;
      continue;
    }
    if (ext == ".icon" || (ext == ".xcassets" && res.filename() == "Assets.xcassets")) {
      if (compiledCatalog) continue;
      if (ext == ".xcassets" && hasIcon) continue;
      if (fs::exists(helper)) {
        std::string cmd = quote(python) + " " + quote(helper) +
                          " --catalog " + quote(res.string()) +
                          " --output " + quote(bundle.string()) +
                          " --deployment-target " + quote(deployment) +
                          " --info-plist " + quote((bundle / "Info.plist").string());
        if (run(cmd, p.dir) == 0) {
          compiledCatalog = true;
        } else {
          std::fprintf(stderr, "xbuild: warning: could not compile %s\n", res.c_str());
        }
      }
      continue;
    }
    if (!fs::exists(res)) continue;
    fs::path dst = bundle / res.filename();
    if (fs::is_directory(res)) copy_tree(res, dst);
    else {
      fs::create_directories(dst.parent_path());
      fs::copy_file(res, dst, fs::copy_options::overwrite_existing);
    }
  }

  for (const auto& s : t.postScripts) {
    if (run_script(s.first, s.second, p, t, configuration) != 0)
      return fail("post-build script failed: " + s.first);
  }

  if (!isLibraryTarget) {
    write_file(bundle / "PkgInfo",
               t.productType == "com.apple.product-type.application" ? "APPL????" : "XPC!????");
    // A package can ship a dynamic xcframework slice (EMProxy is one). SwiftPM
    // embeds those in Xcode builds, so the bundle carries a copy as well and
    // the target's rpath (@executable_path/Frameworks) resolves it.
    for (const auto& framework : packages.frameworkBundles) {
      copy_tree(framework, bundle / "Frameworks" / framework.filename());
    }
  }

  built.push_back(t.id);
  return 0;
}

#include "swift_package.inc"
#include "xcodegen.inc"

}  // namespace

int xbuild_xcodeproj_build_native(const char* projectPath, const char* configuration,
                                  const char* sdkArg, const char* derivedData,
                                  char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return 1;
  };
  prepare_toolchain();
  if (!projectPath) return fail("no project path");
  fs::path bundle = fs::absolute(projectPath);
  if (!fs::exists(bundle / "project.pbxproj")) return fail("no project.pbxproj in " + bundle.string());

  Parser parser(read_file(bundle / "project.pbxproj"));
  Val root = parser.value();
  const Val* objects = member(root, "objects");
  if (!objects) return fail("project has no objects");

  std::string projectId = str(member(root, "rootObject"));
  const Val* project = member(*objects, projectId);
  if (!project) return fail("project root object missing");

  Project p;
  p.bundle = bundle;
  p.dir = bundle.parent_path();
  p.root = std::move(root);
  p.objects = objects;
  p.projectId = projectId;
  p.project = project;

  std::string configurationName = configuration ? configuration : "Debug";
  if (configurationName.empty()) configurationName = "Debug";

  std::string sdk = find_sdk(sdkArg ? sdkArg : "", p.dir);
  if (sdk.empty()) return fail("no iPhoneOS SDK found (set XBUILD_SDK)");

  p.projectSettings = load_settings(*objects, str(member(*project, "buildConfigurationList")),
                                    configurationName, Settings());

  // Builtins shared by the project.
  std::map<std::string, std::string> projectBuiltins;
  projectBuiltins["SRCROOT"] = p.dir.string();
  projectBuiltins["PROJECT_NAME"] = p.bundle.stem().string();
  projectBuiltins["CONFIGURATION"] = configurationName;
  projectBuiltins["PLATFORM_NAME"] = "iphoneos";
  projectBuiltins["EFFECTIVE_PLATFORM_NAME"] = "-iphoneos";
  projectBuiltins["DEVELOPMENT_LANGUAGE"] = str(member(*project, "developmentRegion"));
  if (projectBuiltins["DEVELOPMENT_LANGUAGE"].empty()) projectBuiltins["DEVELOPMENT_LANGUAGE"] = "en";
  p.language = projectBuiltins["DEVELOPMENT_LANGUAGE"];

  // Resolve group-relative file paths.
  std::set<std::string> seen;
  walk_group(*objects, str(member(*project, "mainGroup")), p.dir, p.filePaths, seen);

  fs::path derived = derivedData ? fs::absolute(derivedData) : (p.dir / "build" / "xbuild-derived");
  fs::path products = derived / "Build" / "Products" / (configurationName + "-iphoneos");
  fs::path intermediates = derived / "Build" / "Intermediates.noindex";
  fs::create_directories(products);
  fs::create_directories(intermediates);

  const Val* targets = member(*project, "targets");
  if (!targets) return fail("project has no targets");

  std::vector<Target> list;
  for (const auto& tid : targets->array) {
    const Val* tobj = member(*objects, tid.text);
    if (!tobj || str(member(*tobj, "isa")) != "PBXNativeTarget") continue;
    Target t;
    t.id = tid.text;
    t.name = str(member(*tobj, "name"));
    t.productType = str(member(*tobj, "productType"));
    const Val* pref = member(*tobj, "productReference");
    if (pref) {
      const Val* ref = member(*objects, pref->text);
      if (ref) t.productPath = str(member(*ref, "path"));
    }
    if (t.productPath.empty()) t.productPath = t.name + (t.productType.find("extension") != std::string::npos ? ".appex" : ".app");

    t.settings = load_settings(*objects, str(member(*tobj, "buildConfigurationList")),
                               configurationName, p.projectSettings);
    t.builtins = projectBuiltins;
    t.builtins["TARGET_NAME"] = t.name;
    std::string productName = scalar(t.settings, "PRODUCT_NAME", t.builtins);
    if (productName.empty()) productName = t.name;
    t.builtins["PRODUCT_NAME"] = productName;
    t.builtins["EXECUTABLE_NAME"] = productName;
    t.builtins["PRODUCT_BUNDLE_IDENTIFIER"] =
        scalar(t.settings, "PRODUCT_BUNDLE_IDENTIFIER", t.builtins);
    std::string module = scalar(t.settings, "PRODUCT_MODULE_NAME", t.builtins);
    if (module.empty()) module = module_name(productName);
    t.module = module;
    t.builtins["PRODUCT_MODULE_NAME"] = module;

    const Val* phases = member(*tobj, "buildPhases");
    int sourcesIndex = -1;
    if (phases) {
      int index = 0;
      for (const auto& ph : phases->array) {
        if (ph.type != Val::String) { ++index; continue; }
        const Val* phase = member(*objects, ph.text);
        if (!phase) { ++index; continue; }
        std::string isa = str(member(*phase, "isa"));
        if (isa == "PBXSourcesBuildPhase") sourcesIndex = index;
        ++index;
      }
      index = 0;
      for (const auto& ph : phases->array) {
        if (ph.type != Val::String) { ++index; continue; }
        const Val* phase = member(*objects, ph.text);
        if (!phase) { ++index; continue; }
        std::string isa = str(member(*phase, "isa"));
        if (isa == "PBXShellScriptBuildPhase") {
          std::string name = str(member(*phase, "name"));
          std::string body = str(member(*phase, "shellScript"));
          if (sourcesIndex >= 0 && index < sourcesIndex) t.preScripts.push_back({name, body});
          else t.postScripts.push_back({name, body});
        } else if (isa == "PBXFrameworksBuildPhase") {
          const Val* files = member(*phase, "files");
          if (files) {
            for (const auto& bf : files->array) {
              const Val* build = member(*objects, bf.text);
              if (!build) continue;
              const Val* ref = member(*build, "fileRef");
              if (!ref) continue;
              auto it = p.filePaths.find(ref->text);
              if (it == p.filePaths.end()) continue;
              std::string name = it->second.filename().string();
              for (const char* ext : {".framework", ".xcframework"}) {
                std::string suffix = ext;
                if (name.size() > suffix.size() &&
                    name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                  name = name.substr(0, name.size() - suffix.size());
                  break;
                }
              }
              t.frameworks.push_back(name);
            }
          }
        } else if (isa == "PBXSourcesBuildPhase" || isa == "PBXResourcesBuildPhase") {
          const Val* files = member(*phase, "files");
          if (files) {
            for (const auto& bf : files->array) {
              const Val* build = member(*objects, bf.text);
              if (!build) continue;
              const Val* ref = member(*build, "fileRef");
              if (!ref) continue;
              auto it = p.filePaths.find(ref->text);
              if (it == p.filePaths.end()) continue;
              if (isa == "PBXSourcesBuildPhase") t.sources.push_back(it->second);
              else t.resources.push_back(it->second);
            }
          }
        } else if (isa == "PBXCopyFilesBuildPhase") {
          // Embedded products are copied after their target is built.
        }
        ++index;
      }
    }

    const Val* deps = member(*tobj, "dependencies");
    if (deps) {
      for (const auto& d : deps->array) {
        const Val* dep = member(*objects, d.text);
        if (!dep) continue;
        const Val* proxy = member(*dep, "targetProxy");
        if (!proxy) continue;
        const Val* remote = member(*objects, str(member(*proxy, "remoteGlobalIDString")));
        (void)remote;
        std::string remoteId = str(member(*proxy, "remoteGlobalIDString"));
        if (!remoteId.empty()) t.dependencies.push_back(remoteId);
      }
    }
    list.push_back(std::move(t));
  }

  // Extensions first so the app can embed them.
  std::stable_sort(list.begin(), list.end(), [](const Target& a, const Target& b) {
    bool ae = a.productType.find("extension") != std::string::npos;
    bool be = b.productType.find("extension") != std::string::npos;
    return ae && !be;
  });

  std::vector<std::string> built;
  for (auto& t : list) {
    if (build_target(p, t, configurationName, sdk, products, intermediates, built, err, errlen) != 0)
      return 1;
    // Embed any extension product into the app.
    if (t.productType.find("application") != std::string::npos) {
      for (const auto& other : list) {
        if (other.productType.find("extension") == std::string::npos) continue;
        fs::path src = products / other.productPath;
        if (fs::exists(src)) copy_tree(src, products / t.productPath / "PlugIns" / other.productPath);
      }
    }
  }

  std::printf("xbuild native: %s\n", sdk.c_str());
  return 0;
}

int xbuild_xcodegen_build_native(const char* specPath, const char* configuration,
                                 const char* sdk, const char* derivedData,
                                 char* err, size_t errlen) {
  return xcodegen_build_impl(specPath, configuration, sdk, derivedData, err, errlen);
}
