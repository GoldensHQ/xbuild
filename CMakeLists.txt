cmake_minimum_required(VERSION 3.20)
project(XBuild VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0)
endif()
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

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

find_program(CARGO_EXECUTABLE cargo REQUIRED)
set(RUST_TARGET_DIR ${CMAKE_BINARY_DIR}/rust)
set(RUST_LIB ${CMAKE_BINARY_DIR}/lib/libxbuild_security.a)

add_custom_command(
  OUTPUT ${RUST_LIB}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/lib
  COMMAND ${CARGO_EXECUTABLE} build --release
          --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml
          --target-dir ${RUST_TARGET_DIR}
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${RUST_TARGET_DIR}/release/libxbuild_security.a ${RUST_LIB}
  DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml
    ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/lib.rs
    ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/sign.rs
  COMMENT "Building Rust security core"
)

add_custom_target(xbuild_security_build ALL DEPENDS ${RUST_LIB})

add_library(xbuild_security STATIC IMPORTED GLOBAL)
set_target_properties(xbuild_security PROPERTIES IMPORTED_LOCATION ${RUST_LIB})
add_dependencies(xbuild_security xbuild_security_build)
