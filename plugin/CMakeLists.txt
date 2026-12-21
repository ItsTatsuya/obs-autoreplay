cmake_minimum_required(VERSION 3.20)
project(obs-autoreplay VERSION 1.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

set(DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.deps" CACHE PATH "Dependency directory")
list(APPEND CMAKE_PREFIX_PATH "${DEPS_DIR}/qt")
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

add_library(obs-autoreplay MODULE
  src/plugin.cpp src/config.cpp src/controller.cpp src/settings_page.cpp src/overlay.cpp src/sound.cpp src/dock.cpp src/naming.cpp src/token_edit.cpp src/hotkey_hook.cpp src/voice.cpp src/session_end.cpp
  src/common.hpp src/config.hpp src/controller.hpp src/settings_page.hpp src/overlay.hpp src/sound.hpp src/dock.hpp src/naming.hpp src/token_edit.hpp src/hotkey_hook.hpp src/voice.hpp src/session_end.hpp src/quality_map.hpp)

target_include_directories(obs-autoreplay PRIVATE
  "${DEPS_DIR}/obs/libobs" "${DEPS_DIR}/obs/frontend-api")
target_link_libraries(obs-autoreplay PRIVATE
  "${DEPS_DIR}/lib/obs.lib" "${DEPS_DIR}/lib/obs-frontend-api.lib"
  Qt6::Core Qt6::Gui Qt6::Widgets)
set_target_properties(obs-autoreplay PROPERTIES
  PREFIX ""
  MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release
  MAP_IMPORTED_CONFIG_MINSIZEREL Release)
target_compile_definitions(obs-autoreplay PRIVATE
  AR_VERSION="${PROJECT_VERSION}" _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
if(MSVC)
  string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
target_compile_options(obs-autoreplay PRIVATE /utf-8 /W3 /permissive- /Oi /Ot)
target_link_options(obs-autoreplay PRIVATE /DEBUG)
target_link_libraries(obs-autoreplay PRIVATE user32 shell32 ole32 sapi)

add_custom_command(TARGET obs-autoreplay POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/data" "$<TARGET_FILE_DIR:obs-autoreplay>/data")
