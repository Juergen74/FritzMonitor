set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

set(APP_ICON_ICNS
    "${CMAKE_CURRENT_SOURCE_DIR}/FritzMonitor.icns"
)

set(APP_ICON_TAHOE
    "${CMAKE_CURRENT_SOURCE_DIR}/FritzMonitor.icon"
)

set(ACTOOL 
    "/Applications/Xcode.app/Contents/Developer/usr/bin/actool"
)

set(APP_ICON_BUILD_DIR 
    "${CMAKE_CURRENT_BINARY_DIR}/icon-build"
)

set_source_files_properties(
    "${APP_ICON_ICNS}"
    PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
)

# Each language's Info.plist texts (e.g. the Contacts prompt). The app's own
# texts are in src/core/Localization.cpp; keep this list in step with it.
set(APP_LOCALIZATIONS en de)
set(APP_INFOPLIST_STRINGS)
foreach(language IN LISTS APP_LOCALIZATIONS)
    set(strings "${CMAKE_CURRENT_SOURCE_DIR}/${language}.lproj/InfoPlist.strings")
    set_source_files_properties("${strings}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${language}.lproj")
    list(APPEND APP_INFOPLIST_STRINGS "${strings}")
endforeach()

# Sparkle installs updates (updates/README.md). To move to a newer version, take the
# checksum from the Package.swift of that release.
include(FetchContent)
FetchContent_Declare(Sparkle
    URL https://github.com/sparkle-project/Sparkle/releases/download/2.11.1/Sparkle-for-Swift-Package-Manager.zip
    URL_HASH SHA256=a2117a9371eae8058cee212525e16c0613b553ab068e66e70642e3b0a3ef9628
)
FetchContent_MakeAvailable(Sparkle)
set(SPARKLE_FRAMEWORK
    "${sparkle_SOURCE_DIR}/Sparkle.xcframework/macos-arm64_x86_64/Sparkle.framework")

# Without a public key the app is built, but never looks for updates.
set(UPDATE_PUBLIC_KEY "")
set(update_key_file "${FRITZMONITOR_UPDATE_KEYS_DIR}/mac-update-key.txt")
if(EXISTS "${update_key_file}")
    file(STRINGS "${update_key_file}" UPDATE_PUBLIC_KEY LIMIT_COUNT 1)
else()
    message(STATUS "No signing key in updates/keys: the app will not look for updates.")
endif()

add_executable(FritzMonitor MACOSX_BUNDLE
    "${APP_ICON_ICNS}"
    ${APP_INFOPLIST_STRINGS}
    main.mm
    AppUpdater.mm
    CredentialStoreKeychain.cpp
)
set_source_files_properties(AppUpdater.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

set_target_properties(FritzMonitor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.jonny.FritzMonitor"
    MACOSX_BUNDLE_BUNDLE_NAME "FritzMonitor"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_COPYRIGHT "Copyright © 2026 Jürgen Müller. MIT License."
    MACOSX_BUNDLE_ICON_FILE "FritzMonitor.icns"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
    BUILD_RPATH "@executable_path/../Frameworks"
)

target_link_libraries(FritzMonitor PRIVATE
    FritzMonitorCore
    "-framework AppKit"
    "-framework UserNotifications"
    "-framework Contacts"
    "-framework ServiceManagement"
    "-framework Security"
    "-framework CoreFoundation"
    "${SPARKLE_FRAMEWORK}"
)

set(SPARKLE_IN_APP "$<TARGET_BUNDLE_DIR:FritzMonitor>/Contents/Frameworks/Sparkle.framework")

add_custom_command(TARGET FritzMonitor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${APP_ICON_BUILD_DIR}"

    COMMAND "${ACTOOL}"
        "${APP_ICON_TAHOE}"
        --compile "${APP_ICON_BUILD_DIR}"
        --app-icon FritzMonitor
        --enable-on-demand-resources NO
        --development-region en
        --target-device mac
        --platform macosx
        --minimum-deployment-target "${CMAKE_OSX_DEPLOYMENT_TARGET}"
        --output-partial-info-plist "${APP_ICON_BUILD_DIR}/partial.plist"

    COMMAND ${CMAKE_COMMAND} -E copy
        "${APP_ICON_BUILD_DIR}/Assets.car"
        "$<TARGET_BUNDLE_DIR:FritzMonitor>/Contents/Resources/Assets.car"

    COMMAND ${CMAKE_COMMAND} -E copy
        "${APP_ICON_BUILD_DIR}/FritzMonitor.icns"
        "$<TARGET_BUNDLE_DIR:FritzMonitor>/Contents/Resources/FritzMonitor.icns"

    # Sparkle's XPC services are only for sandboxed apps.
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${SPARKLE_IN_APP}"
    COMMAND ditto "${SPARKLE_FRAMEWORK}" "${SPARKLE_IN_APP}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf
        "${SPARKLE_IN_APP}/XPCServices" "${SPARKLE_IN_APP}/Versions/B/XPCServices"

    # From the inside out, as nested code has to be signed first.
    COMMAND codesign --force --sign - "${SPARKLE_IN_APP}/Versions/B/Autoupdate"
    COMMAND codesign --force --sign - "${SPARKLE_IN_APP}/Versions/B/Updater.app"
    COMMAND codesign --force --sign - "${SPARKLE_IN_APP}"
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:FritzMonitor>"

    COMMENT "Compiling app icon, updating resources, and signing FritzMonitor"
    VERBATIM
)