cmake_minimum_required(VERSION 3.16)
project(wetypex-slim VERSION 3.0.4.702 LANGUAGES C CXX)
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 NEW)
endif()
if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)
endif()
include(GNUInstallDirs)
include(FetchContent)

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" WETYPE_ARCHITECTURE)
if(NOT WETYPE_ARCHITECTURE MATCHES "^(x86_64|amd64)$")
  message(FATAL_ERROR "This trimmed build supports Linux x86-64 only")
endif()

set(WETYPE_SANDBOX bwrap)
set(WETYPE_SUPPORT_DIR "${CMAKE_INSTALL_FULL_LIBDIR}/wetypex-slim")
set(WETYPE_DATA_DIR "${CMAKE_INSTALL_FULL_DATADIR}/wetypex-slim")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ENABLE_FCITX5 "Build Fcitx5 input method plugin" ON)
option(ENABLE_IBUS "Build IBus input method engine" ON)

if(ENABLE_FCITX5)
  find_package(Fcitx5Core 5.1 REQUIRED)
  find_package(Fcitx5Config REQUIRED)
  find_package(Fcitx5Utils REQUIRED)
endif()
find_package(PkgConfig REQUIRED)
if(ENABLE_IBUS)
  pkg_check_modules(WETYPE_IBUS REQUIRED IMPORTED_TARGET ibus-1.0 glib-2.0 gio-2.0)
endif()
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)
pkg_check_modules(WETYPE_WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
find_package(Threads REQUIRED)
find_package(Qt6 6.2 REQUIRED COMPONENTS Gui)

find_program(WETYPE_CLANGXX clang++)
if(NOT WETYPE_CLANGXX)
  message(FATAL_ERROR "clang++ is required for the original libc++ ABI")
endif()

set(ENABLE_TESTING OFF CACHE BOOL "libkqueue tests" FORCE)
FetchContent_Declare(kqueue
  GIT_REPOSITORY https://github.com/mheily/libkqueue.git
  GIT_TAG 46a3e130f88b0b0742575dcb01d77e336538024b
)
FetchContent_GetProperties(kqueue)
if(NOT kqueue_POPULATED)
  FetchContent_Populate(kqueue)
  add_subdirectory(${kqueue_SOURCE_DIR} ${kqueue_BINARY_DIR} EXCLUDE_FROM_ALL)
endif()

pkg_check_modules(CURL REQUIRED libcurl>=8.9)
pkg_get_variable(WETYPE_CURL_PROTOCOLS libcurl supported_protocols)
string(TOUPPER "${WETYPE_CURL_PROTOCOLS}" WETYPE_CURL_PROTOCOLS)
string(REPLACE " " ";" WETYPE_CURL_PROTOCOLS "${WETYPE_CURL_PROTOCOLS}")
if(WETYPE_CURL_PROTOCOLS AND
   (NOT "WS" IN_LIST WETYPE_CURL_PROTOCOLS OR NOT "WSS" IN_LIST WETYPE_CURL_PROTOCOLS))
  message(FATAL_ERROR "System libcurl must support WS and WSS")
endif()

# Cross-device clipboard helper (Qt6::Gui + wayland-client only)
add_executable(wetypex-clipboard-set src/clipboard/main.cpp)
target_link_libraries(wetypex-clipboard-set PRIVATE Qt6::Gui PkgConfig::WETYPE_WAYLAND)

# Original engine compatibility host (requires libkqueue for _kqueue/_kevent imports)
add_executable(wetypex-engine-host
  src/backend/macos_host.cpp
  src/backend/host_state.cpp
  src/backend/darwin_runtime.cpp
  src/backend/darwin_system.cpp
  src/backend/darwin_sync.cpp
  src/backend/darwin_fs.cpp
  src/backend/darwin_net.cpp
  src/backend/darwin_resolve.cpp
  src/backend/macho_loader.cpp
  src/backend/business_protocol.cpp
  src/backend/business_services.cpp
  src/backend/service_session.cpp
  src/backend/service_loop.cpp)
add_dependencies(wetypex-engine-host kqueue)
target_link_libraries(wetypex-engine-host PRIVATE PkgConfig::JSONC Threads::Threads ${CMAKE_DL_LIBS})
target_compile_options(wetypex-engine-host PRIVATE -Wall -Wextra)

# libc++ ABI bridges
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wetypex-locale.so
  COMMAND ${WETYPE_CLANGXX} -std=c++17 -stdlib=libc++ -shared -fPIC -O2
  ${CMAKE_CURRENT_SOURCE_DIR}/src/backend/darwin_locale.cpp -ldl -pthread
  -Wl,-z,relro,-z,now -o ${CMAKE_CURRENT_BINARY_DIR}/wetypex-locale.so
  DEPENDS src/backend/darwin_locale.cpp VERBATIM COMMAND_EXPAND_LISTS)
add_custom_target(wetypex-locale ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wetypex-locale.so)

add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wcwss_bridge.so
  COMMAND ${WETYPE_CLANGXX} -std=c++17 -stdlib=libc++ -shared -fPIC -O2
  ${CURL_CFLAGS} ${CMAKE_CURRENT_SOURCE_DIR}/src/backend/wcwss_bridge.cpp
  ${CURL_LDFLAGS} -lcurl -pthread -Wl,-z,relro,-z,now,-z,defs
  -o ${CMAKE_CURRENT_BINARY_DIR}/wcwss_bridge.so
  DEPENDS src/backend/wcwss_bridge.cpp VERBATIM COMMAND_EXPAND_LISTS)
add_custom_target(wetypex-wcwss-bridge ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wcwss_bridge.so)

# Framework-agnostic frontend core (shared by Fcitx5 and future IBus frontends)
add_library(wetypex-frontend STATIC
  src/frontend/punctuation.cpp
  src/frontend/settings.cpp
  src/frontend/key_binding.cpp
  src/frontend/backend_client.cpp
  src/frontend/session_state.cpp)
set_target_properties(wetypex-frontend PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_STANDARD 17)
target_link_libraries(wetypex-frontend PUBLIC PkgConfig::JSONC)
target_compile_definitions(wetypex-frontend PRIVATE
  WETYPE_LAUNCHER="${WETYPE_SUPPORT_DIR}/wetypex-backend"
  WETYPE_SYNCD="${WETYPE_SUPPORT_DIR}/wetypex-syncd")
target_compile_options(wetypex-frontend PRIVATE -Wall -Wextra)

# Fcitx5 input method plugin (C++20 for Fcitx5 >= 5.1)
if(ENABLE_FCITX5)
  add_library(wetypex MODULE
    src/fcitx5/settings_bridge.cpp
    src/fcitx5/wetype_backend.cpp
    src/fcitx5/wetype_ui.cpp
    src/fcitx5/wetype_engine.cpp
    src/fcitx5/wetype_keys.cpp)
  set_target_properties(wetypex PROPERTIES PREFIX "" CXX_STANDARD 20)
  target_link_libraries(wetypex PRIVATE wetypex-frontend Fcitx5::Core Fcitx5::Config Fcitx5::Utils
    PkgConfig::JSONC)
  target_compile_options(wetypex PRIVATE -Wall -Wextra)
  configure_file(data/wetypex-addon.conf.in wetypex-addon.conf @ONLY)
endif()

# IBus input method engine
if(ENABLE_IBUS)
  add_executable(ibus-engine-wetypex
    src/ibus/main.cpp
    src/ibus/engine_manager.cpp
    src/ibus/ibus_engine.cpp
    src/ibus/ibus_ui.cpp
    src/ibus/ibus_keys.cpp)
  target_link_libraries(ibus-engine-wetypex PRIVATE wetypex-frontend PkgConfig::WETYPE_IBUS PkgConfig::JSONC)
  target_compile_definitions(ibus-engine-wetypex PRIVATE WETYPE_VERSION="${PROJECT_VERSION}")
  target_compile_options(ibus-engine-wetypex PRIVATE -Wall -Wextra)
  configure_file(data/wetypex-ibus.xml.in wetypex-ibus.xml @ONLY)
endif()

# Configured Python CLI and internal helper entry scripts
configure_file(scripts/wetypex.py.in wetypex @ONLY)
execute_process(COMMAND chmod 755 "${CMAKE_CURRENT_BINARY_DIR}/wetypex"
  RESULT_VARIABLE chmod_result)
if(NOT chmod_result EQUAL 0)
  message(FATAL_ERROR "Unable to make wetypex executable")
endif()
foreach(script backend syncd)
  configure_file(scripts/wetypex-${script}.py.in wetypex-${script} @ONLY)
  execute_process(COMMAND chmod 755 "${CMAKE_CURRENT_BINARY_DIR}/wetypex-${script}"
    RESULT_VARIABLE chmod_result)
  if(NOT chmod_result EQUAL 0)
    message(FATAL_ERROR "Unable to make ${script} executable")
  endif()
endforeach()

if(ENABLE_FCITX5)
  install(TARGETS wetypex LIBRARY DESTINATION "${FCITX_INSTALL_ADDONDIR}")
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wetypex-addon.conf
    DESTINATION ${CMAKE_INSTALL_DATADIR}/fcitx5/addon RENAME wetypex.conf)
  install(FILES data/wetypex-inputmethod.conf
    DESTINATION ${CMAKE_INSTALL_DATADIR}/fcitx5/inputmethod RENAME wetypex.conf)
endif()
if(ENABLE_IBUS)
  install(TARGETS ibus-engine-wetypex RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wetypex-ibus.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/ibus/component RENAME wetypex.xml)
endif()
install(TARGETS wetypex-engine-host RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim)
install(TARGETS kqueue LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wetypex-locale.so
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim RENAME locale.so)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wcwss_bridge.so
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim)
install(TARGETS wetypex-clipboard-set RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim)
install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/wetypex
  DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS
  ${CMAKE_CURRENT_BINARY_DIR}/wetypex-backend
  ${CMAKE_CURRENT_BINARY_DIR}/wetypex-syncd
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/wetypex-slim)
install(DIRECTORY data/icons/hicolor/ DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor)
install(CODE "
  if(NOT DEFINED ENV{DESTDIR} OR \"\$ENV{DESTDIR}\" STREQUAL \"\")
    find_program(_WETYPE_GTK_ICON_CACHE NAMES gtk-update-icon-cache gtk4-update-icon-cache)
    if(_WETYPE_GTK_ICON_CACHE AND EXISTS \"${CMAKE_INSTALL_FULL_DATADIR}/icons/hicolor\")
      execute_process(
        COMMAND \"\${_WETYPE_GTK_ICON_CACHE}\" -q -t -f \"${CMAKE_INSTALL_FULL_DATADIR}/icons/hicolor\"
        RESULT_VARIABLE _icon_cache_res)
      if(NOT _icon_cache_res EQUAL 0)
        message(WARNING \"Failed to update icon cache for ${CMAKE_INSTALL_FULL_DATADIR}/icons/hicolor\")
      endif()
    endif()
  endif()
")
install(PROGRAMS tools/prepare_macos_runtime.py
  DESTINATION ${CMAKE_INSTALL_DATADIR}/wetypex-slim)
install(FILES data/runtime-profiles.json
  DESTINATION ${CMAKE_INSTALL_DATADIR}/wetypex-slim)
install(DIRECTORY scripts/wetypex_cli
  DESTINATION ${CMAKE_INSTALL_DATADIR}/wetypex-slim
  PATTERN "__pycache__" EXCLUDE
  PATTERN "*.pyc" EXCLUDE)
install(FILES ${kqueue_SOURCE_DIR}/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/wetypex-slim RENAME libkqueue-LICENSE)
install(FILES LICENSE NOTICE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/wetypex-slim)
