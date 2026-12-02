# Revive.System: one device API for the shell and any QML app. See docs/SYSTEM-API.md.
#
# revive_system_core: abstract backends, the generic Linux backends and the profile-driven factories.
# Qt6::Core only, so the unit tests (tst_deviceprofile) run headless on every host.
qt_add_library(revive_system_core STATIC backend.h backends.h backends.cpp fakebluetoothbackend.h
    locationparse.h locationparse.cpp fakelocationbackend.h)
target_include_directories(revive_system_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(revive_system_core PUBLIC revive_core)

# revive_system_linux: the generic Linux backends of Display, Power, Keys and Audio (logind over D-Bus,
# wlopm, wpctl, evdev), of Wi-Fi (iwd) and of the Modem (ModemManager), and their factories. Linux only;
# the Qt6::Core-only parts stay in revive_system_core.
# revive_system: the QML module Revive.System (singleton front classes). STATIC for now, linked into
# revive-shell; drop STATIC to ship it as a plugin that other QML apps import.
if(UNIX AND NOT APPLE)
find_package(Qt6 REQUIRED COMPONENTS DBus)
qt_add_library(revive_system_linux STATIC linuxbackends.h linuxbackends.cpp
    iwdbackend.h iwdbackend.cpp modembackend.h modembackend.cpp sensorproxybackend.h sensorproxybackend.cpp
    iioreader.h iioreader.cpp bluezbackend.h bluezbackend.cpp modemlocationbackend.h modemlocationbackend.cpp)
target_link_libraries(revive_system_linux PUBLIC revive_system_core Qt6::DBus)

qt_add_qml_module(revive_system
    URI Revive.System
    VERSION 1.0
    STATIC
    SOURCES batteryservice.h batteryservice.cpp systemstatsservice.h systemstatsservice.cpp
            displayservice.h displayservice.cpp powerservice.h powerservice.cpp
            keysservice.h keysservice.cpp audioservice.h audioservice.cpp
            wifiservice.h wifiservice.cpp modemservice.h modemservice.cpp
            orientationservice.h orientationservice.cpp ambientlightservice.h ambientlightservice.cpp
            sensorsservice.h sensorsservice.cpp bluetoothservice.h bluetoothservice.cpp
            locationservice.h locationservice.cpp
            # The notifications server (org.freedesktop.Notifications); its model lives in revive_core.
            notificationsservice.h notificationsservice.cpp)
target_link_libraries(revive_system PUBLIC revive_system_core revive_system_linux Qt6::Qml)
endif()
