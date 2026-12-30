#include "xbuild/core.h"

#include "simpleidevice_api.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

void progress_log(int level, const char *message, void *) {
  if (level <= 2 && message) {
    std::fprintf(stderr, "%s\n", message);
  }
}

void write_error(char *err, size_t errlen, const std::string &message) {
  if (!err || errlen == 0) {
    return;
  }
  size_t n = message.size() < errlen - 1 ? message.size() : errlen - 1;
  std::memcpy(err, message.data(), n);
  err[n] = '\0';
}

}  // namespace

extern "C" int xbuild_device_install(const char *udid, const char *app_path,
                                      char *err, size_t errlen) {
  if (!udid || !*udid) {
    write_error(err, errlen, "missing device UDID");
    return -1;
  }
  if (!app_path || !*app_path) {
    write_error(err, errlen, "missing app path");
    return -1;
  }

  xbuild::SimpleIDeviceAPI &api = xbuild::simpleidevice();
  if (!api.device_new || !api.device_free || !api.instproxy_new ||
      !api.instproxy_free || !api.install_package || !api.upgrade_package) {
    write_error(err, errlen,
                "simpleidevice not found: install libsimpleidevice-1.0 from "
                "simpleidevice, or point XBUILD_DEVICE_LIB at the library");
    return -1;
  }

  sid_device *device = nullptr;
  if (api.device_new(&device, udid, 0) != 0 || !device) {
    write_error(err, errlen, api.error());
    return -1;
  }

  sid_instproxy *proxy = nullptr;
  if (api.instproxy_new(device, &proxy) != 0 || !proxy) {
    write_error(err, errlen, api.error());
    api.device_free(device);
    return -1;
  }

  int status = api.install_package(proxy, app_path, progress_log, nullptr);
  if (status != 0) {
    write_error(err, errlen, api.error());
  }

  api.instproxy_free(proxy);
  api.device_free(device);
  return status;
}
