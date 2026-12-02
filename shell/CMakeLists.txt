cmake_minimum_required(VERSION 3.22)
project(revive-shell LANGUAGES C CXX)  # C: wayland-scanner's generated protocol code
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick Test)
qt_standard_project_setup(REQUIRES 6.5)
# All QML modules (Revive.Shell, Revive.System) are built into one tree so they find each other.
set(QT_QML_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml)

# Pure logic, no GUI: unit-tested on its own.
qt_add_library(revive_core STATIC src/desktopentry.cpp src/desktopentry.h src/status.cpp src/status.h
    src/wifi.cpp src/wifi.h src/cellular.cpp src/cellular.h src/backlight.cpp src/backlight.h src/volume.cpp src/volume.h
    src/theme.cpp src/theme.h src/deviceprofile.cpp src/deviceprofile.h src/sysstats.cpp src/sysstats.h
    src/orientation.cpp src/orientation.h src/autobrightness.cpp src/autobrightness.h src/iio.cpp src/iio.h
    src/notificationmodel.cpp src/notificationmodel.h)
target_include_directories(revive_core PUBLIC src)
target_link_libraries(revive_core PUBLIC Qt6::Core)  # Core only: tests must run without a window system

# Revive.System: the device API (QML module) and its backends. See docs/SYSTEM-API.md.
add_subdirectory(system)

enable_testing()
qt_add_executable(tst_desktopentry tests/tst_desktopentry.cpp)
target_link_libraries(tst_desktopentry PRIVATE revive_core Qt6::Test)
add_test(NAME desktopentry COMMAND tst_desktopentry)
qt_add_executable(tst_status tests/tst_status.cpp)
target_link_libraries(tst_status PRIVATE revive_core Qt6::Test)
add_test(NAME status COMMAND tst_status)
qt_add_executable(tst_wifi tests/tst_wifi.cpp)
target_link_libraries(tst_wifi PRIVATE revive_core Qt6::Test)
add_test(NAME wifi COMMAND tst_wifi)
qt_add_executable(tst_cellular tests/tst_cellular.cpp)
target_link_libraries(tst_cellular PRIVATE revive_core Qt6::Test)
add_test(NAME cellular COMMAND tst_cellular)
qt_add_executable(tst_backlight tests/tst_backlight.cpp)
target_link_libraries(tst_backlight PRIVATE revive_core Qt6::Test)
add_test(NAME backlight COMMAND tst_backlight)
qt_add_executable(tst_volume tests/tst_volume.cpp)
target_link_libraries(tst_volume PRIVATE revive_core Qt6::Test)
add_test(NAME volume COMMAND tst_volume)
qt_add_executable(tst_theme tests/tst_theme.cpp)
target_link_libraries(tst_theme PRIVATE revive_core Qt6::Test)
add_test(NAME theme COMMAND tst_theme)
qt_add_executable(tst_sysstats tests/tst_sysstats.cpp)
target_link_libraries(tst_sysstats PRIVATE revive_system_core Qt6::Test)
add_test(NAME sysstats COMMAND tst_sysstats)
qt_add_executable(tst_deviceprofile tests/tst_deviceprofile.cpp)
target_link_libraries(tst_deviceprofile PRIVATE revive_system_core Qt6::Test)
add_test(NAME deviceprofile COMMAND tst_deviceprofile)
qt_add_executable(tst_orientation tests/tst_orientation.cpp)
target_link_libraries(tst_orientation PRIVATE revive_core Qt6::Test)
add_test(NAME orientation COMMAND tst_orientation)
qt_add_executable(tst_autobrightness tests/tst_autobrightness.cpp)
target_link_libraries(tst_autobrightness PRIVATE revive_core Qt6::Test)
add_test(NAME autobrightness COMMAND tst_autobrightness)
qt_add_executable(tst_iio tests/tst_iio.cpp)
target_link_libraries(tst_iio PRIVATE revive_core Qt6::Test)
add_test(NAME iio COMMAND tst_iio)
qt_add_executable(tst_notifications tests/tst_notifications.cpp)
target_link_libraries(tst_notifications PRIVATE revive_core Qt6::Test)
add_test(NAME notifications COMMAND tst_notifications)
# AppModel needs only Core at runtime; QmlIntegration is header-only (qqmlregistration.h). The test
# supplies LanguageModel::activeLanguage() itself so the QML-dependent languagemodel.cpp stays out.
qt_add_executable(tst_appmodel tests/tst_appmodel.cpp src/appmodel.cpp src/appmodel.h)
target_link_libraries(tst_appmodel PRIVATE revive_core Qt6::QmlIntegration Qt6::Test)
add_test(NAME appmodel COMMAND tst_appmodel)
# AndroidApps runs revive-android with QProcess and parses its output; Core only at runtime, like AppModel.
qt_add_executable(tst_androidapps tests/tst_androidapps.cpp src/androidapps.cpp src/androidapps.h)
target_link_libraries(tst_androidapps PRIVATE revive_core Qt6::QmlIntegration Qt6::Test)
add_test(NAME androidapps COMMAND tst_androidapps)
# LockPin is a QML singleton but needs only Core at runtime. PBKDF2 runs on OpenSSL where there is one
# (Linux: ~0.2 s on the phone, against seconds for the portable code) and on QMessageAuthenticationCode
# elsewhere (Windows host tests); revive_lockpin_crypto carries the choice for the shell and the test.
add_library(revive_lockpin_crypto INTERFACE)
if(UNIX AND NOT APPLE)
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
  target_link_libraries(revive_lockpin_crypto INTERFACE OpenSSL::Crypto)
  target_compile_definitions(revive_lockpin_crypto INTERFACE REVIVE_LOCKPIN_OPENSSL=1)
endif()
qt_add_executable(tst_lockpin tests/tst_lockpin.cpp src/lockpin.cpp src/lockpin.h)
target_link_libraries(tst_lockpin PRIVATE revive_core revive_lockpin_crypto Qt6::QmlIntegration Qt6::Test)
add_test(NAME lockpin COMMAND tst_lockpin)

if(UNIX AND NOT APPLE)
find_package(Qt6 REQUIRED COMPONENTS WaylandClient DBus LinguistTools)
# BluetoothService against the fake backend: no BlueZ and no D-Bus connection needed at runtime. The service
# sources are compiled into the test as well (the QML module Revive.System is only built with the shell);
# revive_system_linux supplies createBluetoothBackend() for the service's default constructor. Linux only,
# like revive_system_linux, so it is not in the WIN32 foreach below.
qt_add_executable(tst_bluetooth tests/tst_bluetooth.cpp system/bluetoothservice.cpp system/bluetoothservice.h)
target_link_libraries(tst_bluetooth PRIVATE revive_system_linux Qt6::QmlIntegration Qt6::Test)
add_test(NAME bluetooth COMMAND tst_bluetooth)
# LocationService against the fake backend, and the pure NMEA / gps-raw parsing (locationparse.cpp is in
# revive_system_core). Same shape as tst_bluetooth; the test points QSettings at a temp directory.
qt_add_executable(tst_location tests/tst_location.cpp system/locationservice.cpp system/locationservice.h)
target_link_libraries(tst_location PRIVATE revive_system_linux Qt6::QmlIntegration Qt6::Test)
add_test(NAME location COMMAND tst_location)
qt_add_executable(revive-shell src/main.cpp src/appmodel.cpp src/appmodel.h src/iconprovider.h
    src/androidapps.cpp src/androidapps.h
    src/toplevelmodel.cpp src/toplevelmodel.h
    src/thememodel.cpp src/thememodel.h src/languagemodel.cpp src/languagemodel.h src/osk.cpp src/osk.h
    src/lockpin.cpp src/lockpin.h)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(revive-shell
    URI Revive.Shell
    VERSION 1.0
    QML_FILES qml/Main.qml qml/Theme.qml qml/StatusBar.qml qml/QuickSettings.qml qml/WifiIcon.qml qml/CellularIcon.qml qml/Launcher.qml qml/Dock.qml qml/LineIcon.qml qml/HomeClock.qml qml/VolumeOsd.qml qml/Dashboard.qml qml/LockScreen.qml
    qml/NotificationBanner.qml qml/BluetoothIcon.qml
    # Settings window and its pages; each file is a type of Revive.Shell by its file name
    qml/Settings.qml qml/settings/SettingsButton.qml qml/settings/SettingsSlider.qml
    qml/settings/WifiPage.qml qml/settings/BluetoothPage.qml qml/settings/LocationPage.qml qml/settings/DisplayPage.qml
    qml/settings/SoundPage.qml
    qml/settings/AppsPage.qml qml/settings/AppDetailPage.qml
    qml/settings/LockPage.qml qml/settings/LanguagePage.qml qml/settings/SystemPage.qml)
# Translations: the .qm files are embedded under :/i18n (LanguageModel lists them).
qt_add_translations(revive-shell TS_FILES i18n/revive-shell_ka.ts)
# zwlr_foreign_toplevel_management_v1 client code, generated at build time.
qt6_generate_wayland_protocol_client_sources(revive-shell FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-foreign-toplevel-management-unstable-v1.xml)
target_include_directories(revive-shell PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(revive-shell PRIVATE revive_core revive_lockpin_crypto Qt6::Gui Qt6::Qml Qt6::Quick Qt6::WaylandClient Qt6::DBus)
# Revive.System: the static QML module and its plugin initialiser (registers the singletons).
target_link_libraries(revive-shell PRIVATE revive_system revive_systemplugin)
install(TARGETS revive-shell RUNTIME DESTINATION bin)
install(FILES themes/revive-dark.json themes/revive-light.json DESTINATION share/revive/themes)
endif()

if(WIN32)
  get_filename_component(_cxx_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  # Some Windows machines carry other MinGW runtime DLLs in System32, which Windows loads before
  # PATH. Put the matching runtime and Qt DLLs next to the test exe, which is searched first.
  foreach(_t tst_desktopentry tst_status tst_wifi tst_cellular tst_backlight tst_volume tst_theme tst_sysstats tst_deviceprofile tst_orientation tst_autobrightness tst_iio tst_notifications tst_appmodel tst_androidapps tst_lockpin)
    add_custom_command(TARGET ${_t} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Test>
        ${_cxx_bin}/libstdc++-6.dll ${_cxx_bin}/libgcc_s_seh-1.dll ${_cxx_bin}/libwinpthread-1.dll
        $<TARGET_FILE_DIR:${_t}>)
  endforeach()
endif()
