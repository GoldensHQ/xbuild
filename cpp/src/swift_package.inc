// SPDX-License-Identifier: GPL-3.0-or-later
//
// Local SwiftPM packages for XcodeGen specs, included from native_build.cpp.
//
// A project.yml can declare `packages:` entries that point at a package
// directory on disk, and target `dependencies:` entries that name one of its
// products:
//
//   packages:
//     Minimuxer:
//       path: Vendor
//   targets:
//     App:
//       dependencies:
//         - package: Minimuxer
//           product: Minimuxer
//
// SwiftPM itself cannot cross-compile to iOS on a Linux host without a Swift
// SDK bundle, so xbuild reads the package manifests with
// `swift package dump-package` / `describe` and compiles the reachable Swift
// targets with swiftc against the iPhoneOS SDK. The result is a module
// directory plus one static archive per target, which the app target then
// imports with -I and links from.

struct PackageTarget {
  std::string name;
  std::string type;                 // "regular", "binary", ...
  bool isClang = false;            // target is a C/Clang target (module_type ClangTarget)
  fs::path dir;                     // directory that holds the sources
  fs::path publicHeadersDir;       // publicHeadersPath resolved (for Clang targets)
  std::vector<std::string> sources; // absolute paths
  std::vector<std::string> targetDeps;
  std::vector<std::pair<std::string, std::string>> productDeps;  // product, package
  std::vector<fs::path> includeDirs;  // -I paths from the target's settings
  std::vector<std::string> linkedLibraries;  // names from linkedLibrary settings
  std::vector<fs::path> librarySearchPaths;  // -L paths from unsafeFlags
};

struct PackageUnit {
  std::string name;
  fs::path dir;
  std::vector<PackageTarget> targets;
  std::vector<fs::path> dependencies;  // local packages
};

struct PackageGraph {
  std::vector<PackageUnit> units;

  PackageUnit* find(const std::string& name) {
    for (auto& unit : units) {
      if (unit.name == name) return &unit;
    }
    return nullptr;
  }
  PackageUnit* find_dir(const fs::path& dir) {
    for (auto& unit : units) {
      if (unit.dir == dir) return &unit;
    }
    return nullptr;
  }
};

std::string json_str(const xbuild::Json* node) {
  return node && node->type == xbuild::Json::String ? node->text : std::string();
}

bool run_capture(const std::string& command, std::string& out, const fs::path& cwd) {
  std::string full = "cd " + quote(cwd.string()) + " && " + command + " 2>/dev/null";
  FILE* pipe = popen(full.c_str(), "r");
  if (!pipe) return false;
  out.clear();
  char buffer[8192];
  while (fgets(buffer, sizeof(buffer), pipe)) out += buffer;
  int status = pclose(pipe);
  return status == 0;
}

// Reads one package directory: its manifest graph and its source file list.
bool load_package_unit(const fs::path& dir, const std::string& tool, PackageUnit& out) {
  std::string dump;
  if (!run_capture(quote(tool) + " package --package-path " + quote(dir.string()) +
                       " dump-package",
                   dump, dir)) {
    return false;
  }
  xbuild::Json manifest;
  {
    xbuild::JsonParser parser(dump);
    if (!parser.parse(manifest)) return false;
  }
  out.dir = dir;
  out.name = json_str(manifest.get("name"));
  if (out.name.empty()) out.name = dir.filename().string();

  if (const xbuild::Json* dependencies = manifest.get("dependencies")) {
    for (const auto& dependency : dependencies->array) {
      const xbuild::Json* local = dependency.get("fileSystem");
      if (!local || local->array.empty()) continue;
      std::string path = json_str(local->array.front().get("path"));
      if (path.empty()) continue;
      fs::path resolved = path;
      if (resolved.is_relative()) resolved = fs::absolute(dir / resolved);
      out.dependencies.push_back(resolved);
    }
  }

  // describe gives the source list and the product -> target mapping; the
  // manifest above gives the target -> product dependency graph.
  std::string describe;
  if (!run_capture(quote(tool) + " package --package-path " + quote(dir.string()) +
                       " describe --type json",
                   describe, dir)) {
    return false;
  }
  xbuild::Json info;
  {
    xbuild::JsonParser parser(describe);
    if (!parser.parse(info)) return false;
  }

  if (const xbuild::Json* targets = info.get("targets")) {
    for (const auto& target : targets->array) {
      PackageTarget entry;
      entry.name = json_str(target.get("name"));
      if (entry.name.empty()) continue;
      entry.type = json_str(target.get("type"));
      std::string moduleType = json_str(target.get("module_type"));
      if (moduleType == "ClangTarget") entry.isClang = true;
      std::string path = json_str(target.get("path"));
      if (!path.empty()) {
        fs::path resolved = path;
        if (resolved.is_relative()) resolved = dir / resolved;
        entry.dir = resolved;
      }
      // Clang targets expose their public headers; remember the directory
      // so the C compiler and dependent Swift targets can find them.
      if (const auto* all = manifest.get("targets")) {
        for (const auto& candidate : all->array) {
          if (json_str(candidate.get("name")) != entry.name) continue;
          if (const auto* php = candidate.get("publicHeadersPath")) {
            std::string rel = json_str(php);
            if (!rel.empty() && !entry.dir.empty()) {
              entry.publicHeadersDir = entry.dir / rel;
            }
          }
          break;
        }
      }
      // Collect -I paths and -L search paths from the target's settings
      // (unsafeFlags) in the manifest, and the linkedLibrary names.
      if (const auto* all = manifest.get("targets")) {
        for (const auto& candidate : all->array) {
          if (json_str(candidate.get("name")) != entry.name) continue;
          if (const auto* settings = candidate.get("settings")) {
            for (const auto& setting : settings->array) {
              if (!setting.get("kind")) continue;
              if (const auto* kind = setting.get("kind")) {
                if (const auto* unsafe = kind->get("unsafeFlags")) {
                  for (const auto& kv : unsafe->object) {
                    const xbuild::Json* v = &kv.second;
                    if (v->type != xbuild::Json::Array) continue;
                    for (const auto& item : v->array) {
                      if (item.type != xbuild::Json::String) continue;
                      if (item.text.rfind("-I", 0) == 0) {
                        std::string path = item.text.substr(2);
                        if (!path.empty()) entry.includeDirs.push_back(fs::path(path));
                      } else if (item.text.rfind("-L", 0) == 0) {
                        std::string path = item.text.substr(2);
                        if (!path.empty()) entry.librarySearchPaths.push_back(fs::path(path));
                      }
                    }
                  }
                }
                if (const auto* linked = kind->get("linkedLibrary")) {
                  for (const auto& kv : linked->object) {
                    const xbuild::Json* v = &kv.second;
                    if (v->type != xbuild::Json::String) continue;
                    entry.linkedLibraries.push_back(v->text);
                  }
                }
              }
            }
          }
          break;
        }
      }
      if (const xbuild::Json* sources = target.get("sources")) {
        for (const auto& source : sources->array) {
          std::string file = json_str(&source);
          if (file.empty()) continue;
          // describe lists sources relative to the target's own path, not to
          // the package root.
          fs::path resolved = file;
          if (resolved.is_relative()) {
            resolved = entry.dir.empty() ? (dir / resolved) : (entry.dir / resolved);
          }
          entry.sources.push_back(resolved.string());
        }
      }
      // `describe` calls a Swift target "library"; the manifest calls the same
      // target "regular". Binary targets are the only ones without sources.
      if (entry.type != "binary") {
        if (const xbuild::Json* declared = target.get("target_dependencies")) {
          for (const auto& dep : declared->array) {
            std::string name = json_str(&dep);
            if (!name.empty()) entry.targetDeps.push_back(name);
          }
        }
        // The manifest carries the same edges with their package names.
        if (const xbuild::Json* all = manifest.get("targets")) {
          for (const auto& candidate : all->array) {
            if (json_str(candidate.get("name")) != entry.name) continue;
            if (const xbuild::Json* deps = candidate.get("dependencies")) {
              for (const auto& dep : deps->array) {
                if (const xbuild::Json* byName = dep.get("byName")) {
                  for (const auto& name : byName->array) {
                    std::string value = json_str(&name);
                    if (!value.empty()) entry.targetDeps.push_back(value);
                  }
                }
                if (const xbuild::Json* product = dep.get("product")) {
                  if (product->array.size() >= 2) {
                    entry.productDeps.push_back(
                        {json_str(&product->array[0]), json_str(&product->array[1])});
                  }
                }
              }
            }
          }
        }
      }
      out.targets.push_back(std::move(entry));
    }
  }
  return true;
}

bool collect_package_graph(const fs::path& dir, const std::string& tool,
                           PackageGraph& graph, std::set<std::string>& seen) {
  fs::path resolved = fs::absolute(dir);
  if (!seen.insert(resolved.string()).second) return true;
  PackageUnit unit;
  if (!load_package_unit(resolved, tool, unit)) return false;
  std::vector<fs::path> deps = unit.dependencies;
  graph.units.push_back(std::move(unit));
  for (const auto& dep : deps) {
    if (!collect_package_graph(dep, tool, graph, seen)) return false;
  }
  return true;
}

PackageTarget* find_package_target(PackageGraph& graph, const fs::path& dir,
                                   const std::string& name) {
  for (auto& unit : graph.units) {
    if (unit.dir != dir) continue;
    for (auto& target : unit.targets) {
      if (target.name == name) return &target;
    }
  }
  return nullptr;
}

// Resolves a linkedLibrary name (e.g. "imobiledevice-1.0") to an existing
// archive/dylib/so in one of the -L search paths the target declares.
static bool resolve_package_library(const std::string& name,
                                    const std::vector<fs::path>& searchPaths,
                                    fs::path& out) {
  for (const auto& dir : searchPaths) {
    for (const auto& ext : {".a", ".dylib", ".so"}) {
      fs::path candidate = dir / ("lib" + name + ext);
      std::error_code ec;
      if (fs::exists(candidate, ec)) {
        out = candidate;
        return true;
      }
    }
  }
  return false;
}

bool build_swift_packages(const Target& target, const Project& project,
                          const std::string& triple, const std::string& sdk,
                          const std::string& configuration, const fs::path& intermediates,
                          PackageLink& link, char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return false;
  };
  if (project.packages.empty()) return fail("project.yml declares no packages");

  std::string tool = find_tool("swift");
  PackageGraph graph;
  std::set<std::string> seen;
  for (const auto& entry : target.packageProducts) {
    auto path = project.packages.find(entry.first);
    if (path == project.packages.end()) {
      return fail("unknown package in dependencies: " + entry.first);
    }
    if (!collect_package_graph(path->second, tool, graph, seen)) {
      return fail("could not read package " + path->second.string());
    }
  }

  fs::path mods = intermediates / "SwiftPackages" / (configuration == "Release" ? "release" : "debug");
  fs::create_directories(mods);
  fs::path moduleCache = intermediates / "SwiftModuleCache";
  fs::create_directories(moduleCache);
  std::string resourceDir = swift_resource_dir();
  std::string clangResourceDir = host_clang_resource_dir();

  std::set<std::string> built;
  std::vector<fs::path> includeHeaders;
  // Archives resolved from package targets' linkedLibrary settings. They go
  // on the link line after the package target archives, because ld only
  // pulls archive members that resolve undefined symbols at that point.
  std::vector<fs::path> resolvedLibs;

  // Depth-first over products and target dependencies. Every Swift target is
  // compiled once; binary targets contribute headers and archives as they are.
  std::function<bool(PackageUnit&, const std::string&)> build_product;
  std::function<bool(PackageUnit&, PackageTarget&)> build_target_entry;

  build_target_entry = [&](PackageUnit& unit, PackageTarget& entry) -> bool {
    std::string key = unit.dir.string() + "::" + entry.name;
    if (!built.insert(key).second) return true;

    // A package target may declare linkedLibrary settings plus -L search
    // paths (unsafeFlags). Resolve the named libraries in those search
    // paths; the found archives are added to the link line after the
    // package target archives.
    for (const auto& lib : entry.linkedLibraries) {
      fs::path found;
      if (resolve_package_library(lib, entry.librarySearchPaths, found)) {
        resolvedLibs.push_back(found);
      }
    }

    bool debug = std::getenv("XBUILD_DEBUG_PACKAGES") != nullptr;
    if (debug) {
      std::fprintf(stderr, "xbuild: package target %s (%s) at %s\n", entry.name.c_str(),
                   entry.type.c_str(), entry.dir.c_str());
    }
    if (entry.type == "binary") {
      fs::path xcf = entry.dir;
      fs::path slice = xcf / "ios-arm64";
      if (!fs::exists(slice)) return true;
      std::error_code ec;
      for (const auto& item : fs::directory_iterator(slice, ec)) {
        std::string ext = item.path().extension().string();
        if (debug) {
          std::fprintf(stderr, "xbuild: binary slice entry %s\n", item.path().c_str());
        }
        if (ext == ".a") {
          link.archives.push_back(item.path());
        } else if (ext == ".framework") {
          link.frameworkDirs.push_back(slice.string());
          link.frameworks.push_back(item.path().stem().string());
          link.frameworkBundles.push_back(item.path());
        } else if (item.path().filename() == "Headers") {
          includeHeaders.push_back(item.path());
        }
      }
      return true;
    }
    if (entry.sources.empty()) return true;

    for (const auto& dependency : entry.targetDeps) {
      PackageTarget* next = find_package_target(graph, unit.dir, dependency);
      if (next) {
        if (!build_target_entry(unit, *next)) return false;
      }
    }
    for (const auto& dependency : entry.productDeps) {
      PackageUnit* other = nullptr;
      for (auto& candidate : graph.units) {
        if (candidate.name == dependency.second) other = &candidate;
      }
      if (!other) return fail("package not found for product " + dependency.first);
      if (!build_product(*other, dependency.first)) return false;
    }

    if (entry.isClang) {
      // Clang targets are compiled with the C compiler. They have no
      // Swift module to emit.
      fs::path objectPath = mods / (entry.name + ".o");
      fs::path archivePath = mods / ("lib" + entry.name + ".a");
      std::vector<fs::path> objects;
      for (size_t i = 0; i < entry.sources.size(); ++i) {
        fs::path op = objectPath;
        if (entry.sources.size() > 1) {
          op = mods / (entry.name + "-" + std::to_string(i) + ".o");
        }
        std::string cmd = quote(find_tool("clang")) + " -target " + quote(triple) +
                          " -isysroot " + quote(sdk);
        for (const auto& dir : includeHeaders) cmd += " -I " + quote(dir.string());
        if (!entry.publicHeadersDir.empty()) cmd += " -I " + quote(entry.publicHeadersDir.string());
        for (const auto& dir : entry.includeDirs) cmd += " -I " + quote(dir.string());
        cmd += " -c -o " + quote(op.string()) + " " + quote(entry.sources[i]);
        if (debug) std::fprintf(stderr, "xbuild: package compile %s\n", cmd.c_str());
        if (run(cmd, unit.dir) != 0) {
          return fail("Swift package target failed to compile: " + entry.name);
        }
        objects.push_back(op);
      }
      std::string ar = find_tool("llvm-ar");
      if (ar == "llvm-ar") ar = find_tool("ar");
      std::string archive = quote(ar) + " crs " + quote(archivePath.string());
      for (const auto& op : objects) archive += " " + quote(op.string());
      if (run(archive, mods) != 0) {
        return fail("could not archive Swift package target: " + entry.name);
      }
      // The Clang target's public headers are on the include path of the
      // dependent Swift targets, so they can import the C module.
      if (!entry.publicHeadersDir.empty()) includeHeaders.push_back(entry.publicHeadersDir);
      for (const auto& dir : entry.includeDirs) includeHeaders.push_back(dir);
      link.includeDirs.push_back(mods.string());
      link.archives.push_back(archivePath);
      return true;
    }
    fs::path modulePath = mods / (entry.name + ".swiftmodule");
    fs::path objectPath = mods / (entry.name + ".o");
    fs::path archivePath = mods / ("lib" + entry.name + ".a");
    // One object for the whole module, then a plain archive: `swiftc
    // -emit-library -static` shells out to libtool, which GNU hosts do not
    // have.
    std::string base = quote(find_tool("swiftc")) + " -target " + quote(triple) +
                       " -sdk " + quote(sdk);
    if (!resourceDir.empty()) {
      base += " -resource-dir " + quote(resourceDir);
      if (!clangResourceDir.empty())
        base += " -Xcc -resource-dir -Xcc " + quote(clangResourceDir);
    }
    base += " -module-cache-path " + quote(moduleCache.string());
    base += " -Xfrontend -interface-compiler-version -Xfrontend 6.4.4";
    base += " -Xfrontend -enable-cross-import-overlays";
    base += " -I " + quote(sdk + "/usr/lib/swift/shims");
    if (const char* h = getenv("HOME")) {
      std::string pp = std::string(h) + "/.local/share/xbuild/oam-plugins";
      base += " -external-plugin-path " + quote(pp) + "#" + quote(pp + "/OpenAppleMacrosServer");
    }
    base += " -parse-as-library -swift-version 5 -module-name " + quote(entry.name) +
            " -package-name " + quote("xbuild-packages") +
            " -I " + quote(mods.string());
    for (const auto& dir : link.frameworkDirs) base += " -F " + quote(dir);
    for (const auto& header : includeHeaders) base += " -I " + quote(header.string());
    for (const auto& dir : entry.includeDirs) base += " -I " + quote(dir.string());
    std::string sources;
    for (const auto& source : entry.sources) sources += " " + quote(source);

    // Whole-module compile to one object, then emit the module beside it.
    // A single command cannot do both: -o is rejected when the compiler
    // produces more than one output file.
    std::string compile = base + " -whole-module-optimization -c -o " +
                          quote(objectPath.string()) + sources;
    if (debug) std::fprintf(stderr, "xbuild: package compile %s\n", compile.c_str());
    if (run(compile, unit.dir) != 0) {
      return fail("Swift package target failed to compile: " + entry.name);
    }
    std::string emit = base + " -emit-module -emit-module-path " +
                       quote(modulePath.string()) + sources;
    if (run(emit, unit.dir) != 0) {
      return fail("Swift package target failed to emit a module: " + entry.name);
    }
    std::string ar = find_tool("llvm-ar");
    if (ar == "llvm-ar") ar = find_tool("ar");
    std::string archive = quote(ar) + " crs " + quote(archivePath.string()) + " " +
                          quote(objectPath.string());
    if (run(archive, mods) != 0) {
      return fail("could not archive Swift package target: " + entry.name);
    }
    link.includeDirs.push_back(mods.string());
    link.archives.push_back(archivePath);
    for (const auto& dir : entry.includeDirs) includeHeaders.push_back(dir);
    return true;
  };

  build_product = [&](PackageUnit& unit, const std::string& product) -> bool {
    // Products map onto targets by name here: SwiftPM names a library target's
    // product after the target, which is what the vendored packages do.
    PackageTarget* entry = find_package_target(graph, unit.dir, product);
    if (!entry) {
      // Fall back to a manifest lookup for products whose name differs.
      std::string describe;
      run_capture(quote(tool) + " package --package-path " + quote(unit.dir.string()) +
                      " describe --type json",
                  describe, unit.dir);
      xbuild::Json info;
      xbuild::JsonParser parser(describe);
      if (parser.parse(info)) {
        if (const xbuild::Json* products = info.get("products")) {
          for (const auto& candidate : products->array) {
            if (json_str(candidate.get("name")) != product) continue;
            if (const xbuild::Json* targets = candidate.get("targets")) {
              for (const auto& name : targets->array) {
                PackageTarget* found =
                    find_package_target(graph, unit.dir, json_str(&name));
                if (found && !build_target_entry(unit, *found)) return false;
              }
            }
          }
        }
      }
      return true;
    }
    return build_target_entry(unit, *entry);
  };

  for (const auto& entry : target.packageProducts) {
    auto path = project.packages.find(entry.first);
    if (path == project.packages.end()) return fail("unknown package: " + entry.first);
    PackageUnit* unit = graph.find_dir(fs::absolute(path->second));
    if (!unit) return fail("package not loaded: " + entry.first);
    if (!build_product(*unit, entry.second)) return false;
  }

  for (const auto& header : includeHeaders) link.includeDirs.push_back(header.string());
  for (const auto& archive : resolvedLibs) link.archives.push_back(archive);
  if (std::getenv("XBUILD_DEBUG_PACKAGES")) {
    for (const auto& dir : link.includeDirs) std::fprintf(stderr, "xbuild: -I %s\n", dir.c_str());
    for (const auto& dir : link.frameworkDirs) std::fprintf(stderr, "xbuild: -F %s\n", dir.c_str());
    for (const auto& fw : link.frameworks) std::fprintf(stderr, "xbuild: -framework %s\n", fw.c_str());
    for (const auto& archive : link.archives) {
      std::fprintf(stderr, "xbuild: archive %s\n", archive.c_str());
    }
  }
  return true;
}
