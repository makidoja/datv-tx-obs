cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)

# first builds: warnings stay warnings (MSVC is fussier than GCC)
set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  if(NOT OS_WINDOWS)
    # the BATC spectrum feed's TLS (Windows uses WinHTTP)
    find_package(Qt6 REQUIRED COMPONENTS Network)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Network)
  endif()
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/config.cpp
    src/net.cpp
    src/tsmux.cpp
    src/mqtt.cpp
    src/radio.cpp
    src/engine.cpp
    src/dock.cpp
    src/dock.hpp
    src/eit.cpp
    src/guidevars.cpp
    src/qo100.cpp
    src/batc-feed.cpp
    src/process.cpp
    src/remote.cpp
    src/spectrum.cpp
    src/spectrum.hpp
)

if(OS_WINDOWS)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE ws2_32 winhttp setupapi)
elseif(OS_LINUX)
  # a missing source file has to fail the build here, not when OBS loads the plugin
  target_link_options(${CMAKE_PROJECT_NAME} PRIVATE -Wl,--no-undefined)
endif()

# x265: OBS has no software H.265 encoder, so the plugin brings its own
option(ENABLE_X265 "Build the x265 H.265 encoder" ON)
if(ENABLE_X265)
  find_path(X265_INCLUDE_DIR x265.h HINTS "$ENV{X265_ROOT}/include")
  find_library(X265_LIBRARY NAMES x265-static x265 libx265 HINTS "$ENV{X265_ROOT}/lib")
  if(NOT X265_INCLUDE_DIR OR NOT X265_LIBRARY)
    message(FATAL_ERROR "x265 not found (set X265_ROOT, or -DENABLE_X265=OFF)")
  endif()
  message(STATUS "x265: ${X265_LIBRARY}")
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/x265-encoder.cpp)
  target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE "${X265_INCLUDE_DIR}")
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE "${X265_LIBRARY}")
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE HAVE_X265=1)
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
