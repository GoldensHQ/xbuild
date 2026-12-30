#include "xbuild/core.h"

#include "simpleidevice_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

void write_error(char *err, size_t errlen, const std::string &message) {
  if (!err || errlen == 0) {
    return;
  }
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

std::string plist_string(plist_t node) {
  if (!node || plist_get_node_type(node) != PLIST_STRING) {
    return std::string();
  }
  char *text = nullptr;
  plist_get_string_val(node, &text);
  if (!text) {
    return std::string();
  }
  std::string value(text);
  std::free(text);
  return value;
}

int product_major(xbuild::SimpleIDeviceAPI &api, sid_device *device) {
  plist_t value = nullptr;
  if (!api.device_get_value || api.device_get_value(device, nullptr, "ProductVersion", &value) != 0 || !value) {
    plist_free(value);
    return 0;
  }
  std::string version = plist_string(value);
  plist_free(value);
  if (version.empty()) {
    return 0;
  }
  return std::atoi(version.c_str());
}

void free_reply(xbuild::SimpleIDeviceAPI &api, char *reply) {
  if (!reply) {
    return;
  }
  if (api.free_string) {
    api.free_string(reply);
  } else {
    std::free(reply);
  }
}

int command(xbuild::SimpleIDeviceAPI &api, sid_debugserver *debugserver,
            const char *name, const char *const *argv, size_t argc,
            bool require_ok, char *err, size_t errlen) {
  char *reply = nullptr;
  int status = api.debugserver_send_command(debugserver, name, argv, argc, &reply);
  if (status != 0) {
    write_error(err, errlen, api.error());
    free_reply(api, reply);
    return -1;
  }
  if (require_ok && (!reply || std::strncmp(reply, "OK", 2) != 0)) {
    write_error(err, errlen, std::string(name) + " failed: " +
                                (reply && *reply ? reply : "no response"));
    free_reply(api, reply);
    return -1;
  }
  free_reply(api, reply);
  return 0;
}

struct launch_handles {
  sid_device *classic = nullptr;
  sid_device *target = nullptr;
  sid_instproxy *proxy = nullptr;
  sid_debugserver *debugserver = nullptr;
};

}  // namespace

extern "C" int xbuild_device_launch(const char *udid, const char *bundle_id,
                                    const char *const *app_args, size_t app_argc,
                                    char *err, size_t errlen) {
  if (!udid || !*udid) {
    write_error(err, errlen, "missing device UDID");
    return -1;
  }
  if (!bundle_id || !*bundle_id) {
    write_error(err, errlen, "missing bundle identifier");
    return -1;
  }

  xbuild::SimpleIDeviceAPI &api = xbuild::simpleidevice();
  if (!api.device_new || !api.device_free || !api.instproxy_new ||
      !api.instproxy_free || !api.instproxy_get_path ||
      !api.instproxy_lookup || !api.debugserver_free ||
      !api.debugserver_send_command || !api.debugserver_set_argv ||
      !(api.debugserver_new_service || api.debugserver_new)) {
    write_error(err, errlen,
                "simpleidevice not found or too old: build and install "
                "libsimpleidevice-1.0 from simpleidevice, or point "
                "XBUILD_DEVICE_LIB at the library");
    return -1;
  }

  launch_handles handles;
  int result = -1;
  char *app_path = nullptr;
  sid_tunnel *tunnel = nullptr;

  if (api.device_new(&handles.classic, udid, 0) != 0 || !handles.classic) {
    write_error(err, errlen, api.error());
    goto done;
  }

  {
    int major = product_major(api, handles.classic);
    if (major >= 17) {
      if (!api.tunnel_create_core_device || !api.device_new_rsd ||
          !api.debugserver_new_service) {
        write_error(err, errlen,
                    "simpleidevice does not provide the iOS 17+ debug tunnel API");
        goto done;
      }
      if (api.tunnel_create_core_device(handles.classic, &tunnel) != 0 || !tunnel) {
        write_error(err, errlen, api.error());
        goto done;
      }
      // sid_device_new_rsd takes ownership of the tunnel.
      if (api.device_new_rsd(tunnel, &handles.target) != 0 || !handles.target) {
        tunnel = nullptr;
        write_error(err, errlen, api.error());
        goto done;
      }
      tunnel = nullptr;
    } else {
      handles.target = handles.classic;
    }
  }

  // installation_proxy lookup over the iOS 17+ RSD tunnel returns an incomplete
  // list and fails to resolve bundle ids; classic lockdownd works on all iOS
  // versions. Only debugserver needs the RSD tunnel below.
  if (api.instproxy_new(handles.classic, &handles.proxy) != 0 || !handles.proxy) {
    write_error(err, errlen, api.error());
    goto done;
  }

  if (api.instproxy_get_path(handles.proxy, bundle_id, &app_path) != 0 || !app_path) {
    write_error(err, errlen, api.error());
    goto done;
  }

  {
  // app_path is the executable inside the .app bundle. Debugserver must get
  // the .app directory itself so it launches through SpringBoard/FrontBoard;
  // posix_spawn of an app executable is denied (EPERM) on the device.
  std::string app_dir = app_path;
  size_t slash = app_dir.find_last_of('/');
  if (slash != std::string::npos) app_dir.resize(slash);

  // If the app is already running, the first SpringBoard launch fails and
  // terminates the old instance; a fresh debugserver connection then succeeds.
  for (int attempt = 0; attempt < 2 && result != 0; ++attempt) {
    if (handles.target == handles.classic) {
      if (api.debugserver_new(handles.classic, &handles.debugserver) != 0 ||
          !handles.debugserver) {
        write_error(err, errlen, api.error());
        goto done;
      }
    } else {
      if (api.debugserver_new_service(handles.target,
                                      "com.apple.internal.dt.remote.debugproxy",
                                      &handles.debugserver) != 0 ||
          !handles.debugserver) {
        write_error(err, errlen, api.error());
        goto done;
      }
    }

    // Enable readable error strings for failed launch replies (best effort).
    command(api, handles.debugserver, "QEnableErrorStrings", nullptr, 0, false,
            err, errlen);
    const char *packet_size = "1024";
    if (command(api, handles.debugserver, "QSetMaxPacketSize:", &packet_size, 1,
                true, err, errlen) != 0) {
      goto done;
    }
    const char *working_dir = app_dir.c_str();
    if (command(api, handles.debugserver, "QSetWorkingDir:", &working_dir, 1,
                true, err, errlen) != 0) {
      goto done;
    }

    std::vector<const char *> argv;
    argv.push_back(app_dir.c_str());
    for (size_t i = 0; i < app_argc; ++i) {
      argv.push_back(app_args && app_args[i] ? app_args[i] : "");
    }
    char *reply = nullptr;
    if (api.debugserver_set_argv(handles.debugserver, argv.data(), argv.size(),
                                 &reply) != 0) {
      write_error(err, errlen, api.error());
      free_reply(api, reply);
      goto done;
    }
    free_reply(api, reply);
    reply = nullptr;

    if (command(api, handles.debugserver, "qLaunchSuccess", nullptr, 0, true,
                err, errlen) != 0) {
      api.debugserver_free(handles.debugserver);
      handles.debugserver = nullptr;
      if (attempt == 0) {
        usleep(500000);
        continue;
      }
      goto done;
    }
    if (command(api, handles.debugserver, "D", nullptr, 0, false, err, errlen) != 0) {
      goto done;
    }
    result = 0;
  }
  }

done:
  free(app_path);
  if (handles.debugserver) {
    api.debugserver_free(handles.debugserver);
  }
  if (handles.proxy) {
    api.instproxy_free(handles.proxy);
  }
  if (handles.target && handles.target != handles.classic) {
    api.device_free(handles.target);
  }
  if (handles.classic) {
    api.device_free(handles.classic);
  }
  if (tunnel && api.tunnel_free) {
    api.tunnel_free(tunnel);
  }
  return result;
}
