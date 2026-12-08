// SPDX-License-Identifier: GPL-3.0-or-later
//
// Minimal YAML reader for XcodeGen project.yml files. It covers the subset
// XcodeGen specs use in practice: nested maps and sequences, flow collections,
// quoted and block scalars, comments, anchors/aliases and merge keys. It is not
// a general YAML 1.2 implementation.

#pragma once

#include <cctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace xbuild {

struct Yaml {
  enum Type { Null, Scalar, Map, Seq } type = Null;
  std::string scalar;
  std::map<std::string, Yaml> map;
  std::vector<Yaml> seq;

  const Yaml* get(const std::string& key) const {
    if (type != Map) return nullptr;
    auto it = map.find(key);
    return it == map.end() ? nullptr : &it->second;
  }

  std::string text() const { return type == Scalar ? scalar : std::string(); }
  bool is_null() const { return type == Null; }
};

namespace yaml_detail {

inline std::string trim(const std::string& in) {
  size_t begin = 0, end = in.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(in[begin]))) ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(in[end - 1]))) --end;
  return in.substr(begin, end - begin);
}

inline bool is_null_token(const std::string& s) {
  return s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL";
}

inline std::string unquote(const std::string& raw) {
  std::string s = trim(raw);
  if (s.size() < 2 || (s.front() != '"' && s.front() != '\'')) return s;
  char quote_char = s.front();
  if (s.back() != quote_char) return s;
  std::string out;
  for (size_t i = 1; i + 1 < s.size(); ++i) {
    if (quote_char == '\'' && s[i] == '\'' && i + 2 < s.size() && s[i + 1] == '\'') {
      out += '\'';
      ++i;
    } else if (quote_char == '"' && s[i] == '\\' && i + 2 < s.size()) {
      char e = s[++i];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        default: out += e; break;
      }
    } else {
      out += s[i];
    }
  }
  return out;
}

// Finds a mapping separator outside quotes and flow collections.
inline size_t find_colon(const std::string& s, size_t from = 0) {
  int depth = 0;
  char quote_char = 0;
  for (size_t i = from; i < s.size(); ++i) {
    char c = s[i];
    if (quote_char) {
      if (c == quote_char) {
        if (quote_char == '\'' && i + 1 < s.size() && s[i + 1] == '\'') ++i;
        else quote_char = 0;
      } else if (c == '\\' && quote_char == '"' && i + 1 < s.size()) {
        ++i;
      }
      continue;
    }
    if (c == '\'' || c == '"') quote_char = c;
    else if (c == '[' || c == '{') ++depth;
    else if (c == ']' || c == '}') --depth;
    else if (c == ':' && depth == 0) {
      if (i + 1 == s.size() || std::isspace(static_cast<unsigned char>(s[i + 1]))) return i;
    }
  }
  return std::string::npos;
}

inline std::string strip_comment(const std::string& s) {
  char quote_char = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (quote_char) {
      if (c == quote_char) {
        if (quote_char == '\'' && i + 1 < s.size() && s[i + 1] == '\'') ++i;
        else quote_char = 0;
      } else if (c == '\\' && quote_char == '"') {
        ++i;
      }
      continue;
    }
    if (c == '\'' || c == '"') quote_char = c;
    else if (c == '#' && (i == 0 || std::isspace(static_cast<unsigned char>(s[i - 1])))) {
      return s.substr(0, i);
    }
  }
  return s;
}

class FlowParser {
 public:
  explicit FlowParser(const std::string& source) : src_(source) {}

  bool parse(Yaml& out) {
    skip();
    if (!value(out)) return false;
    skip();
    return pos_ >= src_.size();
  }

 private:
  const std::string& src_;
  size_t pos_ = 0;

  void skip() {
    while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) ++pos_;
  }

  bool value(Yaml& out) {
    skip();
    if (pos_ >= src_.size()) return false;
    char c = src_[pos_];
    if (c == '[') return sequence(out);
    if (c == '{') return mapping(out);
    if (c == '\'' || c == '"') {
      out.type = Yaml::Scalar;
      return quoted(out.scalar);
    }
    size_t start = pos_;
    while (pos_ < src_.size() && src_[pos_] != ',' && src_[pos_] != ']' && src_[pos_] != '}') ++pos_;
    std::string raw = trim(src_.substr(start, pos_ - start));
    if (is_null_token(raw)) out.type = Yaml::Null;
    else {
      out.type = Yaml::Scalar;
      out.scalar = raw;
    }
    return true;
  }

  bool quoted(std::string& out) {
    char quote_char = src_[pos_++];
    while (pos_ < src_.size()) {
      char c = src_[pos_++];
      if (c == quote_char) {
        if (quote_char == '\'' && pos_ < src_.size() && src_[pos_] == '\'') {
          out += '\'';
          ++pos_;
          continue;
        }
        return true;
      }
      if (c == '\\' && quote_char == '"' && pos_ < src_.size()) {
        char e = src_[pos_++];
        switch (e) {
          case 'n': out += '\n'; break;
          case 't': out += '\t'; break;
          case 'r': out += '\r'; break;
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          default: out += e; break;
        }
      } else {
        out += c;
      }
    }
    return false;
  }

  bool sequence(Yaml& out) {
    ++pos_;  // [
    out.type = Yaml::Seq;
    for (;;) {
      skip();
      if (pos_ >= src_.size()) return false;
      if (src_[pos_] == ']') {
        ++pos_;
        return true;
      }
      Yaml item;
      if (!value(item)) return false;
      out.seq.push_back(std::move(item));
      skip();
      if (pos_ < src_.size() && src_[pos_] == ',') ++pos_;
      else if (pos_ < src_.size() && src_[pos_] == ']') {
        ++pos_;
        return true;
      } else {
        return false;
      }
    }
  }

  bool mapping(Yaml& out) {
    ++pos_;  // {
    out.type = Yaml::Map;
    for (;;) {
      skip();
      if (pos_ >= src_.size()) return false;
      if (src_[pos_] == '}') {
        ++pos_;
        return true;
      }
      std::string key;
      if (src_[pos_] == '\'' || src_[pos_] == '"') {
        if (!quoted(key)) return false;
      } else {
        size_t start = pos_;
        while (pos_ < src_.size() && src_[pos_] != ':' && src_[pos_] != ',' && src_[pos_] != '}') ++pos_;
        key = trim(src_.substr(start, pos_ - start));
      }
      skip();
      if (pos_ >= src_.size() || src_[pos_] != ':') return false;
      ++pos_;
      Yaml item;
      if (!value(item)) return false;
      out.map[key] = std::move(item);
      skip();
      if (pos_ < src_.size() && src_[pos_] == ',') ++pos_;
      else if (pos_ < src_.size() && src_[pos_] == '}') {
        ++pos_;
        return true;
      } else {
        return false;
      }
    }
  }
};

inline Yaml parse_inline(const std::string& raw) {
  std::string s = trim(raw);
  Yaml out;
  if (s.empty() || is_null_token(s)) return out;
  if (s.front() == '[' || s.front() == '{') {
    FlowParser parser(s);
    Yaml flow;
    if (parser.parse(flow)) return flow;
  }
  out.type = Yaml::Scalar;
  out.scalar = unquote(s);
  return out;
}

}  // namespace yaml_detail

class YamlParser {
 public:
  explicit YamlParser(std::string source) : src_(std::move(source)) {}

  bool parse(Yaml& out) {
    tokenize();
    size_t i = next(0);
    if (i >= lines_.size()) return false;
    out = parse_block(i, lines_[i].indent);
    return i >= lines_.size();
  }

 private:
  struct Line {
    int indent = 0;
    std::string text;   // comments stripped, trailing whitespace removed
    std::string raw;    // used by block scalars
    bool blank = false;
  };

  std::string src_;
  std::vector<Line> lines_;
  std::map<std::string, Yaml> anchors_;

  void tokenize() {
    std::string line;
    auto flush = [&]() {
      size_t end = line.size();
      while (end > 0 && (line[end - 1] == '\r' || line[end - 1] == '\n')) --end;
      line.resize(end);
      Line l;
      l.raw = line;
      size_t pos = 0;
      while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
        l.indent += line[pos] == '\t' ? 2 : 1;
        ++pos;
      }
      l.text = yaml_detail::trim(yaml_detail::strip_comment(line.substr(pos)));
      l.blank = l.text.empty();
      if (l.text == "---" || l.text == "...") l.blank = true;
      lines_.push_back(std::move(l));
      line.clear();
    };
    for (char c : src_) {
      if (c == '\n') flush();
      else line += c;
    }
    if (!line.empty()) flush();
  }

  size_t next(size_t i) const {
    while (i < lines_.size() && lines_[i].blank) ++i;
    return i;
  }

  static bool is_seq_item(const std::string& s) {
    return !s.empty() && s[0] == '-' && (s.size() == 1 || std::isspace(static_cast<unsigned char>(s[1])));
  }

  static bool is_block_scalar(const std::string& s) {
    return !s.empty() && (s[0] == '|' || s[0] == '>');
  }

  Yaml parse_block(size_t& i, int indent) {
    size_t j = next(i);
    if (j >= lines_.size() || lines_[j].indent < indent) return Yaml{};
    i = j;
    if (is_seq_item(lines_[i].text)) return parse_sequence(i, lines_[i].indent);
    return parse_mapping(i, lines_[i].indent);
  }

  void assign(Yaml& target, const std::string& key, const std::string& raw_value,
              size_t& i, int indent) {
    std::string value = yaml_detail::trim(raw_value);
    std::string anchor;
    if (!value.empty() && value[0] == '&') {
      size_t space = value.find_first_of(" \t");
      anchor = space == std::string::npos ? value.substr(1)
                                          : value.substr(1, space - 1);
      value = space == std::string::npos ? std::string() : yaml_detail::trim(value.substr(space + 1));
    }

    Yaml node;
    if (!value.empty() && value[0] == '*') {
      auto it = anchors_.find(yaml_detail::trim(value.substr(1)));
      if (it != anchors_.end()) node = it->second;
    } else if (value.empty()) {
      size_t j = next(i);
      if (j < lines_.size() && lines_[j].indent > indent) {
        node = parse_block(i, lines_[j].indent);
      }
    } else if (is_block_scalar(value)) {
      node.type = Yaml::Scalar;
      node.scalar = block_scalar(i, indent, value);
    } else {
      node = yaml_detail::parse_inline(value);
      if (!anchor.empty()) anchors_[anchor] = node;
    }
    if (!anchor.empty()) anchors_[anchor] = node;

    if (key == "<<" && node.type == Yaml::Map) {
      for (const auto& kv : node.map) target.map.emplace(kv.first, kv.second);
      return;
    }
    target.map[key] = std::move(node);
  }

  Yaml parse_mapping(size_t& i, int indent) {
    Yaml out;
    out.type = Yaml::Map;
    for (;;) {
      size_t j = next(i);
      if (j >= lines_.size() || lines_[j].indent < indent) break;
      if (lines_[j].indent > indent) {
        // Tolerate over-indented continuation by consuming it as nested data.
        i = j;
        parse_block(i, lines_[j].indent);
        continue;
      }
      if (is_seq_item(lines_[j].text)) break;
      i = j;
      const std::string& text = lines_[i].text;
      size_t colon = yaml_detail::find_colon(text);
      if (colon == std::string::npos) {
        ++i;
        continue;
      }
      std::string key = yaml_detail::unquote(text.substr(0, colon));
      std::string value = text.substr(colon + 1);
      ++i;
      assign(out, key, value, i, indent);
    }
    return out;
  }

  Yaml parse_sequence(size_t& i, int indent) {
    Yaml out;
    out.type = Yaml::Seq;
    for (;;) {
      size_t j = next(i);
      if (j >= lines_.size() || lines_[j].indent != indent) break;
      if (!is_seq_item(lines_[j].text)) break;
      i = j;
      std::string rest = yaml_detail::trim(lines_[i].text.substr(1));
      ++i;

      if (rest.empty()) {
        size_t k = next(i);
        if (k < lines_.size() && lines_[k].indent > indent) {
          out.seq.push_back(parse_block(i, lines_[k].indent));
        } else {
          out.seq.push_back(Yaml{});
        }
        continue;
      }
      if (is_block_scalar(rest)) {
        Yaml node;
        node.type = Yaml::Scalar;
        node.scalar = block_scalar(i, indent, rest);
        out.seq.push_back(std::move(node));
        continue;
      }
      if (rest.front() == '{' || rest.front() == '[') {
        out.seq.push_back(yaml_detail::parse_inline(rest));
        continue;
      }
      size_t colon = yaml_detail::find_colon(rest);
      if (colon == std::string::npos) {
        if (rest.front() == '*') {
          auto it = anchors_.find(rest.substr(1));
          out.seq.push_back(it == anchors_.end() ? Yaml{} : it->second);
        } else {
          out.seq.push_back(yaml_detail::parse_inline(rest));
        }
        continue;
      }

      // "- key: value" starts a map item. Continuation lines at a deeper
      // indentation add more keys to the same item.
      Yaml item;
      item.type = Yaml::Map;
      std::string key = yaml_detail::unquote(rest.substr(0, colon));
      std::string value = rest.substr(colon + 1);
      assign(item, key, value, i, indent + 2);
      size_t k = next(i);
      if (k < lines_.size() && lines_[k].indent > indent && !is_seq_item(lines_[k].text)) {
        Yaml more = parse_mapping(i, lines_[k].indent);
        for (auto& kv : more.map) item.map[kv.first] = std::move(kv.second);
      }
      out.seq.push_back(std::move(item));
    }
    return out;
  }

  std::string block_scalar(size_t& i, int indent, const std::string& indicator) {
    bool folded = indicator[0] == '>';
    bool keep = indicator.find('+') != std::string::npos;
    bool strip = indicator.find('-') != std::string::npos;

    std::vector<std::string> content;
    int content_indent = -1;
    while (i < lines_.size()) {
      const Line& line = lines_[i];
      if (line.blank) {
        content.push_back(std::string());
        ++i;
        continue;
      }
      if (line.indent <= indent) break;
      if (content_indent < 0) content_indent = line.indent;
      size_t remove = static_cast<size_t>(std::min(line.indent, content_indent));
      std::string value = line.raw;
      value = remove <= value.size() ? value.substr(remove) : std::string();
      content.push_back(value);
      ++i;
    }
    while (!content.empty() && content.back().empty()) content.pop_back();

    std::string out;
    if (folded) {
      for (size_t n = 0; n < content.size(); ++n) {
        if (n) out += content[n].empty() ? "\n" : " ";
        out += content[n];
      }
    } else {
      for (size_t n = 0; n < content.size(); ++n) {
        if (n) out += "\n";
        out += content[n];
      }
    }
    if (!strip && !keep) out += "\n";
    if (keep && !out.empty() && out.back() != '\n') out += "\n";
    return out;
  }
};

}  // namespace xbuild
