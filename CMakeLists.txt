cmake_minimum_required(VERSION 3.20)
project(obs-3d-model-source LANGUAGES CXX)

set(PLUGIN_BUILD_VERSION "" CACHE STRING "Plugin version supplied by the build workflow")
if(PLUGIN_BUILD_VERSION STREQUAL "")
  message(FATAL_ERROR "PLUGIN_BUILD_VERSION must be supplied by the build workflow.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT DEFINED OBS_SDK_ROOT)
  message(FATAL_ERROR "OBS_SDK_ROOT must point to the OBS Studio 28 source checkout.")
endif()

# OBS 28's Windows CI install excludes development headers from the default
# install component. Use the checked-out OBS source headers plus generated
# configuration headers, and link against the import library produced by OBS.
set(OBS_SOURCE_INCLUDE_DIR "${OBS_SDK_ROOT}/libobs")
set(OBS_GENERATED_INCLUDE_DIR "${OBS_SDK_ROOT}/build64/config")
if(NOT EXISTS "${OBS_SOURCE_INCLUDE_DIR}/obs-module.h")
  message(FATAL_ERROR "OBS headers not found at ${OBS_SOURCE_INCLUDE_DIR}")
endif()
if(NOT EXISTS "${OBS_GENERATED_INCLUDE_DIR}/obsconfig.h")
  message(FATAL_ERROR "Generated OBS headers not found at ${OBS_GENERATED_INCLUDE_DIR}")
endif()

find_library(OBS_LIBOBS_LIBRARY NAMES obs libobs
  HINTS
    "${OBS_SDK_ROOT}/build64/install/bin/64bit"
    "${OBS_SDK_ROOT}/build64/libobs/Release")
if(NOT OBS_LIBOBS_LIBRARY)
  message(FATAL_ERROR "Could not locate OBS 28 obs.lib under ${OBS_SDK_ROOT}/build64")
endif()

# OBS 28.1.2's Windows build script installs its pinned Qt 6.3.1
# package into this dependency prefix. Reuse that exact package instead of
# relying on a system-wide Qt installation.
set(OBS_WINDOWS_DEPS_DIR "${OBS_SDK_ROOT}/../obs-build-dependencies/windows-deps-2022-08-02-x64")
if(NOT EXISTS "${OBS_WINDOWS_DEPS_DIR}/lib/cmake/Qt6/Qt6Config.cmake")
  message(FATAL_ERROR "OBS 28 Qt package not found at ${OBS_WINDOWS_DEPS_DIR}/lib/cmake/Qt6/Qt6Config.cmake")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${OBS_WINDOWS_DEPS_DIR}")
find_package(Qt6 6.3.1 EXACT REQUIRED COMPONENTS Widgets)


add_library(obs-3d-model-source MODULE src/plugin-main.cpp src/obj-loader.cpp src/glb-loader.cpp)
target_include_directories(obs-3d-model-source PRIVATE
  "${OBS_SOURCE_INCLUDE_DIR}"
  "${OBS_GENERATED_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(obs-3d-model-source PRIVATE
  "${OBS_LIBOBS_LIBRARY}"
  Qt6::Widgets
  user32)
target_compile_definitions(obs-3d-model-source PRIVATE
  WIN32_LEAN_AND_MEAN NOMINMAX
  PLUGIN_BUILD_VERSION="${PLUGIN_BUILD_VERSION}")
set_target_properties(obs-3d-model-source PROPERTIES PREFIX "" OUTPUT_NAME "obs-3d-model-source" SUFFIX ".dll")

install(TARGETS obs-3d-model-source
  RUNTIME DESTINATION "obs-plugins/64bit"
  LIBRARY DESTINATION "obs-plugins/64bit")
install(FILES data/effects/model.effect DESTINATION "data/obs-plugins/obs-3d-model-source/effects")

include(CTest)
if(BUILD_TESTING)
  add_executable(view-pose-test tests/view-pose-test.cpp)
  add_test(NAME view-pose-test COMMAND view-pose-test)
  add_executable(depth-range-test tests/depth-range-test.cpp)
  add_test(NAME depth-range-test COMMAND depth-range-test)
  add_executable(scene-planes-test tests/scene-planes-test.cpp)
  add_test(NAME scene-planes-test COMMAND scene-planes-test)
  add_executable(lightmap-diagnostics-test tests/lightmap-diagnostics-test.cpp)
  add_test(NAME lightmap-diagnostics-test COMMAND lightmap-diagnostics-test)
  add_executable(glb-loader-test tests/glb-loader-test.cpp src/glb-loader.cpp)
  add_test(NAME glb-loader-test COMMAND glb-loader-test)
  add_executable(walk-camera-test tests/walk-camera-test.cpp)
  add_test(NAME walk-camera-test COMMAND walk-camera-test)
  add_executable(walk-input-test tests/walk-input-test.cpp)
  add_test(NAME walk-input-test COMMAND walk-input-test)
  add_executable(properties-accordion-test tests/properties-accordion-test.cpp)
  target_link_libraries(properties-accordion-test PRIVATE Qt6::Widgets)
  add_test(NAME properties-accordion-test COMMAND properties-accordion-test)
  set_tests_properties(properties-accordion-test PROPERTIES
    TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QPA_PLATFORM_PLUGIN_PATH=${OBS_WINDOWS_DEPS_DIR}/plugins/platforms;QT_PLUGIN_PATH=${OBS_WINDOWS_DEPS_DIR}/plugins;QT_DEBUG_PLUGINS=1"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Widgets>")
endif()
