cmake_minimum_required(VERSION 3.20)
project(XBuild VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0)
endif()
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(APPLE)
  enable_language(OBJC)
  enable_language(OBJCXX)
endif()

add_subdirectory(cpp)

if(APPLE)
  add_subdirectory(objc)
else()
  add_library(xbuild_apple STATIC cpp/src/apple_stub.cpp)
  target_include_directories(xbuild_apple PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
endif()

target_link_libraries(xbuild PRIVATE xbuild_apple)
