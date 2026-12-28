#include "xbuild/apple_account.h"
#include "xbuild/settings.h"

#include "simpleidevice_api.h"

#include "../../vendor/simpleidevice/include/simpleidevice/apple_id.h"
#include "../../vendor/simpleidevice/include/simpleidevice/developer.h"

#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace {

bool verbose_enabled() {
  const char *value = std::getenv("XBUILD_VERBOSE");
  if (!value || !*value) return true;
  return std::strcmp(value, "0") != 0 && std::strcmp(value, "false") != 0 &&
         std::strcmp(value, "no") != 0 && std::strcmp(value, "off") != 0;
}

void vlog(const char *format, ...) {
  if (!verbose_enabled()) return;
  const auto now = std::chrono::system_clock::now();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      now.time_since_epoch()) % 1000;
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm tm_now{};
#ifdef _WIN32
  localtime_s(&tm_now, &tt);
#else
  localtime_r(&tt, &tm_now);
#endif
  char ts[32];
  std::snprintf(ts, sizeof(ts), "%02d:%02d:%02d.%03d",
                tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, static_cast<int>(ms.count()));
  char message[2048];
  va_list args;
  va_start(args, format);
  std::vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  std::fprintf(stderr, "[%s] %s\n", ts, message);
  std::fflush(stderr);
}

std::string join_strings(const std::vector<std::string> &items) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) out += ", ";
    out += items[i];
  }
  return out;
}

fs::path signing_output_dir(const char *out_dir) {
  fs::path dir = (out_dir && *out_dir) ? fs::path(out_dir) : fs::path(xbuild_settings_signing_dir());
  fs::create_directories(dir);
#ifndef _WIN32
  ::chmod(dir.string().c_str(), 0700);
#endif
  return dir;
}

void write_error(char *err, size_t errlen, const std::string &message) {
  if (!err || errlen == 0) return;
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

std::string sid_error_text() {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (sid.last_error && sid.last_error()[0]) return sid.last_error();
  if (sid.strerror) {
    // best effort: no code here; caller passes code separately
  }
  return "simpleidevice call failed";
}

void trim_newline(char *value) {
  if (!value) return;
  size_t n = std::strlen(value);
  while (n > 0 && (value[n - 1] == '\n' || value[n - 1] == '\r')) {
    value[--n] = '\0';
  }
}

sid_error_t two_factor_callback(const sid_two_factor_request_t *request,
                               char *answer, size_t answer_len, void *) {
  const char *kind =
      (request && request->kind == SID_2FA_DEVICE) ? "trusted device" : "SMS";
  std::fprintf(stdout, "Two-factor authentication (%s) is required.\n", kind);
  if (request && request->details) {
    plist_t message = plist_dict_get_item(request->details, "message");
    if (message && plist_get_node_type(message) == PLIST_STRING) {
      char *text = nullptr;
      plist_get_string_val(message, &text);
      if (text && *text) std::fprintf(stdout, "  %s\n", text);
      free(text);
    }
    plist_t numbers = plist_dict_get_item(request->details, "trusted_numbers");
    if (numbers && plist_get_node_type(numbers) == PLIST_ARRAY) {
      uint32_t count = plist_array_get_size(numbers);
      for (uint32_t i = 0; i < count; i++) {
        plist_t item = plist_array_get_item(numbers, i);
        plist_t id_node = item ? plist_dict_get_item(item, "id") : nullptr;
        plist_t number_node = item ? plist_dict_get_item(item, "number") : nullptr;
        uint64_t id = 0;
        char *number = nullptr;
        if (id_node) plist_get_uint_val(id_node, &id);
        if (number_node) plist_get_string_val(number_node, &number);
        std::fprintf(stdout, "  %llu: %s\n", (unsigned long long)id,
                     number ? number : "?");
        free(number);
      }
    }
  }
  std::fprintf(stdout,
               "Enter a code, 'd' (devices), 'p<id>' (SMS), 'r' (resend) or "
               "'q' (abort): ");
  std::fflush(stdout);
  vlog("2fa: prompt shown, blocking on fgets(stdin) waiting for user input...");
  char buffer[256] = {0};
  if (!std::fgets(buffer, sizeof(buffer), stdin)) {
    vlog("2fa: fgets returned EOF -> answering 'q'");
    std::snprintf(answer, answer_len, "q");
    return SID_E_SUCCESS;
  }
  trim_newline(buffer);
  vlog("2fa: read input from stdin (len=%zu)", std::strlen(buffer));
  std::snprintf(answer, answer_len, "%s", buffer);
  return SID_E_SUCCESS;
}

std::vector<std::string> parse_anisette_server_urls(const std::string &value) {
  std::vector<std::string> servers;
  size_t start = 0;
  while (start < value.size()) {
    size_t comma = value.find(',', start);
    if (comma == std::string::npos) comma = value.size();
    std::string address = value.substr(start, comma - start);
    while (!address.empty() && (address.front() == ' ' || address.front() == '\t'))
      address.erase(address.begin());
    while (!address.empty() && (address.back() == ' ' || address.back() == '\t'))
      address.pop_back();
    while (!address.empty() && address.back() == '/') address.pop_back();
    if (!address.empty()) {
      // Accept a bare host:port (or a docker-style host:port:port mapping)
      // by turning it into an http:// URL.
      if (address.compare(0, 7, "http://") != 0 &&
          address.compare(0, 8, "https://") != 0) {
        size_t first_colon = address.find(':');
        size_t second_colon = (first_colon == std::string::npos)
                                  ? std::string::npos
                                  : address.find(':', first_colon + 1);
        if (second_colon != std::string::npos) {
          // host:port:port -> http://host:port
          address = "http://" + address.substr(0, second_colon);
        } else {
          address = "http://" + address;
        }
      }
      if (address.compare(0, 7, "http://") == 0 ||
          address.compare(0, 8, "https://") == 0) {
        servers.push_back(address);
      }
    }
    start = comma + 1;
  }
  return servers;
}

// Environment (SID_ANISETTE_SERVER and aliases) wins over the persistent
// "anisette.server" setting. Returns an empty vector when neither is set.
std::vector<std::string> configured_anisette_servers() {
  const char *forced = std::getenv("SID_ANISETTE_SERVER");
  if (!forced || !*forced) forced = std::getenv("SID_ANISETTE_SERVER_URL");
  if (!forced || !*forced) forced = std::getenv("ALTSERVER_ANISETTE_SERVER");
  if (!forced || !*forced) forced = std::getenv("ANISSETTE_SERVER");
  if (forced && *forced) {
    auto servers = parse_anisette_server_urls(forced);
    if (!servers.empty()) {
      vlog("anisette: using env-forced server(s): %s", forced);
      return servers;
    }
  }
  char setting[1024] = {};
  if (xbuild_settings_get("anisette.server", setting, sizeof(setting)) >= 0 &&
      setting[0]) {
    auto servers = parse_anisette_server_urls(setting);
    if (!servers.empty()) {
      vlog("anisette: using configured anisette.server: %s", setting);
      return servers;
    }
  }
  return {};
}

std::vector<std::string> fetch_anisette_servers(xbuild::SimpleIDeviceAPI &sid) {
  // Respect a forced anisette server from the environment or settings. This
  // keeps xbuild from fetching the public SideStore server list and from trying
  // servers the user did not ask for.
  auto configured = configured_anisette_servers();
  if (!configured.empty()) return configured;

  std::vector<std::string> servers;
  if (sid.anisette_fetch_servers && sid.anisette_servers_free) {
    sid_anisette_server_t *list = nullptr;
    size_t count = 0;
    vlog("anisette: fetching public anisette server list (GitHub/SideStore URLs)...");
    const auto started = std::chrono::steady_clock::now();
    int rc = sid.anisette_fetch_servers(&list, &count);
    const double elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    vlog("anisette: anisette_fetch_servers rc=%d count=%zu in %.2fs", rc, count, elapsed);
    if (rc == SID_E_SUCCESS && list) {
      for (size_t i = 0; i < count; i++) {
        if (list[i].address) servers.emplace_back(list[i].address);
      }
      sid.anisette_servers_free(list, count);
    }
  }
  if (servers.empty()) {
    vlog("anisette: no servers fetched, using fallback default (empty URL)");
    servers.emplace_back("");
  }
  vlog("anisette: selected %zu server(s): %s", servers.size(),
       join_strings(servers).c_str());
  return servers;
}

constexpr size_t kAnisetteBatchSize = 5;

std::vector<std::string> anisette_batch(const std::vector<std::string> &servers,
                                        size_t attempt) {
  const size_t start = attempt * kAnisetteBatchSize;
  if (start >= servers.size()) return {};
  const size_t end = start + kAnisetteBatchSize < servers.size()
                         ? start + kAnisetteBatchSize
                         : servers.size();
  return std::vector<std::string>(servers.begin() + start,
                                  servers.begin() + end);
}

size_t anisette_attempts(const std::vector<std::string> &servers) {
  const size_t attempts =
      (servers.size() + kAnisetteBatchSize - 1) / kAnisetteBatchSize;
  return attempts ? attempts : 1;
}

bool anisette_retryable_error(const std::string &error) {
  static const char *const needles[] = {
      "could not get anisette client info", "could not obtain anisette data",
      "all anisette servers failed",        "could not fetch anisette",
      "could not create anisette provider", "no anisette servers",
      "503",                                "502",
      "504",                                "curl:",
      "Timed out",                          "timed out",
      "Connection",                         "connection",
  };
  for (const char *needle : needles) {
    if (error.find(needle) != std::string::npos) return true;
  }
  return false;
}

bool login_once(xbuild::SimpleIDeviceAPI &sid, const char *apple_id,
                const char *password, const char *state_path,
                const std::vector<std::string> &servers,
                sid_anisette_t **anisette, sid_apple_id_t **account,
                std::string &error) {
  if (!sid.anisette_new || !sid.apple_id_new || !sid.apple_id_login) {
    error = "simpleidevice Apple ID support not available";
    return false;
  }
  vlog("login_once: anisette_new...");
  int result = sid.anisette_new(anisette);
  if (result != SID_E_SUCCESS) {
    error = "could not create anisette provider";
    const char *detail = sid.last_error ? sid.last_error() : nullptr;
    if (detail && *detail) {
      error += ": ";
      error += detail;
    }
    return false;
  }
  if (!servers.empty() && sid.anisette_set_urls) {
    std::vector<const char *> urls;
    for (const auto &server : servers) {
      if (!server.empty()) urls.push_back(server.c_str());
    }
    if (!urls.empty()) {
      vlog("login_once: anisette_set_urls (%zu urls)", urls.size());
      int url_rc = sid.anisette_set_urls(*anisette, urls.data(), urls.size());
      vlog("login_once: anisette_set_urls rc=%d", url_rc);
    } else {
      vlog("login_once: anisette URLs list is empty; using provider defaults");
    }
  }
  if (state_path && *state_path) {
    vlog("login_once: anisette_set_state_path %s", state_path);
    result = sid.anisette_set_state_path(*anisette, state_path);
    if (result != SID_E_SUCCESS) {
      error = "could not set anisette state path";
      sid.anisette_free(*anisette);
      *anisette = nullptr;
      return false;
    }
  } else {
    vlog("login_once: state_path not set");
  }
  vlog("login_once: apple_id_new for %s", apple_id);
  result = sid.apple_id_new(account, apple_id, *anisette, two_factor_callback,
                            nullptr);
  if (result != SID_E_SUCCESS) {
    error = "could not create Apple ID session";
    const char *detail = sid.last_error ? sid.last_error() : nullptr;
    if (detail && *detail) {
      error += ": ";
      error += detail;
    }
    sid.anisette_free(*anisette);
    *anisette = nullptr;
    *account = nullptr;
    return false;
  }
  std::fprintf(stdout, "Signing in...\n");
  std::fflush(stdout);
  vlog("login_once: calling sid_apple_id_login...");
  const auto login_started = std::chrono::steady_clock::now();
  result = sid.apple_id_login(*account, password ? password : "");
  const double login_elapsed = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - login_started).count();
  vlog("login_once: sid_apple_id_login returned rc=%d in %.2fs", result, login_elapsed);
  if (result != SID_E_SUCCESS) {
    const char *detail = sid.last_error ? sid.last_error() : nullptr;
    if (detail && std::strstr(detail, "-20970")) {
      error =
          "Apple turned this sign-in down before checking the password "
          "(error -20970). Check that the Apple ID's email address has no "
          "typo. If it's right, try another anisette server "
          "(set SID_ANISETTE_SERVER) and wait before you retry: more attempts "
          "won't help, and too many attempts can lock the account.";
    } else {
      error = "Apple ID sign-in failed";
      if (detail && *detail) {
        error += ": ";
        error += detail;
      }
    }
    sid.apple_id_free(*account);
    *account = nullptr;
    sid.anisette_free(*anisette);
    *anisette = nullptr;
    return false;
  }
  std::fprintf(stdout, "Signed in.\n");
  return true;
}

bool login(xbuild::SimpleIDeviceAPI &sid, const char *apple_id,
           const char *password, const char *state_path, sid_anisette_t **anisette,
           sid_apple_id_t **account, std::string &error) {
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    if (*account) { sid.apple_id_free(*account); *account = nullptr; }
    if (*anisette) { sid.anisette_free(*anisette); *anisette = nullptr; }
    error.clear();
    const auto batch = anisette_batch(servers, attempt);
    vlog("login: batch attempt %zu/%zu with servers: %s", attempt + 1, maxAttempts,
         join_strings(batch).c_str());
    if (login_once(sid, apple_id, password, state_path, batch,
                   anisette, account, error)) {
      return true;
    }
    if (!anisette_retryable_error(error) || attempt + 1 >= maxAttempts) {
      return false;
    }
    std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
  }
  if (error.empty()) error = "Apple ID sign-in failed";
  return false;
}

} // namespace

extern "C" int xbuild_apple_id_login(const char *apple_id, const char *password,
                                    int save_password, const char *state_path,
                                    char *err, size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return -1;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return -1;
  }
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  sid_anisette_t *anisette = nullptr;
  sid_apple_id_t *account = nullptr;
  std::string error;
  if (!login(sid, apple_id, password, state_path, &anisette, &account, error)) {
    write_error(err, errlen, error);
    return -1;
  }
  if (save_password && sid.keyring_set) {
    vlog("appleid login: saving password to keyring...");
    int krc = sid.keyring_set("simpleidevice.appleid", apple_id, password);
    vlog("appleid login: keyring_set rc=%d", krc);
    if (krc != 0) {
      write_error(err, errlen, "could not save password to keyring");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return -1;
    }
    std::fprintf(stdout, "PASSWORD_SAVED %s\n", apple_id);
  }
  if (sid.apple_id_get_app_token) {
    vlog("appleid login: fetching app token (com.apple.gs.xcode.auth)...");
    char *token = nullptr;
    int trc = sid.apple_id_get_app_token(account, "com.apple.gs.xcode.auth", &token);
    vlog("appleid login: app token rc=%d", trc);
    if (trc == SID_E_SUCCESS) {
      if (token) {
        std::fprintf(stdout, "APP_TOKEN %s\n", token);
        std::free(token);
      }
    }
  }
  sid.apple_id_free(account);
  sid.anisette_free(anisette);
  return 0;
}

extern "C" char *xbuild_anisette_list_servers_json(char *err, size_t errlen) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.anisette_fetch_servers || !sid.anisette_servers_free) {
    write_error(err, errlen, "simpleidevice anisette support not available");
    return nullptr;
  }
  sid_anisette_server_t *servers = nullptr;
  size_t count = 0;
  int result = sid.anisette_fetch_servers(&servers, &count);
  if (result != SID_E_SUCCESS) {
    write_error(err, errlen, sid_error_text());
    return nullptr;
  }
  std::string out = "[";
  for (size_t i = 0; i < count; i++) {
    if (i) out += ",";
    out += "{\"name\":\"";
    // minimal escaping
    const char *name = servers[i].name ? servers[i].name : "";
    for (const char *p = name; *p; ++p) {
      if (*p == '"') out += "\\\"";
      else if (*p == '\\') out += "\\\\";
      else out += *p;
    }
    out += "\",\"address\":\"";
    const char *address = servers[i].address ? servers[i].address : "";
    for (const char *p = address; *p; ++p) {
      if (*p == '"') out += "\\\"";
      else if (*p == '\\') out += "\\\\";
      else out += *p;
    }
    out += "\",\"kind\":" + std::to_string(servers[i].kind) + "}";
  }
  out += "]";
  sid.anisette_servers_free(servers, count);
  char *allocated = static_cast<char *>(std::malloc(out.size() + 1));
  if (!allocated) {
    write_error(err, errlen, "out of memory");
    return nullptr;
  }
  std::memcpy(allocated, out.c_str(), out.size() + 1);
  return allocated;
}

extern "C" int xbuild_anisette_check(const char *state_path, char *err,
                                     size_t errlen) {
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  if (!sid.anisette_new || !sid.anisette_get_client_info ||
      !sid.anisette_get_headers) {
    write_error(err, errlen, "simpleidevice anisette support not available");
    return -1;
  }
  sid_anisette_t *anisette = nullptr;
  int result = sid.anisette_new(&anisette);
  if (result != SID_E_SUCCESS) {
    write_error(err, errlen, sid_error_text());
    return -1;
  }
  if (state_path && *state_path) {
    sid.anisette_set_state_path(anisette, state_path);
  }
  auto configured = configured_anisette_servers();
  if (!configured.empty() && sid.anisette_set_urls) {
    std::vector<const char *> urls;
    for (const auto &server : configured) urls.push_back(server.c_str());
    sid.anisette_set_urls(anisette, urls.data(), urls.size());
  }
  char *info = nullptr;
  char *agent = nullptr;
  result = sid.anisette_get_client_info(anisette, &info, &agent);
  if (result != SID_E_SUCCESS) {
    write_error(err, errlen, sid_error_text());
    sid.anisette_free(anisette);
    return -1;
  }
  plist_t headers = nullptr;
  result = sid.anisette_get_headers(anisette, &headers);
  if (result != SID_E_SUCCESS) {
    write_error(err, errlen, sid_error_text());
    std::free(info);
    std::free(agent);
    sid.anisette_free(anisette);
    return -1;
  }
  if (headers) plist_free(headers);
  std::free(info);
  std::free(agent);
  sid.anisette_free(anisette);
  return 0;
}

extern "C" char *xbuild_developer_list_teams_json(const char *apple_id,
                                                 const char *password,
                                                 const char *state_path,
                                                 char *err, size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return nullptr;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return nullptr;
  }
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    sid_anisette_t *anisette = nullptr;
    sid_apple_id_t *account = nullptr;
    std::string error;
    if (!login_once(sid, apple_id, password, state_path, anisette_batch(servers, attempt),
                    &anisette, &account, error)) {
      vlog("developer: login_once failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, error.c_str());
      if (anisette_retryable_error(error) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, error);
      return nullptr;
    }
    if (!sid.developer_new_from_apple_id || !sid.developer_list_teams) {
      write_error(err, errlen, "simpleidevice developer support not available");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return nullptr;
    }
    sid_developer_t *developer = nullptr;
    vlog("developer: calling developer_new_from_apple_id (fetching xcode app token)...");
    int result = sid.developer_new_from_apple_id(&developer, account);
    vlog("developer: developer_new_from_apple_id rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return nullptr;
    }
    plist_t teams = nullptr;
    vlog("developer: calling developer_list_teams...");
    result = sid.developer_list_teams(developer, &teams);
    vlog("developer: developer_list_teams rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return nullptr;
    }
  // Build JSON array.
  std::string out = "[";
  if (teams && plist_get_node_type(teams) == PLIST_ARRAY) {
    uint32_t count = plist_array_get_size(teams);
    for (uint32_t i = 0; i < count; i++) {
      if (i) out += ",";
      plist_t team = plist_array_get_item(teams, i);
      auto field = [&](const char *key) {
        std::string value;
        plist_t node = team ? plist_dict_get_item(team, key) : nullptr;
        if (node && plist_get_node_type(node) == PLIST_STRING) {
          char *text = nullptr;
          plist_get_string_val(node, &text);
          if (text) {
            value = text;
            free(text);
          }
        }
        std::string escaped = "\"";
        for (char c : value) {
          if (c == '"') escaped += "\\\"";
          else if (c == '\\') escaped += "\\\\";
          else escaped += c;
        }
        escaped += "\"";
        return escaped;
      };
      out += "{\"teamId\":" + field("teamId") + ",\"name\":" + field("name") +
             ",\"type\":" + field("type") + "}";
    }
  }
  out += "]";
  if (teams) plist_free(teams);
  sid.developer_free(developer);
  sid.apple_id_free(account);
  sid.anisette_free(anisette);
  char *allocated = static_cast<char *>(std::malloc(out.size() + 1));
  if (!allocated) {
    write_error(err, errlen, "out of memory");
    return nullptr;
  }
  std::memcpy(allocated, out.c_str(), out.size() + 1);
  return allocated;
  }
  return nullptr;
}

extern "C" int xbuild_developer_register_device(const char *apple_id,
                                               const char *password,
                                               const char *team_id,
                                               const char *udid,
                                               const char *state_path,
                                               char *err, size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return -1;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return -1;
  }
  if (!team_id || !*team_id) {
    write_error(err, errlen, "missing team id");
    return -1;
  }
  if (!udid || !*udid) {
    write_error(err, errlen, "missing device UDID");
    return -1;
  }
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    sid_anisette_t *anisette = nullptr;
    sid_apple_id_t *account = nullptr;
    std::string error;
    if (!login_once(sid, apple_id, password, state_path, anisette_batch(servers, attempt),
                    &anisette, &account, error)) {
      vlog("developer: login_once failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, error.c_str());
      if (anisette_retryable_error(error) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, error);
      return -1;
    }
    if (!sid.developer_new_from_apple_id || !sid.developer_register_device) {
      write_error(err, errlen, "simpleidevice developer support not available");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return -1;
    }
    sid_developer_t *developer = nullptr;
    vlog("developer: calling developer_new_from_apple_id (fetching xcode app token)...");
    int result = sid.developer_new_from_apple_id(&developer, account);
    vlog("developer: developer_new_from_apple_id rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }
    vlog("developer: calling developer_register_device team=%s udid=%s", team_id, udid);
    result = sid.developer_register_device(developer, team_id, udid, "iPhone",
                                          "ios");
    vlog("developer: developer_register_device rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }
    sid.developer_free(developer);
    sid.apple_id_free(account);
    sid.anisette_free(anisette);
    return 0;
  }
  return -1;
}

extern "C" int xbuild_developer_create_certificate(const char *apple_id,
                                                 const char *password,
                                                 const char *team_id,
                                                 const char *machine_name,
                                                 const char *out_dir,
                                                 char *cert_path, size_t cert_cap,
                                                 char *key_path, size_t key_cap,
                                                 char *err, size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return -1;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return -1;
  }
  if (!team_id || !*team_id) {
    write_error(err, errlen, "missing team id");
    return -1;
  }
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    sid_anisette_t *anisette = nullptr;
    sid_apple_id_t *account = nullptr;
    std::string error;
    if (!login_once(sid, apple_id, password, nullptr, anisette_batch(servers, attempt),
                    &anisette, &account, error)) {
      vlog("developer: login_once failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, error.c_str());
      if (anisette_retryable_error(error) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, error);
      return -1;
    }
    if (!sid.developer_new_from_apple_id || !sid.developer_create_certificate) {
      write_error(err, errlen, "simpleidevice developer support not available");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return -1;
    }
    sid_developer_t *developer = nullptr;
    vlog("developer: calling developer_new_from_apple_id (fetching xcode app token)...");
    int result = sid.developer_new_from_apple_id(&developer, account);
    vlog("developer: developer_new_from_apple_id rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }
    char *cert_pem = nullptr;
    char *key_pem = nullptr;
    vlog("developer: calling developer_create_certificate team=%s", team_id);
    result = sid.developer_create_certificate(developer, team_id,
                                             machine_name && *machine_name
                                                 ? machine_name
                                                 : nullptr,
                                             &cert_pem, &key_pem);
    vlog("developer: developer_create_certificate rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      if (sid.developer_free_string) {
        // noop
      }
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        if (cert_pem) std::free(cert_pem);
        if (key_pem) std::free(key_pem);
        continue;
      }
      write_error(err, errlen, detail);
      if (cert_pem) std::free(cert_pem);
      if (key_pem) std::free(key_pem);
      return -1;
    }
  fs::path dir = signing_output_dir(out_dir);
  fs::path cert_file = dir / ("apple_" + std::string(team_id) + "_certificate.pem");
  fs::path key_file = dir / ("apple_" + std::string(team_id) + "_private.key");
  {
    std::ofstream out(cert_file, std::ios::binary | std::ios::trunc);
    if (cert_pem) out << cert_pem;
  }
  {
    std::ofstream out(key_file, std::ios::binary | std::ios::trunc);
    if (key_pem) out << key_pem;
  }
  if (sid.developer_free_string) {
    sid.developer_free_string(cert_pem);
    sid.developer_free_string(key_pem);
  } else {
    std::free(cert_pem);
    std::free(key_pem);
  }
  sid.developer_free(developer);
  sid.apple_id_free(account);
  sid.anisette_free(anisette);
  std::string cp = cert_file.string();
  std::string kp = key_file.string();
  if (cert_path && cert_cap > 0) {
    size_t n = cp.size() < cert_cap - 1 ? cp.size() : cert_cap - 1;
    std::memcpy(cert_path, cp.c_str(), n);
    cert_path[n] = '\0';
  }
  if (key_path && key_cap > 0) {
    size_t n = kp.size() < key_cap - 1 ? kp.size() : key_cap - 1;
    std::memcpy(key_path, kp.c_str(), n);
    key_path[n] = '\0';
  }
  return 0;
  }
  return -1;
}

extern "C" int xbuild_developer_revoke_certificate(const char *apple_id,
                                                   const char *password,
                                                   const char *team_id,
                                                   const char *name_or_serial,
                                                   const char *state_path,
                                                   char *err, size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return -1;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return -1;
  }
  if (!team_id || !*team_id) {
    write_error(err, errlen, "missing team id");
    return -1;
  }
  if (!name_or_serial || !*name_or_serial) {
    write_error(err, errlen, "missing certificate name or serial number");
    return -1;
  }

  auto lower = [](std::string value) {
    for (char &c : value) {
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
  };
  auto string_field = [](plist_t item, const char *key) {
    if (!item) return std::string();
    plist_t node = plist_dict_get_item(item, key);
    if (!node || plist_get_node_type(node) != PLIST_STRING) return std::string();
    char *text = nullptr;
    plist_get_string_val(node, &text);
    std::string value = text ? text : "";
    free(text);
    return value;
  };

  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    sid_anisette_t *anisette = nullptr;
    sid_apple_id_t *account = nullptr;
    std::string error;
    if (!login_once(sid, apple_id, password, state_path,
                    anisette_batch(servers, attempt), &anisette, &account,
                    error)) {
      if (anisette_retryable_error(error) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr,
                     "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, error);
      return -1;
    }
    if (!sid.developer_new_from_apple_id ||
        !sid.developer_list_certificates ||
        !sid.developer_revoke_certificate) {
      write_error(err, errlen, "simpleidevice developer support not available");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return -1;
    }

    sid_developer_t *developer = nullptr;
    int result = sid.developer_new_from_apple_id(&developer, account);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr,
                     "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }

    plist_t certificates = nullptr;
    result = sid.developer_list_certificates(developer, team_id, &certificates);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      write_error(err, errlen, detail);
      return -1;
    }

    const std::string wanted = lower(name_or_serial);
    int matches = 0;
    int revoked = 0;
    std::string last_error;
    uint32_t count = certificates ? plist_array_get_size(certificates) : 0;
    for (uint32_t i = 0; i < count; i++) {
      plist_t cert = plist_array_get_item(certificates, i);
      if (!cert) continue;
      std::string cert_name = string_field(cert, "name");
      std::string cert_machine = string_field(cert, "machineName");
      std::string cert_serial = string_field(cert, "serialNumber");
      if (cert_serial.empty()) cert_serial = string_field(cert, "serialNum");
      vlog("developer: certificate[%u] name=\"%s\" machineName=\"%s\" serial=%s",
           i, cert_name.c_str(), cert_machine.c_str(), cert_serial.c_str());
      const char *match_keys[] = {"name", "machineName", "serialNumber", "serialNum"};
      bool matched = false;
      for (const char *key : match_keys) {
        std::string value = string_field(cert, key);
        if (!value.empty() && lower(value) == wanted) {
          matched = true;
          break;
        }
      }
      if (!matched) continue;
      matches++;
      std::string serial = string_field(cert, "serialNumber");
      if (serial.empty()) serial = string_field(cert, "serialNum");
      if (serial.empty()) {
        last_error = "matched certificate has no serial number";
        continue;
      }
      result = sid.developer_revoke_certificate(developer, team_id, serial.c_str());
      if (result == SID_E_SUCCESS) {
        revoked++;
        vlog("developer: revoked certificate %s (serial %s)",
             name_or_serial, serial.c_str());
      } else {
        last_error = sid_error_text();
      }
    }
    if (certificates) plist_free(certificates);
    sid.developer_free(developer);
    sid.apple_id_free(account);
    sid.anisette_free(anisette);

    if (matches == 0) {
      write_error(err, errlen,
                  std::string("certificate not found: ") + name_or_serial);
      return -1;
    }
    if (revoked == 0) {
      write_error(err, errlen,
                  last_error.empty() ? "certificate revoke failed" : last_error);
      return -1;
    }
    return 0;
  }
  write_error(err, errlen, "Apple ID sign-in failed");
  return -1;
}

extern "C" int xbuild_developer_prepare_profile(const char *apple_id,
                                               const char *password,
                                               const char *team_id,
                                               const char *bundle_id,
                                               const char *app_name,
                                               const char *out_dir,
                                               char *profile_path,
                                               size_t profile_cap, char *err,
                                               size_t errlen) {
  if (!apple_id || !*apple_id) {
    write_error(err, errlen, "missing Apple ID");
    return -1;
  }
  if (!password || !*password) {
    write_error(err, errlen, "missing password");
    return -1;
  }
  if (!team_id || !*team_id) {
    write_error(err, errlen, "missing team id");
    return -1;
  }
  if (!bundle_id || !*bundle_id) {
    write_error(err, errlen, "missing bundle id");
    return -1;
  }
  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  auto servers = fetch_anisette_servers(sid);
  const size_t maxAttempts = anisette_attempts(servers);
  for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
    sid_anisette_t *anisette = nullptr;
    sid_apple_id_t *account = nullptr;
    std::string error;
    if (!login_once(sid, apple_id, password, nullptr, anisette_batch(servers, attempt),
                    &anisette, &account, error)) {
      vlog("developer: login_once failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, error.c_str());
      if (anisette_retryable_error(error) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, error);
      return -1;
    }
    if (!sid.developer_new_from_apple_id || !sid.developer_ensure_app_id ||
        !sid.developer_download_profile) {
      write_error(err, errlen, "simpleidevice developer support not available");
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      return -1;
    }
    sid_developer_t *developer = nullptr;
    vlog("developer: calling developer_new_from_apple_id (fetching xcode app token)...");
    int result = sid.developer_new_from_apple_id(&developer, account);
    vlog("developer: developer_new_from_apple_id rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }
    char *app_id = nullptr;
    vlog("developer: calling developer_ensure_app_id bundle=%s", bundle_id);
    result = sid.developer_ensure_app_id(developer, team_id, bundle_id,
                                        app_name && *app_name ? app_name : nullptr,
                                        &app_id);
    vlog("developer: developer_ensure_app_id rc=%d", result);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        continue;
      }
      write_error(err, errlen, detail);
      return -1;
    }
    char *profile = nullptr;
    size_t profile_len = 0;
    vlog("developer: calling developer_download_profile app_id=%s", app_id ? app_id : "");
    result = sid.developer_download_profile(developer, team_id, app_id, &profile,
                                           &profile_len);
    vlog("developer: developer_download_profile rc=%d len=%zu", result, profile_len);
    if (sid.developer_free_string) sid.developer_free_string(app_id);
    else std::free(app_id);
    if (result != SID_E_SUCCESS) {
      std::string detail = sid_error_text();
      vlog("developer: step failed (attempt %zu/%zu): %s", attempt + 1, maxAttempts, detail.c_str());
      sid.developer_free(developer);
      sid.apple_id_free(account);
      sid.anisette_free(anisette);
      if (anisette_retryable_error(detail) && attempt + 1 < maxAttempts) {
        std::fprintf(stderr, "anisette server attempt failed; retrying with another server\n");
        if (profile) {
          if (sid.developer_free_string) sid.developer_free_string(profile);
          else std::free(profile);
        }
        continue;
      }
      write_error(err, errlen, detail);
      if (profile) {
        if (sid.developer_free_string) sid.developer_free_string(profile);
        else std::free(profile);
      }
      return -1;
    }
  fs::path dir = signing_output_dir(out_dir);
  fs::path profile_file = dir / (std::string(bundle_id) + ".mobileprovision");
  {
    std::ofstream out(profile_file, std::ios::binary | std::ios::trunc);
    if (profile && profile_len > 0) out.write(profile, profile_len);
  }
  if (sid.developer_free_string) sid.developer_free_string(profile);
  else std::free(profile);
  sid.developer_free(developer);
  sid.apple_id_free(account);
  sid.anisette_free(anisette);
  std::string pp = profile_file.string();
  if (profile_path && profile_cap > 0) {
    size_t n = pp.size() < profile_cap - 1 ? pp.size() : profile_cap - 1;
    std::memcpy(profile_path, pp.c_str(), n);
    profile_path[n] = '\0';
  }
  return 0;
  }
  return -1;
}
