cmake_minimum_required(VERSION 3.20)
project(nintool VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------- dependencies
find_package(OpenSSL REQUIRED)  # MD5 / SHA1
find_package(ZLIB REQUIRED)     # GCZ block compression
find_package(Threads REQUIRED)
find_program(CARGO_EXECUTABLE cargo REQUIRED)

# ------------------------------------------------------------------ nod (Rust)
set(NOD_VENDOR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/nod)
set(NOD_CARGO_TARGET_DIR ${CMAKE_BINARY_DIR}/cargo)

if(WIN32)
  set(NOD_STATIC_LIB ${NOD_CARGO_TARGET_DIR}/release/nod.lib)
  set(NODTOOL_BIN ${NOD_CARGO_TARGET_DIR}/release/nodtool.exe)
else()
  set(NOD_STATIC_LIB ${NOD_CARGO_TARGET_DIR}/release/libnod.a)
  set(NODTOOL_BIN ${NOD_CARGO_TARGET_DIR}/release/nodtool)
endif()

file(GLOB_RECURSE NOD_RUST_SOURCES CONFIGURE_DEPENDS
  ${NOD_VENDOR}/nod/src/*.rs
  ${NOD_VENDOR}/nod-ffi/src/*.rs
  ${NOD_VENDOR}/nodtool/src/*.rs)
list(APPEND NOD_RUST_SOURCES
  ${NOD_VENDOR}/Cargo.toml
  ${NOD_VENDOR}/Cargo.lock
  ${NOD_VENDOR}/nod/Cargo.toml
  ${NOD_VENDOR}/nod-ffi/Cargo.toml
  ${NOD_VENDOR}/nodtool/Cargo.toml)

# nodtool is built alongside nod-ffi: nod-ffi exposes a read-only API, so the
# compressed writers (RVZ/WIA) are delegated to nodtool, which uses the same
# Rust library.
add_custom_command(
  OUTPUT ${NOD_STATIC_LIB} ${NODTOOL_BIN}
  COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${NOD_CARGO_TARGET_DIR}
          ${CARGO_EXECUTABLE} build --release
          --manifest-path ${NOD_VENDOR}/Cargo.toml
          -p nod-ffi -p nodtool
  DEPENDS ${NOD_RUST_SOURCES}
  COMMENT "Building nod-ffi static library and nodtool (cargo)"
  VERBATIM)

add_custom_target(nod_rust ALL DEPENDS ${NOD_STATIC_LIB} ${NODTOOL_BIN})

# ---------------------------------------------------------------------- nintool
add_executable(nintool
  src/main.cpp
  src/common.cpp
  src/disc.cpp
  src/cmd_convert.cpp
  src/cmd_extract.cpp
  src/cmd_info.cpp
  src/cmd_verify.cpp
  src/cmd_list.cpp
  src/cmd_gen.cpp
  src/hash/crc32.cpp
  src/hash/md5.cpp
  src/hash/sha1.cpp
  src/hash/rchash.cpp
)

add_dependencies(nintool nod_rust)

target_include_directories(nintool PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${NOD_VENDOR}/nod-ffi/include
  ${CMAKE_CURRENT_SOURCE_DIR}/vendor/cli11)

target_link_libraries(nintool PRIVATE
  ${NOD_STATIC_LIB}
  OpenSSL::Crypto
  Threads::Threads)

# nod-ffi embeds zlib when built with compress-zlib; linking the system zlib
# too produces duplicate symbols on MSVC.
if(NOT MSVC)
  target_link_libraries(nintool PRIVATE ZLIB::ZLIB)
endif()

if(UNIX)
  # Resolve absolute paths so keg-only Homebrew libraries (zstd, bzip2, xz) link.
  find_library(BZ2_LIBRARY NAMES bz2 REQUIRED)
  find_library(ZSTD_LIBRARY NAMES zstd REQUIRED)
  find_library(LZMA_LIBRARY NAMES lzma REQUIRED)
  target_link_libraries(nintool PRIVATE
    ${BZ2_LIBRARY} ${ZSTD_LIBRARY} ${LZMA_LIBRARY}
    dl m pthread)
  if(NOT APPLE)
    target_link_libraries(nintool PRIVATE util)
  endif()
endif()

if(MSVC)
  # Synchronization.lib provides WaitOnAddress/WakeByAddress*, used by Rust std.
  target_link_libraries(nintool PRIVATE userenv ws2_32 bcrypt ntdll advapi32 Synchronization)
endif()

# Ship nodtool next to nintool so `nintool convert -f rvz` works out of the box.
add_custom_command(TARGET nintool POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${NODTOOL_BIN} $<TARGET_FILE_DIR:nintool>/nodtool${CMAKE_EXECUTABLE_SUFFIX}
  COMMENT "Copying nodtool next to nintool")

install(TARGETS nintool RUNTIME DESTINATION bin)
install(PROGRAMS ${NODTOOL_BIN} DESTINATION bin)
