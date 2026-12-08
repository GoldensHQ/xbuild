#pragma once

// Minimal JSON reader used for .xcstrings catalogs. Only what the catalog
// format needs: objects, arrays, strings, numbers, booleans and null.

#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace xbuild {

struct Json {
  enum Type { Null, Bool, Number, String, Array, Object } type = Null;
  bool boolean = false;
  double number = 0;
  std::string text;
  std::vector<Json> array;
  std::map<std::string, Json> object;

  const Json* get(const std::string& key) const {
    if (type != Object) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
  }
};

class JsonParser {
 public:
  explicit JsonParser(std::string source) : src_(std::move(source)) {}

  bool parse(Json& out) {
    skip();
    if (!value(out)) return false;
    skip();
    return pos_ >= src_.size();
  }

  const std::string& error() const { return error_; }

 private:
  std::string src_;
  size_t pos_ = 0;
  std::string error_;

  bool fail(const char* message) {
    if (error_.empty()) error_ = message;
    return false;
  }

  void skip() {
    while (pos_ < src_.size()) {
      unsigned char c = static_cast<unsigned char>(src_[pos_]);
      if (std::isspace(c)) {
        ++pos_;
      } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '/') {
        while (pos_ < src_.size() && src_[pos_] != '\n') ++pos_;
      } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '*') {
        pos_ += 2;
        while (pos_ + 1 < src_.size() && !(src_[pos_] == '*' && src_[pos_ + 1] == '/')) ++pos_;
        pos_ = pos_ + 2 <= src_.size() ? pos_ + 2 : src_.size();
      } else {
        break;
      }
    }
  }

  bool value(Json& out) {
    skip();
    if (pos_ >= src_.size()) return fail("unexpected end of JSON");
    char c = src_[pos_];
    if (c == '{') return object(out);
    if (c == '[') return array(out);
    if (c == '"') {
      out.type = Json::String;
      return string(out.text);
    }
    if (c == 't' && src_.compare(pos_, 4, "true") == 0) {
      out.type = Json::Bool;
      out.boolean = true;
      pos_ += 4;
      return true;
    }
    if (c == 'f' && src_.compare(pos_, 5, "false") == 0) {
      out.type = Json::Bool;
      pos_ += 5;
      return true;
    }
    if (c == 'n' && src_.compare(pos_, 4, "null") == 0) {
      out.type = Json::Null;
      pos_ += 4;
      return true;
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
      size_t start = pos_;
      ++pos_;
      while (pos_ < src_.size() &&
             (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.' ||
              src_[pos_] == 'e' || src_[pos_] == 'E' || src_[pos_] == '+' || src_[pos_] == '-'))
        ++pos_;
      out.type = Json::Number;
      out.number = std::strtod(src_.substr(start, pos_ - start).c_str(), nullptr);
      return true;
    }
    return fail("unexpected JSON token");
  }

  bool string(std::string& out) {
    if (pos_ >= src_.size() || src_[pos_] != '"') return fail("expected string");
    ++pos_;
    out.clear();
    while (pos_ < src_.size()) {
      char c = src_[pos_++];
      if (c == '"') return true;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (pos_ >= src_.size()) return fail("unterminated escape");
      char e = src_[pos_++];
      switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          if (pos_ + 4 > src_.size()) return fail("short unicode escape");
          unsigned code = 0;
          for (int i = 0; i < 4; ++i) {
            char h = src_[pos_++];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= unsigned(h - '0');
            else if (h >= 'a' && h <= 'f') code |= unsigned(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= unsigned(h - 'A' + 10);
            else return fail("bad unicode escape");
          }
          // Encode UTF-16 code units, combining surrogate pairs.
          if (code >= 0xD800 && code <= 0xDBFF && pos_ + 6 <= src_.size() &&
              src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
            unsigned low = 0;
            size_t save = pos_;
            pos_ += 2;
            for (int i = 0; i < 4; ++i) {
              char h = src_[pos_++];
              low <<= 4;
              if (h >= '0' && h <= '9') low |= unsigned(h - '0');
              else if (h >= 'a' && h <= 'f') low |= unsigned(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') low |= unsigned(h - 'A' + 10);
              else { pos_ = save; low = 0; break; }
            }
            if (low >= 0xDC00 && low <= 0xDFFF) {
              code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            } else {
              pos_ = save;
            }
          }
          append_utf8(out, code);
          break;
        }
        default: return fail("unknown escape");
      }
    }
    return fail("unterminated string");
  }

  static void append_utf8(std::string& out, unsigned code) {
    if (code <= 0x7F) {
      out += char(code);
    } else if (code <= 0x7FF) {
      out += char(0xC0 | (code >> 6));
      out += char(0x80 | (code & 0x3F));
    } else if (code <= 0xFFFF) {
      out += char(0xE0 | (code >> 12));
      out += char(0x80 | ((code >> 6) & 0x3F));
      out += char(0x80 | (code & 0x3F));
    } else {
      out += char(0xF0 | (code >> 18));
      out += char(0x80 | ((code >> 12) & 0x3F));
      out += char(0x80 | ((code >> 6) & 0x3F));
      out += char(0x80 | (code & 0x3F));
    }
  }

  bool object(Json& out) {
    out.type = Json::Object;
    ++pos_;
    skip();
    if (pos_ < src_.size() && src_[pos_] == '}') {
      ++pos_;
      return true;
    }
    for (;;) {
      skip();
      std::string key;
      if (!string(key)) return false;
      skip();
      if (pos_ >= src_.size() || src_[pos_] != ':') return fail("expected ':'");
      ++pos_;
      Json child;
      if (!value(child)) return false;
      out.object[key] = std::move(child);
      skip();
      if (pos_ < src_.size() && src_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < src_.size() && src_[pos_] == '}') {
        ++pos_;
        return true;
      }
      return fail("expected ',' or '}'");
    }
  }

  bool array(Json& out) {
    out.type = Json::Array;
    ++pos_;
    skip();
    if (pos_ < src_.size() && src_[pos_] == ']') {
      ++pos_;
      return true;
    }
    for (;;) {
      Json child;
      if (!value(child)) return false;
      out.array.push_back(std::move(child));
      skip();
      if (pos_ < src_.size() && src_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < src_.size() && src_[pos_] == ']') {
        ++pos_;
        return true;
      }
      return fail("expected ',' or ']'");
    }
  }
};

}  // namespace xbuild
