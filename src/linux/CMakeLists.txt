find_package(OpenSSL REQUIRED COMPONENTS Crypto)
target_link_libraries(FritzMonitorCore PRIVATE OpenSSL::Crypto)

option(FRITZMONITOR_BUILD_QT_APP "Build the Linux Qt 6 Widgets application (requires qt6-base-dev and qt6-svg-dev on Mint)" OFF)
option(FRITZMONITOR_BUILD_DEB "Create a Debian package as part of the Linux build" OFF)

if(FRITZMONITOR_BUILD_DEB AND NOT FRITZMONITOR_BUILD_QT_APP)
    message(FATAL_ERROR "FRITZMONITOR_BUILD_DEB requires FRITZMONITOR_BUILD_QT_APP=ON.")
endif()

if(FRITZMONITOR_BUILD_QT_APP)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DBus1 REQUIRED IMPORTED_TARGET dbus-1)
    pkg_check_modules(LibSecret REQUIRED IMPORTED_TARGET libsecret-1>=0.19)
    find_package(Qt6 REQUIRED COMPONENTS Widgets Svg DBus)

    # The FRITZ!Box login for dialing, in the Secret Service keyring.
    add_library(FritzMonitorCredentialStore STATIC CredentialStoreSecret.cpp)
    target_link_libraries(FritzMonitorCredentialStore PUBLIC FritzMonitorCore PRIVATE PkgConfig::LibSecret)

    # Caller names from the Contacts app (contactsd on the session bus).
    add_library(FritzMonitorContactsService STATIC ContactsService.cpp ContactsService.h)
    set_target_properties(FritzMonitorContactsService PROPERTIES AUTOMOC ON)
    target_include_directories(FritzMonitorContactsService PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(FritzMonitorContactsService PUBLIC FritzMonitorCore Qt6::DBus)

    # One instance per session; tel: links reach it over D-Bus.
    add_library(FritzMonitorSingleInstance STATIC SingleInstance.cpp SingleInstance.h)
    set_target_properties(FritzMonitorSingleInstance PROPERTIES AUTOMOC ON)
    target_include_directories(FritzMonitorSingleInstance PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(FritzMonitorSingleInstance PUBLIC Qt6::DBus)

    add_executable(FritzMonitor main.cpp DialingDialog.cpp DialingDialog.h CallDialog.cpp CallDialog.h)
    target_link_libraries(FritzMonitor PRIVATE FritzMonitorCore FritzMonitorContactsService
        FritzMonitorSingleInstance
        FritzMonitorCredentialStore Qt6::Widgets Qt6::Svg PkgConfig::DBus1)
    qt_add_resources(FritzMonitor tray_icon
        PREFIX "/icons"
        BASE "${PROJECT_SOURCE_DIR}/assets"
        FILES "${PROJECT_SOURCE_DIR}/assets/phone.svg")

    if(FRITZMONITOR_BUILD_DEB)
        install(TARGETS FritzMonitor RUNTIME DESTINATION usr/bin)
        install(FILES fritzmonitor.desktop DESTINATION etc/xdg/autostart)
        install(FILES fritzmonitor.desktop DESTINATION usr/share/applications)
        install(FILES "${PROJECT_SOURCE_DIR}/debian/copyright" DESTINATION usr/share/doc/fritzmonitor)
        install(FILES "${PROJECT_SOURCE_DIR}/assets/phone.svg"
            DESTINATION usr/share/icons/hicolor/scalable/status
            RENAME fritzmonitor-phone-symbolic.svg)
        foreach(size IN ITEMS 48 64 128 256)
            install(FILES "${PROJECT_SOURCE_DIR}/assets/linux/fritzmonitor-${size}.png"
                DESTINATION "usr/share/icons/hicolor/${size}x${size}/apps"
                RENAME fritzmonitor.png)
        endforeach()
        # Public key of the update source that the package adds to apt.
        install(FILES "${FRITZMONITOR_UPDATE_KEYS_DIR}/fritzmonitor-archive-keyring.gpg"
            DESTINATION usr/share/keyrings OPTIONAL)
    endif()
else()
    message(STATUS "Linux: building the shared core only; set FRITZMONITOR_BUILD_QT_APP=ON to build the Qt application.")
endif()
