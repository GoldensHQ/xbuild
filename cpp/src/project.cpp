#include "xbuild/core.h"

#include "native_build.h"
#include "yaml.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c;
    }
  }
  return out;
}

bool has_extension(const fs::path& path, std::initializer_list<const char*> exts) {
  for (const char* ext : exts) {
    if (path.extension() == ext) return true;
  }
  return false;
}

struct ScanResult {
  bool swift = false;
  bool objc = false;
  bool c = false;
  bool cpp = false;
  bool rust = false;
  int files = 0;
};

ScanResult scan_sources(const fs::path& root) {
  ScanResult result;
  std::error_code ec;
  const auto options = fs::directory_options::skip_permission_denied;
  for (auto it = fs::recursive_directory_iterator(root, options, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (it.depth() > 12) it.disable_recursion_pending();
    if (!it->is_regular_file()) continue;
    const auto& path = it->path();
    if (has_extension(path, {".swift"})) result.swift = true;
    else if (has_extension(path, {".m"})) result.objc = true;
    else if (has_extension(path, {".mm"})) { result.objc = true; result.cpp = true; }
    else if (has_extension(path, {".c"})) result.c = true;
    else if (has_extension(path, {".cc", ".cpp", ".cxx", ".hpp", ".hh"})) result.cpp = true;
    else if (has_extension(path, {".rs"})) result.rust = true;
    else continue;
    ++result.files;
  }
  return result;
}

bool valid_identifier(const std::string& name) {
  if (name.empty()) return false;
  if (!std::isalpha(static_cast<unsigned char>(name[0])) && name[0] != '_') return false;
  for (char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
  }
  return true;
}

bool write_text(const fs::path& path, const std::string& text) {
  FILE* file = std::fopen(path.string().c_str(), "wb");
  if (!file) return false;
  const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  return std::fclose(file) == 0 && written;
}

bool is_yaml_file(const fs::path& path) {
  const std::string ext = path.extension().string();
  return ext == ".yml" || ext == ".yaml";
}

std::string read_text(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::string();
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

// Returns true when the YAML file has a top-level `xbuild_version` scalar.
bool xbuild_version_key(const fs::path& path, std::string& version) {
  std::string text = read_text(path);
  xbuild::YamlParser parser(text);
  xbuild::Yaml root;
  if (!parser.parse(root) || root.type != xbuild::Yaml::Map) return false;
  const xbuild::Yaml* value = root.get("xbuild_version");
  if (!value || value->type != xbuild::Yaml::Scalar) return false;
  version = value->scalar;
  return true;
}

bool valid_xbuild_version(const std::string& version) {
  if (version.empty()) return false;
  for (char c : version) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

// Finds the Xbuild Project File for a directory or file path: a file named
// xbuild.yml / xbuild.yaml, or any YAML file whose root map has a
// top-level `xbuild_version`.
bool find_xbuild_spec(const fs::path& root, fs::path& out) {
  std::error_code ec;
  if (fs::is_directory(root, ec)) {
    for (const char* name : {"xbuild.yml", "xbuild.yaml"}) {
      fs::path candidate = root / name;
      if (fs::is_regular_file(candidate, ec)) {
        out = candidate;
        return true;
      }
    }
    for (auto it = fs::directory_iterator(root, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
      const fs::path& path = it->path();
      if (!fs::is_regular_file(path, ec) || !is_yaml_file(path)) continue;
      std::string version;
      if (xbuild_version_key(path, version)) {
        out = path;
        return true;
      }
    }
    return false;
  }
  if (fs::is_regular_file(root, ec)) {
    if (root.filename() == "xbuild.yml" || root.filename() == "xbuild.yaml") {
      out = root;
      return true;
    }
    if (is_yaml_file(root)) {
      std::string version;
      if (xbuild_version_key(root, version)) {
        out = root;
        return true;
      }
    }
  }
  return false;
}

std::string detect_format(const fs::path& root, std::string& kind) {
  std::error_code ec;
  if (fs::is_directory(root, ec)) {
    if (root.extension() == ".xcodeproj") {
      if (fs::exists(root / "project.xcproj")) { kind = "xcodeproj"; return "xcproj"; }
      if (fs::exists(root / "project.pbxproj")) { kind = "xcodeproj"; return "pbxproj"; }
      kind = "xcodeproj";
      return "unknown";
    }
    if (fs::exists(root / "project.pbxproj")) { kind = "xcodeproj"; return "pbxproj"; }
    if (fs::exists(root / "project.xcproj")) { kind = "xcodeproj"; return "xcproj"; }
    fs::path xbuildSpec;
    if (find_xbuild_spec(root, xbuildSpec)) {
      kind = "xbuild";
      return xbuildSpec.filename().string();
    }
    if (fs::exists(root / "project.yml")) { kind = "xcodegen"; return "project.yml"; }
    if (fs::exists(root / "project.yaml")) { kind = "xcodegen"; return "project.yaml"; }
    if (fs::exists(root / "Package.swift")) { kind = "swiftpm"; return "swiftpm"; }
    if (fs::exists(root / "Cargo.toml")) { kind = "cargo"; return "cargo"; }
  }
  if (!fs::is_directory(root, ec)) {
    fs::path xbuildSpec;
    if (find_xbuild_spec(root, xbuildSpec)) {
      kind = "xbuild";
      return xbuildSpec.filename().string();
    }
  }
  if (root.filename() == "project.pbxproj") { kind = "pbxproj"; return "pbxproj"; }
  if (root.filename() == "project.xcproj") { kind = "xcproj"; return "xcproj"; }
  if (root.filename() == "project.yml" || root.filename() == "project.yaml") {
    kind = "xcodegen";
    return root.filename().string();
  }
  kind = "unknown";
  return "unknown";
}

}  // namespace

extern "C" char* xbuild_project_inspect_json(const char* path) {
  if (!path) return nullptr;
  const fs::path root(path);
  std::error_code ec;
  if (!fs::exists(root, ec)) {
    std::ostringstream out;
    out << "{\"ok\":false,\"path\":\"" << escape(root.string())
        << "\",\"error\":\"path does not exist\"}";
    return ::strdup(out.str().c_str());
  }

  std::string kind;
  const std::string format = detect_format(root, kind);

  std::string version;
  if (kind == "xbuild") {
    fs::path spec;
    std::string error;
    if (!find_xbuild_spec(root, spec)) {
      error = "no xbuild project file at " + root.string();
    } else if (!xbuild_version_key(spec, version)) {
      error = "xbuild project file must set xbuild_version: " + spec.string();
    } else if (!valid_xbuild_version(version)) {
      error = "xbuild_version must be an integer in " + spec.string();
    }
    if (!error.empty()) {
      std::ostringstream out;
      out << "{\"ok\":false,\"path\":\"" << escape(root.string())
          << "\",\"error\":\"" << escape(error) << "\"}";
      return ::strdup(out.str().c_str());
    }
  }

  fs::path scanRoot = root;
  if (!fs::is_directory(scanRoot, ec)) {
    if (kind == "pbxproj" || kind == "xcproj") {
      scanRoot = scanRoot.parent_path().parent_path();
    } else {
      scanRoot = scanRoot.parent_path();
    }
  }
  const ScanResult scan = scan_sources(scanRoot);

  std::ostringstream out;
  out << "{\"ok\":true"
      << ",\"path\":\"" << escape(root.string()) << "\""
      << ",\"kind\":\"" << escape(kind) << "\"";
  if (kind == "xbuild") {
    out << ",\"format\":\"" << escape(format) << "\""
        << ",\"xbuild_version\":\"" << escape(version) << "\"";
  } else {
    out << ",\"format\":\"" << escape(format) << "\"";
  }
  out << ",\"files\":" << scan.files
      << ",\"languages\":{"
      << "\"swift\":" << (scan.swift ? "true" : "false")
      << ",\"objc\":" << (scan.objc ? "true" : "false")
      << ",\"c\":" << (scan.c ? "true" : "false")
      << ",\"cpp\":" << (scan.cpp ? "true" : "false")
      << ",\"rust\":" << (scan.rust ? "true" : "false")
      << "}}";
  return ::strdup(out.str().c_str());
}

extern "C" char* xbuild_project_new_json(const char* path, const char* name,
                                         char* err, size_t errlen) {
  auto fail = [&](const std::string& message) -> char* {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return nullptr;
  };

  if (!path || !*path) return fail("no project path");
  if (!name || !*name) return fail("no project name");
  const std::string project = name;
  if (!valid_identifier(project)) {
    return fail("invalid project name \"" + project +
                "\" (use letters, digits and underscores, starting with a letter)");
  }

  std::error_code ec;
  const fs::path root = fs::absolute(fs::path(path), ec).lexically_normal();
  const fs::path spec = root / "project.yml";
  const fs::path sources = root / "Sources";
  if (fs::exists(spec, ec)) return fail("project.yml already exists at " + spec.string());

  fs::create_directories(sources, ec);
  if (ec) return fail("could not create " + sources.string() + ": " + ec.message());

  const std::string specText =
      "name: " + project + "\n"
      "options:\n"
      "  bundleIdPrefix: com.example\n"
      "  deploymentTarget:\n"
      "    iOS: \"17.0\"\n"
      "targets:\n"
      "  " + project + ":\n"
      "    type: application\n"
      "    platform: iOS\n"
      "    sources: [Sources]\n"
      "    info:\n"
      "      properties:\n"
      "        UILaunchScreen: {}\n";

  const std::string sourceName = project + "App.swift";
  const std::string sourceText =
      "import SwiftUI\n"
      "\n"
      "@main\n"
      "struct " + project + "App: App {\n"
      "    var body: some Scene {\n"
      "        WindowGroup {\n"
      "            Text(\"Hello, World!\")\n"
      "        }\n"
      "    }\n"
      "}\n";

  if (!write_text(spec, specText)) return fail("could not write " + spec.string());
  const fs::path source = sources / sourceName;
  if (!write_text(source, sourceText)) return fail("could not write " + source.string());

  std::ostringstream out;
  out << "{\"ok\":true"
      << ",\"name\":\"" << escape(project) << "\""
      << ",\"path\":\"" << escape(root.string()) << "\""
      << ",\"files\":[\"project.yml\",\"Sources/" << escape(sourceName) << "\"]}";
  return ::strdup(out.str().c_str());
}

extern "C" int xbuild_project_build(const char* path, const char* configuration,
                                    const char* sdk, const char* destination,
                                    const char* derived_data,
                                    char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return 1;
  };

  if (!path) return fail("no project path");
  const fs::path root(path);
  std::error_code ec;
  if (!fs::exists(root, ec)) return fail("project path does not exist");

  std::string kind;
  const std::string format = detect_format(root, kind);
  const std::string config = configuration ? configuration : "Debug";

  fs::path workdir = fs::is_directory(root, ec) ? root : root.parent_path();
  std::string command;

  (void)destination;  // native builds target iOS and take no Xcode destination.

  if (kind == "xcodeproj") {
    // Always use the native planner: project.pbxproj is parsed here and the
    // SDK/toolchain do the compiling and linking. No Xcode or xcodebuild is
    // involved.
    return xbuild_xcodeproj_build_native(root.c_str(), config.c_str(), sdk,
                                         derived_data, err, errlen);
  } else if (kind == "xcodegen") {
    return xbuild_xcodegen_build_native(root.c_str(), config.c_str(), sdk,
                                        derived_data, err, errlen);
  } else if (kind == "xbuild") {
    // An Xbuild Project File (a YAML file with a top-level xbuild_version)
    // uses the same target schema as an XcodeGen project.yml spec.
    fs::path spec;
    if (!find_xbuild_spec(root, spec)) {
      return fail("no xbuild project file at " + root.string());
    }
    std::string version;
    if (!xbuild_version_key(spec, version)) {
      return fail("xbuild project file must set xbuild_version: " + spec.string());
    }
    if (!valid_xbuild_version(version)) {
      return fail("xbuild_version must be an integer in " + spec.string());
    }
    return xbuild_xcodegen_build_native(spec.c_str(), config.c_str(), sdk,
                                        derived_data, err, errlen);
  } else if (kind == "swiftpm") {
    command = "swift build -c " + std::string(config == "Release" ? "release" : "debug");
  } else if (kind == "cargo") {
    command = std::string("cargo build") +
              (config == "Release" ? " --release" : "");
  } else {
    return fail("unrecognised project at " + root.string());
  }

  const fs::path previous = fs::current_path(ec);
  fs::current_path(workdir, ec);
  const int status = std::system(command.c_str());
  if (!previous.empty()) fs::current_path(previous, ec);
  if (status != 0) return fail("build command failed: " + command);
  return 0;
}
