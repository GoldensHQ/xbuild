add_library(xbuild_core STATIC
  src/core.cpp
  src/project.cpp
  src/native_build.cpp
  src/string_catalog.cpp
  src/device.cpp
  src/install.cpp
  src/launch.cpp
  src/security.cpp
  src/simpleidevice_api.cpp
  src/apple_account.cpp
  src/settings.cpp
)
target_include_directories(xbuild_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_include_directories(xbuild_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/simpleidevice/include)
target_compile_definitions(xbuild_core PRIVATE
  XBUILD_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../scripts"
  XBUILD_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_features(xbuild_core PUBLIC cxx_std_17)

# Device services (discovery, install, signing and the system keyring) are
# provided by simpleidevice. By default the vendored static archive is linked
# into xbuild, so the binary does not need a shared simpleidevice at run time.
# When the archive is missing, fall back to loading a shared library with
# dlopen.
option(XBUILD_STATIC_SIMPLEIDEVICE
  "Link the vendored simpleidevice statically into xbuild" ON)
set(_xbuild_sid_static FALSE)
if(XBUILD_STATIC_SIMPLEIDEVICE AND UNIX)
  set(_sid_root "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/simpleidevice")

  # Newer simpleidevice releases build libsimpleidevice-1.0; older checkouts
  # still produced the historical libimobiledevice-1.0 archive.
  set(_sid_main_candidates
    "${_sid_root}/src/.libs/libsimpleidevice-1.0.a"
    "${_sid_root}/src/.libs/libimobiledevice-1.0.a")
  set(_sid_main_archive "")
  foreach(_candidate IN LISTS _sid_main_candidates)
    if(EXISTS "${_candidate}")
      set(_sid_main_archive "${_candidate}")
      break()
    endif()
  endforeach()

  set(_sid_component_archives
    "${_sid_root}/common/.libs/libinternalcommon.a"
    "${_sid_root}/3rd_party/.libs/libzsign.a"
    "${_sid_root}/3rd_party/ed25519/.libs/libed25519.a"
    "${_sid_root}/3rd_party/libsrp6a-sha512/.libs/libsrp6a-sha512.a")

  set(_sid_archives_present TRUE)
  if(NOT _sid_main_archive)
    message(STATUS "simpleidevice static archive missing: ${_sid_root}/src/.libs/libsimpleidevice-1.0.a")
    set(_sid_archives_present FALSE)
  endif()
  foreach(_archive IN LISTS _sid_component_archives)
    if(NOT EXISTS "${_archive}")
      message(STATUS "simpleidevice static archive missing: ${_archive}")
      set(_sid_archives_present FALSE)
    endif()
  endforeach()

  if(_sid_archives_present)
    set(_sid_archives "${_sid_main_archive}" ${_sid_component_archives})
    set(_xbuild_sid_static TRUE)
    target_compile_definitions(xbuild_core PRIVATE
      XBUILD_SIMPLEIDEVICE_STATIC SIMPLEIDEVICE_STATIC LIBIMOBILEDEVICE_STATIC)
    target_include_directories(xbuild_core PRIVATE "${_sid_root}/include")
  endif()
endif()

if(UNIX)
  target_link_libraries(xbuild_core PRIVATE ${CMAKE_DL_LIBS})
endif()

if(UNIX AND NOT APPLE)
  find_package(LibLZMA REQUIRED)
  find_package(ZLIB REQUIRED)
  target_sources(xbuild_core PRIVATE src/xip.cpp)
  target_link_libraries(xbuild_core PRIVATE LibLZMA::LibLZMA ZLIB::ZLIB)
  target_compile_definitions(xbuild_core PRIVATE XBUILD_HAVE_XIP_EXTRACTOR=1)
endif()

# CLI frontend.
add_executable(xbuild src/cli.cpp)
target_link_libraries(xbuild PRIVATE xbuild_core)

# The backend uses libplist directly for device and Apple ID payloads, so the
# executable has to resolve those symbols at link time.
if(APPLE)
  # Homebrew installs libplist outside the default search path.
  list(APPEND CMAKE_PREFIX_PATH /opt/homebrew /usr/local)
endif()
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(LIBPLIST QUIET libplist-2.0)
endif()
if(NOT LIBPLIST_FOUND)
  find_path(LIBPLIST_INCLUDE_DIRS plist/plist.h)
  find_library(LIBPLIST_LIBRARIES NAMES plist-2.0 plist)
endif()
# xbuild_core includes plist/plist.h directly, so it needs the headers too.
if(LIBPLIST_INCLUDE_DIRS)
  target_include_directories(xbuild_core PRIVATE ${LIBPLIST_INCLUDE_DIRS})
endif()
if(LIBPLIST_LIBRARIES)
  target_include_directories(xbuild PRIVATE ${LIBPLIST_INCLUDE_DIRS})
  target_link_libraries(xbuild PRIVATE ${LIBPLIST_LIBRARIES})
else()
  target_link_libraries(xbuild PRIVATE plist-2.0)
endif()

if(_xbuild_sid_static)
  if(APPLE)
    target_link_libraries(xbuild PRIVATE ${_sid_archives}
      curl usbmuxd-2.0 imobiledevice-glue-1.0 ssl crypto
      "-framework Security" "-framework CoreFoundation"
      "-framework SystemConfiguration" pthread)
  else()
    target_link_libraries(xbuild PRIVATE
      -Wl,--start-group ${_sid_archives} -Wl,--end-group
      curl usbmuxd-2.0 imobiledevice-glue-1.0 ssl crypto
      secret-1 gio-2.0 gobject-2.0 glib-2.0 pthread dl)
  endif()
  if(LIBPLIST_LIBRARIES)
    target_link_libraries(xbuild PRIVATE ${LIBPLIST_LIBRARIES})
  else()
    target_link_libraries(xbuild PRIVATE plist-2.0)
  endif()
  message(STATUS "simpleidevice: linking vendored static library")
else()
  message(STATUS "simpleidevice: runtime loading (dlopen)")
endif()
