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
  XBUILD_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../scripts")
target_compile_features(xbuild_core PUBLIC cxx_std_17)

# Device services (discovery, install, signing and the system keyring) are
# provided by simpleidevice and loaded at runtime (dlopen), so no link-time
# dependency is required. This keeps the build cross-platform and lets
# simpleidevice be dropped in on machines that have it.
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
