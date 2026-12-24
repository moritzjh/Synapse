cmake_minimum_required(VERSION 3.20)
project(synapse_backend C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(SYNAPSE_DESKTOP "Build the desktop app (native window, system web view)" OFF)

# One version for everything (app, installer, packages): the git tag. CI passes
# -DSYNAPSE_VERSION=<tag>; otherwise `git describe` gives e.g. 0.2.0-4-g1a2b3c4.
set(SYNAPSE_VERSION "" CACHE STRING "Version shown in the app (default: from the latest git tag v*)")
set(_version "${SYNAPSE_VERSION}")
if(NOT _version)
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --match "v[0-9]*"
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE _version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
  if(NOT _version)
    set(_version "0.0.0-dev")
  endif()
endif()
string(REGEX REPLACE "^v" "" SYNAPSE_VERSION_STRING "${_version}")
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" SYNAPSE_VERSION_NUMBER "${SYNAPSE_VERSION_STRING}")
message(STATUS "Synapse version: ${SYNAPSE_VERSION_STRING}")

if(MSVC)
  add_compile_options(/utf-8 /EHsc /bigobj)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  # -march=native is fastest locally; pass -DSYNAPSE_ARCH_FLAGS= for portable binaries (Docker, desktop)
  set(SYNAPSE_ARCH_FLAGS "-march=native" CACHE STRING "CPU-specific compiler flags")
  set(CMAKE_CXX_FLAGS_RELEASE "-O3 ${SYNAPSE_ARCH_FLAGS}")
endif()

find_package(Threads REQUIRED)
find_package(SQLite3)

# libcurl talks to the AI providers (HTTPS). Linux and macOS have it; on
# Windows it is built with the system TLS (Schannel), no OpenSSL needed.
if(WIN32)
  include(FetchContent)
  foreach(opt BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_TESTING BUILD_LIBCURL_DOCS BUILD_MISC_DOCS ENABLE_CURL_MANUAL
              CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_ZLIB CURL_BROTLI CURL_ZSTD USE_NGHTTP2 USE_LIBIDN2 CURL_USE_OPENSSL)
    set(${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
  set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
  set(HTTP_ONLY ON CACHE BOOL "" FORCE)
  set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
  FetchContent_Declare(curl URL https://github.com/curl/curl/releases/download/curl-8_11_1/curl-8.11.1.tar.gz)
  FetchContent_MakeAvailable(curl)
else()
  find_package(CURL REQUIRED)
endif()
if(NOT SQLite3_FOUND)
  # Windows has no system SQLite: build the amalgamation (with FTS5)
  include(FetchContent)
  FetchContent_Declare(sqlite URL https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip)
  FetchContent_MakeAvailable(sqlite)
  add_library(sqlite3_static STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
  target_include_directories(sqlite3_static PUBLIC ${sqlite_SOURCE_DIR})
  target_compile_definitions(sqlite3_static PRIVATE SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=1)
  add_library(SQLite::SQLite3 ALIAS sqlite3_static)
endif()

set(ORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime)
find_library(ONNXRUNTIME_LIB onnxruntime PATHS ${ORT_DIR}/lib NO_DEFAULT_PATH)
if(NOT ONNXRUNTIME_LIB)
  message(FATAL_ERROR "ONNX Runtime not found – run ./scripts/setup_onnxruntime.sh first")
endif()

add_library(synapse_core STATIC
  src/db.cpp
  src/note_store.cpp
  src/history.cpp
  src/offline.cpp
  src/mock_exam.cpp
  src/note_templates.cpp
  src/mock_exam_store.cpp
  src/wikilinks.cpp
  src/content.cpp
  src/fsrs.cpp
  src/tokenizer.cpp
  src/embedder.cpp
  src/note_model.cpp
  src/semantic_index.cpp
  src/similar_notes.cpp
  src/models.cpp
  src/markdown.cpp
  src/vault.cpp
  src/service.cpp
  src/service_history.cpp
  src/sync_noise.cpp
  src/sync_merge.cpp
  src/sync_canvas.cpp
  src/sync_store.cpp
  src/sync_net.cpp
  src/sync_apply.cpp
  src/sync.cpp
  src/mcp.cpp
  src/explain.cpp
  src/passages.cpp
  src/passage_index.cpp
  src/ask.cpp
  src/fields.cpp
  src/brain.cpp
  src/wiki.cpp
  src/settings.cpp
  src/sha256.cpp
  src/backups.cpp
  src/update_signature.cpp
  src/access.cpp
  src/headers.cpp
  src/gzip.cpp
  src/unzip.cpp
  src/ocr.cpp
  src/scans.cpp
  src/pdf_notes.cpp
  src/canvas_files.cpp
  src/shares.cpp
  src/public_page.cpp
  src/save_file.cpp
  src/secrets.cpp
  src/ai.cpp
  src/server.cpp
  third_party/md4c/md4c.c
  third_party/miniz/miniz.c
  third_party/monocypher/monocypher.c
  third_party/monocypher/monocypher-ed25519.c
)
target_include_directories(synapse_core PUBLIC src)
# only for compressing answers, see gzip.cpp (reading them again is for the tests)
target_compile_definitions(synapse_core PRIVATE MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_compile_definitions(synapse_core PUBLIC SYNAPSE_VERSION=\"${SYNAPSE_VERSION_STRING}\")
target_include_directories(synapse_core SYSTEM PUBLIC third_party ${ORT_DIR}/include)
target_link_libraries(synapse_core PUBLIC SQLite::SQLite3 Threads::Threads CURL::libcurl ${ONNXRUNTIME_LIB})
if(NOT MSVC)
  target_compile_options(synapse_core PRIVATE -Wall -Wextra)
endif()
if(WIN32)
  target_link_libraries(synapse_core PUBLIC ws2_32 crypt32)
endif()
set_target_properties(synapse_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(synapse src/main.cpp)
target_link_libraries(synapse PRIVATE synapse_core)
set_target_properties(synapse PROPERTIES BUILD_RPATH ${ORT_DIR}/lib INSTALL_RPATH ${ORT_DIR}/lib)

if(SYNAPSE_DESKTOP)
  include(FetchContent)
  FetchContent_Declare(webview GIT_REPOSITORY https://github.com/webview/webview GIT_TAG 3ab4b5d722438fc8a13e6ca830c5e2372d19a01d) # 0.12.0
  set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(webview)
  add_executable(synapse_desktop WIN32 MACOSX_BUNDLE desktop/main.cpp desktop/updater.cpp)
  target_link_libraries(synapse_desktop PRIVATE synapse_core webview::core)
  if(WIN32)
    # FILEVERSION needs four numbers: 0.3.0 → 0,3,0,0
    string(REPLACE "." ";" _rc_parts "${SYNAPSE_VERSION_NUMBER}.0.0.0")
    list(SUBLIST _rc_parts 0 4 _rc_parts)
    string(REPLACE ";" "," SYNAPSE_RC_VERSION "${_rc_parts}")
    set(SYNAPSE_ICO "${CMAKE_CURRENT_SOURCE_DIR}/desktop/windows/synapse.ico")
    # rc.exe accepts forward slashes, so the absolute path needs no escaping
    configure_file(desktop/windows/synapse.rc.in ${CMAKE_CURRENT_BINARY_DIR}/synapse.rc @ONLY)
    target_sources(synapse_desktop PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/synapse.rc desktop/windows/synapse.manifest)
    target_link_libraries(synapse_desktop PRIVATE urlmon)
    set_target_properties(synapse_desktop PROPERTIES OUTPUT_NAME Synapse)
  endif()
  if(APPLE)
    set_target_properties(synapse_desktop PROPERTIES
      OUTPUT_NAME Synapse
      MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/desktop/macos/Info.plist.in
      MACOSX_BUNDLE_SHORT_VERSION_STRING ${SYNAPSE_VERSION_NUMBER}
      MACOSX_BUNDLE_BUNDLE_VERSION ${SYNAPSE_VERSION_NUMBER}
      BUILD_RPATH "@executable_path/../Frameworks" INSTALL_RPATH "@executable_path/../Frameworks")
  elseif(UNIX)
    set_target_properties(synapse_desktop PROPERTIES OUTPUT_NAME synapse-desktop BUILD_RPATH ${ORT_DIR}/lib INSTALL_RPATH "$ORIGIN/../lib")
  endif()
endif()

add_executable(tokenize tools/tokenize.cpp)
target_link_libraries(tokenize PRIVATE synapse_core)
set_target_properties(tokenize PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)

add_executable(synapse_ocr EXCLUDE_FROM_ALL tools/ocr.cpp)
target_link_libraries(synapse_ocr PRIVATE synapse_core)
set_target_properties(synapse_ocr PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)

# Fuzzing (clang only), see tests/fuzz.cpp. SYNAPSE_SANITIZE also checks the normal tests.
option(SYNAPSE_SANITIZE "AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(SYNAPSE_FUZZ "Build synapse_fuzz (needs clang)" OFF)
if(SYNAPSE_FUZZ)
  set(SYNAPSE_SANITIZE ON)
  target_compile_options(synapse_core PRIVATE -fsanitize=fuzzer-no-link)
  add_executable(synapse_fuzz tests/fuzz.cpp)
  target_link_libraries(synapse_fuzz PRIVATE synapse_core -fsanitize=fuzzer)
  target_compile_options(synapse_fuzz PRIVATE -fsanitize=fuzzer-no-link)
  set_target_properties(synapse_fuzz PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
endif()
if(SYNAPSE_SANITIZE)
  target_compile_options(synapse_core PUBLIC -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g1)
  target_link_options(synapse_core PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_executable(synapse_tests tests/tests.cpp tests/test_sync.cpp tests/test_security.cpp)
target_link_libraries(synapse_tests PRIVATE synapse_core)
set_target_properties(synapse_tests PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
add_test(NAME synapse_tests COMMAND synapse_tests)
