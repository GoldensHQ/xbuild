#include "xbuild/core.h"

#include "simpleidevice_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

namespace {

void json_string(std::ostringstream &out, const char *value) {
  out << "\"";
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p) {
    switch (*p) {
      case '"': out << "\\\""; break;
      case '\\': out << "\\\\"; break;
      case '\b': out << "\\b"; break;
      case '\f': out << "\\f"; break;
      case '\n': out << "\\n"; break;
      case '\r': out << "\\r"; break;
      case '\t': out << "\\t"; break;
      default:
        if (*p < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", *p);
          out << buf;
        } else {
          out << static_cast<char>(*p);
        }
    }
  }
  out << "\"";
}

}  // namespace

extern "C" char *xbuild_device_list_json(void) {
  std::ostringstream out;
  out << "[";

  xbuild::SimpleIDeviceAPI &sid = xbuild::simpleidevice();
  bool first = true;

  // The high-level simpleidevice API knows about USB and network devices.
  if (sid.device_list_new && sid.device_list_count && sid.device_list_get &&
      sid.device_list_free) {
    sid_device_list *list = nullptr;
    if (sid.device_list_new(&list) == 0 && list) {
      const std::size_t count = sid.device_list_count(list);
      for (std::size_t i = 0; i < count; ++i) {
        const char *udid = nullptr;
        if (sid.device_list_get(list, i, &udid, nullptr) != 0 || !udid || !*udid) {
          continue;
        }
        if (!first) out << ",";
        first = false;
        out << "{\"udid\":";
        json_string(out, udid);
        out << "}";
      }
      sid.device_list_free(list);
    }
  } else if (sid.get_device_list && sid.free_device_list) {
    // Stock libimobiledevice fallback.
    char **devices = nullptr;
    int count = 0;
    if (sid.get_device_list(&devices, &count) == 0 && devices) {
      for (int i = 0; i < count; ++i) {
        if (!devices[i] || !*devices[i]) continue;
        if (!first) out << ",";
        first = false;
        out << "{\"udid\":";
        json_string(out, devices[i]);
        out << "}";
      }
      sid.free_device_list(devices);
    }
  }

  out << "]";
  return ::strdup(out.str().c_str());
}
