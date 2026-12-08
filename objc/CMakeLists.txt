add_library(xbuild_apple STATIC src/apple.m)
target_include_directories(xbuild_apple PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../include)
set_source_files_properties(src/apple.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
target_link_libraries(xbuild_apple PUBLIC "-framework Foundation")
