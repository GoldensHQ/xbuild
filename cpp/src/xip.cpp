#include "xip.h"

#include <lzma.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

constexpr uint64_t kMaxTocSize = 512ull << 20;
constexpr uint64_t kMaxChunkSize = 512ull << 20;
constexpr uint64_t kMaxNameSize = 16ull << 20;

uint16_t read_be16(const unsigned char* data) {
  return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8) | data[1]);
}

uint64_t read_be64(const unsigned char* data) {
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value = (value << 8) | data[i];
  }
  return value;
}

std::string trim_copy(const std::string& value) {
  size_t begin = value.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return std::string();
  size_t end = value.find_last_not_of(" \t\r\n");
  return value.substr(begin, end - begin + 1);
}

bool tag_text(const std::string& xml, const char* tag, std::string& out) {
  std::string opening = std::string("<") + tag + ">";
  std::string closing = std::string("</") + tag + ">";
  size_t start = xml.find(opening);
  if (start == std::string::npos) return false;
  start += opening.size();
  size_t end = xml.find(closing, start);
  if (end == std::string::npos) return false;
  out = xml.substr(start, end - start);
  return true;
}

bool parse_u64(const std::string& raw, uint64_t& out) {
  std::string value = trim_copy(raw);
  if (value.empty()) return false;
  uint64_t result = 0;
  for (unsigned char c : value) {
    if (c < '0' || c > '9') return false;
    uint64_t digit = static_cast<uint64_t>(c - '0');
    if (result > (UINT64_MAX - digit) / 10) return false;
    result = result * 10 + digit;
  }
  out = result;
  return true;
}

bool parse_octal(const unsigned char* data, size_t length, uint64_t& out) {
  size_t pos = 0;
  while (pos < length && (data[pos] == ' ' || data[pos] == '\0')) ++pos;
  size_t end = length;
  while (end > pos && (data[end - 1] == ' ' || data[end - 1] == '\0')) --end;
  if (pos == end) return false;
  uint64_t result = 0;
  for (size_t i = pos; i < end; ++i) {
    if (data[i] < '0' || data[i] > '7') return false;
    result = (result << 3) | static_cast<uint64_t>(data[i] - '0');
  }
  out = result;
  return true;
}

bool parse_hex(const unsigned char* data, size_t length, uint64_t& out) {
  uint64_t result = 0;
  for (size_t i = 0; i < length; ++i) {
    unsigned char c = data[i];
    uint64_t digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<uint64_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = static_cast<uint64_t>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      digit = static_cast<uint64_t>(c - 'A' + 10);
    } else {
      return false;
    }
    result = (result << 4) | digit;
  }
  out = result;
  return true;
}

bool read_slice(const fs::path& path, uint64_t offset, uint64_t length,
                std::vector<unsigned char>& out, std::string& error) {
  if (length > kMaxTocSize) {
    error = "XIP table of contents is too large";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "cannot open " + path.string();
    return false;
  }
  in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!in) {
    error = "cannot seek in " + path.string();
    return false;
  }
  out.resize(static_cast<size_t>(length));
  if (length > 0) {
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(length));
    if (!in || static_cast<uint64_t>(in.gcount()) != length) {
      error = "unexpected end of XIP archive";
      return false;
    }
  }
  return true;
}

bool find_xip_content(const std::string& toc, uint64_t& offset, uint64_t& length,
                      std::string& encoding, std::string& error) {
  size_t pos = 0;
  while ((pos = toc.find("<file", pos)) != std::string::npos) {
    size_t open_end = toc.find('>', pos);
    if (open_end == std::string::npos) break;
    size_t close = toc.find("</file>", open_end);
    if (close == std::string::npos) break;
    std::string block = toc.substr(pos, close + 7 - pos);
    std::string name;
    if (tag_text(block, "name", name) && trim_copy(name) == "Content") {
      size_t data_start = block.find("<data");
      if (data_start == std::string::npos) {
        error = "XAR Content entry has no data element";
        return false;
      }
      size_t data_open_end = block.find('>', data_start);
      if (data_open_end == std::string::npos) {
        error = "malformed XAR Content data element";
        return false;
      }
      size_t data_close = block.find("</data>", data_open_end);
      if (data_close == std::string::npos) {
        error = "malformed XAR Content data element";
        return false;
      }
      std::string data = block.substr(data_open_end + 1, data_close - data_open_end - 1);
      std::string offset_text;
      std::string length_text;
      if (!tag_text(data, "offset", offset_text) ||
          !tag_text(data, "length", length_text)) {
        error = "XAR Content entry has incomplete data metadata";
        return false;
      }
      if (!parse_u64(offset_text, offset) || !parse_u64(length_text, length)) {
        error = "XAR Content entry has invalid data metadata";
        return false;
      }
      encoding.clear();
      size_t enc_pos = data.find("<encoding");
      if (enc_pos != std::string::npos) {
        size_t enc_end = data.find('>', enc_pos);
        if (enc_end == std::string::npos) {
          error = "malformed XAR Content encoding";
          return false;
        }
        std::string enc_tag = data.substr(enc_pos, enc_end - enc_pos);
        size_t style_pos = enc_tag.find("style=\"");
        if (style_pos != std::string::npos) {
          style_pos += 7;
          size_t style_end = enc_tag.find('"', style_pos);
          if (style_end != std::string::npos) {
            encoding = enc_tag.substr(style_pos, style_end - style_pos);
          }
        }
      }
      return true;
    }
    pos = close + 7;
  }
  error = "XAR archive does not contain a Content file";
  return false;
}

class PbzxReader {
 public:
  PbzxReader(const fs::path& archive, uint64_t offset, uint64_t length)
      : archive_(archive), offset_(offset), length_(length) {}

  bool open(std::string& error) {
    file_.open(archive_, std::ios::binary);
    if (!file_) {
      error = "cannot open " + archive_.string();
      return false;
    }
    file_.seekg(static_cast<std::streamoff>(offset_), std::ios::beg);
    if (!file_) {
      error = "cannot seek in " + archive_.string();
      return false;
    }
    remaining_ = length_;
    unsigned char header[12];
    if (!read_raw(header, sizeof(header), error)) return false;
    if (std::memcmp(header, "pbzx", 4) != 0) {
      error = "XIP Content is not a pbzx stream";
      return false;
    }
    chunk_hint_ = read_be64(header + 4);
    (void)chunk_hint_;
    return true;
  }

  int64_t read(unsigned char* destination, size_t length, std::string& error) {
    size_t done = 0;
    while (done < length) {
      if (position_ >= chunk_.size()) {
        if (done > 0) break;
        bool at_end = false;
        if (!next_chunk(at_end, error)) return -1;
        if (at_end) return 0;
      }
      size_t take = std::min(length - done, chunk_.size() - position_);
      std::memcpy(destination + done, chunk_.data() + position_, take);
      position_ += take;
      done += take;
    }
    return static_cast<int64_t>(done);
  }

 private:
  bool read_raw(unsigned char* destination, uint64_t length, std::string& error) {
    if (length > remaining_) {
      error = "unexpected end of XIP Content stream";
      return false;
    }
    if (length > 0) {
      file_.read(reinterpret_cast<char*>(destination), static_cast<std::streamsize>(length));
      if (!file_ || static_cast<uint64_t>(file_.gcount()) != length) {
        error = "unexpected end of XIP Content stream";
        return false;
      }
      remaining_ -= length;
    }
    return true;
  }

  bool decompress_chunk(const std::vector<unsigned char>& input, size_t expected,
                        std::vector<unsigned char>& output, std::string& error) {
    lzma_stream stream = LZMA_STREAM_INIT;
    lzma_ret result = lzma_auto_decoder(&stream, UINT64_MAX, 0);
    if (result != LZMA_OK) {
      error = "could not initialize XZ decoder";
      return false;
    }
    output.assign(expected + 1, 0);
    stream.next_in = input.data();
    stream.avail_in = input.size();
    stream.next_out = output.data();
    stream.avail_out = output.size();
    bool done = false;
    size_t last_in = input.size() + 1;
    size_t last_out = output.size() + 1;
    while (true) {
      result = lzma_code(&stream, LZMA_FINISH);
      if (result == LZMA_STREAM_END) {
        done = true;
        break;
      }
      if (result != LZMA_OK) {
        error = "could not decompress XIP chunk";
        break;
      }
      if (stream.avail_out == 0) {
        error = "XIP chunk decompressed larger than expected";
        break;
      }
      if (stream.avail_in == last_in && stream.avail_out == last_out) {
        error = "truncated compressed XIP chunk";
        break;
      }
      last_in = stream.avail_in;
      last_out = stream.avail_out;
    }
    size_t produced = output.size() - stream.avail_out;
    lzma_end(&stream);
    if (!done) return false;
    if (produced != expected) {
      error = "XIP chunk size mismatch";
      return false;
    }
    output.resize(expected);
    return true;
  }

  bool next_chunk(bool& at_end, std::string& error) {
    at_end = false;
    chunk_.clear();
    position_ = 0;
    if (remaining_ == 0) {
      at_end = true;
      return true;
    }
    if (remaining_ < 16) {
      error = "truncated pbzx chunk header";
      return false;
    }
    unsigned char header[16];
    if (!read_raw(header, sizeof(header), error)) return false;
    uint64_t uncompressed_size = read_be64(header);
    uint64_t compressed_size = read_be64(header + 8);
    if (compressed_size == 0) {
      remaining_ = 0;
      at_end = true;
      return true;
    }
    if (uncompressed_size > kMaxChunkSize || compressed_size > kMaxChunkSize ||
        compressed_size > remaining_) {
      error = "invalid pbzx chunk size";
      return false;
    }
    std::vector<unsigned char> compressed(static_cast<size_t>(compressed_size));
    if (!read_raw(compressed.data(), compressed_size, error)) return false;
    if (uncompressed_size == compressed_size) {
      chunk_ = std::move(compressed);
    } else if (!decompress_chunk(compressed, static_cast<size_t>(uncompressed_size),
                                 chunk_, error)) {
      return false;
    }
    return true;
  }

  fs::path archive_;
  std::ifstream file_;
  uint64_t offset_ = 0;
  uint64_t length_ = 0;
  uint64_t remaining_ = 0;
  uint64_t chunk_hint_ = 0;
  std::vector<unsigned char> chunk_;
  size_t position_ = 0;
};

struct DirectoryMetadata {
  fs::path path;
  mode_t mode = 0;
  int64_t mtime = 0;
};

}  // namespace

namespace xbuild {

bool extract_xip(const fs::path& archive, const fs::path& destination,
                 std::string& error) {
  std::error_code ec;
  uint64_t archive_size = fs::file_size(archive, ec);
  if (ec) {
    error = "cannot stat " + archive.string();
    return false;
  }
  std::vector<unsigned char> header;
  if (!read_slice(archive, 0, 28, header, error)) return false;
  if (std::memcmp(header.data(), "xar!", 4) != 0) {
    error = "not a XAR archive";
    return false;
  }
  uint16_t header_size = read_be16(header.data() + 4);
  uint64_t compressed_toc_size = read_be64(header.data() + 8);
  uint64_t uncompressed_toc_size = read_be64(header.data() + 16);
  if (header_size < 28 || header_size > archive_size) {
    error = "invalid XAR header";
    return false;
  }
  if (compressed_toc_size > archive_size - header_size) {
    error = "invalid XAR table of contents size";
    return false;
  }
  if (uncompressed_toc_size > kMaxTocSize) {
    error = "XAR table of contents is too large";
    return false;
  }
  std::vector<unsigned char> compressed_toc;
  if (!read_slice(archive, header_size, compressed_toc_size, compressed_toc, error)) {
    return false;
  }
  std::string toc;
  if (compressed_toc_size == uncompressed_toc_size) {
    toc.assign(reinterpret_cast<const char*>(compressed_toc.data()), compressed_toc.size());
  } else {
    toc.resize(static_cast<size_t>(uncompressed_toc_size));
    uLongf destination_size = static_cast<uLongf>(toc.size());
    int zlib_result = uncompress(reinterpret_cast<Bytef*>(&toc[0]), &destination_size,
                                 compressed_toc.data(),
                                 static_cast<uLong>(compressed_toc.size()));
    if (zlib_result != Z_OK) {
      error = "could not decompress XAR table of contents";
      return false;
    }
    toc.resize(static_cast<size_t>(destination_size));
  }

  uint64_t content_offset = 0;
  uint64_t content_length = 0;
  std::string content_encoding;
  if (!find_xip_content(toc, content_offset, content_length, content_encoding, error)) {
    return false;
  }
  if (!content_encoding.empty() && content_encoding != "application/octet-stream") {
    error = "unsupported XIP Content encoding: " + content_encoding;
    return false;
  }
  uint64_t heap_start = static_cast<uint64_t>(header_size) + compressed_toc_size;
  if (content_offset > archive_size - heap_start ||
      content_length > archive_size - heap_start - content_offset) {
    error = "XAR Content is outside the archive";
    return false;
  }

  fs::create_directories(destination, ec);
  if (ec) {
    error = "cannot create extraction directory";
    return false;
  }

  PbzxReader reader(archive, heap_start + content_offset, content_length);
  if (!reader.open(error)) return false;

  auto read_exact = [&](unsigned char* destination_buffer, size_t length) -> bool {
    size_t done = 0;
    while (done < length) {
      size_t chunk = std::min<size_t>(length - done, 1u << 20);
      int64_t got = reader.read(destination_buffer + done, chunk, error);
      if (got < 0) return false;
      if (got == 0) {
        error = "unexpected end of XIP cpio stream";
        return false;
      }
      done += static_cast<size_t>(got);
    }
    return true;
  };

  auto skip_exact = [&](uint64_t length) -> bool {
    unsigned char buffer[65536];
    uint64_t remaining = length;
    while (remaining > 0) {
      size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, sizeof(buffer)));
      if (!read_exact(buffer, chunk)) return false;
      remaining -= chunk;
    }
    return true;
  };

  auto path_for = [&](const std::string& raw, fs::path& target, bool& is_root) -> bool {
    if (raw.empty()) {
      error = "empty cpio entry name";
      return false;
    }
    if (raw[0] == '/') {
      error = "absolute cpio entry name: " + raw;
      return false;
    }
    if (raw.find('\0') != std::string::npos) {
      error = "invalid cpio entry name";
      return false;
    }
    fs::path relative;
    for (const auto& component : fs::path(raw)) {
      std::string part = component.string();
      if (part.empty() || part == ".") continue;
      if (part == "..") {
        error = "cpio entry escapes extraction directory: " + raw;
        return false;
      }
      relative /= component;
    }
    if (relative.empty()) {
      target = destination;
      is_root = true;
    } else {
      target = destination / relative;
      is_root = false;
    }
    return true;
  };

  auto ensure_parent = [&](const fs::path& target) -> bool {
    std::error_code parent_error;
    fs::create_directories(target.parent_path(), parent_error);
    if (parent_error && !fs::is_directory(target.parent_path())) {
      error = "cannot create parent directory for " + target.string();
      return false;
    }
    return true;
  };

  auto remove_existing = [&](const fs::path& target) -> bool {
    std::error_code status_error;
    fs::file_status status = fs::symlink_status(target, status_error);
    if (status_error) {
      status_error.clear();
      return true;
    }
    if (status.type() == fs::file_type::not_found) return true;
    if (status.type() == fs::file_type::directory) {
      error = "cpio entry conflicts with directory: " + target.string();
      return false;
    }
    std::error_code remove_error;
    fs::remove(target, remove_error);
    if (remove_error) {
      error = "cannot replace " + target.string();
      return false;
    }
    return true;
  };

  auto apply_mode = [&](const fs::path& target, mode_t mode) -> bool {
    if (::chmod(target.c_str(), mode & 0777) != 0 && errno != EPERM) {
      error = "cannot set permissions on " + target.string();
      return false;
    }
    return true;
  };

  auto apply_mtime = [&](const fs::path& target, int64_t mtime, bool symlink) {
    struct timespec times[2];
    times[0].tv_sec = static_cast<time_t>(mtime);
    times[0].tv_nsec = 0;
    times[1] = times[0];
    ::utimensat(AT_FDCWD, target.c_str(), times,
                symlink ? AT_SYMLINK_NOFOLLOW : 0);
  };

  std::vector<DirectoryMetadata> directories;
  std::map<std::pair<uint64_t, uint64_t>, fs::path> hardlinks;

  while (true) {
    unsigned char magic[6];
    if (!read_exact(magic, sizeof(magic))) return false;
    bool newc = false;
    uint64_t dev = 0;
    uint64_t inode = 0;
    uint64_t mode = 0;
    uint64_t nlink = 1;
    uint64_t mtime = 0;
    uint64_t namesize = 0;
    uint64_t filesize = 0;
    if (std::memcmp(magic, "070707", 6) == 0) {
      unsigned char rest[70];
      if (!read_exact(rest, sizeof(rest))) return false;
      uint64_t ignored = 0;
      if (!parse_octal(rest + 0, 6, dev) ||
          !parse_octal(rest + 6, 6, inode) ||
          !parse_octal(rest + 12, 6, mode) ||
          !parse_octal(rest + 18, 6, ignored) ||
          !parse_octal(rest + 24, 6, ignored) ||
          !parse_octal(rest + 30, 6, nlink) ||
          !parse_octal(rest + 36, 6, ignored) ||
          !parse_octal(rest + 42, 11, mtime) ||
          !parse_octal(rest + 53, 6, namesize) ||
          !parse_octal(rest + 59, 11, filesize)) {
        error = "invalid cpio odc header";
        return false;
      }
    } else if (std::memcmp(magic, "070701", 6) == 0 ||
               std::memcmp(magic, "070702", 6) == 0) {
      newc = true;
      unsigned char rest[104];
      if (!read_exact(rest, sizeof(rest))) return false;
      uint64_t fields[13] = {};
      for (int i = 0; i < 13; ++i) {
        if (!parse_hex(rest + i * 8, 8, fields[i])) {
          error = "invalid cpio newc header";
          return false;
        }
      }
      inode = fields[0];
      mode = fields[1];
      nlink = fields[4];
      mtime = fields[5];
      filesize = fields[6];
      dev = (fields[7] << 32) | fields[8];
      namesize = fields[11];
    } else {
      error = "unrecognized cpio header";
      return false;
    }

    if (namesize == 0 || namesize > kMaxNameSize) {
      error = "invalid cpio entry name length";
      return false;
    }
    std::vector<char> name_buffer(static_cast<size_t>(namesize));
    if (!read_exact(reinterpret_cast<unsigned char*>(name_buffer.data()),
                    name_buffer.size())) {
      return false;
    }
    size_t name_length = name_buffer.size();
    while (name_length > 0 && name_buffer[name_length - 1] == '\0') --name_length;
    std::string name(name_buffer.data(), name_length);
    if (newc) {
      size_t name_padding = (4 - ((110 + namesize) % 4)) % 4;
      if (!skip_exact(name_padding)) return false;
    }

    if (name == "TRAILER!!!") {
      if (!skip_exact(filesize)) return false;
      if (newc) {
        size_t data_padding = (4 - (filesize % 4)) % 4;
        if (!skip_exact(data_padding)) return false;
      }
      break;
    }

    fs::path target;
    bool is_root = false;
    if (!path_for(name, target, is_root)) return false;
    mode_t type = static_cast<mode_t>(mode & 0170000);
    mode_t permissions = static_cast<mode_t>(mode & 0777);
    auto key = std::make_pair(dev, inode);

    if (type == 0040000) {
      if (!skip_exact(filesize)) return false;
      if (!is_root) {
        if (!ensure_parent(target)) return false;
        std::error_code dir_error;
        if (fs::exists(target, dir_error) &&
            !fs::is_directory(target, dir_error)) {
          if (!remove_existing(target)) return false;
        }
        fs::create_directories(target, dir_error);
        if (dir_error && !fs::is_directory(target)) {
          error = "cannot create directory " + target.string();
          return false;
        }
        directories.push_back({target, permissions, static_cast<int64_t>(mtime)});
      }
    } else if (type == 0120000) {
      if (filesize > kMaxNameSize) {
        error = "cpio symlink target is too long";
        return false;
      }
      std::string link_target(static_cast<size_t>(filesize), '\0');
      if (filesize > 0 &&
          !read_exact(reinterpret_cast<unsigned char*>(&link_target[0]),
                      link_target.size())) {
        return false;
      }
      if (!ensure_parent(target) || !remove_existing(target)) return false;
      std::error_code symlink_error;
      fs::create_symlink(link_target, target, symlink_error);
      if (symlink_error) {
        error = "cannot create symlink " + target.string();
        return false;
      }
      apply_mtime(target, static_cast<int64_t>(mtime), true);
    } else if (type == 0100000) {
      // Apple's XIP cpio deduplicates hard-linked files: only the first entry
      // with a given (dev, inode) carries the data. Later entries repeat the
      // file size but hold the placeholder prefix "NULLcanary" followed by
      // zeros, and must become hard links to the first entry.
      unsigned char prefix[10] = {};
      size_t prefix_length = static_cast<size_t>(std::min<uint64_t>(filesize, sizeof(prefix)));
      if (prefix_length > 0 && !read_exact(prefix, prefix_length)) return false;
      bool canary = prefix_length == sizeof(prefix) &&
                    std::memcmp(prefix, "NULLcanary", sizeof(prefix)) == 0;
      bool linked = false;
      if (nlink > 1 && (filesize == 0 || canary)) {
        auto existing = hardlinks.find(key);
        if (existing != hardlinks.end()) {
          if (canary && !skip_exact(filesize - prefix_length)) return false;
          if (!ensure_parent(target) || !remove_existing(target)) return false;
          std::error_code link_error;
          fs::create_hard_link(existing->second, target, link_error);
          if (link_error) {
            error = "cannot create hard link " + target.string();
            return false;
          }
          linked = true;
        }
      }
      if (!linked) {
        if (!ensure_parent(target) || !remove_existing(target)) return false;
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out) {
          error = "cannot create file " + target.string() + ": " + std::strerror(errno);
          return false;
        }
        if (prefix_length > 0) {
          out.write(reinterpret_cast<const char*>(prefix), prefix_length);
          if (!out) {
            error = "cannot write file " + target.string() + ": " + std::strerror(errno);
            return false;
          }
        }
        unsigned char buffer[65536];
        uint64_t remaining = filesize - prefix_length;
        while (remaining > 0) {
          size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, sizeof(buffer)));
          int64_t got = reader.read(buffer, chunk, error);
          if (got < 0) return false;
          if (got == 0) {
            error = "unexpected end of XIP cpio data";
            return false;
          }
          out.write(reinterpret_cast<const char*>(buffer), got);
          if (!out) {
            error = "cannot write file " + target.string() + ": " + std::strerror(errno);
            return false;
          }
          remaining -= static_cast<uint64_t>(got);
        }
        out.close();
        if (!out) {
          error = "cannot write file " + target.string() + ": " + std::strerror(errno);
          return false;
        }
        if (nlink > 1) hardlinks[key] = target;
        if (!apply_mode(target, permissions)) return false;
        apply_mtime(target, static_cast<int64_t>(mtime), false);
      }
    } else {
      if (!skip_exact(filesize)) return false;
    }
    if (newc) {
      size_t data_padding = (4 - (filesize % 4)) % 4;
      if (!skip_exact(data_padding)) return false;
    }
  }

  for (auto it = directories.rbegin(); it != directories.rend(); ++it) {
    if (!apply_mode(it->path, it->mode)) return false;
    apply_mtime(it->path, it->mtime, false);
  }
  return true;
}

}  // namespace xbuild
