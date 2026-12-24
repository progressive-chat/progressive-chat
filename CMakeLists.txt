# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 4.0.0 FATAL_ERROR)

# Progressive Chat: pure C++26 cross-platform multi-protocol chat & agentic
# workspace on the mux stack (skiff, skiff-widgets, skiff-framework, splice,
# cmake-everywhere, SDL3, Skia).
include(${CMAKE_CURRENT_LIST_DIR}/cmake/import-std.cmake)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT COMMAND cme_declare_port AND NOT CMAKE_PROJECT_TOP_LEVEL_INCLUDES)
  set(CMAKE_PROJECT_TOP_LEVEL_INCLUDES ${CMAKE_CURRENT_LIST_DIR}/cmake/get_cme.cmake)
endif()

project(progressive-chat VERSION 0.1.0 LANGUAGES C CXX)

if(NOT PCHAT_REVISION)
  find_program(GIT_EXECUTABLE NAMES git)
  if(GIT_EXECUTABLE)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE pchat_revision OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    set(PCHAT_REVISION "${pchat_revision}" CACHE STRING
      "Short git commit revision embedded in version metadata" FORCE)
  endif()
endif()
if(PCHAT_REVISION)
  set(PCHAT_VERSION_SAID "${PROJECT_VERSION}-${PCHAT_REVISION}")
else()
  set(PCHAT_VERSION_SAID "${PROJECT_VERSION}")
endif()

include(CheckCXXSymbolExists)
check_cxx_symbol_exists(__GLIBCXX__ "version" pchat_libstdcxx)
if(pchat_libstdcxx AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 23.1.4)
  message(FATAL_ERROR
    "progressive-chat with libstdc++ requires clang 23.1.4 or later; found "
    "${CMAKE_CXX_COMPILER_VERSION}")
endif()

if(NOT COMMAND cme_provider)
  message(FATAL_ERROR
    "cmake-everywhere is not loaded; configure this directory as the top-level CMake project.")
endif()

macro(pchat_find_package pchat_requested_package)
  set_property(GLOBAL APPEND PROPERTY PCHAT_ABOUT_PRIMARY_PACKAGES "${pchat_requested_package}")
  cme_find_package(${pchat_requested_package} ${ARGN})
endmacro()

set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)

set(PCHAT_BROWSER OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
  set(PCHAT_BROWSER ON)
endif()

if(ANDROID)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  include(cmake/android.cmake)
elseif(WIN32)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
  endif()
endif()

include(CMakeDependentOption)
cmake_dependent_option(PCHAT_TESTS "Build headless C++26 module tests" ${PROJECT_IS_TOP_LEVEL} "NOT ANDROID AND NOT IOS" OFF)
option(PCHAT_UI "Build the Voyage skiff/Skia UI and progressive-chat executable" ON)
option(PCHAT_GL "Enable OpenGL/GLES GPU acceleration in Skia alongside software fallback" ON)

set(pchat_openssl_default OFF)
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT PCHAT_BROWSER)
  set(pchat_openssl_default ON)
endif()
option(PCHAT_OPENSSL "Enable OpenSSL 3 TLS 1.2/1.3 transport in pchat_net" ${pchat_openssl_default})
set(PCHAT_IOS_OPENSSL_ROOT "" CACHE PATH
  "Optional prebuilt static OpenSSL 3 root directory for iOS arm64 builds")
set(PCHAT_PREBUILT_OPENSSL_ROOT "" CACHE PATH
  "Optional prebuilt static OpenSSL 3 root directory for cross-compiled mobile builds (iOS/Android)")

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-modules-reduced-bmi>)
endif()

set(PCHAT_CONSTEXPR_STEPS 300000000 CACHE STRING
  "Clang -fconstexpr-steps unified across all C++26 module targets")
set(pchat_std_flags
  $<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang>:-fconstexpr-steps=${PCHAT_CONSTEXPR_STEPS}>
  $<$<AND:$<COMPILE_LANG_AND_ID:CXX,Clang>,$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,23>>:-fno-experimental-new-constant-interpreter>)

# ---------------------------------------------------------------------------
# Layer 0..4 — Headless pure C++26 libraries (zero GPU, zero SDL, 0% Rust)
# ---------------------------------------------------------------------------

add_library(pchat_core STATIC)
target_sources(pchat_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/core/version.cc
        src/core/types.cc
        src/core/json.cc
        src/core/xml.cc
        src/core/model.cc
        src/core/markdown.cc
        src/core/rich_text.cc
        src/core/media.cc
        src/core/i18n.cc
        src/core/notifications.cc
        src/core/autocomplete.cc)
target_sources(pchat_core PRIVATE src/core/version_impl.cc)
set_source_files_properties(src/core/version_impl.cc PROPERTIES
  COMPILE_DEFINITIONS "PCHAT_VERSION_STRING=\"${PCHAT_VERSION_SAID}\"")
target_compile_features(pchat_core PUBLIC cxx_std_26)
target_compile_options(pchat_core PUBLIC ${pchat_std_flags})

add_library(pchat_crypto STATIC)
target_sources(pchat_crypto PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/crypto/primitives.cc
        src/crypto/curve25519.cc
        src/crypto/olm.cc
        src/crypto/verification.cc)
target_sources(pchat_crypto PRIVATE src/crypto/rng.cc)
target_compile_features(pchat_crypto PUBLIC cxx_std_26)
target_compile_options(pchat_crypto PUBLIC ${pchat_std_flags})
if(WIN32)
  target_link_libraries(pchat_crypto PRIVATE bcrypt)
endif()

add_library(pchat_theme STATIC)
target_sources(pchat_theme PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/theme/palette.cc)
target_compile_features(pchat_theme PUBLIC cxx_std_26)
target_compile_options(pchat_theme PUBLIC ${pchat_std_flags})

if(PCHAT_BROWSER)
  set(pchat_transport_src src/net/transport_web.cc)
elseif(WIN32)
  set(pchat_transport_src src/net/transport_windows.cc)
else()
  set(pchat_transport_src src/net/transport_posix.cc)
endif()

add_library(pchat_net STATIC)
target_sources(pchat_net PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/net/url.cc
        src/net/proxy.cc
        src/net/http.cc
        src/net/ws.cc
        ${pchat_transport_src})
target_compile_features(pchat_net PUBLIC cxx_std_26)
target_compile_options(pchat_net PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_net PUBLIC pchat_core pchat_crypto)
if(WIN32)
  target_link_libraries(pchat_net PRIVATE winhttp ws2_32)
endif()
if(PCHAT_OPENSSL AND NOT PCHAT_BROWSER AND NOT WIN32)
  set(pchat_prebuilt_ssl "${PCHAT_PREBUILT_OPENSSL_ROOT}")
  if(NOT pchat_prebuilt_ssl AND IOS AND PCHAT_IOS_OPENSSL_ROOT)
    set(pchat_prebuilt_ssl "${PCHAT_IOS_OPENSSL_ROOT}")
  endif()
  if(pchat_prebuilt_ssl)
    add_library(pchat_prebuilt_crypto STATIC IMPORTED)
    set_target_properties(pchat_prebuilt_crypto PROPERTIES
      IMPORTED_LOCATION "${pchat_prebuilt_ssl}/lib/libcrypto.a"
      INTERFACE_INCLUDE_DIRECTORIES "${pchat_prebuilt_ssl}/include")
    add_library(pchat_prebuilt_ssl STATIC IMPORTED)
    set_target_properties(pchat_prebuilt_ssl PROPERTIES
      IMPORTED_LOCATION "${pchat_prebuilt_ssl}/lib/libssl.a"
      INTERFACE_INCLUDE_DIRECTORIES "${pchat_prebuilt_ssl}/include"
      INTERFACE_LINK_LIBRARIES pchat_prebuilt_crypto)
    target_compile_definitions(pchat_net PRIVATE PCHAT_HAS_OPENSSL=1)
    target_link_libraries(pchat_net PRIVATE pchat_prebuilt_ssl pchat_prebuilt_crypto)
  else()
    pchat_find_package(OpenSSL REQUIRED)
    target_compile_definitions(pchat_net PRIVATE PCHAT_HAS_OPENSSL=1)
    target_link_libraries(pchat_net PRIVATE OpenSSL::SSL OpenSSL::Crypto)
  endif()
endif()

add_library(pchat_store STATIC)
target_sources(pchat_store PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/store/vault.cc)
target_compile_features(pchat_store PUBLIC cxx_std_26)
target_compile_options(pchat_store PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_store PUBLIC pchat_core pchat_crypto pchat_theme)

add_library(pchat_proto STATIC)
target_sources(pchat_proto PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/proto/matrix/matrix.cc
        src/proto/matrix/client.cc
        src/proto/matrix/oidc.cc
        src/proto/matrix/rtc.cc
        src/proto/matrix/media.cc
        src/proto/irc/irc.cc
        src/proto/irc/client.cc
        src/proto/xmpp/xmpp.cc
        src/proto/xmpp/client.cc)
target_compile_features(pchat_proto PUBLIC cxx_std_26)
target_compile_options(pchat_proto PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_proto PUBLIC pchat_core pchat_crypto pchat_net)
if(WIN32)
  target_link_libraries(pchat_proto PRIVATE ws2_32)
endif()

add_library(pchat_agent STATIC)
target_sources(pchat_agent PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/agent/harness.cc
        src/agent/wire.cc
        src/agent/client.cc
        src/agent/cordis.cc
        src/agent/protocols.cc
        src/agent/executor.cc
        src/agent/remote.cc
        src/agent/swarm.cc
        src/agent/stdio_bridge.cc
        src/agent/scheduler.cc
        src/agent/workspace.cc)
target_compile_features(pchat_agent PUBLIC cxx_std_26)
target_compile_options(pchat_agent PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_agent PUBLIC pchat_core pchat_crypto pchat_net)

add_library(pchat_wm STATIC)
target_sources(pchat_wm PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/wm/layout.cc
        src/wm/applet.cc
        src/wm/ecosystem.cc)
target_include_directories(pchat_wm PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(pchat_wm PUBLIC cxx_std_26)
target_compile_options(pchat_wm PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_wm PUBLIC pchat_core)

add_library(pchat_applets STATIC)
target_sources(pchat_applets PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/applets/radio.cc
        src/applets/radio_stream.cc
        src/applets/browser.cc)
target_compile_features(pchat_applets PUBLIC cxx_std_26)
target_compile_options(pchat_applets PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_applets PUBLIC pchat_core pchat_net)

add_library(pchat_runtime STATIC)
target_sources(pchat_runtime PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
  FILES src/runtime/worker.cc)
target_compile_features(pchat_runtime PUBLIC cxx_std_26)
target_compile_options(pchat_runtime PUBLIC ${pchat_std_flags})
target_link_libraries(pchat_runtime PUBLIC
  pchat_core pchat_crypto pchat_net pchat_store pchat_proto pchat_agent pchat_wm pchat_applets pchat_theme)

if(IOS)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/ios/Info.plist.in"
    "${CMAKE_CURRENT_BINARY_DIR}/ios/Info.plist" @ONLY)
  add_library(pchat_ios_core STATIC ios/ios_core_probe.cc)
  target_compile_features(pchat_ios_core PUBLIC cxx_std_26)
  target_compile_options(pchat_ios_core PUBLIC ${pchat_std_flags})
  target_include_directories(pchat_ios_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/ios")
  target_link_libraries(pchat_ios_core PUBLIC
    pchat_runtime pchat_applets pchat_core pchat_crypto pchat_net pchat_store pchat_proto pchat_agent pchat_wm pchat_theme)
elseif(APPLE)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
    "${CMAKE_CURRENT_BINARY_DIR}/macos/Info.plist" @ONLY)
  add_library(pchat_macos_core STATIC ios/ios_core_probe.cc)
  target_compile_features(pchat_macos_core PUBLIC cxx_std_26)
  target_compile_options(pchat_macos_core PUBLIC ${pchat_std_flags})
  target_include_directories(pchat_macos_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/ios")
  target_link_libraries(pchat_macos_core PUBLIC
    pchat_runtime pchat_applets pchat_core pchat_crypto pchat_net pchat_store pchat_proto pchat_agent pchat_wm pchat_theme)
elseif(WIN32 AND NOT PCHAT_UI)
  add_library(pchat_win32_core STATIC ios/ios_core_probe.cc)
  target_compile_features(pchat_win32_core PUBLIC cxx_std_26)
  target_compile_options(pchat_win32_core PUBLIC ${pchat_std_flags})
  target_include_directories(pchat_win32_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/ios")
  target_link_libraries(pchat_win32_core PUBLIC
    pchat_runtime pchat_applets pchat_core pchat_crypto pchat_net pchat_store pchat_proto pchat_agent pchat_wm pchat_theme)

  add_executable(progressive-chat-win32 WIN32 win32/win32_app.cc)
  set_target_properties(progressive-chat-win32 PROPERTIES OUTPUT_NAME "progressive-chat")
  target_compile_features(progressive-chat-win32 PRIVATE cxx_std_26)
  target_compile_options(progressive-chat-win32 PRIVATE ${pchat_std_flags})
  target_include_directories(progressive-chat-win32 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ios")
  target_link_libraries(progressive-chat-win32 PRIVATE pchat_win32_core user32 gdi32)
  if(MINGW)
    target_link_options(progressive-chat-win32 PRIVATE -municode)
  endif()
endif()

# ---------------------------------------------------------------------------
# Layer 5..6 — Voyage UI & Cross-Platform Hosts (skiff + SDL3 + Skia)
# ---------------------------------------------------------------------------

if(PCHAT_UI)
  # Declare splice before skiff so every dependent resolves to one exact pin.
  cme_declare_port(NAME splice PROVIDES splice
    GITHUB_REPOSITORY j4niwzis/splice
    GIT_TAG 3197b7cc3a4656916d09b4a49454a43b9bff5556
    VERSION 0.4.3
    LICENSE GPL-3.0-only
    TARGETS splice)
  cme_options(splice "SPLICE_TESTS OFF")
  pchat_find_package(splice 0.4.3 REQUIRED)

  cme_declare_port(NAME skiff PROVIDES skiff
    GITHUB_REPOSITORY j4niwzis/skiff
    GIT_TAG 4ed6367b24f8d7d67b6b9b3afc62d15732cff5a0
    VERSION 0.1.0
    LICENSE AGPL-3.0-only)
  cme_declare_port(NAME skiff-widgets PROVIDES skiff-widgets skiff_widgets
    GITHUB_REPOSITORY j4niwzis/skiff-widgets
    GIT_TAG d1bcbf6288b34fa58e1e8f4cfb12ea582080130a
    VERSION 0.1.0
    LICENSE AGPL-3.0-only)
  cme_declare_port(NAME skiff-framework PROVIDES skiff-framework skiff_framework
    GITHUB_REPOSITORY j4niwzis/skiff-framework
    GIT_TAG 3b32853da648774e44087d4343ca42c75283b8cd
    VERSION 0.1.0
    LICENSE AGPL-3.0-only)

  set(pchat_skiff_components fontmgr-directory text-shaping png jpeg gif)
  if(PCHAT_GL)
    list(APPEND pchat_skiff_components gl)
  endif()
  set(pchat_skiff_options)
  if(PCHAT_BROWSER)
    list(APPEND pchat_skiff_options "SKIFF_WEB ON" "SKIFF_EMSCRIPTEN_THREADS ON")
  endif()
  list(APPEND pchat_skiff_options "SKIFF_WEB_DOM memory")
  cme_options(skiff ${pchat_skiff_options})
  cme_options(skiff-framework
    "SKIFF_FRAMEWORK_APP OFF"
    "SKIFF_FRAMEWORK_SITE OFF"
    "SKIFF_FRAMEWORK_WINDOW ON"
    "SKIFF_FRAMEWORK_PAGE OFF")

  pchat_find_package(skiff 0.1.0 COMPONENTS ${pchat_skiff_components} REQUIRED)
  pchat_find_package(SDL3 REQUIRED)
  pchat_find_package(skiff-widgets 0.1.0 REQUIRED)
  pchat_find_package(skiff-framework 0.1.0 REQUIRED)

  add_library(pchat_requests STATIC)
  target_sources(pchat_requests PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
    FILES src/app/requests.cc)
  target_compile_features(pchat_requests PUBLIC cxx_std_26)
  target_compile_options(pchat_requests PUBLIC ${pchat_std_flags})
  target_link_libraries(pchat_requests PUBLIC pchat_core pchat_wm splice)

  add_library(pchat_ui STATIC)
  target_sources(pchat_ui PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
    FILES src/platform/kept.cc
          src/platform/drawn.cc
          src/platform/audio.cc
          src/ui/icons.cc
          src/ui/window.cc
          src/ui/ui.cc)
  target_compile_features(pchat_ui PUBLIC cxx_std_26)
  target_compile_options(pchat_ui PUBLIC ${pchat_std_flags})
  target_link_libraries(pchat_ui PUBLIC
    pchat_core pchat_theme pchat_wm pchat_applets pchat_requests
    SDL3::SDL3 skiff::skiff skiff::widgets skiff::window)

  add_library(pchat_app OBJECT)
  target_sources(pchat_app PUBLIC FILE_SET CXX_MODULES BASE_DIRS src
    FILES src/app/faces.cc
          src/app/sample.cc
          src/app/program.cc)
  target_compile_features(pchat_app PUBLIC cxx_std_26)
  target_compile_options(pchat_app PUBLIC ${pchat_std_flags})
  target_link_libraries(pchat_app PUBLIC
    pchat_ui pchat_runtime pchat_applets pchat_core pchat_crypto pchat_net pchat_store pchat_proto pchat_agent pchat_wm pchat_theme pchat_requests splice)

  if(PCHAT_BROWSER)
    add_executable(progressive-chat src/main.cc src/main_web.cc src/browser_host.cc)
    target_link_libraries(progressive-chat PRIVATE skiff::browser)
    include(cmake/browser.cmake)
  elseif(ANDROID)
    add_library(progressive-chat SHARED src/main.cc src/main_android.cc src/window_host.cc)
    target_link_options(progressive-chat PRIVATE ${PCHAT_ANDROID_LINK_OPTIONS})
    target_link_libraries(progressive-chat PRIVATE log)
    include(cmake/android-apk.cmake)
    pchat_add_android_apk(progressive-chat)
  else()
    add_executable(progressive-chat src/main.cc src/main_desktop.cc src/window_host.cc)
  endif()
  target_link_libraries(progressive-chat PRIVATE pchat_app pchat_ui pchat_core)
endif()

if(PCHAT_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Normalize C++26 standard and module flags across every target in the tree so
# Clang 23 synthesizes exactly one `std` BMI.
function(pchat_targets_under dir out)
  get_property(found DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
  get_property(subdirectories DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
  foreach(subdirectory IN LISTS subdirectories)
    pchat_targets_under(${subdirectory} more)
    list(APPEND found ${more})
  endforeach()
  set(${out} ${found} PARENT_SCOPE)
endfunction()

pchat_targets_under(${CMAKE_CURRENT_SOURCE_DIR} pchat_all_targets)
foreach(target IN LISTS pchat_all_targets)
  get_target_property(module_sets ${target} CXX_MODULE_SETS)
  get_target_property(imported ${target} IMPORTED)
  get_target_property(kind ${target} TYPE)
  if(NOT imported AND kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
    set_target_properties(${target} PROPERTIES
      INTERPROCEDURAL_OPTIMIZATION OFF
      INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
  endif()
  if(NOT imported AND (module_sets OR
      (target MATCHES "^(pchat|progressive-chat)" AND
       kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")))
    set_target_properties(${target} PROPERTIES
      CXX_STANDARD 26
      CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF)
  endif()
  if(module_sets AND NOT imported AND NOT target MATCHES "^pchat")
    target_compile_options(${target} PUBLIC ${pchat_std_flags})
  endif()
endforeach()
