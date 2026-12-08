// String Catalog compiler: the native replacement for xcstringstool's
// `compile` command. Emits one .strings (and .stringsdict when plural
// variations are present) per language, the same layout SwiftBuild/xtool
// expect from an Xcode build.

#include "string_catalog.h"

#include "json.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write_file(const fs::path& path, const std::string& data) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out << data;
}

std::string escape_strings(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (char c : value) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"': out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

std::string escape_xml(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (char c : value) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out += c; break;
    }
  }
  return out;
}

struct Plural {
  std::map<std::string, std::string> categories;
};

struct Localization {
  bool hasUnit = false;
  std::string value;
  Plural plural;
  bool hasPlural = false;
};

using Languages = std::map<std::string, std::map<std::string, Localization>>;

void read_entry(const std::string& key, const xbuild::Json& entry, Languages& languages) {
  if (entry.type != xbuild::Json::Object) return;
  if (const auto* translate = entry.get("shouldTranslate");
      translate && translate->type == xbuild::Json::Bool && !translate->boolean)
    return;

  const auto* localizations = entry.get("localizations");
  if (!localizations || localizations->type != xbuild::Json::Object) return;

  for (const auto& [language, loc] : localizations->object) {
    if (loc.type != xbuild::Json::Object) continue;
    Localization out;
    if (const auto* unit = loc.get("stringUnit"); unit && unit->type == xbuild::Json::Object) {
      if (const auto* value = unit->get("value"); value && value->type == xbuild::Json::String) {
        out.hasUnit = true;
        out.value = value->text;
      }
    }
    if (const auto* variations = loc.get("variations");
        variations && variations->type == xbuild::Json::Object) {
      if (const auto* plural = variations->get("plural");
          plural && plural->type == xbuild::Json::Object) {
        out.hasPlural = true;
        for (const auto& [category, rule] : plural->object) {
          if (rule.type != xbuild::Json::Object) continue;
          const auto* unit = rule.get("stringUnit");
          if (!unit || unit->type != xbuild::Json::Object) continue;
          const auto* value = unit->get("value");
          if (!value || value->type != xbuild::Json::String) continue;
          out.plural.categories[category] = value->text;
        }
      }
    }
    languages[language][key] = out;
  }
}

std::string stringsdict(const std::map<std::string, Localization>& entries) {
  std::ostringstream out;
  out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
         "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
      << "<plist version=\"1.0\">\n<dict>\n";
  for (const auto& [key, loc] : entries) {
    if (!loc.hasPlural) continue;
    out << "  <key>" << escape_xml(key) << "</key>\n  <dict>\n"
        << "    <key>NSStringLocalizedFormatKey</key>\n"
        << "    <string>%#@value@</string>\n"
        << "    <key>value</key>\n    <dict>\n"
        << "      <key>NSStringFormatSpecTypeKey</key>\n"
        << "      <string>NSStringPluralRuleType</string>\n"
        << "      <key>NSStringFormatValueTypeKey</key>\n"
        << "      <string>d</string>\n";
    for (const auto& [category, value] : loc.plural.categories) {
      out << "      <key>" << escape_xml(category) << "</key>\n"
          << "      <string>" << escape_xml(value) << "</string>\n";
    }
    out << "    </dict>\n  </dict>\n";
  }
  out << "</dict>\n</plist>\n";
  return out.str();
}

}  // namespace

int xbuild_compile_string_catalog(const std::string& catalogPath,
                                  const std::string& bundleDir,
                                  char* err, size_t errlen) {
  auto fail = [&](const std::string& message) {
    if (err && errlen) std::snprintf(err, errlen, "%s", message.c_str());
    return 1;
  };

  fs::path catalog(catalogPath);
  if (!fs::exists(catalog)) return fail("string catalog missing: " + catalogPath);

  xbuild::Json root;
  xbuild::JsonParser parser(read_file(catalog));
  if (!parser.parse(root) || root.type != xbuild::Json::Object)
    return fail("invalid string catalog: " + catalogPath);

  std::string sourceLanguage = "en";
  if (const auto* source = root.get("sourceLanguage");
      source && source->type == xbuild::Json::String)
    sourceLanguage = source->text;

  const auto* strings = root.get("strings");
  if (!strings || strings->type != xbuild::Json::Object)
    return fail("string catalog has no strings: " + catalogPath);

  Languages languages;
  for (const auto& [key, entry] : strings->object) {
    Languages one;
    read_entry(key, entry, one);
    if (one.empty()) {
      // The key itself is the source-language string when no localization
      // block was written for it.
      Localization loc;
      loc.hasUnit = true;
      loc.value = key;
      languages[sourceLanguage][key] = loc;
      continue;
    }
    for (auto& [language, entries] : one) {
      languages[language][key] = entries.begin()->second;
    }
  }

  std::string stem = catalog.stem().string();
  for (const auto& [language, entries] : languages) {
    bool hasPlural = false;
    for (const auto& [key, loc] : entries) {
      (void)key;
      if (loc.hasPlural && !loc.plural.categories.empty()) hasPlural = true;
    }

    fs::path lproj = fs::path(bundleDir) / (language + ".lproj");
    fs::create_directories(lproj);

    std::ostringstream strings;
    strings << "/* " << stem << ".strings (" << language << ") */\n\n";
    for (const auto& [key, loc] : entries) {
      if (loc.hasPlural && !loc.plural.categories.empty()) continue;
      if (!loc.hasUnit) continue;
      strings << "\"" << escape_strings(key) << "\" = \"" << escape_strings(loc.value)
              << "\";\n";
    }
    write_file(lproj / (stem + ".strings"), strings.str());

    if (hasPlural) write_file(lproj / (stem + ".stringsdict"), stringsdict(entries));
  }

  return 0;
}
