cmake_minimum_required(VERSION 3.22)
project(revive-camera-app LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The camera needs GStreamer (the pipeline) and Qt Quick (the UI). The image build chroot has both; a
# machine without them (the Windows host build) skips the whole subproject, with a message.
find_package(PkgConfig QUIET)
if(NOT PkgConfig_FOUND)
  message(STATUS "revive-camera: pkg-config not found, skipping the camera app")
  return()
endif()
pkg_check_modules(GST QUIET IMPORTED_TARGET gstreamer-1.0 gstreamer-video-1.0)
if(NOT GST_FOUND)
  message(STATUS "revive-camera: GStreamer (gstreamer-1.0, gstreamer-video-1.0) not found, skipping the camera app")
  return()
endif()
find_package(Qt6 6.5 QUIET COMPONENTS Core)
if(NOT Qt6_FOUND)
  message(STATUS "revive-camera: Qt 6.5 not found, skipping the camera app")
  return()
endif()
find_package(Qt6 6.5 QUIET OPTIONAL_COMPONENTS Gui Qml Quick Test LinguistTools)
if(NOT (TARGET Qt6::Gui AND TARGET Qt6::Qml AND TARGET Qt6::Quick))
  message(STATUS "revive-camera: Qt Quick not found, skipping the camera app")
  return()
endif()
qt_standard_project_setup(REQUIRES 6.5)
message(STATUS "revive-camera: building the camera app (GStreamer ${GST_VERSION})")

# CameraUtil: file names, camera order and labels, readable errors. Qt Core only, so the test needs
# neither GStreamer nor a window system.
set(CAMERA_UTIL_SOURCES src/camerautil.cpp src/camerautil.h)

# Revive.Camera: the QML module (the page and CameraBackend) as a static library, like Revive.Market in
# market/: the app links the library and its plugin.
qt_add_library(revive_cameraui STATIC)
set_source_files_properties(qml/Colors.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# Without an alias the QML files would land in Revive/Camera/qml/ in the resources, outside the module
# directory, and could not see the module's own types (see market/CMakeLists.txt).
foreach(_qml Main Colors)
  set_source_files_properties(qml/${_qml}.qml PROPERTIES QT_RESOURCE_ALIAS ${_qml}.qml)
endforeach()
qt_add_qml_module(revive_cameraui
  URI Revive.Camera
  VERSION 1.0
  SOURCES src/camerabackend.cpp src/camerabackend.h ${CAMERA_UTIL_SOURCES}
  QML_FILES qml/Main.qml qml/Colors.qml)
target_include_directories(revive_cameraui PUBLIC src)
target_link_libraries(revive_cameraui PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick PkgConfig::GST)

qt_add_executable(revive-camera src/main.cpp)
target_link_libraries(revive-camera PRIVATE revive_cameraui revive_camerauiplugin
  Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick PkgConfig::GST)
# VideoSurface.qml imports the qml6glsink plugin's QML type, so it is not part of the module (whose build
# would try to resolve that import): a plain resource, loaded by a Loader in Main.qml.
qt_add_resources(revive-camera viewfinder PREFIX /camera BASE qml FILES qml/VideoSurface.qml)
if(TARGET Qt6::LinguistTools)
  # i18n/revive-camera_ka.ts becomes :/i18n/revive-camera_ka.qm in the executable (main.cpp loads it).
  qt_add_translations(revive-camera TS_FILES i18n/revive-camera_ka.ts)
endif()
# The desktop entry and the icon are installed by build.sh (like the Market's), not by CMake.
install(TARGETS revive-camera RUNTIME DESTINATION bin)

enable_testing()
if(TARGET Qt6::Test)
  qt_add_executable(tst_camerautil tests/tst_camerautil.cpp ${CAMERA_UTIL_SOURCES})
  target_include_directories(tst_camerautil PRIVATE src)
  target_link_libraries(tst_camerautil PRIVATE Qt6::Core Qt6::Test)
  add_test(NAME camerautil COMMAND tst_camerautil)
  set_tests_properties(camerautil PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
else()
  message(STATUS "revive-camera: Qt Test not found, the test is skipped")
endif()
