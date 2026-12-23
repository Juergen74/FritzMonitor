cmake_minimum_required(VERSION 3.25)

# The oldest macOS the app supports; ignored on Linux.
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Oldest macOS version the app runs on")

project(FritzMonitor
    VERSION 1.0.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

# Addresses and names of the update site as UPDATE_<KEY> (see updates/README.md).
file(STRINGS updates/site.conf update_settings REGEX "^[A-Z_]+=")
foreach(setting IN LISTS update_settings)
    string(REGEX MATCH "^([A-Z_]+)=(.*)$" matched "${setting}")
    set("UPDATE_${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
endforeach()
set(FRITZMONITOR_UPDATE_KEYS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/updates/keys" CACHE PATH
    "Folder with the public keys that updates are checked against")

add_library(FritzMonitorCore STATIC
    src/core/CallMonitor.cpp
    src/core/CallPresentation.cpp
    src/core/ConnectionMonitor.cpp
    src/core/FritzBox.cpp
    src/core/FritzBoxConnection.cpp
    src/core/FritzBoxSetup.cpp
    src/core/Localization.cpp
    src/core/PhoneNumber.cpp
    src/core/SipClient.cpp
    src/core/Tr064Client.cpp
    src/core/FritzBoxDialer.cpp
    src/core/Utils.cpp
    src/core/VCardContacts.cpp
    src/libs/pugixml/pugixml.cpp
)

target_include_directories(FritzMonitorCore
    PUBLIC src/core
    PRIVATE src/libs/pugixml
)
target_link_libraries(FritzMonitorCore PRIVATE Threads::Threads)
target_compile_definitions(FritzMonitorCore PUBLIC
    FRITZMONITOR_VERSION="${PROJECT_VERSION}"
)

if(APPLE)
    enable_language(OBJCXX)
    add_subdirectory(src/macos)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(src/linux)
else()
    message(FATAL_ERROR "FritzMonitor supports macOS and Linux (core only).")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(FritzMonitorCoreTests tests/CoreTests.cpp)
    target_link_libraries(FritzMonitorCoreTests PRIVATE FritzMonitorCore)
    add_test(NAME FritzMonitorCoreTests COMMAND FritzMonitorCoreTests)
    add_executable(FritzMonitorSipTests tests/SipTests.cpp)
    target_link_libraries(FritzMonitorSipTests PRIVATE FritzMonitorCore Threads::Threads)
    add_test(NAME FritzMonitorSipTests COMMAND FritzMonitorSipTests)
    add_executable(FritzMonitorMonitorTests tests/MonitorTests.cpp)
    target_link_libraries(FritzMonitorMonitorTests PRIVATE FritzMonitorCore)
    add_test(NAME FritzMonitorMonitorTests COMMAND FritzMonitorMonitorTests)
    add_executable(FritzMonitorLoginTests tests/LoginTests.cpp)
    target_link_libraries(FritzMonitorLoginTests PRIVATE FritzMonitorCore Threads::Threads)
    add_test(NAME FritzMonitorLoginTests COMMAND FritzMonitorLoginTests)
    add_executable(FritzMonitorDialerTests tests/DialerTests.cpp)
    target_link_libraries(FritzMonitorDialerTests PRIVATE FritzMonitorCore Threads::Threads)
    add_test(NAME FritzMonitorDialerTests COMMAND FritzMonitorDialerTests)
    add_executable(FritzMonitorSetupTests tests/SetupTests.cpp)
    target_link_libraries(FritzMonitorSetupTests PRIVATE FritzMonitorCore Threads::Threads)
    add_test(NAME FritzMonitorSetupTests COMMAND FritzMonitorSetupTests)
    add_executable(FritzMonitorCallMonitorTests tests/CallMonitorTests.cpp)
    target_link_libraries(FritzMonitorCallMonitorTests PRIVATE FritzMonitorCore Threads::Threads)
    add_test(NAME FritzMonitorCallMonitorTests COMMAND FritzMonitorCallMonitorTests)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FRITZMONITOR_BUILD_QT_APP)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(DBus1 REQUIRED IMPORTED_TARGET dbus-1)
        find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)
        add_executable(FritzMonitorTrayIconTests tests/PhoneTrayIconTests.cpp)
        target_include_directories(FritzMonitorTrayIconTests PRIVATE src/linux)
        target_link_libraries(FritzMonitorTrayIconTests PRIVATE Qt6::Widgets Qt6::Svg)
        qt_add_resources(FritzMonitorTrayIconTests tray_icon
            PREFIX "/icons"
            BASE "${PROJECT_SOURCE_DIR}/assets"
            FILES "${PROJECT_SOURCE_DIR}/assets/phone.svg")
        add_test(NAME FritzMonitorTrayIconTests COMMAND FritzMonitorTrayIconTests)
        find_program(DESKTOP_FILE_VALIDATE desktop-file-validate)
        if(DESKTOP_FILE_VALIDATE)
            add_test(NAME FritzMonitorDesktopFile
                COMMAND "${DESKTOP_FILE_VALIDATE}" "${PROJECT_SOURCE_DIR}/src/linux/fritzmonitor.desktop")
        else()
            message(STATUS "desktop-file-validate not found: skipping the desktop file check.")
        endif()
        set_tests_properties(FritzMonitorTrayIconTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        find_program(DBUS_RUN_SESSION dbus-run-session)
        if(DBUS_RUN_SESSION)
            add_executable(FritzMonitorTrayHostTests tests/TrayHostTests.cpp)
            target_include_directories(FritzMonitorTrayHostTests PRIVATE src/linux)
            target_link_libraries(FritzMonitorTrayHostTests PRIVATE Qt6::Core PkgConfig::DBus1)
            add_test(NAME FritzMonitorTrayHostTests
                COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:FritzMonitorTrayHostTests>)
            add_executable(FritzMonitorContactsServiceTests tests/ContactsServiceTests.cpp)
            set_target_properties(FritzMonitorContactsServiceTests PROPERTIES AUTOMOC ON)
            target_link_libraries(FritzMonitorContactsServiceTests PRIVATE FritzMonitorContactsService)
            add_test(NAME FritzMonitorContactsServiceTests
                COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:FritzMonitorContactsServiceTests>)
            add_executable(FritzMonitorSingleInstanceTests tests/SingleInstanceTests.cpp)
            target_link_libraries(FritzMonitorSingleInstanceTests PRIVATE FritzMonitorSingleInstance)
            add_test(NAME FritzMonitorSingleInstanceTests
                COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:FritzMonitorSingleInstanceTests>)

            # Needs GNOME Keyring (package gnome-keyring) for a throwaway keyring.
            find_program(GNOME_KEYRING_DAEMON gnome-keyring-daemon)
            add_executable(FritzMonitorCredentialStoreTests tests/CredentialStoreTests.cpp)
            target_link_libraries(FritzMonitorCredentialStoreTests PRIVATE FritzMonitorCredentialStore)
            if(GNOME_KEYRING_DAEMON)
                add_test(NAME FritzMonitorCredentialStoreTests
                    COMMAND "${DBUS_RUN_SESSION}" -- "${PROJECT_SOURCE_DIR}/tests/run-with-keyring.sh"
                            $<TARGET_FILE:FritzMonitorCredentialStoreTests>)
            else()
                message(STATUS "gnome-keyring-daemon not found: skipping the keyring test.")
            endif()
        endif()
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FRITZMONITOR_BUILD_DEB)
    set(CPACK_GENERATOR DEB)
    set(CPACK_PACKAGING_INSTALL_PREFIX "/")
    set(CPACK_INSTALL_PREFIX "/")
    set(CPACK_PACKAGE_NAME fritzmonitor)
    set(CPACK_PACKAGE_CONTACT "Jürgen Müller <11347951+Juergen74@users.noreply.github.com>")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "FRITZ!Box incoming call monitor for the desktop tray")
    set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
        "Shows a notification when someone calls your landline.\nOpen FritzMonitor from the menu to start it now. From then on it starts\nwhen you log in.")
    set(CPACK_DEBIAN_PACKAGE_SECTION net)
    set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Juergen74/FritzMonitor")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    # Build against the Mint 22.3 baseline, then accept both pre- and post-time64
    # runtime package names where Mint releases differ.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
    string(CONCAT CPACK_DEBIAN_PACKAGE_DEPENDS
        "libc6 (>= 2.39), libgcc-s1, libstdc++6 (>= 13.1), "
        "libssl3t64 (>= 3.0.0) | libssl3 (>= 3.0.0), "
        "libdbus-1-3 (>= 1.10), "
        "libsecret-1-0 (>= 0.19), "
        "libqt6core6t64 (>= 6.4.0) | libqt6core6 (>= 6.4.0), "
        "libqt6dbus6t64 (>= 6.4.0) | libqt6dbus6 (>= 6.4.0), "
        "libqt6gui6t64 (>= 6.4.0) | libqt6gui6 (>= 6.4.0), "
        "libqt6widgets6t64 (>= 6.4.0) | libqt6widgets6 (>= 6.4.0), "
        "libqt6svg6 (>= 6.4.0)")
    # German texts for Qt's own dialog buttons; a keyring for the phone password
    # and the dialing login.
    set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-translations-l10n, gnome-keyring")
    # Caller names from the Contacts app when it is installed.
    set(CPACK_DEBIAN_PACKAGE_SUGGESTS "contacts-linux")
    # The update source, left out until its key exists (updates/README.md).
    if(EXISTS "${FRITZMONITOR_UPDATE_KEYS_DIR}/fritzmonitor-archive-keyring.gpg")
        foreach(key IN ITEMS SITE_URL REPO_URL APT_SUITE APT_COMPONENT APT_ARCH APT_KEYRING APT_SOURCE_LIST)
            set(${key} "${UPDATE_${key}}")
        endforeach()
        foreach(script IN ITEMS postinst postrm)
            configure_file("debian/${script}.in" "${CMAKE_CURRENT_BINARY_DIR}/debian/${script}" @ONLY)
            list(APPEND CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_BINARY_DIR}/debian/${script}")
        endforeach()
        set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)
    else()
        message(STATUS "No signing key in updates/keys: the package will not add an update source.")
    endif()
    # CPack's Makefile preinstall target would re-enter the default build.
    set(CPACK_INSTALL_CMAKE_PROJECTS "")
    set(CPACK_FRITZMONITOR_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    set(CPACK_INSTALL_SCRIPTS "${CMAKE_CURRENT_SOURCE_DIR}/debian/StagePackage.cmake")
    include(CPack)

    add_custom_target(FritzMonitorDeb ALL
        COMMAND "${CMAKE_CPACK_COMMAND}" --config "${CMAKE_CURRENT_BINARY_DIR}/CPackConfig.cmake"
                 -C "$<CONFIG>"
        DEPENDS FritzMonitor
        COMMENT "Packaging FritzMonitor as a .deb"
        VERBATIM
    )
endif()
