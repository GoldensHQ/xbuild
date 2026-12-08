add_library(xbuild_core STATIC
  src/core.cpp
  src/project.cpp
  src/native_build.cpp
  src/string_catalog.cpp
  src/device.cpp
  src/install.cpp
  src/settings.cpp
)
target_include_directories(xbuild_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_definitions(xbuild_core PRIVATE
  XBUILD_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../scripts")
target_compile_features(xbuild_core PUBLIC cxx_std_17)

# The device bridge loads libimobiledevice at runtime (dlopen), so no link-time
# dependency is required. This keeps the build cross-platform and lets
# simpleidevice be dropped in on machines that have it.
if(UNIX)
  target_link_libraries(xbuild_core PRIVATE ${CMAKE_DL_LIBS})
endif()
