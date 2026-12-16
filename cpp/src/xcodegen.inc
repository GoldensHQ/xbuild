// SPDX-License-Identifier: GPL-3.0-or-later
//
// XcodeGen project.yml support. Included from native_build.cpp so it can share
// the Target model and native compile/link/bundle pipeline.

using xbuild::Yaml;

std::string yaml_text(const Yaml* node) {
  return node && node->type == Yaml::Scalar ? node->scalar : std::string();
}

std::vector<std::string> yaml_strings(const Yaml* node) {
  std::vector<std::string> out;
  if (!node) return out;
  if (node->type == Yaml::Scalar) out.push_back(node->scalar);
  if (node->type == Yaml::Seq) {
    for (const auto& item : node->seq) {
      if (item.type == Yaml::Scalar) out.push_back(item.scalar);
    }
  }
  return out;
}

void apply_setting_values(Settings& out, const Yaml& map) {
  if (map.type != Yaml::Map) return;
  for (const auto& kv : map.map) {
    if (kv.second.type == Yaml::Seq) {
      out[kv.first] = yaml_strings(&kv.second);
    } else if (kv.second.type == Yaml::Scalar) {
      out[kv.first] = {kv.second.scalar};
    } else if (kv.second.type == Yaml::Null) {
      out[kv.first].clear();
    }
  }
}

void apply_settings(Settings& out, const Yaml* node, const std::string& configuration) {
  if (!node || node->type != Yaml::Map) return;
  if (node->get("base") || node->get("configs")) {
    if (const Yaml* base = node->get("base")) apply_setting_values(out, *base);
    if (const Yaml* configs = node->get("configs")) {
      if (const Yaml* config = configs->get(configuration)) apply_setting_values(out, *config);
    }
    return;
  }
  apply_setting_values(out, *node);
}

std::string yaml_platform_version(const Yaml* node, const std::string& platform) {
  if (!node) return std::string();
  if (node->type == Yaml::Scalar) return node->scalar;
  if (node->type == Yaml::Map) {
    if (const Yaml* value = node->get(platform)) return yaml_text(value);
    if (const Yaml* value = node->get("iOS")) return yaml_text(value);
  }
  return std::string();
}

std::string slash_path(const fs::path& path) {
  std::string out = path.generic_string();
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  return out;
}

bool glob_match_impl(const std::string& pattern, size_t pi, const std::string& value, size_t vi) {
  while (pi < pattern.size()) {
    if (pattern[pi] == '*') {
      bool deep = pi + 1 < pattern.size() && pattern[pi + 1] == '*';
      size_t next = pi + (deep ? 2 : 1);
      if (deep && next < pattern.size() && pattern[next] == '/') ++next;
      for (size_t at = vi; at <= value.size(); ++at) {
        if (!deep && at > vi && value[at - 1] == '/') break;
        if (glob_match_impl(pattern, next, value, at)) return true;
      }
      return false;
    }
    if (vi >= value.size()) return false;
    if (pattern[pi] == '?') {
      if (value[vi] == '/') return false;
    } else if (pattern[pi] != value[vi]) {
      return false;
    }
    ++pi;
    ++vi;
  }
  return vi == value.size();
}

bool glob_match(const std::string& pattern, const std::string& value) {
  return glob_match_impl(slash_path(pattern), 0, slash_path(value), 0);
}

bool excluded_path(const fs::path& path, const fs::path& base,
                   const std::vector<std::string>& patterns) {
  if (patterns.empty()) return false;
  std::string rel = slash_path(path.lexically_relative(base));
  for (auto pattern : patterns) {
    while (!pattern.empty() && pattern[0] == '/') pattern.erase(pattern.begin());
    std::string clean = slash_path(pattern);
    if (glob_match(clean, rel) || rel == clean ||
        (rel.size() > clean.size() && rel.compare(0, clean.size(), clean) == 0 &&
         rel[clean.size()] == '/')) {
      return true;
    }
  }
  return false;
}

bool source_extension(const fs::path& path) {
  static const std::set<std::string> extensions = {
      ".swift", ".m", ".mm", ".c", ".cc", ".cpp", ".cxx", ".s", ".S"};
  return extensions.count(path.extension().string()) != 0;
}

bool resource_directory(const fs::path& path) {
  static const std::set<std::string> extensions = {
      ".xcassets", ".icon", ".bundle", ".framework", ".xcframework",
      ".storyboard", ".xib", ".lproj", ".atlas", ".scnassets",
      ".xcdatamodeld", ".xcmappingmodel", ".rcproject", ".playground",
      ".docc"};
  return extensions.count(path.extension().string()) != 0;
}

void add_resource(Target& target, const fs::path& path, std::set<std::string>& seen) {
  if (path.filename() == "Info.plist") return;
  if (seen.insert(path.string()).second) target.resources.push_back(path);
}

void collect_tree(Target& target, const fs::path& path, const fs::path& base,
                  const std::vector<std::string>& excludes,
                  std::set<std::string>& seenSources, std::set<std::string>& seenResources) {
  std::error_code ec;
  if (!fs::exists(path, ec)) return;
  if (excluded_path(path, base, excludes)) return;

  if (fs::is_directory(path, ec)) {
    if (resource_directory(path)) {
      add_resource(target, path, seenResources);
      return;
    }
    std::vector<fs::path> children;
    for (const auto& entry : fs::directory_iterator(path, ec)) {
      if (entry.path().filename().string().rfind(".", 0) != 0 ||
          entry.path().extension() == ".lproj") {
        children.push_back(entry.path());
      }
    }
    std::sort(children.begin(), children.end());
    for (const auto& child : children) {
      collect_tree(target, child, base, excludes, seenSources, seenResources);
    }
    return;
  }

  if (source_extension(path)) {
    if (seenSources.insert(path.string()).second) target.sources.push_back(path);
  } else {
    add_resource(target, path, seenResources);
  }
}

void collect_item(Target& target, const Yaml& item, const fs::path& base,
                  std::set<std::string>& seenSources, std::set<std::string>& seenResources) {
  fs::path path;
  bool folder = false;
  bool forceResources = false;
  std::vector<std::string> excludes;

  if (item.type == Yaml::Scalar) {
    path = item.scalar;
  } else if (item.type == Yaml::Map) {
    path = yaml_text(item.get("path"));
    folder = yaml_text(item.get("type")) == "folder";
    forceResources = yaml_text(item.get("buildPhase")) == "resources";
    excludes = yaml_strings(item.get("excludes"));
  }
  if (path.empty()) return;

  fs::path resolved = path.is_absolute() ? path : base / path;
  if (!fs::exists(resolved)) return;
  if (folder) {
    add_resource(target, resolved, seenResources);
    return;
  }
  if (forceResources && fs::is_directory(resolved)) {
    add_resource(target, resolved, seenResources);
    return;
  }
  collect_tree(target, resolved, base, excludes, seenSources, seenResources);
}

std::string xml_escape(const std::string& value) {
  std::string out;
  for (char c : value) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out += c;
    }
  }
  return out;
}

void plist_value(std::string& out, const Yaml& value, int depth) {
  std::string pad(static_cast<size_t>(depth) * 2, ' ');
  if (value.type == Yaml::Map) {
    if (value.map.empty()) {
      out += "<dict/>";
      return;
    }
    out += "<dict>\n";
    for (const auto& kv : value.map) {
      out += pad + "  <key>" + xml_escape(kv.first) + "</key>\n" + pad + "  ";
      plist_value(out, kv.second, depth + 1);
      out += "\n";
    }
    out += pad + "</dict>";
    return;
  }
  if (value.type == Yaml::Seq) {
    if (value.seq.empty()) {
      out += "<array/>";
      return;
    }
    out += "<array>\n";
    for (const auto& item : value.seq) {
      out += pad + "  ";
      plist_value(out, item, depth + 1);
      out += "\n";
    }
    out += pad + "</array>";
    return;
  }
  if (value.type == Yaml::Null) {
    out += "<string></string>";
    return;
  }
  if (value.scalar == "true" || value.scalar == "YES") {
    out += "<true/>";
  } else if (value.scalar == "false" || value.scalar == "NO") {
    out += "<false/>";
  } else {
    out += "<string>" + xml_escape(value.scalar) + "</string>";
  }
}

Yaml make_info_plist(const std::string& productType, const Yaml* properties) {
  Yaml root;
  root.type = Yaml::Map;
  auto put = [&](const std::string& key, const std::string& value) {
    Yaml scalar;
    scalar.type = Yaml::Scalar;
    scalar.scalar = value;
    root.map[key] = scalar;
  };
  put("CFBundleDevelopmentRegion", "$(DEVELOPMENT_LANGUAGE)");
  put("CFBundleExecutable", "$(EXECUTABLE_NAME)");
  put("CFBundleIdentifier", "$(PRODUCT_BUNDLE_IDENTIFIER)");
  put("CFBundleInfoDictionaryVersion", "6.0");
  put("CFBundleName", "$(PRODUCT_NAME)");
  std::string packageType = "APPL";
  if (productType.find("extension") != std::string::npos) packageType = "XPC!";
  else if (productType.find("framework") != std::string::npos) packageType = "FMWK";
  else if (productType.find("bundle") != std::string::npos) packageType = "BNDL";
  put("CFBundlePackageType", packageType);
  put("CFBundleShortVersionString", "1.0");
  put("CFBundleVersion", "1");
  if (productType.find("application") != std::string::npos) {
    Yaml launch;
    launch.type = Yaml::Map;
    root.map["UILaunchScreen"] = launch;
  }
  if (properties && properties->type == Yaml::Map) {
    for (const auto& kv : properties->map) root.map[kv.first] = kv.second;
  }
  return root;
}

bool product_type(const std::string& type, const std::string& name,
                  std::string& productType, std::string& productPath) {
  if (type == "application" || type == "com.apple.product-type.application") {
    productType = "com.apple.product-type.application";
    productPath = name + ".app";
  } else if (type == "app-extension" || type == "com.apple.product-type.app-extension") {
    productType = "com.apple.product-type.app-extension";
    productPath = name + ".appex";
  } else if (type == "framework" || type == "com.apple.product-type.framework") {
    productType = "com.apple.product-type.framework";
    productPath = name + ".framework";
  } else if (type == "static-library" || type == "com.apple.product-type.library.static") {
    productType = "com.apple.product-type.library.static";
    productPath = "lib" + name + ".a";
  } else if (type == "dynamic-library" || type == "com.apple.product-type.library.dynamic") {
    productType = "com.apple.product-type.library.dynamic";
    productPath = "lib" + name + ".dylib";
  } else if (type == "bundle" || type == "com.apple.product-type.bundle") {
    productType = "com.apple.product-type.bundle";
    productPath = name + ".bundle";
  } else if (type == "tool" || type == "command-line-tool") {
    productType = "com.apple.product-type.tool";
    productPath = name;
  } else {
    return false;
  }
  return true;
}

bool ios_target(const Yaml& target) {
  const Yaml* platform = target.get("platform");
  if (!platform) {
    const Yaml* destinations = target.get("supportedDestinations");
    if (!destinations) return true;
    for (const auto& item : yaml_strings(destinations)) {
      if (item == "iOS" || item == "ios") return true;
    }
    return false;
  }
  if (platform->type == Yaml::Scalar) {
    return platform->scalar == "iOS" || platform->scalar == "ios";
  }
  for (const auto& item : yaml_strings(platform)) {
    if (item == "iOS" || item == "ios") return true;
  }
  return false;
}

void add_scripts(Target& target, const Yaml* scripts, const fs::path& base, bool pre) {
  if (!scripts || scripts->type != Yaml::Seq) return;
  for (const auto& item : scripts->seq) {
    if (item.type != Yaml::Map) continue;
    std::string name = yaml_text(item.get("name"));
    std::string body = yaml_text(item.get("script"));
    std::string path = yaml_text(item.get("path"));
    if (body.empty() && !path.empty()) {
      fs::path file = path;
      if (file.is_relative()) file = base / file;
      body = read_file(file);
    }
    if (name.empty()) name = pre ? "Pre-build script" : "Post-build script";
    if (!body.empty()) {
      if (pre) target.preScripts.push_back({name, body});
      else target.postScripts.push_back({name, body});
    }
  }
}

int xcodegen_build_impl(const char* specPath, const char* configuration,
                        const char* sdkArg, const char* derivedData,
                        char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return 1;
  };
  prepare_toolchain();
  if (!specPath) return fail("no project.yml path");

  fs::path specFile = fs::absolute(specPath);
  std::error_code ec;
  if (fs::is_directory(specFile, ec)) {
    specFile /= fs::exists(specFile / "project.yml", ec) ? "project.yml" : "project.yaml";
  }
  if (!fs::exists(specFile, ec)) return fail("no project.yml at " + specFile.string());
  const fs::path base = specFile.parent_path();

  xbuild::YamlParser parser(read_file(specFile));
  Yaml root;
  if (!parser.parse(root) || root.type != Yaml::Map) {
    return fail("could not parse " + specFile.string());
  }

  const std::string configurationName =
      configuration && *configuration ? configuration : "Debug";
  std::string sdk = find_sdk(sdkArg ? sdkArg : "", base);
  if (sdk.empty()) return fail("no iPhoneOS SDK found (set XBUILD_SDK)");

  fs::path derived = derivedData ? fs::absolute(derivedData)
                                 : (base / "build" / "xbuild-derived");
  fs::path products = derived / "Build" / "Products" / (configurationName + "-iphoneos");
  fs::path intermediates = derived / "Build" / "Intermediates.noindex";
  fs::create_directories(products);
  fs::create_directories(intermediates);

  const Yaml* options = root.get("options");
  std::string bundlePrefix = yaml_text(options ? options->get("bundleIdPrefix") : nullptr);
  std::string language = yaml_text(options ? options->get("developmentLanguage") : nullptr);
  if (language.empty()) language = "en";
  const Yaml* optionDeployment = options ? options->get("deploymentTarget") : nullptr;

  Project project;
  project.dir = base;
  project.language = language;
  apply_settings(project.projectSettings, root.get("settings"), configurationName);

  // Local SwiftPM packages the targets can depend on. Only `path:` entries are
  // buildable without a package registry; remote ones are ignored here.
  if (const Yaml* packages = root.get("packages")) {
    if (packages->type == Yaml::Map) {
      for (const auto& entry : packages->map) {
        std::string path = yaml_text(entry.second.get("path"));
        if (path.empty()) continue;
        fs::path resolved = path;
        if (resolved.is_relative()) resolved = base / resolved;
        project.packages[entry.first] = fs::absolute(resolved);
      }
    }
  }

  std::map<std::string, std::string> projectBuiltins;
  projectBuiltins["SRCROOT"] = base.string();
  projectBuiltins["PROJECT_NAME"] = yaml_text(root.get("name"));
  if (projectBuiltins["PROJECT_NAME"].empty()) {
    projectBuiltins["PROJECT_NAME"] = base.filename().string();
  }
  projectBuiltins["CONFIGURATION"] = configurationName;
  projectBuiltins["PLATFORM_NAME"] = "iphoneos";
  projectBuiltins["EFFECTIVE_PLATFORM_NAME"] = "-iphoneos";
  projectBuiltins["DEVELOPMENT_LANGUAGE"] = language;

  const Yaml* targets = root.get("targets");
  if (!targets || targets->type != Yaml::Map || targets->map.empty()) {
    return fail("project.yml has no targets");
  }

  std::vector<Target> list;
  for (const auto& kv : targets->map) {
    const std::string& name = kv.first;
    const Yaml& targetSpec = kv.second;
    if (targetSpec.type != Yaml::Map || !ios_target(targetSpec)) continue;

    std::string type = yaml_text(targetSpec.get("type"));
    std::string productTypeValue;
    std::string productPath;
    if (!product_type(type, name, productTypeValue, productPath)) continue;

    Target target;
    target.id = name;
    target.name = name;
    target.productType = productTypeValue;
    target.productPath = productPath;
    target.settings = project.projectSettings;
    apply_settings(target.settings, targetSpec.get("settings"), configurationName);
    target.builtins = projectBuiltins;
    target.builtins["TARGET_NAME"] = name;

    std::string productName = scalar(target.settings, "PRODUCT_NAME", target.builtins);
    if (productName.empty()) productName = name;
    target.builtins["PRODUCT_NAME"] = productName;
    target.builtins["EXECUTABLE_NAME"] = productName;

    std::string bundleId =
        scalar(target.settings, "PRODUCT_BUNDLE_IDENTIFIER", target.builtins);
    if (bundleId.empty()) {
      bundleId = (bundlePrefix.empty() ? "com.example" : bundlePrefix) + "." + name;
      target.settings["PRODUCT_BUNDLE_IDENTIFIER"] = {bundleId};
    }
    target.builtins["PRODUCT_BUNDLE_IDENTIFIER"] = bundleId;

    std::string deployment =
        yaml_platform_version(targetSpec.get("deploymentTarget"), "iOS");
    if (deployment.empty()) deployment = yaml_platform_version(optionDeployment, "iOS");
    // A spec can also state the minimum in settings; keep that instead of
    // overwriting it with the default.
    if (deployment.empty()) {
      deployment = scalar(target.settings, "IPHONEOS_DEPLOYMENT_TARGET", target.builtins);
    }
    if (deployment.empty()) deployment = "17.0";
    target.settings["IPHONEOS_DEPLOYMENT_TARGET"] = {deployment};

    std::string module = scalar(target.settings, "PRODUCT_MODULE_NAME", target.builtins);
    if (module.empty()) module = module_name(productName);
    target.module = module;
    target.builtins["PRODUCT_MODULE_NAME"] = module;

    const Yaml* info = targetSpec.get("info");
    std::string infoPath = scalar(target.settings, "INFOPLIST_FILE", target.builtins);
    const Yaml* properties = info ? info->get("properties") : nullptr;
    if (info) {
      std::string declared = yaml_text(info->get("path"));
      if (!declared.empty()) infoPath = declared;
    }
    if (!infoPath.empty()) {
      fs::path resolved = infoPath;
      if (resolved.is_relative()) resolved = base / resolved;
      target.settings["INFOPLIST_FILE"] = {resolved.string()};
    } else {
      fs::path generated = derived / "XcodeGen" / (name + "-Info.plist");
      std::string plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                          "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                          "<plist version=\"1.0\">\n";
      Yaml infoRoot = make_info_plist(productTypeValue, properties);
      plist_value(plist, infoRoot, 0);
      plist += "\n</plist>\n";
      write_file(generated, plist);
      target.settings["INFOPLIST_FILE"] = {generated.string()};
    }

    std::set<std::string> seenSources;
    std::set<std::string> seenResources;
    if (const Yaml* sources = targetSpec.get("sources")) {
      if (sources->type == Yaml::Seq) {
        for (const auto& item : sources->seq) {
          collect_item(target, item, base, seenSources, seenResources);
        }
      } else {
        collect_item(target, *sources, base, seenSources, seenResources);
      }
    }
    if (const Yaml* resources = targetSpec.get("resources")) {
      if (resources->type == Yaml::Seq) {
        for (const auto& item : resources->seq) {
          collect_item(target, item, base, seenSources, seenResources);
        }
      } else {
        collect_item(target, *resources, base, seenSources, seenResources);
      }
    }

    if (const Yaml* dependencies = targetSpec.get("dependencies")) {
      for (const auto& dependency : dependencies->seq) {
        if (dependency.type != Yaml::Map) continue;
        std::string dependencyTarget = yaml_text(dependency.get("target"));
        if (!dependencyTarget.empty()) target.dependencies.push_back(dependencyTarget);

        std::string framework = yaml_text(dependency.get("framework"));
        if (!framework.empty()) {
          fs::path path = framework;
          std::string frameworkName = path.stem().string();
          if (std::find(target.frameworks.begin(), target.frameworks.end(), frameworkName) ==
              target.frameworks.end()) {
            target.frameworks.push_back(frameworkName);
          }
          if (path.has_parent_path()) {
            fs::path search = path.parent_path();
            if (search.is_relative()) search = base / search;
            target.settings["FRAMEWORK_SEARCH_PATHS"].push_back(search.string());
          }
        }

        // `- package: Minimuxer` with an optional `product:`. Package products
        // are compiled and linked by build_swift_packages().
        std::string packageName = yaml_text(dependency.get("package"));
        if (!packageName.empty()) {
          std::string product = yaml_text(dependency.get("product"));
          if (product.empty()) product = packageName;
          target.packageProducts.push_back({packageName, product});
        }

        std::string library = yaml_text(dependency.get("sdk"));
        if (!library.empty()) {
          fs::path path = library;
          std::string libName = path.filename().string();
          // A `- sdk: Name.framework` entry is a framework, not a library.
          if (libName.size() > 10 &&
              libName.compare(libName.size() - 10, 10, ".framework") == 0) {
            std::string frameworkName = libName.substr(0, libName.size() - 10);
            if (std::find(target.frameworks.begin(), target.frameworks.end(),
                          frameworkName) == target.frameworks.end()) {
              target.frameworks.push_back(frameworkName);
            }
            continue;
          }
          if (libName.size() > 4 && libName.compare(libName.size() - 4, 4, ".tbd") == 0) {
            libName = libName.substr(0, libName.size() - 4);
          }
          if (libName.size() > 3 && libName.compare(0, 3, "lib") == 0) {
            libName = libName.substr(3);
          }
          if (!libName.empty()) target.settings["OTHER_LDFLAGS"].push_back("-l" + libName);
        }
      }
    }

    add_scripts(target, targetSpec.get("preBuildScripts"), base, true);
    add_scripts(target, targetSpec.get("postBuildScripts"), base, false);
    list.push_back(std::move(target));
  }

  if (list.empty()) return fail("project.yml has no buildable iOS targets");

  std::map<std::string, const Target*> byName;
  for (const auto& target : list) byName[target.name] = &target;

  for (auto& target : list) {
    for (const auto& dependency : target.dependencies) {
      auto it = byName.find(dependency);
      if (it == byName.end()) continue;
      const Target& dep = *it->second;
      if (dep.productType.find("framework") != std::string::npos) {
        if (std::find(target.frameworks.begin(), target.frameworks.end(), dep.name) ==
            target.frameworks.end()) {
          target.frameworks.push_back(dep.name);
        }
        target.settings["FRAMEWORK_SEARCH_PATHS"].push_back(products.string());
      } else if (dep.productType.find("library") != std::string::npos) {
        target.settings["LIBRARY_SEARCH_PATHS"].push_back(products.string());
        target.settings["OTHER_LDFLAGS"].push_back("-l" + dep.name);
      }
    }
  }

  std::stable_sort(list.begin(), list.end(), [](const Target& a, const Target& b) {
    bool ae = a.productType.find("extension") != std::string::npos;
    bool be = b.productType.find("extension") != std::string::npos;
    return ae && !be;
  });

  std::vector<std::string> built;
  std::set<std::string> builtNames;
  std::set<std::string> allNames;
  for (const auto& target : list) allNames.insert(target.name);

  size_t remaining = list.size();
  while (remaining > 0) {
    bool progress = false;
    for (auto& target : list) {
      if (builtNames.count(target.name)) continue;
      bool ready = true;
      for (const auto& dependency : target.dependencies) {
        if (allNames.count(dependency) && !builtNames.count(dependency)) {
          ready = false;
          break;
        }
      }
      if (!ready) continue;
      if (build_target(project, target, configurationName, sdk, products, intermediates,
                       built, err, errlen) != 0) {
        return 1;
      }
      builtNames.insert(target.name);
      --remaining;
      progress = true;
    }
    if (!progress) return fail("dependency cycle in project.yml targets");
  }

  for (const auto& target : list) {
    if (target.productType.find("application") == std::string::npos) continue;
    fs::path app = products / target.productPath;
    for (const auto& other : list) {
      if (other.productType.find("extension") != std::string::npos) {
        fs::path src = products / other.productPath;
        if (fs::exists(src)) copy_tree(src, app / "PlugIns" / other.productPath);
      } else if (other.productType.find("framework") != std::string::npos) {
        fs::path src = products / other.productPath;
        if (fs::exists(src)) copy_tree(src, app / "Frameworks" / other.productPath);
      }
    }
  }

  std::printf("xbuild native (XcodeGen): %s\n", sdk.c_str());
  return 0;
}
