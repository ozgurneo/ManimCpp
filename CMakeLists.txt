cmake_minimum_required(VERSION 3.16)

# --- Windows + MSVC: get Cairo/Pango/GLFW from vcpkg (see vcpkg.json) without any setup.
# Uses $VCPKG_ROOT if set, otherwise the vcpkg that ships with Visual Studio / Build Tools.
# Skipped for MinGW/MSYS2 builds, where the libraries come from pacman.
if(CMAKE_HOST_WIN32 AND NOT DEFINED CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_GENERATOR MATCHES "MinGW|MSYS|Unix")
  set(_vcpkg_candidates)
  if(DEFINED ENV{VCPKG_ROOT})
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" _vcpkg_root)
    list(APPEND _vcpkg_candidates "${_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
  endif()
  file(GLOB _vs_vcpkg
    "C:/Program Files/Microsoft Visual Studio/*/*/VC/vcpkg/scripts/buildsystems/vcpkg.cmake"
    "C:/Program Files (x86)/Microsoft Visual Studio/*/*/VC/vcpkg/scripts/buildsystems/vcpkg.cmake")
  list(SORT _vs_vcpkg ORDER DESCENDING)
  list(APPEND _vcpkg_candidates ${_vs_vcpkg} "C:/vcpkg/scripts/buildsystems/vcpkg.cmake")
  foreach(_c IN LISTS _vcpkg_candidates)
    if(EXISTS "${_c}")
      set(CMAKE_TOOLCHAIN_FILE "${_c}" CACHE FILEPATH "vcpkg toolchain")
      message(STATUS "Using vcpkg toolchain: ${_c}")
      break()
    endif()
  endforeach()
  # Release-only libraries: half the build time, and one set of DLLs for every configuration.
  if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    set(VCPKG_TARGET_TRIPLET "x64-windows-release" CACHE STRING "vcpkg triplet")
  endif()
  if(NOT DEFINED VCPKG_HOST_TRIPLET)
    set(VCPKG_HOST_TRIPLET "x64-windows-release" CACHE STRING "vcpkg host triplet")
  endif()
endif()

# vcpkg's build scripts break when its download folder (%LOCALAPPDATA%/vcpkg) contains non-ASCII
# characters, e.g. from the Windows user name. Keep its caches in the project then. This must run
# on every configure (vcpkg runs again each time), not only on the first one.
if(CMAKE_HOST_WIN32 AND CMAKE_TOOLCHAIN_FILE MATCHES "vcpkg" AND NOT DEFINED ENV{VCPKG_DOWNLOADS}
   AND "$ENV{LOCALAPPDATA}" MATCHES "[^ -~]")
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg/downloads" "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg/archives")
  set(ENV{VCPKG_DOWNLOADS} "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg/downloads")
  if(NOT DEFINED ENV{VCPKG_DEFAULT_BINARY_CACHE})
    set(ENV{VCPKG_DEFAULT_BINARY_CACHE} "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg/archives")
  endif()
endif()
project(ManimCpp VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(MANIMCPP_BUILD_GUI "Build the Dear ImGui editor" ON)

include(FetchContent)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo cairo)

# --- third-party sources (use ./third_party/<name> if present, otherwise download)
function(manimcpp_fetch name repo tag)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/${name})
    set(${name}_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/${name} PARENT_SCOPE)
  else()
    FetchContent_Declare(${name} GIT_REPOSITORY ${repo} GIT_TAG ${tag} GIT_SHALLOW TRUE)
    FetchContent_Populate(${name})
    set(${name}_SOURCE_DIR ${${name}_SOURCE_DIR} PARENT_SCOPE)
  endif()
endfunction()

manimcpp_fetch(json https://github.com/nlohmann/json.git v3.11.3)

# --- core engine + project model (no GUI dependencies)
add_library(manimcpp_core STATIC
  src/core/color.cpp
  src/core/color_palettes.cpp
  src/core/mobject.cpp
  src/core/geometry.cpp
  src/core/image_file.cpp
  src/core/rate_functions.cpp
  src/core/animation.cpp
  src/core/renderer.cpp
  src/core/svg.cpp
  src/core/tex.cpp
  src/core/expr.cpp
  src/core/graphing.cpp
    src/core/three_d.cpp
  src/model/manim_api.cpp
  src/model/registry.cpp
  src/model/project.cpp
  src/model/python_import.cpp
  src/model/manimized.cpp
  src/model/py_array.cpp
  src/model/py_lib.cpp
  src/model/py_random.cpp
  src/model/py_run.cpp
  src/model/py_syntax.cpp
  src/app/tasks.cpp)
target_include_directories(manimcpp_core PUBLIC src ${json_SOURCE_DIR}/single_include)
target_link_libraries(manimcpp_core PUBLIC PkgConfig::PANGOCAIRO)
if(WIN32)
  # tasks.cpp: Documents (SHGetKnownFolderPath) for the Microsoft Store package
  target_link_libraries(manimcpp_core PUBLIC shell32 ole32)
endif()

if(MANIMCPP_BUILD_GUI)
  manimcpp_fetch(imgui https://github.com/ocornut/imgui.git master)
  find_package(OpenGL REQUIRED)
  find_package(glfw3 3.3 QUIET)
  if(NOT glfw3_FOUND)
    manimcpp_fetch(glfw https://github.com/glfw/glfw.git 3.4)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(${glfw_SOURCE_DIR} ${CMAKE_BINARY_DIR}/glfw EXCLUDE_FROM_ALL)
  endif()
  add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
  target_link_libraries(imgui PUBLIC glfw OpenGL::GL)
  if(APPLE)
    # OpenGL is deprecated on macOS (it still works); without this every GL call is a warning.
    target_compile_definitions(imgui PUBLIC GL_SILENCE_DEPRECATION)
  endif()

  add_executable(manimcpp src/main.cpp src/app/gui.cpp src/app/dialogs.cpp)
  target_link_libraries(manimcpp PRIVATE manimcpp_core imgui)
  if(APPLE)
    # The part of dialogs.cpp that needs Cocoa (the menu bar as the title bar) is Objective-C++.
    enable_language(OBJCXX)
    target_sources(manimcpp PRIVATE src/app/dialogs_mac.mm)
    set_source_files_properties(src/app/dialogs_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-std=c++17")
    target_link_libraries(manimcpp PRIVATE "-framework Cocoa")
  endif()
  if(WIN32)
    target_compile_definitions(manimcpp PRIVATE NOMINMAX _USE_MATH_DEFINES)
  endif()
else()
  add_executable(manimcpp src/main.cpp)
  target_compile_definitions(manimcpp PRIVATE MANIMCPP_NO_GUI)
  target_link_libraries(manimcpp PRIVATE manimcpp_core)
endif()

# data/ (Manim API), tools/ and examples/ next to the executable. A target of its own that runs at every build, not a
# step after linking: a change in tools/*.py alone (the program runs those scripts) must reach the build folder too.
add_custom_target(manimcpp_files ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data $<TARGET_FILE_DIR:manimcpp>/data
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/tools $<TARGET_FILE_DIR:manimcpp>/tools
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/examples $<TARGET_FILE_DIR:manimcpp>/examples)
add_dependencies(manimcpp_files manimcpp)

# --- tests
enable_testing()
add_executable(manimcpp_tests tests/test_core.cpp)
if(MSVC)
  # these have more sections than an object file takes without this in a Debug build (error C1128)
  set_source_files_properties(src/model/registry.cpp src/model/py_run.cpp src/model/python_import.cpp PROPERTIES COMPILE_OPTIONS /bigobj)
  # A Debug build takes several times the stack: main() of the tests 370 KB, a script's function that calls itself 400 times
  # more than the 1 MB Windows gives (macOS and Linux 8 MB)
  target_link_options(manimcpp_tests PRIVATE $<$<CONFIG:Debug>:/STACK:8388608>)
  target_link_options(manimcpp PRIVATE $<$<CONFIG:Debug>:/STACK:8388608>)
  # UTF-8 process code page: paths with non-ASCII characters (e.g. the user folder) just work
  target_sources(manimcpp PRIVATE src/app/utf8.manifest)
  target_sources(manimcpp_tests PRIVATE src/app/utf8.manifest)
  # the icon and the version of manimcpp.exe (src/app/manimcpp.rc.in, with the icon copied next to it)
  enable_language(RC)
  configure_file(src/app/manimcpp.rc.in ${CMAKE_CURRENT_BINARY_DIR}/manimcpp.rc @ONLY)
  configure_file(packaging/windows/icon.ico ${CMAKE_CURRENT_BINARY_DIR}/manimcpp.ico COPYONLY)
  target_sources(manimcpp PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/manimcpp.rc)
  if(MANIMCPP_BUILD_GUI)
    # manimcpp-editor.exe: the editor without a console window, for the Start menu (src/app/launcher_win.cpp)
    add_executable(manimcpp_editor WIN32 src/app/launcher_win.cpp src/app/utf8.manifest ${CMAKE_CURRENT_BINARY_DIR}/manimcpp.rc)
    set_target_properties(manimcpp_editor PROPERTIES OUTPUT_NAME manimcpp-editor)
    target_compile_definitions(manimcpp_editor PRIVATE UNICODE _UNICODE)
    add_dependencies(manimcpp manimcpp_editor)
  endif()
endif()
target_link_libraries(manimcpp_tests PRIVATE manimcpp_core)
add_test(NAME core COMMAND manimcpp_tests WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
