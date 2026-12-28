// Command-line frontend for the xbuild backend libraries.
//
// Parses arguments, dispatches to the C API exported by libxbuild_core and
// prints the results. This is the C++ replacement for the former Swift CLI.

#include "xbuild/apple.h"
#include "xbuild/apple_account.h"
#include "xbuild/core.h"
#include "xbuild/security.h"
#include "xbuild/settings.h"

#include "json.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

using Arguments = std::vector<std::string>;

// ---------------------------------------------------------------------------
// String, environment and filesystem helpers
// ---------------------------------------------------------------------------

std::string text(const char* pointer) {
  return pointer ? std::string(pointer) : std::string();
}

void vlog(const char* format, ...) {
  const char* toggle = std::getenv("XBUILD_VERBOSE");
  if (toggle && *toggle &&
      (std::strcmp(toggle, "0") == 0 || std::strcmp(toggle, "false") == 0 ||
       std::strcmp(toggle, "no") == 0 || std::strcmp(toggle, "off") == 0)) {
    return;
  }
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

const char* optional_c_str(const std::optional<std::string>& value) {
  return value ? value->c_str() : nullptr;
}

std::optional<std::string> environment_value(const std::string& name) {
  const char* value = std::getenv(name.c_str());
  if (!value) return std::nullopt;
  return std::string(value);
}

void set_environment(const std::string& name, const std::string& value) {
#ifdef _WIN32
  _putenv_s(name.c_str(), value.c_str());
#else
  setenv(name.c_str(), value.c_str(), 1);
#endif
}

std::string trim(const std::string& value) {
  const char* whitespace = " \t\n\r\f\v";
  const size_t first = value.find_first_not_of(whitespace);
  if (first == std::string::npos) return "";
  const size_t last = value.find_last_not_of(whitespace);
  return value.substr(first, last - first + 1);
}

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool starts_with(const std::string& value, const std::string& prefix) {
  return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

bool ends_with(const std::string& value, const std::string& suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains(const Arguments& args, const std::string& value) {
  return std::find(args.begin(), args.end(), value) != args.end();
}

std::optional<std::string> option_value(const Arguments& args, const std::string& name) {
  const auto it = std::find(args.begin(), args.end(), name);
  if (it == args.end() || it + 1 == args.end()) return std::nullopt;
  return *(it + 1);
}

bool file_exists(const std::string& path) {
  std::error_code error;
  return fs::exists(path, error);
}

std::string current_directory() {
  std::error_code error;
  const fs::path path = fs::current_path(error);
  return error ? std::string() : path.string();
}

std::string absolute_path(const std::string& value) {
  if (fs::path(value).is_absolute()) return value;
  return current_directory() + "/" + value;
}

std::vector<char> make_buffer(size_t size) { return std::vector<char>(size, '\0'); }

std::string buffer_text(const std::vector<char>& buffer) {
  size_t length = 0;
  while (length < buffer.size() && buffer[length] != '\0') ++length;
  return std::string(buffer.data(), length);
}

std::string read_line() {
  std::string line;
  if (!std::getline(std::cin, line)) return "";
  return line;
}

std::string prompt_line(const std::string& prompt) {
  std::cout << prompt << std::flush;
#ifndef _WIN32
  if (isatty(STDIN_FILENO)) {
    struct termios old_term = {};
    if (tcgetattr(STDIN_FILENO, &old_term) == 0) {
      struct termios no_echo = old_term;
      no_echo.c_lflag &= ~static_cast<tcflag_t>(ECHO);
      if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &no_echo) == 0) {
        std::string line = read_line();
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &old_term);
        std::cout << "\n";
        return line;
      }
    }
  }
#endif
  return read_line();
}

bool stdin_is_terminal() {
#ifdef _WIN32
  return _isatty(_fileno(stdin)) != 0;
#else
  return isatty(STDIN_FILENO) != 0;
#endif
}

bool is_executable_file(const fs::path& path) {
  std::error_code error;
#ifdef _WIN32
  if (!fs::is_regular_file(path, error)) return false;
  const std::string extension = lowercase(path.extension().string());
  return extension == ".exe" || extension == ".bat" || extension == ".cmd" ||
         extension == ".com";
#else
  (void)error;
  return ::access(path.c_str(), X_OK) == 0;
#endif
}

void print_json(char* pointer) {
  if (!pointer) {
    std::cout << "{}\n";
    return;
  }
  std::cout << pointer << "\n";
  xbuild_free_string(pointer);
}

// ---------------------------------------------------------------------------
// Child processes
// ---------------------------------------------------------------------------

struct ProcessResult {
  bool started = false;
  int status = 0;
};

/// Runs `arguments` (argv[0] is looked up on PATH), optionally in `directory`.
/// With `capture_output` the child's stdout is collected into `output` and its
/// stderr is discarded; otherwise both inherit this process's streams.
ProcessResult run_process(const Arguments& arguments,
                          const std::optional<std::string>& directory,
                          bool capture_output, std::string* output) {
#ifdef _WIN32
  std::error_code error;
  fs::path previous;
  if (directory && !directory->empty()) {
    previous = fs::current_path(error);
    fs::current_path(*directory, error);
    error.clear();
  }
  ProcessResult result;
  if (capture_output) {
    std::string command;
    for (const auto& argument : arguments) {
      if (!command.empty()) command += ' ';
      command += '"' + argument + '"';
    }
    FILE* pipe = _popen(command.c_str(), "r");
    if (pipe) {
      char buffer[4096];
      while (std::fgets(buffer, sizeof(buffer), pipe)) output->append(buffer);
      result.started = true;
      result.status = _pclose(pipe);
    }
  } else {
    std::vector<const char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) argv.push_back(argument.c_str());
    argv.push_back(nullptr);
    const intptr_t status = _spawnvp(_P_WAIT, argv[0], argv.data());
    if (status != -1) {
      result.started = true;
      result.status = static_cast<int>(status);
    }
  }
  if (!previous.empty()) fs::current_path(previous, error);
  return result;
#else
  int pipe_fds[2] = {-1, -1};
  if (capture_output && ::pipe(pipe_fds) != 0) return {};
  const pid_t pid = ::fork();
  if (pid < 0) {
    if (capture_output) {
      ::close(pipe_fds[0]);
      ::close(pipe_fds[1]);
    }
    return {};
  }
  if (pid == 0) {
    if (directory && !directory->empty() && ::chdir(directory->c_str()) != 0) {
      ::_exit(127);
    }
    if (capture_output) {
      ::dup2(pipe_fds[1], STDOUT_FILENO);
      const int null_fd = ::open("/dev/null", O_WRONLY);
      if (null_fd >= 0) {
        ::dup2(null_fd, STDERR_FILENO);
        ::close(null_fd);
      }
      ::close(pipe_fds[0]);
      ::close(pipe_fds[1]);
    }
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    ::execvp(argv[0], argv.data());
    ::_exit(127);
  }
  if (capture_output) ::close(pipe_fds[1]);
  if (capture_output) {
    char buffer[4096];
    ssize_t count = 0;
    while ((count = ::read(pipe_fds[0], buffer, sizeof(buffer))) > 0) {
      output->append(buffer, static_cast<size_t>(count));
    }
    ::close(pipe_fds[0]);
  }
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return {true, 1};
  }
  if (WIFEXITED(status)) return {true, WEXITSTATUS(status)};
  return {true, 1};
#endif
}

// ---------------------------------------------------------------------------
// JSON result helpers
// ---------------------------------------------------------------------------

std::optional<std::string> first_array_string(const std::string& source,
                                              const std::string& key) {
  xbuild::Json root;
  xbuild::JsonParser parser(source);
  if (!parser.parse(root) || root.type != xbuild::Json::Array ||
      root.array.empty()) {
    return std::nullopt;
  }
  const xbuild::Json* item = root.array.front().get(key);
  if (!item || item->type != xbuild::Json::String) return std::nullopt;
  return item->text;
}

std::optional<std::string> first_device_udid() {
  char* json = xbuild_device_list_json();
  if (!json) return std::nullopt;
  const std::string source(json);
  xbuild_free_string(json);
  return first_array_string(source, "udid");
}

// ---------------------------------------------------------------------------
// Settings and SDK commands
// ---------------------------------------------------------------------------

std::optional<std::string> settings_value(const std::string& key,
                                          size_t capacity = 4096) {
  std::vector<char> buffer = make_buffer(capacity);
  const int length = xbuild_settings_get(key.c_str(), buffer.data(), buffer.size());
  if (length < 0) return std::nullopt;
  return buffer_text(buffer);
}

void usage() {
  std::cout <<
      "xbuild \u2014 cross-platform Xcode alternative\n"
      "\n"
      "USAGE: xbuild <command>\n"
      "\n"
      "COMMANDS:\n"
      "  version                         Print the backend version\n"
      "  doctor                          Show the active toolchain and backends\n"
      "  new <Name> [--path <dir>]       Create a minimal SwiftUI Hello World\n"
      "                                  project (project.yml + Sources)\n"
      "  inspect <path>                  Inspect a project (.xcodeproj, project.yml,\n"
      "                                  xbuild_version YAML, SwiftPM or Cargo)\n"
      "  build <path> [--release]        Build a project\n"
      "  build <path> [--release] [--ipa [path]]\n"
      "                                  Build and package the app as an .ipa\n"
      "  run <path> [--release]          Build and run a project (SwiftPM/Cargo:\n"
      "                                  run the executable; iOS: install and\n"
      "                                  launch on a device)\n"
      "  devices                         List connected iOS devices\n"
      "  sign <app> --p12 <file> --profile <file> [--password <pw>]\n"
      "                                  Sign an .app/.ipa with simpleidevice/zsign\n"
      "                                  (password also read from XBUILD_P12_PASSWORD\n"
      "                                  or the prompt)\n"
      "  sign <app> --adhoc             Ad-hoc sign without an identity\n"
      "  install <app> --udid <id> [--p12 <file> --profile <file> | --adhoc]\n"
      "                                  Sign (when requested) and install an\n"
      "                                  .ipa/.app on a device\n"
      "  secret set <service> <account>  Store a secret (reads stdin when omitted)\n"
      "  secret get <service> <account>  Load a secret\n"
      "  secret delete <service> <account>\n"
      "  settings                         Show settings, paths and the SDK directory\n"
      "  settings get <key>               Read one setting\n"
      "  settings set <key> <value>       Write one setting\n"
      "  settings unset <key>             Remove one setting\n"
      "  sdk install <archive|dir>        Extract an SDK (.xip/.zip/.tar.*) or link a\n"
      "                                  .sdk directory into the SDK folder and\n"
      "                                  record it in settings\n"
      "  sdk list                         SDKs installed in the SDK folder\n"
      "  sdk dir                          Print the SDK folder\n"
      "  anisette servers                List SideStore anisette servers\n"
      "  anisette check [--state <path>]  Verify anisette client info/headers\n"
      "  appleid login <email> [--password <pw>|--password-stdin|--keyring]\n"
      "                                  [--save-password] [--state <path>]\n"
      "  developer teams <email> ...      List developer teams for an Apple ID\n"
      "  developer register <email> <team> <udid> ...\n"
      "                                  Register a device with a team\n"
      "  developer certificate <email> <team> [--out-dir <dir>] [--machine-name <name>]\n"
      "                                  Create a free development certificate\n"
      "  developer revoke <email> <team> <name|serial>\n"
      "                                  Revoke a development certificate\n"
      "  developer profile <email> <team> <bundle-id> [--name <name>] [--out-dir <dir>]\n"
      "                                  Create an App ID and download its profile\n";
}

int settings_command(const Arguments& args) {
  if (args.empty()) {
    std::cout << "settings: " << text(xbuild_settings_path()) << "\n";
    std::cout << "sdks:     " << text(xbuild_settings_sdk_dir()) << "\n";
    print_json(xbuild_settings_json());
    return 0;
  }
  const std::string& action = args.front();
  if (action == "path") {
    std::cout << text(xbuild_settings_path()) << "\n";
    return 0;
  }
  if (action == "get") {
    if (args.size() < 2) {
      usage();
      return 1;
    }
    const std::optional<std::string> value = settings_value(args[1]);
    if (!value) {
      std::cout << args[1] << " is not set\n";
      return 1;
    }
    std::cout << *value << "\n";
    return 0;
  }
  if (action == "set") {
    if (args.size() < 3) {
      usage();
      return 1;
    }
    if (xbuild_settings_set(args[1].c_str(), args[2].c_str()) != 0) {
      std::cout << "could not write " << text(xbuild_settings_path()) << "\n";
      return 1;
    }
    return 0;
  }
  if (action == "unset") {
    if (args.size() < 2) {
      usage();
      return 1;
    }
    if (xbuild_settings_unset(args[1].c_str()) != 0) {
      std::cout << "could not write " << text(xbuild_settings_path()) << "\n";
      return 1;
    }
    return 0;
  }
  usage();
  return 1;
}

int sdk_command(const Arguments& args) {
  if (args.empty()) {
    usage();
    return 1;
  }
  const std::string& action = args.front();
  if (action == "install" || action == "extract") {
    if (args.size() < 2) {
      usage();
      return 1;
    }
    std::vector<char> error = make_buffer(1024);
    char* json = xbuild_sdk_extract_json(args[1].c_str(), error.data(), error.size());
    if (!json) {
      std::cout << "sdk install failed: " << buffer_text(error) << "\n";
      return 1;
    }
    print_json(json);
    return 0;
  }
  if (action == "list") {
    print_json(xbuild_sdk_list_json());
    return 0;
  }
  if (action == "dir" || action == "path") {
    std::cout << text(xbuild_settings_sdk_dir()) << "\n";
    return 0;
  }
  usage();
  return 1;
}

// ---------------------------------------------------------------------------
// Signing
// ---------------------------------------------------------------------------

std::string bundle_identifier_of_app(const std::string& app_path) {
  const std::string plist_path = app_path + "/Info.plist";
  std::string output;
  const ProcessResult result = run_process(
      {"/usr/bin/env", "python3", "-c",
       "import plistlib,sys; d=plistlib.load(open(sys.argv[1],'rb')); "
       "print(d.get('CFBundleIdentifier',''))",
       plist_path},
      std::nullopt, true, &output);
  if (!result.started) return "";
  return trim(output);
}

int sign(const std::string& app_path, const Arguments& args);

std::optional<std::string> apple_id_password(const Arguments& args,
                                            const std::string& apple_id) {
  if (const auto value = option_value(args, "--password")) return value;
  if (contains(args, "--keyring")) {
    std::vector<char> buffer = make_buffer(4096);
    const int length = xbuild_security_load("simpleidevice.appleid",
                                            apple_id.c_str(), buffer.data(),
                                            buffer.size());
    if (length >= 0) return buffer_text(buffer);
    return std::nullopt;
  }
  if (contains(args, "--password-stdin")) {
    return prompt_line("Apple ID password: ");
  }
  if (stdin_is_terminal()) {
    return prompt_line("Apple ID password: ");
  }
  return std::nullopt;
}

static bool reset_app_info_plist_bundle_id(const std::string& app_path,
                                          const std::string& new_id) {
  const std::string plist_path = app_path + "/Info.plist";
  const std::string script =
      "import plistlib,sys; p=sys.argv[1]; d=plistlib.load(open(p,'rb')); "
      "d['CFBundleIdentifier']=sys.argv[2]; plistlib.dump(d, open(p,'wb'))";
  std::string output;
  ProcessResult result = run_process(
      {"/usr/bin/env", "python3", "-c", script, plist_path, new_id},
      std::nullopt, true, &output);
  return result.started;
}

int sign_with_apple_id(const std::string& app_path, const Arguments& args) {
  const auto apple_id = option_value(args, "--apple-id");
  if (!apple_id) {
    std::cout << "missing --apple-id value\n";
    return 1;
  }
  const std::string out_dir =
      option_value(args, "--out-dir").value_or(text(xbuild_settings_signing_dir()));
  const bool refresh = contains(args, "--refresh");
  std::optional<std::string> team = option_value(args, "--team");
  if (!team) team = settings_value("apple.team");
  std::optional<std::string> bundle_id = option_value(args, "--bundle-id");
  if (!bundle_id || bundle_id->empty()) bundle_id = bundle_identifier_of_app(app_path);
  if (!bundle_id || bundle_id->empty()) {
    std::cout << "missing --bundle-id\n";
    return 1;
  }
  std::string original_bundle_id = *bundle_id;
  if (team && starts_with(original_bundle_id, "XBUILD-" + *team + ".")) {
    original_bundle_id.erase(0, ("XBUILD-" + *team + ".").size());
  }
  if (*bundle_id != original_bundle_id) {
    if (!reset_app_info_plist_bundle_id(app_path, original_bundle_id)) {
      std::cout << "sign: failed to reset Info.plist bundle id\n";
      return 1;
    }
  }
  vlog("sign: sign_with_apple_id enter apple_id=%s team=%s bundle=%s out_dir=%s refresh=%d",
       apple_id->c_str(), team ? team->c_str() : "(unset)", original_bundle_id.c_str(),
       out_dir.c_str(), refresh ? 1 : 0);

  // If we already have signing materials for a known team, skip Apple
  // network calls entirely.
  if (team) {
    const std::string transformed =
        starts_with(original_bundle_id, "XBUILD-" + *team + ".")
            ? original_bundle_id
            : "XBUILD-" + *team + "." + original_bundle_id;
    const std::string cert_path = out_dir + "/apple_" + *team + "_certificate.pem";
    const std::string key_path = out_dir + "/apple_" + *team + "_private.key";
    const std::string profile_path = out_dir + "/" + transformed + ".mobileprovision";
    if (!refresh && file_exists(cert_path) && file_exists(key_path) &&
        file_exists(profile_path)) {
      std::cout << "using existing signing materials in " << out_dir << "\n";
      return sign(app_path, {"--cert", cert_path, "--key", key_path,
                             "--profile", profile_path, "--bundle-id",
                             transformed});
    }
  }

  vlog("sign: looking up password (has --password=%d, --keyring=%d, --password-stdin=%d)",
       contains(args, "--password") ? 1 : 0, contains(args, "--keyring") ? 1 : 0,
       contains(args, "--password-stdin") ? 1 : 0);
  const auto password = apple_id_password(args, *apple_id);
  if (!password) {
    vlog("sign: no password resolved");
    std::cout << "missing password\n";
    return 1;
  }
  vlog("sign: password resolved (len=%zu)", password->size());
  if (!team) {
    std::vector<char> error = make_buffer(1024);
    vlog("sign: resolving team via xbuild_developer_list_teams_json...");
    char* json = xbuild_developer_list_teams_json(
        apple_id->c_str(), password->c_str(),
        option_value(args, "--state").value_or("").c_str(), error.data(),
        error.size());
    vlog("sign: xbuild_developer_list_teams_json finished (%s)", json ? "ok" : "failed");
    if (!json) {
      std::cout << "sign failed: " << buffer_text(error) << "\n";
      return 1;
    }
    const std::string source(json);
    xbuild_free_string(json);
    const auto team_id = first_array_string(source, "teamId");
    if (!team_id) {
      std::cout << "sign failed: no teams found\n";
      return 1;
    }
    team = *team_id;
  }
  if (!team) {
    std::cout << "missing team\n";
    return 1;
  }
  const std::string resolved_team = *team;
  xbuild_settings_set("apple.team", resolved_team.c_str());

  // Free/personal-team profiles are signed under a derived bundle id.
  // Avoid double-prefixing when signing an app that is already signed.
  const std::string transformed_bundle_id =
      starts_with(original_bundle_id, "XBUILD-" + resolved_team + ".")
          ? original_bundle_id
          : "XBUILD-" + resolved_team + "." + original_bundle_id;
  const std::string expected_cert_path =
      out_dir + "/apple_" + resolved_team + "_certificate.pem";
  const std::string expected_key_path =
      out_dir + "/apple_" + resolved_team + "_private.key";
  const std::string expected_profile_path =
      out_dir + "/" + transformed_bundle_id + ".mobileprovision";
  const bool has_cert = !refresh && file_exists(expected_cert_path) &&
                        file_exists(expected_key_path);
  const bool has_profile = !refresh && file_exists(expected_profile_path);

  if (has_cert && has_profile) {
    std::cout << "using existing signing materials in " << out_dir << "\n";
  } else {
    if (const auto udid = option_value(args, "--udid")) {
      std::vector<char> error = make_buffer(1024);
      vlog("sign: step register_device (%s) on team %s", udid->c_str(), resolved_team.c_str());
      const int status = xbuild_developer_register_device(
          apple_id->c_str(), password->c_str(), resolved_team.c_str(),
          udid->c_str(), option_value(args, "--state").value_or("").c_str(),
          error.data(), error.size());
      vlog("sign: step register_device finished status=%d", status);
      if (status != 0) {
        std::cout << "sign failed: " << buffer_text(error) << "\n";
        return status;
      }
    }
  }

  std::string cert_path;
  std::string key_path;
  if (has_cert) {
    cert_path = expected_cert_path;
    key_path = expected_key_path;
  } else {
    std::vector<char> cert_buffer = make_buffer(4096);
    std::vector<char> key_buffer = make_buffer(4096);
    std::vector<char> error = make_buffer(1024);
    vlog("sign: step create_certificate on team %s", resolved_team.c_str());
    const int status = xbuild_developer_create_certificate(
        apple_id->c_str(), password->c_str(), resolved_team.c_str(),
        optional_c_str(option_value(args, "--machine-name")), out_dir.c_str(),
        cert_buffer.data(), cert_buffer.size(), key_buffer.data(),
        key_buffer.size(), error.data(), error.size());
    vlog("sign: step create_certificate finished status=%d", status);
    if (status != 0) {
      std::cout << "sign failed: " << buffer_text(error) << "\n";
      return status;
    }
    cert_path = buffer_text(cert_buffer);
    key_path = buffer_text(key_buffer);
  }

  std::string profile_path;
  if (has_profile) {
    profile_path = expected_profile_path;
  } else {
    std::vector<char> profile_buffer = make_buffer(4096);
    std::vector<char> error = make_buffer(1024);
    vlog("sign: step prepare_profile for %s", transformed_bundle_id.c_str());
    const int status = xbuild_developer_prepare_profile(
        apple_id->c_str(), password->c_str(), resolved_team.c_str(),
        transformed_bundle_id.c_str(),
        optional_c_str(option_value(args, "--name")), out_dir.c_str(),
        profile_buffer.data(), profile_buffer.size(), error.data(),
        error.size());
    vlog("sign: step prepare_profile finished status=%d", status);
    if (status != 0) {
      std::cout << "sign failed: " << buffer_text(error) << "\n";
      return status;
    }
    profile_path = buffer_text(profile_buffer);
  }
  vlog("sign: signing materials ready, running local sign on %s", app_path.c_str());
  const int local_rc = sign(app_path, {"--cert", cert_path, "--key", key_path, "--profile",
                                       profile_path, "--bundle-id", transformed_bundle_id});
  vlog("sign: local sign finished rc=%d", local_rc);
  return local_rc;
}

int sign(const std::string& app_path, const Arguments& args) {
  const bool adhoc = contains(args, "--adhoc");
  const auto p12 = option_value(args, "--p12");
  const auto cert = option_value(args, "--cert");
  const auto key = option_value(args, "--key");
  const auto profile = option_value(args, "--profile");
  std::vector<char> error = make_buffer(1024);

  if (adhoc) {
    const int status = xbuild_app_sign(app_path.c_str(), nullptr, nullptr,
                                       nullptr, error.data(), error.size());
    if (status != 0) {
      std::cout << "sign failed: " << buffer_text(error) << "\n";
      return status;
    }
    std::cout << "ad-hoc signed " << app_path << "\n";
    return 0;
  }

  if (cert) {
    if (!key) {
      std::cout << "missing --key (with --cert)\n";
      return 1;
    }
    if (!profile) {
      std::cout << "missing --profile (with --cert)\n";
      return 1;
    }
    std::string password = option_value(args, "--password").value_or("");
    if (password.empty() && stdin_is_terminal()) {
      password = prompt_line("Key password: ");
    }
    const auto bundle_id = option_value(args, "--bundle-id");
    const int status = xbuild_app_sign_identity(
        app_path.c_str(), cert->c_str(), key->c_str(), password.c_str(),
        profile->c_str(), optional_c_str(bundle_id), error.data(), error.size());
    if (status != 0) {
      std::cout << "sign failed: " << buffer_text(error) << "\n";
      return status;
    }
    std::cout << "signed " << app_path << "\n";
    return 0;
  }

  if (!p12) {
    std::cout << "missing --p12 (or pass --adhoc)\n";
    return 1;
  }
  if (!profile) {
    std::cout << "missing --profile (or pass --adhoc)\n";
    return 1;
  }

  std::string password = option_value(args, "--password")
                             .value_or(environment_value("XBUILD_P12_PASSWORD")
                                           .value_or(""));
  if (password.empty() && stdin_is_terminal()) {
    password = prompt_line("P12 password: ");
  }

  const int status = xbuild_app_sign(app_path.c_str(), p12->c_str(),
                                     password.c_str(), profile->c_str(),
                                     error.data(), error.size());
  if (status != 0) {
    std::cout << "sign failed: " << buffer_text(error) << "\n";
    return status;
  }
  std::cout << "signed " << app_path << "\n";
  return 0;
}

// ---------------------------------------------------------------------------
// Host (SwiftPM / Cargo) projects
// ---------------------------------------------------------------------------

std::optional<std::string> find_swift_executable(const std::string& root,
                                                 const std::string& configuration) {
  const std::string build_root = root + "/.build";
  if (!file_exists(build_root)) return std::nullopt;
  const std::string config_name = configuration == "release" ? "release" : "debug";
  std::vector<std::string> candidates;
  std::error_code error;
  for (fs::recursive_directory_iterator it(build_root, error), end;
       !error && it != end; it.increment(error)) {
    const fs::path full = it->path();
    std::error_code entry_error;
    const bool is_directory = fs::is_directory(full, entry_error);
    if (entry_error || is_directory) continue;
    const std::string parent_name =
        lowercase(full.parent_path().filename().string());
    if (parent_name.find(config_name) != std::string::npos &&
        is_executable_file(full)) {
      candidates.push_back(full.string());
    }
  }
  const std::string base = fs::path(root).filename().string();
  for (const auto& candidate : candidates) {
    if (fs::path(candidate).filename().string() == base) return candidate;
  }
  if (!candidates.empty()) return candidates.front();
  return std::nullopt;
}

int run_host_project(const std::string& path, const Arguments& options,
                     const Arguments& app_args) {
  std::string root;
  if (file_exists(path + "/Package.swift") || file_exists(path + "/Cargo.toml")) {
    root = path;
  } else {
    root = fs::path(path).parent_path().string();
  }
  const bool is_cargo = file_exists(root + "/Cargo.toml");
  const std::string configuration =
      contains(options, "--release") ? "release" : "debug";

  if (is_cargo) {
    Arguments arguments = {"cargo", "run"};
    if (configuration == "release") arguments.push_back("--release");
    if (!app_args.empty()) {
      arguments.push_back("--");
      arguments.insert(arguments.end(), app_args.begin(), app_args.end());
    }
    const ProcessResult result = run_process(arguments, root, false, nullptr);
    if (!result.started) {
      std::cout << "run failed: could not start cargo\n";
      return 1;
    }
    return result.status;
  }

  // SwiftPM: build first, then run the produced executable with arguments.
  const ProcessResult build =
      run_process({"swift", "build", "-c", configuration}, root, false, nullptr);
  if (!build.started) {
    std::cout << "run failed: could not start swift\n";
    return 1;
  }
  if (build.status != 0) return build.status;

  const auto executable = find_swift_executable(root, configuration);
  if (!executable) {
    std::cout << "run failed: no executable product found\n";
    return 1;
  }
  Arguments run_arguments = {*executable};
  run_arguments.insert(run_arguments.end(), app_args.begin(), app_args.end());
  const ProcessResult run =
      run_process(run_arguments, root, false, nullptr);
  if (!run.started) {
    std::cout << "run failed: could not start " << *executable << "\n";
    return 1;
  }
  return run.status;
}

// ---------------------------------------------------------------------------
// Command dispatch
// ---------------------------------------------------------------------------

int run(Arguments args) {
  if (args.empty()) {
    usage();
    return 1;
  }
  const std::string command = args.front();
  args.erase(args.begin());

  if (command == "version") {
    std::cout << text(xbuild_core_version()) << "\n";
    return 0;
  }

  if (command == "doctor") {
    std::cout << "version:   " << text(xbuild_core_version()) << "\n";
    std::cout << "platform:  " << text(xbuild_core_platform()) << "\n";
    std::cout << "apple:     " << text(xbuild_apple_platform()) << "\n";
    std::cout << "security:  " << text(xbuild_security_backend()) << "\n";
    const std::string bundle = text(xbuild_apple_bundle_path());
    std::cout << "bundle:    " << (bundle.empty() ? "(none)" : bundle) << "\n";
    std::cout << "settings:  " << text(xbuild_settings_path()) << "\n";
    std::cout << "sdk:       " << settings_value("sdk.ios").value_or("(none)") << "\n";
    return 0;
  }

  if (command == "new") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string name = args.front();
    const std::string directory = option_value(args, "--path").value_or(name);
    std::vector<char> error = make_buffer(1024);
    char* json =
        xbuild_project_new_json(directory.c_str(), name.c_str(), error.data(),
                                error.size());
    if (!json) {
      std::cout << "new failed: " << buffer_text(error) << "\n";
      return 1;
    }
    print_json(json);
    return 0;
  }

  if (command == "inspect") {
    if (args.empty()) {
      usage();
      return 1;
    }
    print_json(xbuild_project_inspect_json(args.front().c_str()));
    return 0;
  }

  if (command == "devices") {
    print_json(xbuild_device_list_json());
    return 0;
  }

  if (command == "sign") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string app_path = args.front();
    args.erase(args.begin());
    if (contains(args, "--apple-id")) return sign_with_apple_id(app_path, args);
    return sign(app_path, args);
  }

  if (command == "install") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string app_path = args.front();
    args.erase(args.begin());
    const auto udid = option_value(args, "--udid");
    if (!udid) {
      std::cout << "missing --udid\n";
      return 1;
    }
    if (contains(args, "--p12") || contains(args, "--adhoc") ||
        contains(args, "--apple-id")) {
      const int sign_status = contains(args, "--apple-id")
                                  ? sign_with_apple_id(app_path, args)
                                  : sign(app_path, args);
      if (sign_status != 0) return sign_status;
    }
    std::vector<char> error = make_buffer(1024);
    const int status = xbuild_device_install(udid->c_str(), app_path.c_str(),
                                             error.data(), error.size());
    if (status != 0) {
      std::cout << "install failed: " << buffer_text(error) << "\n";
      return status;
    }
    std::cout << "install finished\n";
    return 0;
  }

  if (command == "build") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string path = args.front();
    const std::string configuration =
        contains(args, "--release") ? "Release" : "Debug";
    const auto sdk = option_value(args, "--sdk");
    const auto destination = option_value(args, "--destination");
    const auto derived_data = option_value(args, "--derived-data");
    if (contains(args, "--no-cache")) set_environment("XBUILD_NO_CACHE", "1");

    const std::string format = option_value(args, "--format")
                                   .value_or(option_value(args, "--output-format")
                                                 .value_or(""));
    const bool wants_ipa = contains(args, "--ipa") || lowercase(format) == "ipa";
    std::optional<std::string> ipa_output_path;
    const auto ipa_index = std::find(args.begin(), args.end(), "--ipa");
    if (ipa_index != args.end() && ipa_index + 1 != args.end()) {
      const std::string& next = *(ipa_index + 1);
      if (!starts_with(next, "--")) ipa_output_path = next;
    }
    for (const auto& argument : args) {
      if (starts_with(argument, "--ipa=")) {
        ipa_output_path = argument.substr(std::string("--ipa=").size());
      }
    }

    std::vector<char> error = make_buffer(1024);
    const int status = xbuild_project_build(
        path.c_str(), configuration.c_str(), optional_c_str(sdk),
        optional_c_str(destination), optional_c_str(derived_data), error.data(),
        error.size());
    if (status != 0) {
      std::cout << "build failed: " << buffer_text(error) << "\n";
      return status;
    }
    std::cout << "build finished\n";

    if (wants_ipa) {
      const std::string absolute = absolute_path(path);
      std::string derived_root;
      if (derived_data && !derived_data->empty()) {
        derived_root = absolute_path(*derived_data);
      } else if (ends_with(absolute, ".xcodeproj")) {
        derived_root =
            fs::path(absolute).parent_path().string() + "/build/xbuild-derived";
      } else if (ends_with(absolute, ".pbxproj")) {
        derived_root = fs::path(absolute).parent_path().parent_path().string() +
                       "/build/xbuild-derived";
      } else if (ends_with(absolute, ".yml") || ends_with(absolute, ".yaml")) {
        derived_root =
            fs::path(absolute).parent_path().string() + "/build/xbuild-derived";
      } else {
        derived_root = absolute + "/build/xbuild-derived";
      }
      const std::string products_dir =
          derived_root + "/Build/Products/" + configuration + "-iphoneos";
      std::optional<std::string> app_path;
      std::error_code error_code;
      for (fs::directory_iterator it(products_dir, error_code), end;
           !error_code && it != end; it.increment(error_code)) {
        const std::string entry = it->path().filename().string();
        if (ends_with(entry, ".app")) {
          app_path = products_dir + "/" + entry;
          break;
        }
      }
      if (!app_path) {
        std::cout << "no .app found in " << products_dir << "\n";
        return 1;
      }
      const std::string app_name = fs::path(*app_path).filename().string();
      const std::string base_name = fs::path(app_name).stem().string();
      const std::string default_ipa = products_dir + "/" + base_name + ".ipa";
      const std::string target_ipa = ipa_output_path.value_or(default_ipa);
      const std::string parent = fs::path(target_ipa).parent_path().string();
      fs::create_directories(parent, error_code);
      error_code.clear();
      fs::remove(target_ipa, error_code);

      const char* script = R"PY(import os, sys, zipfile
app = sys.argv[1]
out = sys.argv[2]
base = os.path.basename(app)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for root, dirs, files in os.walk(app):
        rel = os.path.relpath(root, app)
        arc = "Payload/" + base if rel == "." else "Payload/" + base + "/" + rel
        info = zipfile.ZipInfo(arc + "/")
        try:
            info.external_attr = (os.stat(root).st_mode & 0xFFFF) << 16
        except OSError:
            pass
        z.writestr(info, "")
        for name in files:
            full = os.path.join(root, name)
            z.write(full, arc + "/" + name)
)PY";
      const ProcessResult result =
          run_process({"/usr/bin/env", "python3", "-c", script, *app_path,
                       target_ipa},
                      std::nullopt, false, nullptr);
      if (!result.started) {
        std::cout << "ipa packaging failed: could not start python3\n";
        return 1;
      }
      if (result.status != 0) {
        std::cout << "ipa packaging failed\n";
        return result.status;
      }
      std::cout << "packaged " << target_ipa << "\n";
    }
    return 0;
  }

  if (command == "run") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string path = args.front();
    args.erase(args.begin());
    // Split off arguments meant for the launched program.
    Arguments run_options = args;
    Arguments app_args;
    const auto separator = std::find(run_options.begin(), run_options.end(), "--");
    if (separator != run_options.end()) {
      app_args.assign(separator + 1, run_options.end());
      run_options.erase(separator, run_options.end());
    }

    const bool is_ios_project = file_exists(path + "/project.yml") ||
                                file_exists(path + "/project.yaml") ||
                                file_exists(path + "/project.pbxproj");
    const bool is_host_project =
        !is_ios_project && (file_exists(path + "/Package.swift") ||
                            file_exists(path + "/Cargo.toml"));
    if (is_host_project) return run_host_project(path, run_options, app_args);

    const std::string configuration =
        contains(run_options, "--release") ? "Release" : "Debug";
    const auto sdk = option_value(run_options, "--sdk");
    const auto destination = option_value(run_options, "--destination");
    const auto derived_data = option_value(run_options, "--derived-data");
    const auto udid_option = option_value(run_options, "--udid");
    const bool no_build = contains(run_options, "--no-build");
    const bool no_install = contains(run_options, "--no-install");
    const bool no_launch = contains(run_options, "--no-launch");
    if (contains(run_options, "--no-cache")) set_environment("XBUILD_NO_CACHE", "1");

    const bool has_signing = contains(run_options, "--p12") ||
                             contains(run_options, "--adhoc") ||
                             contains(run_options, "--apple-id");
    Arguments signing_options = run_options;
    if (!has_signing) {
      std::optional<std::string> apple_id = environment_value("XBUILD_APPLE_ID");
      if (!apple_id) apple_id = settings_value("apple.id");
      if (apple_id) {
        vlog("run: auto-enabling signing via apple.id=%s (keyring)", apple_id->c_str());
        signing_options.push_back("--apple-id");
        signing_options.push_back(*apple_id);
        signing_options.push_back("--keyring");
      }
    }

    std::string project_dir;
    if (ends_with(path, ".yml") || ends_with(path, ".yaml")) {
      const std::string parent = fs::path(path).parent_path().string();
      project_dir = parent.empty()
                        ? current_directory()
                        : (fs::path(parent).is_absolute()
                               ? parent
                               : current_directory() + "/" + parent);
    } else {
      project_dir = fs::path(path).is_absolute() ? path
                                                : current_directory() + "/" + path;
    }
    const std::string derived_root =
        derived_data.value_or(project_dir + "/build/xbuild-derived");

    if (!no_build) {
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_project_build(
          path.c_str(), configuration.c_str(), optional_c_str(sdk),
          optional_c_str(destination), derived_root.c_str(), error.data(),
          error.size());
      if (status != 0) {
        std::cout << "build failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "build finished\n";
    }

    const std::string products_dir =
        derived_root + "/Build/Products/" + configuration + "-iphoneos";
    std::optional<std::string> app_path;
    std::error_code error_code;
    for (fs::directory_iterator it(products_dir, error_code), end;
         !error_code && it != end; it.increment(error_code)) {
      const std::string entry = it->path().filename().string();
      if (ends_with(entry, ".app")) {
        app_path = products_dir + "/" + entry;
        break;
      }
    }
    if (!app_path) {
      std::cout << "run failed: no .app found in " << products_dir << "\n";
      return 1;
    }
    const std::string resolved_app = *app_path;

    std::optional<std::string> udid = udid_option;
    if (!udid && (!no_install || !no_launch)) udid = first_device_udid();

    if (!no_install) {
      if (!udid) {
        std::cout << "missing --udid\n";
        return 1;
      }
      vlog("run: build done; target device udid=%s; entering sign step", udid->c_str());
      if (contains(signing_options, "--p12") ||
          contains(signing_options, "--adhoc") ||
          contains(signing_options, "--apple-id")) {
        int sign_status = 0;
        if (contains(signing_options, "--apple-id")) {
          Arguments options = signing_options;
          if (!contains(options, "--udid")) {
            options.push_back("--udid");
            options.push_back(*udid);
          }
          vlog("run: calling sign_with_apple_id...");
          sign_status = sign_with_apple_id(resolved_app, options);
          vlog("run: sign_with_apple_id returned %d", sign_status);
        } else {
          sign_status = sign(resolved_app, signing_options);
        }
        if (sign_status != 0) return sign_status;
      }
      std::vector<char> error = make_buffer(1024);
      vlog("run: installing %s on device %s...", resolved_app.c_str(), udid->c_str());
      const int status = xbuild_device_install(
          udid->c_str(), resolved_app.c_str(), error.data(), error.size());
      if (status != 0) {
        std::cout << "install failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "install finished\n";
      // Give the device a moment to settle after the install before the
      // launch step resolves the app path.
      std::this_thread::sleep_for(std::chrono::seconds(2));
    }

    if (!no_launch) {
      if (!udid) {
        std::cout << "missing --udid\n";
        return 1;
      }
      const std::string bundle_id = bundle_identifier_of_app(resolved_app);
      if (bundle_id.empty()) {
        std::cout << "run failed: could not read bundle id\n";
        return 1;
      }
      std::vector<char> error = make_buffer(1024);
      std::vector<const char*> arg_pointers;
      arg_pointers.reserve(app_args.size());
      for (const auto& argument : app_args) arg_pointers.push_back(argument.c_str());
      const int status = xbuild_device_launch(
          udid->c_str(), bundle_id.c_str(),
          arg_pointers.empty() ? nullptr : arg_pointers.data(),
          app_args.size(), error.data(), error.size());
      if (status != 0) {
        std::cout << "launch failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "launched " << bundle_id << " on " << *udid << "\n";
    }
    return 0;
  }

  if (command == "settings") return settings_command(args);
  if (command == "sdk") return sdk_command(args);

  if (command == "anisette") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string sub = args.front();
    args.erase(args.begin());
    if (sub == "servers") {
      std::vector<char> error = make_buffer(1024);
      char* json = xbuild_anisette_list_servers_json(error.data(), error.size());
      if (!json) {
        std::cout << "anisette failed: " << buffer_text(error) << "\n";
        return 1;
      }
      print_json(json);
      return 0;
    }
    if (sub == "check") {
      const std::string state = option_value(args, "--state").value_or("");
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_anisette_check(state.c_str(), error.data(),
                                               error.size());
      if (status != 0) {
        std::cout << "anisette failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "anisette OK\n";
      return 0;
    }
    usage();
    return 1;
  }

  if (command == "appleid" || command == "apple-id") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string sub = args.front();
    args.erase(args.begin());
    if (sub != "login") {
      usage();
      return 1;
    }
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string email = args.front();
    args.erase(args.begin());
    const auto password = apple_id_password(args, email);
    if (!password) {
      std::cout << "missing password\n";
      return 1;
    }
    const bool save = contains(args, "--save-password");
    const std::string state = option_value(args, "--state").value_or("");
    std::vector<char> error = make_buffer(1024);
    const int status =
        xbuild_apple_id_login(email.c_str(), password->c_str(), save ? 1 : 0,
                              state.c_str(), error.data(), error.size());
    if (status != 0) {
      std::cout << "appleid failed: " << buffer_text(error) << "\n";
      return status;
    }
    xbuild_settings_set("apple.id", email.c_str());
    return 0;
  }

  if (command == "developer") {
    if (args.empty()) {
      usage();
      return 1;
    }
    const std::string sub = args.front();
    args.erase(args.begin());

    if (sub == "teams") {
      if (args.empty()) {
        usage();
        return 1;
      }
      const std::string email = args.front();
      args.erase(args.begin());
      const auto password = apple_id_password(args, email);
      if (!password) {
        std::cout << "missing password\n";
        return 1;
      }
      const std::string state = option_value(args, "--state").value_or("");
      std::vector<char> error = make_buffer(1024);
      char* json = xbuild_developer_list_teams_json(
          email.c_str(), password->c_str(), state.c_str(), error.data(),
          error.size());
      if (!json) {
        std::cout << "developer failed: " << buffer_text(error) << "\n";
        return 1;
      }
      print_json(json);
      return 0;
    }

    if (sub == "register") {
      if (args.size() < 3) {
        usage();
        return 1;
      }
      const std::string email = args[0];
      const std::string team = args[1];
      const std::string udid = args[2];
      args.erase(args.begin(), args.begin() + 3);
      const auto password = apple_id_password(args, email);
      if (!password) {
        std::cout << "missing password\n";
        return 1;
      }
      const std::string state = option_value(args, "--state").value_or("");
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_developer_register_device(
          email.c_str(), password->c_str(), team.c_str(), udid.c_str(),
          state.c_str(), error.data(), error.size());
      if (status != 0) {
        std::cout << "developer failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "registered " << udid << " with team " << team << "\n";
      return 0;
    }

    if (sub == "certificate" || sub == "cert") {
      if (args.size() < 2) {
        usage();
        return 1;
      }
      const std::string email = args[0];
      const std::string team = args[1];
      args.erase(args.begin(), args.begin() + 2);
      const auto password = apple_id_password(args, email);
      if (!password) {
        std::cout << "missing password\n";
        return 1;
      }
      const std::string out_dir = option_value(args, "--out-dir")
                                      .value_or(text(xbuild_settings_signing_dir()));
      const auto machine = option_value(args, "--machine-name");
      std::vector<char> cert_buffer = make_buffer(4096);
      std::vector<char> key_buffer = make_buffer(4096);
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_developer_create_certificate(
          email.c_str(), password->c_str(), team.c_str(),
          optional_c_str(machine), out_dir.c_str(), cert_buffer.data(),
          cert_buffer.size(), key_buffer.data(), key_buffer.size(),
          error.data(), error.size());
      if (status != 0) {
        std::cout << "developer failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "certificate: " << buffer_text(cert_buffer) << "\n";
      std::cout << "private key: " << buffer_text(key_buffer) << "\n";
      return 0;
    }

    if (sub == "revoke") {
      if (args.size() < 3) {
        usage();
        return 1;
      }
      const std::string email = args[0];
      const std::string team = args[1];
      const std::string name_or_serial = args[2];
      args.erase(args.begin(), args.begin() + 3);
      const auto password = apple_id_password(args, email);
      if (!password) {
        std::cout << "missing password\n";
        return 1;
      }
      const std::string state = option_value(args, "--state").value_or("");
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_developer_revoke_certificate(
          email.c_str(), password->c_str(), team.c_str(),
          name_or_serial.c_str(), state.c_str(), error.data(), error.size());
      if (status != 0) {
        std::cout << "developer failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "revoked " << name_or_serial << "\n";
      return 0;
    }

    if (sub == "profile") {
      if (args.size() < 3) {
        usage();
        return 1;
      }
      const std::string email = args[0];
      const std::string team = args[1];
      const std::string bundle_id = args[2];
      args.erase(args.begin(), args.begin() + 3);
      const auto password = apple_id_password(args, email);
      if (!password) {
        std::cout << "missing password\n";
        return 1;
      }
      const std::string out_dir = option_value(args, "--out-dir")
                                      .value_or(text(xbuild_settings_signing_dir()));
      const auto name = option_value(args, "--name");
      std::vector<char> profile_buffer = make_buffer(4096);
      std::vector<char> error = make_buffer(1024);
      const int status = xbuild_developer_prepare_profile(
          email.c_str(), password->c_str(), team.c_str(), bundle_id.c_str(),
          optional_c_str(name), out_dir.c_str(), profile_buffer.data(),
          profile_buffer.size(), error.data(), error.size());
      if (status != 0) {
        std::cout << "developer failed: " << buffer_text(error) << "\n";
        return status;
      }
      std::cout << "profile: " << buffer_text(profile_buffer) << "\n";
      return 0;
    }

    usage();
    return 1;
  }

  if (command == "secret") {
    if (args.size() < 3) {
      usage();
      return 1;
    }
    const std::string action = args[0];
    const std::string service = args[1];
    const std::string account = args[2];
    if (action == "set") {
      std::string secret = args.size() >= 4 ? args[3] : "";
      if (secret.empty()) secret = read_line();
      return xbuild_security_store(service.c_str(), account.c_str(),
                                   secret.c_str()) == 0
                 ? 0
                 : 1;
    }
    if (action == "get") {
      std::vector<char> buffer = make_buffer(4096);
      const int length = xbuild_security_load(
          service.c_str(), account.c_str(), buffer.data(), buffer.size());
      if (length < 0) return 1;
      std::cout << buffer_text(buffer) << "\n";
      return 0;
    }
    if (action == "delete") {
      return xbuild_security_delete(service.c_str(), account.c_str()) == 0 ? 0
                                                                           : 1;
    }
    usage();
    return 1;
  }

  usage();
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  Arguments args;
  args.reserve(argc > 0 ? static_cast<size_t>(argc - 1) : 0);
  for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
  return run(std::move(args));
}
