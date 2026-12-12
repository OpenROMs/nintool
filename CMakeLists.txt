cmake_minimum_required(VERSION 3.20)
project(nintool VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------- dependencies
find_package(OpenSSL REQUIRED)  # MD5 / SHA1 / AES
find_package(ZLIB REQUIRED)     # GCZ block compression
find_package(Threads REQUIRED)
find_program(CARGO_EXECUTABLE cargo REQUIRED)

# RVZ/WIA writers compress with zstd, bzip2 and liblzma.
find_package(BZip2 REQUIRED)
find_package(LibLZMA REQUIRED)
find_package(zstd CONFIG QUIET)
if(zstd_FOUND)
  if(TARGET zstd::libzstd_static)
    set(ZSTD_TARGET zstd::libzstd_static)
  else()
    set(ZSTD_TARGET zstd::libzstd_shared)
  endif()
else()
  find_library(ZSTD_LIBRARY NAMES zstd libzstd REQUIRED)
  set(ZSTD_TARGET ${ZSTD_LIBRARY})
endif()

# ------------------------------------------------------------------ nod (Rust)
set(NOD_VENDOR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/nod)
set(NOD_CARGO_TARGET_DIR ${CMAKE_BINARY_DIR}/cargo)

if(WIN32)
  set(NOD_STATIC_LIB ${NOD_CARGO_TARGET_DIR}/release/nod.lib)
else()
  set(NOD_STATIC_LIB ${NOD_CARGO_TARGET_DIR}/release/libnod.a)
endif()

file(GLOB_RECURSE NOD_RUST_SOURCES CONFIGURE_DEPENDS
  ${NOD_VENDOR}/nod/src/*.rs
  ${NOD_VENDOR}/nod-ffi/src/*.rs)
list(APPEND NOD_RUST_SOURCES
  ${NOD_VENDOR}/Cargo.toml
  ${NOD_VENDOR}/Cargo.lock
  ${NOD_VENDOR}/nod/Cargo.toml
  ${NOD_VENDOR}/nod-ffi/Cargo.toml)

# nod-ffi provides the disc reader (including RVZ/WIA decoding). Writing is
# implemented natively in C++, so nodtool is no longer built or shipped.
#
# nod-ffi's default features link the system compression libraries; the -static
# variants compile bzip2, liblzma, zlib and zstd from source, which keeps the
# Windows build self-contained (that is what the removed nodtool build used to
# enable, via feature unification).
set(NOD_FFI_FEATURES
  compress-bzip2-static,compress-lzma-static,compress-zlib-static,compress-zstd-static)

add_custom_command(
  OUTPUT ${NOD_STATIC_LIB}
  COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${NOD_CARGO_TARGET_DIR}
          ${CARGO_EXECUTABLE} build --release
          --manifest-path ${NOD_VENDOR}/Cargo.toml
          -p nod-ffi
          --features ${NOD_FFI_FEATURES}
  DEPENDS ${NOD_RUST_SOURCES}
  COMMENT "Building nod-ffi static library (cargo)"
  VERBATIM)

add_custom_target(nod_rust ALL DEPENDS ${NOD_STATIC_LIB})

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
  src/cmd_dolpatch.cpp
  src/cmd_skeletonize.cpp
  src/cmd_gettitles.cpp
  src/cmd_diff.cpp
  src/io_wia.cpp
  src/hash/crc32.cpp
  src/hash/md5.cpp
  src/hash/sha1.cpp
  src/hash/rchash.cpp
  src/hash/xxh64.cpp
)

add_dependencies(nintool nod_rust)

target_include_directories(nintool PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${NOD_VENDOR}/nod-ffi/include
  ${CMAKE_CURRENT_SOURCE_DIR}/vendor/cli11)

target_link_libraries(nintool PRIVATE
  ${NOD_STATIC_LIB}
  OpenSSL::Crypto
  BZip2::BZip2
  ${ZSTD_TARGET}
  LibLZMA::LibLZMA
  Threads::Threads)

# nod-ffi embeds zlib when built with compress-zlib; linking the system zlib
# too produces duplicate symbols on MSVC.
if(NOT MSVC)
  target_link_libraries(nintool PRIVATE ZLIB::ZLIB)
endif()

if(UNIX)
  target_link_libraries(nintool PRIVATE dl m pthread)
  if(NOT APPLE)
    target_link_libraries(nintool PRIVATE util)
  endif()
endif()

if(MSVC)
  # Synchronization.lib provides WaitOnAddress/WakeByAddress*, used by Rust std.
  target_link_libraries(nintool PRIVATE userenv ws2_32 bcrypt ntdll advapi32 Synchronization)
endif()

install(TARGETS nintool RUNTIME DESTINATION bin)

# ---------------------------------------------------------------- tests
# The round-trip test builds a synthetic GameCube and Wii disc, converts them
# to every supported container and verifies the ISO round-trips bit-exactly.
enable_testing()
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME compat
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/compat_test.py
            $<TARGET_FILE:nintool>)
  add_test(NAME features
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/features_test.py
            $<TARGET_FILE:nintool>)
endif()
