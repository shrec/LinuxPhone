cmake_minimum_required(VERSION 3.22)
project(revive-market-app LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core DBus Gui Qml Test)
qt_standard_project_setup(REQUIRES 6.5)
# The tests drive MarketBackend through market/tests/fake-tool.py.
find_package(Python3 COMPONENTS Interpreter)
set(QT_QML_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml)

# MarketBackend and its model. QML_ELEMENT is only seen (qmltyperegistrar) in the sources of the qml module
# that owns the class, so the app lists them in qt_add_qml_module; the backend test, which must not need Qt
# Quick or a window system, compiles the same sources itself.
set(MARKET_BACKEND_SOURCES src/marketbackend.cpp src/marketbackend.h)

# The phone UI (Qt Quick Controls). On Linux it is part of the image, so it must be there; elsewhere (a
# Windows machine that only runs the tests) a Qt without Quick just skips the app.
if(UNIX AND NOT APPLE)
  find_package(Qt6 6.5 REQUIRED COMPONENTS Quick QuickControls2)
else()
  find_package(Qt6 6.5 OPTIONAL_COMPONENTS Quick QuickControls2)
endif()
if(TARGET Qt6::Quick AND TARGET Qt6::QuickControls2)
  # Revive.Market: the QML module (pages and MarketBackend) as a static library, so that the app and the
  # QML smoke test load the very same module. Like Revive.System in shell/: link the library and its plugin.
  qt_add_library(revive_marketui STATIC)
  set_source_files_properties(qml/Colors.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
  # The QML files sit in qml/ in the source tree; without an alias they would land in Revive/Market/qml/ in
  # the resources, outside the module directory, and could not see the module's own types (measured on the
  # phone: "MarketBackend is not a type").
  foreach(_qml Main Colors Card SearchPage AppPage TrustPage)
    set_source_files_properties(qml/${_qml}.qml PROPERTIES QT_RESOURCE_ALIAS ${_qml}.qml)
  endforeach()
  qt_add_qml_module(revive_marketui
    URI Revive.Market
    VERSION 1.0
    SOURCES ${MARKET_BACKEND_SOURCES}
    QML_FILES qml/Main.qml qml/Colors.qml qml/Card.qml qml/SearchPage.qml qml/AppPage.qml qml/TrustPage.qml)
  target_include_directories(revive_marketui PUBLIC src)
  target_link_libraries(revive_marketui PUBLIC Qt6::Core Qt6::DBus Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)

  qt_add_executable(revive-market-app src/main.cpp)
  target_link_libraries(revive-market-app PRIVATE revive_marketui revive_marketuiplugin
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)
  install(TARGETS revive-market-app RUNTIME DESTINATION bin)
else()
  message(STATUS "revive-market-app: Qt Quick Controls not found, building only the backend test")
endif()

enable_testing()
# Both tests drive MarketBackend through tests/fake-tool.py, so they need a Python 3. The image build chroot
# may have none and does not run tests: without Python the tests are skipped, the app still builds.
if(Python3_FOUND)
  qt_add_executable(tst_marketbackend tests/tst_marketbackend.cpp ${MARKET_BACKEND_SOURCES})
  target_include_directories(tst_marketbackend PRIVATE src)
  target_link_libraries(tst_marketbackend PRIVATE Qt6::Core Qt6::DBus Qt6::QmlIntegration Qt6::Test)
  target_compile_definitions(tst_marketbackend PRIVATE
    FAKE_PYTHON="${Python3_EXECUTABLE}"
    FAKE_TOOL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fake-tool.py")
  add_test(NAME marketbackend COMMAND tst_marketbackend)
  set_tests_properties(marketbackend PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180)

  # QML load smoke test: the real Revive.Market module, offscreen, against the fake tool (it reaches the app
  # through REVIVE_MARKET_COMMAND / REVIVE_ANDROID_COMMAND).
  if(TARGET revive_marketui)
    qt_add_executable(tst_marketqml tests/tst_marketqml.cpp)
    target_link_libraries(tst_marketqml PRIVATE revive_marketui revive_marketuiplugin Qt6::Test)
    target_compile_definitions(tst_marketqml PRIVATE
      FAKE_PYTHON="${Python3_EXECUTABLE}"
      FAKE_TOOL="${CMAKE_CURRENT_SOURCE_DIR}/tests/fake-tool.py")
    add_test(NAME marketqml COMMAND tst_marketqml)
    set_tests_properties(marketqml PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180)
  endif()

  if(WIN32)
    get_filename_component(_cxx_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    # As in shell/CMakeLists.txt: the matching MinGW runtime and the Qt DLLs go next to the test exe,
    # which Windows searches before PATH (other MinGW runtimes may sit in System32).
    add_custom_command(TARGET tst_marketbackend POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Test>
        ${_cxx_bin}/libstdc++-6.dll ${_cxx_bin}/libgcc_s_seh-1.dll ${_cxx_bin}/libwinpthread-1.dll
        $<TARGET_FILE_DIR:tst_marketbackend>)
    if(TARGET tst_marketqml)
      # Qt Quick pulls in many more DLLs than the backend test. Same recipe, for every Qt DLL the test links
      # (TARGET_RUNTIME_DLLS) plus the MinGW runtime: all of them next to the exe, so that no DLL of another
      # build is mixed in from PATH or System32 (that gave 0xc0000139, "entry point not found").
      add_custom_command(TARGET tst_marketqml POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          $<TARGET_RUNTIME_DLLS:tst_marketqml>
          ${_cxx_bin}/libstdc++-6.dll ${_cxx_bin}/libgcc_s_seh-1.dll ${_cxx_bin}/libwinpthread-1.dll
          $<TARGET_FILE_DIR:tst_marketqml>
        COMMAND_EXPAND_LISTS)
      # With Qt6Core.dll beside the exe, Qt no longer finds its plugins (platform, image formats) and QML
      # modules (QtQuick.Controls) relative to the DLL: point it at the kit. Qt6_DIR is <kit>/lib/cmake/Qt6.
      get_filename_component(_qt_kit "${Qt6_DIR}/../../.." ABSOLUTE)
      set_tests_properties(marketqml PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=${_qt_kit}/plugins;QML_IMPORT_PATH=${_qt_kit}/qml"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
  endif()
else()
  message(STATUS "revive-market-app: no Python 3 found, the tests are skipped")
endif()
