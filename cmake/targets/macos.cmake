# macos specific target definitions

# The touch helper: a small app bundle inside Sunshine Enhanced for Mac.app/Contents/Helpers that owns the
# macOS 27 virtual touchscreen. It's built for both architectures with the project's warning
# flags. The build signs it like the host, without the HID entitlement; touch needs it signed
# again with a development profile (scripts/macos_sign_touch_helper.sh).
configure_file("${SUNSHINE_SOURCE_ASSETS_DIR}/macos/touch_helper/Info.plist.in"
        "${CMAKE_BINARY_DIR}/touch_helper/Info.plist" @ONLY)
    add_executable(sunshine_enhanced_touch_helper MACOSX_BUNDLE
            "${CMAKE_SOURCE_DIR}/tools/macos_touch_helper/main.cpp"
            "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen_policy.cpp"
            "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen_policy.h")
    set_target_properties(sunshine_enhanced_touch_helper PROPERTIES
            OUTPUT_NAME "${TOUCH_HELPER_EXECUTABLE_NAME}"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/touch_helper/Info.plist"
            OSX_ARCHITECTURES "arm64;x86_64"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/touch_helper")
    target_include_directories(sunshine_enhanced_touch_helper PRIVATE "${CMAKE_SOURCE_DIR}")
    target_include_directories(sunshine_enhanced_touch_helper SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/third-party")
    target_compile_options(sunshine_enhanced_touch_helper PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${SUNSHINE_COMPILE_OPTIONS}>)
    target_compile_definitions(sunshine_enhanced_touch_helper PRIVATE
            TOUCH_HELPER_IDENTIFIER="${TOUCH_HELPER_IDENTIFIER}"
            TOUCH_HELPER_HOST_IDENTIFIER="${PROJECT_FQDN}")
    target_link_libraries(sunshine_enhanced_touch_helper PRIVATE
            "${CORE_FOUNDATION_LIBRARY}" "${IO_KIT_LIBRARY}" "${SECURITY_LIBRARY}")
    add_dependencies(sunshine sunshine_enhanced_touch_helper)

    # Patch upstream BlackHole into the build tree so third-party/BlackHole stays unmodified while
    # keeping dynamic visibility and auto-release-on-client-exit fixes version-controlled.
    set(_blackhole_patched_src "${CMAKE_BINARY_DIR}/blackhole/BlackHole.c")
    add_custom_command(
            OUTPUT "${_blackhole_patched_src}"
            COMMENT "Patching BlackHole driver for dynamic visibility"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/blackhole"
            COMMAND /usr/bin/patch --batch --quiet -p1
                    -i "${CMAKE_SOURCE_DIR}/third-party/patches/blackhole-dynamic-visibility.patch"
                    -o "${_blackhole_patched_src}"
                    "${CMAKE_SOURCE_DIR}/third-party/BlackHole/BlackHole/BlackHole.c"
            DEPENDS "${CMAKE_SOURCE_DIR}/third-party/BlackHole/BlackHole/BlackHole.c"
                    "${CMAKE_SOURCE_DIR}/third-party/patches/blackhole-dynamic-visibility.patch"
            VERBATIM)
    add_custom_target(sunshine_enhanced_blackhole_patched DEPENDS "${_blackhole_patched_src}")

    # The virtual speaker driver, built from BlackHole as an output-only device. Core Audio loads
    # it from /Library/Audio/Plug-Ins/HAL; scripts/macos_install_virtual_speaker.sh copies it there
    # from the app bundle.
    configure_file("${SUNSHINE_SOURCE_ASSETS_DIR}/macos/virtual_speaker/Info.plist.in"
            "${CMAKE_BINARY_DIR}/virtual_speaker/Info.plist" @ONLY)
    add_library(sunshine_enhanced_virtual_speaker MODULE "${_blackhole_patched_src}")
    add_dependencies(sunshine_enhanced_virtual_speaker sunshine_enhanced_blackhole_patched)
    set_target_properties(sunshine_enhanced_virtual_speaker PROPERTIES
            BUNDLE TRUE
            BUNDLE_EXTENSION driver
            OUTPUT_NAME "${VIRTUAL_SPEAKER_BUNDLE_NAME}"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/virtual_speaker/Info.plist"
            OSX_ARCHITECTURES "arm64;x86_64"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/virtual_speaker")
    target_compile_definitions(sunshine_enhanced_virtual_speaker PRIVATE
            kDriver_Name="${VIRTUAL_SPEAKER_BUNDLE_NAME}"
            kHas_Driver_Name_Format=false
            kBox_UID="${VIRTUAL_SPEAKER_BOX_UID}"
            kBox_Aquired=false
            kBox_PersistAcquired=false
            kBox_AutoReleaseOnClientExit=true
            kDevice_Name="${VIRTUAL_SPEAKER_DEVICE_NAME}"
            kManufacturer_Name="${MACOS_DEVICE_BRAND}"
            kPlugIn_BundleID="${VIRTUAL_SPEAKER_IDENTIFIER}"
            kDevice_HasInput=false
            kNumber_Of_Channels=2)
    target_compile_options(sunshine_enhanced_virtual_speaker PRIVATE -w)
    target_link_libraries(sunshine_enhanced_virtual_speaker PRIVATE
            "${ACCELERATE_LIBRARY}" "${CORE_AUDIO_LIBRARY}" "${CORE_FOUNDATION_LIBRARY}")
    add_dependencies(sunshine sunshine_enhanced_virtual_speaker)

    # The virtual microphone driver, also built from BlackHole: a visible input-only device and a
    # hidden output-only mirror that the host plays the client's microphone into. Installed by the
    # same script as the virtual speaker.
    configure_file("${SUNSHINE_SOURCE_ASSETS_DIR}/macos/virtual_microphone/Info.plist.in"
            "${CMAKE_BINARY_DIR}/virtual_microphone/Info.plist" @ONLY)
    add_library(sunshine_enhanced_virtual_microphone MODULE "${_blackhole_patched_src}")
    add_dependencies(sunshine_enhanced_virtual_microphone sunshine_enhanced_blackhole_patched)
    set_target_properties(sunshine_enhanced_virtual_microphone PROPERTIES
            BUNDLE TRUE
            BUNDLE_EXTENSION driver
            OUTPUT_NAME "${VIRTUAL_MICROPHONE_BUNDLE_NAME}"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/virtual_microphone/Info.plist"
            OSX_ARCHITECTURES "arm64;x86_64"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/virtual_microphone")
    target_compile_definitions(sunshine_enhanced_virtual_microphone PRIVATE
            kDriver_Name="${VIRTUAL_MICROPHONE_BUNDLE_NAME}"
            kHas_Driver_Name_Format=false
            kBox_UID="${VIRTUAL_MICROPHONE_BOX_UID}"
            kBox_Aquired=false
            kBox_PersistAcquired=false
            kBox_AutoReleaseOnClientExit=true
            kDevice_Name="${VIRTUAL_MICROPHONE_DEVICE_NAME}"
            kManufacturer_Name="${MACOS_DEVICE_BRAND}"
            kPlugIn_BundleID="${VIRTUAL_MICROPHONE_IDENTIFIER}"
            kDevice_HasInput=true
            kDevice_HasOutput=false
            kDevice2_HasInput=false
            kDevice2_HasOutput=true
            kDevice2_IsHidden=true
            kNumber_Of_Channels=1)
    target_compile_options(sunshine_enhanced_virtual_microphone PRIVATE -w)
    target_link_libraries(sunshine_enhanced_virtual_microphone PRIVATE
            "${ACCELERATE_LIBRARY}" "${CORE_AUDIO_LIBRARY}" "${CORE_FOUNDATION_LIBRARY}")
    add_dependencies(sunshine sunshine_enhanced_virtual_microphone)

    # The native app (see NATIVE_APP_EXECUTABLE_NAME). SwiftPM runs on every build and leaves the
    # binary alone when nothing changed; listing the binary and strings stamp as link dependencies of
    # the service makes the steps below copy and sign them again only after they change.
    # Use a stamp file outside NATIVE_APP_STRINGS_DIR instead of enumerating per-language .strings
    # outputs: Xcode 16's xcstringstool omits en.lproj/Localizable.strings when "en" is only the
    # sourceLanguage with no explicit overrides, whereas newer Xcode versions emit it.
    find_program(SWIFT_EXECUTABLE swift REQUIRED)
    find_program(XCRUN_EXECUTABLE xcrun REQUIRED)
    set(_native_app_strings_stamp "${CMAKE_BINARY_DIR}/native_app_strings.stamp")
    add_custom_command(OUTPUT "${_native_app_strings_stamp}"
            COMMENT "Compiling the native app's strings"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${NATIVE_APP_STRINGS_DIR}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${NATIVE_APP_STRINGS_DIR}"
            COMMAND "${XCRUN_EXECUTABLE}" xcstringstool compile
                    "${NATIVE_APP_PACKAGE_DIR}/Resources/Localizable.xcstrings"
                    --output-directory "${NATIVE_APP_STRINGS_DIR}" --serialization-format binary
            COMMAND "${XCRUN_EXECUTABLE}" xcstringstool compile
                    "${NATIVE_APP_PACKAGE_DIR}/Resources/InfoPlist.xcstrings"
                    --output-directory "${NATIVE_APP_STRINGS_DIR}" --serialization-format binary
            COMMAND "${CMAKE_COMMAND}" -E touch "${_native_app_strings_stamp}"
            DEPENDS "${NATIVE_APP_PACKAGE_DIR}/Resources/Localizable.xcstrings"
                    "${NATIVE_APP_PACKAGE_DIR}/Resources/InfoPlist.xcstrings"
            VERBATIM)
    # SwiftPM's swiftbuild engine can stamp LC_BUILD_VERSION's sdk field with the deployment target
    # (15.0) instead of the active macOS SDK (e.g. 26+/27+), putting the app into pre-Tahoe
    # compatibility mode and breaking native Liquid Glass / MenuBarExtra window styling. Patch the
    # SDK field to match the active macOS SDK while keeping minos unchanged.
    add_custom_target(sunshine_enhanced_native_app
            COMMENT "Building the native app with SwiftPM"
            COMMAND "${SWIFT_EXECUTABLE}" build --configuration release
                    --package-path "${NATIVE_APP_PACKAGE_DIR}" --scratch-path "${NATIVE_APP_SCRATCH_DIR}"
                    --product "${NATIVE_APP_EXECUTABLE_NAME}"
            COMMAND /bin/sh -c
                    "sdk=$(xcrun --sdk macosx --show-sdk-version); cur=$(vtool -show-build \"$1\" | awk '/^[[:space:]]*sdk /{print $2; exit}'); minos=$(vtool -show-build \"$1\" | awk '/^[[:space:]]*minos /{print $2; exit}'); if [ -n \"$sdk\" ] && [ -n \"$minos\" ] && [ \"$cur\" != \"$sdk\" ]; then vtool -set-build-version macos \"$minos\" \"$sdk\" -replace -output \"$1.sdk\" \"$1\" && mv \"$1.sdk\" \"$1\"; fi"
                    _ "${NATIVE_APP_BINARY}"
            BYPRODUCTS "${NATIVE_APP_BINARY}"
            DEPENDS "${_native_app_strings_stamp}"
            USES_TERMINAL
            VERBATIM)
    add_dependencies(sunshine sunshine_enhanced_native_app)
    set_property(TARGET sunshine APPEND PROPERTY LINK_DEPENDS "${NATIVE_APP_BINARY}" "${_native_app_strings_stamp}")

    set(_touch_helper_sign_identity "-")
    if(APPLE_CODESIGN_IDENTITY)
        set(_touch_helper_sign_identity "${APPLE_CODESIGN_IDENTITY}")
    endif()

    # .app build
    set_target_properties(sunshine PROPERTIES
            OUTPUT_NAME "${MACOS_BUNDLE_NAME}"
            MACOSX_BUNDLE_BUNDLE_NAME "${MACOS_BUNDLE_NAME}"
            MACOSX_BUNDLE_GUI_IDENTIFIER "${PROJECT_FQDN}"
            MACOSX_BUNDLE_INFO_PLIST "${APPLE_PLIST_FILE}"
            MACOSX_BUNDLE_ICON_FILE "sunshine-enhanced.icns"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION_NUMERIC}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION_NUMERIC}")

    # Sign the build-tree bundle with the packaging identity too. With a stable (non ad-hoc)
    # identity both copies satisfy the same designated requirement, so macOS privacy permissions
    # granted to one also cover the other and survive rebuilds. The service is signed first, as code
    # nested in the bundle, and with the bundle's identifier so that it meets the same requirement.
    set(_sign_build_tree_bundle "")
    if(APPLE_CODESIGN_IDENTITY)
        set(_sign_build_tree_bundle
                COMMAND /usr/bin/codesign --force --sign "${APPLE_CODESIGN_IDENTITY}"
                        --identifier "${PROJECT_FQDN}" "$<TARGET_FILE:sunshine>"
                COMMAND /usr/bin/codesign --force --sign "${APPLE_CODESIGN_IDENTITY}" "$<TARGET_BUNDLE_DIR:sunshine>")
    endif()

    # Populate bundle resources in the build tree for local runs.
    # MACOSX_BUNDLE_ICON_FILE only writes the Info.plist key, so copy the icon it names too.
    set(_bundle_resources_dir "$<TARGET_FILE_DIR:sunshine>/../Resources")
    set(_bundle_launch_agents_dir "$<TARGET_FILE_DIR:sunshine>/../Library/LaunchAgents")
    add_custom_command(TARGET sunshine POST_BUILD
            COMMENT "Copying bundle resources to build tree"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_bundle_resources_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_BINARY_DIR}/assets" "${_bundle_resources_dir}/assets"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_bundle_resources_dir}/scripts"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${CMAKE_SOURCE_DIR}/scripts/macos_install_virtual_speaker.sh"
                    "${_bundle_resources_dir}/scripts/macos_install_virtual_speaker.sh"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${SUNSHINE_SOURCE_ASSETS_DIR}/macos/build/sunshine-enhanced.icns" "${_bundle_resources_dir}/sunshine-enhanced.icns"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${NATIVE_APP_BINARY}" "$<TARGET_FILE_DIR:sunshine>/${NATIVE_APP_EXECUTABLE_NAME}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${NATIVE_APP_STRINGS_DIR}" "${_bundle_resources_dir}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_bundle_launch_agents_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${APPLE_LAUNCH_AGENT_FILE}" "${_bundle_launch_agents_dir}/${PROJECT_FQDN}.plist"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:sunshine>/../Helpers"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "$<TARGET_FILE_DIR:sunshine>/../Helpers/${TOUCH_HELPER_BUNDLE_NAME}.app"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:sunshine_enhanced_touch_helper>"
                    "$<TARGET_FILE_DIR:sunshine>/../Helpers/${TOUCH_HELPER_BUNDLE_NAME}.app"
            COMMAND /usr/bin/codesign --force --sign "${_touch_helper_sign_identity}" --options runtime
                    --identifier "${TOUCH_HELPER_IDENTIFIER}"
                    "$<TARGET_FILE_DIR:sunshine>/../Helpers/${TOUCH_HELPER_BUNDLE_NAME}.app"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_SPEAKER_BUNDLE_NAME}.driver"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:sunshine_enhanced_virtual_speaker>"
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_SPEAKER_BUNDLE_NAME}.driver"
            COMMAND /usr/bin/codesign --force --sign "${_touch_helper_sign_identity}"
                    --identifier "${VIRTUAL_SPEAKER_IDENTIFIER}"
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_SPEAKER_BUNDLE_NAME}.driver"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_MICROPHONE_BUNDLE_NAME}.driver"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:sunshine_enhanced_virtual_microphone>"
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_MICROPHONE_BUNDLE_NAME}.driver"
            COMMAND /usr/bin/codesign --force --sign "${_touch_helper_sign_identity}"
                    --identifier "${VIRTUAL_MICROPHONE_IDENTIFIER}"
                    "$<TARGET_FILE_DIR:sunshine>/../Library/Audio/Plug-Ins/HAL/${VIRTUAL_MICROPHONE_BUNDLE_NAME}.driver"
            ${_sign_build_tree_bundle}
            VERBATIM)

# Tell linker to dynamically load these symbols at runtime, in case they're unavailable:
target_link_options(sunshine PRIVATE -Wl,-U,_CGPreflightScreenCaptureAccess -Wl,-U,_CGRequestScreenCaptureAccess)
