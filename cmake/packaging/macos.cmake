# macos specific packaging

# .app build
set(APPLE_CODESIGN_IDENTITY "" CACHE STRING "Codesign identity, e.g. 'Developer ID Application: Name (TEAMID)'")

    # Always sign the packaged app: Apple silicon kills code without a signature, and bundling the
    # libraries breaks the ones the linker made.
    set(_package_sign_identity "${APPLE_CODESIGN_IDENTITY}")
    if(NOT _package_sign_identity)
        set(_package_sign_identity "-")
    endif()

    # Hardened runtime and timestamps only matter for notarization, which needs a Developer ID.
    # Ad-hoc ("-") and self-signed identities carry no Team ID, so hardened runtime's library
    # validation would refuse to load the bundled dylibs.
    if(APPLE_CODESIGN_IDENTITY MATCHES "^Developer ID Application")
        set(_codesign_extra_args "--timestamp --options=runtime")
        # The hardened runtime needs entitlements for audio capture.
        set(_codesign_app_args "--entitlements \"${SUNSHINE_SOURCE_ASSETS_DIR}/macos/build/entitlements.plist\"")
    else()
        set(_codesign_extra_args "")
        set(_codesign_app_args "")
    endif()

    # Build an .app
    set(CMAKE_MACOSX_BUNDLE YES)

    set(MAC_BUNDLE_NAME "${MACOS_BUNDLE_NAME}.app")
    set(MAC_BUNDLE_CONTENTS "${MAC_BUNDLE_NAME}/Contents")
    set(MAC_BUNDLE_RESOURCES "${MAC_BUNDLE_CONTENTS}/Resources")

    install(TARGETS sunshine
        BUNDLE DESTINATION .
        COMPONENT Runtime)

    install(FILES "${APPLE_PLIST_FILE}"
            DESTINATION "${MAC_BUNDLE_CONTENTS}"
            COMPONENT Runtime)

    # The native app, the bundle's main executable, and its strings; cmake/targets/macos.cmake builds them.
    install(PROGRAMS "${NATIVE_APP_BINARY}"
            DESTINATION "${MAC_BUNDLE_CONTENTS}/MacOS"
            COMPONENT Runtime)
    install(DIRECTORY "${NATIVE_APP_STRINGS_DIR}/"
            DESTINATION "${MAC_BUNDLE_RESOURCES}"
            COMPONENT Runtime)

    # The touch helper. Release builds sign it with the host's identity and no HID entitlement,
    # so it stays inert and touch is emulated; see docs/macos_touch.md to enable it.
    install(TARGETS sunshine_enhanced_touch_helper
        BUNDLE DESTINATION "${MAC_BUNDLE_CONTENTS}/Helpers"
        COMPONENT Runtime)

    # The virtual speaker and microphone drivers, for scripts/macos_install_virtual_speaker.sh to install.
    install(TARGETS sunshine_enhanced_virtual_speaker sunshine_enhanced_virtual_microphone
        LIBRARY DESTINATION "${MAC_BUNDLE_CONTENTS}/Library/Audio/Plug-Ins/HAL"
        COMPONENT Runtime)

    install(PROGRAMS "${PROJECT_SOURCE_DIR}/scripts/macos_install_virtual_speaker.sh"
            DESTINATION "${MAC_BUNDLE_RESOURCES}/scripts"
            COMPONENT Runtime)

    install(FILES "${PROJECT_SOURCE_DIR}/src_assets/macos/build/sunshine-enhanced.icns"
            DESTINATION "${MAC_BUNDLE_RESOURCES}"
            COMPONENT Runtime)

    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/NOTICE"
            DESTINATION "${MAC_BUNDLE_RESOURCES}"
            COMPONENT Runtime)

    install(FILES "${APPLE_LAUNCH_AGENT_FILE}"
            DESTINATION "${MAC_BUNDLE_CONTENTS}/Library/LaunchAgents"
            COMPONENT Runtime)

    # macOS-specific assets (apps.json, etc.)
    install(DIRECTORY "${SUNSHINE_SOURCE_ASSETS_DIR}/macos/assets/"
            DESTINATION "${MAC_BUNDLE_RESOURCES}/assets"
            COMPONENT Runtime
            PATTERN ".DS_Store" EXCLUDE
            PATTERN "._*" EXCLUDE)

    # copy assets to build directory, for running the build-tree .app without install
    file(COPY "${SUNSHINE_SOURCE_ASSETS_DIR}/macos/assets/"
         DESTINATION "${CMAKE_BINARY_DIR}/assets")

    # Search the linked dylibs' directories too: fixup_bundle can't follow the @rpath a library
    # loads its own dependencies through, such as Homebrew's libwebp loading libsharpyuv.
    set(_bundle_library_dirs "")
    foreach(_library IN LISTS SUNSHINE_EXTERNAL_LIBRARIES)
        if(IS_ABSOLUTE "${_library}" AND _library MATCHES "\\.dylib$")
            get_filename_component(_library_dir "${_library}" DIRECTORY)
            list(APPEND _bundle_library_dirs "${_library_dir}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _bundle_library_dirs)

    # Pull in non-system dylibs for a self-contained .app
    install(CODE "
        set(_app \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${MACOS_BUNDLE_NAME}.app\")

        message(STATUS \"Running fixup_bundle for: \${_app}\")
        include(BundleUtilities)
        set(BU_CHMOD_BUNDLE_ITEMS TRUE)
        fixup_bundle(\"\${_app}\" \"\" \"${_bundle_library_dirs}\")

        # Remove Finder/resource-fork metadata that breaks codesign.
        execute_process(COMMAND /usr/bin/xattr -rc \"\${_app}\")

        message(STATUS \"removing any existing signatures\")
        execute_process(COMMAND /usr/bin/codesign
            --remove-signature --force --deep
            \"\${_app}\"
            RESULT_VARIABLE rc
        )
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR \"codesign failed to remove existing signatures\")
        endif()

        # Debug symbols hold the source paths, and with them the builder's user name.
        execute_process(COMMAND /usr/bin/strip -S
            \"\${_app}/Contents/MacOS/${NATIVE_APP_EXECUTABLE_NAME}\"
            \"\${_app}/Contents/MacOS/${MACOS_BUNDLE_NAME}\"
            RESULT_VARIABLE rc_strip
        )
        if(NOT rc_strip EQUAL 0)
            message(FATAL_ERROR \"strip failed\")
        endif()

        # Sign anything inside Contents/Frameworks
        set(_fw_dir \"\${_app}/Contents/Frameworks\")
        if(EXISTS \"\${_fw_dir}\")
            file(GLOB_RECURSE _sign_items
                \"\${_fw_dir}/*.framework\"
                \"\${_fw_dir}/*.dylib\"
            )

            foreach(item IN LISTS _sign_items)
                execute_process(COMMAND /usr/bin/codesign --verbose=2
                    --sign \"${_package_sign_identity}\" \"\${item}\"
                    --force ${_codesign_extra_args}
                    RESULT_VARIABLE rc2
                )
                if(NOT rc2 EQUAL 0)
                    message(FATAL_ERROR \"codesign failed while signing library: \${item}\")
                endif()
            endforeach()
        endif()

        # Sign the touch helper before the app that contains it, with its fixed identifier.
        set(_helper \"\${_app}/Contents/Helpers/${TOUCH_HELPER_BUNDLE_NAME}.app\")
        if(EXISTS \"\${_helper}\")
            execute_process(COMMAND /usr/bin/codesign --verbose=2
                --sign \"${_package_sign_identity}\" \"\${_helper}\"
                --identifier \"${TOUCH_HELPER_IDENTIFIER}\"
                --force ${_codesign_extra_args}
                RESULT_VARIABLE rc_helper
            )
            if(NOT rc_helper EQUAL 0)
                message(FATAL_ERROR \"codesign failed while signing the touch helper\")
            endif()
        endif()

        # Sign the virtual speaker driver before the app that contains it.
        set(_speaker \"\${_app}/Contents/Library/Audio/Plug-Ins/HAL/${VIRTUAL_SPEAKER_BUNDLE_NAME}.driver\")
        if(EXISTS \"\${_speaker}\")
            execute_process(COMMAND /usr/bin/codesign --verbose=2
                --sign \"${_package_sign_identity}\" \"\${_speaker}\"
                --identifier \"${VIRTUAL_SPEAKER_IDENTIFIER}\"
                --force ${_codesign_extra_args}
                RESULT_VARIABLE rc_speaker
            )
            if(NOT rc_speaker EQUAL 0)
                message(FATAL_ERROR \"codesign failed while signing the virtual speaker driver\")
            endif()
        endif()

        # Sign the virtual microphone driver before the app that contains it.
        set(_microphone \"\${_app}/Contents/Library/Audio/Plug-Ins/HAL/${VIRTUAL_MICROPHONE_BUNDLE_NAME}.driver\")
        if(EXISTS \"\${_microphone}\")
            execute_process(COMMAND /usr/bin/codesign --verbose=2
                --sign \"${_package_sign_identity}\" \"\${_microphone}\"
                --identifier \"${VIRTUAL_MICROPHONE_IDENTIFIER}\"
                --force ${_codesign_extra_args}
                RESULT_VARIABLE rc_microphone
            )
            if(NOT rc_microphone EQUAL 0)
                message(FATAL_ERROR \"codesign failed while signing the virtual microphone driver\")
            endif()
        endif()

        # Sign the service before the app that starts it, with the app's identifier, so that the
        # privacy permissions granted to the app also cover it.
        execute_process(COMMAND /usr/bin/codesign --verbose=2
            --sign \"${_package_sign_identity}\" \"\${_app}/Contents/MacOS/${MACOS_BUNDLE_NAME}\"
            --identifier \"${PROJECT_FQDN}\"
            --force ${_codesign_extra_args} ${_codesign_app_args}
            RESULT_VARIABLE rc_service
        )
        if(NOT rc_service EQUAL 0)
            message(FATAL_ERROR \"codesign failed while signing the service\")
        endif()

        # Sign the app last
        execute_process(COMMAND /usr/bin/codesign --verbose=2
            --sign \"${_package_sign_identity}\" \"\${_app}\"
            --force ${_codesign_extra_args} ${_codesign_app_args}
            RESULT_VARIABLE rc3
        )
        if(NOT rc3 EQUAL 0)
            message(FATAL_ERROR \"codesign failed while signing .app\")
        endif()

        # Verify
        execute_process(COMMAND /usr/bin/codesign --verify --deep --strict --verbose=2 \"\${_app}\"
            RESULT_VARIABLE rc4
        )
        if(NOT rc4 EQUAL 0)
            message(FATAL_ERROR \"codesign --verify failed\")
        endif()
    " COMPONENT Runtime)

    # DragNDrop
    set(CPACK_BUNDLE_NAME "${MACOS_BUNDLE_NAME}")
    set(CPACK_BUNDLE_PLIST "${APPLE_PLIST_FILE}")
    set(CPACK_BUNDLE_ICON "${PROJECT_SOURCE_DIR}/src_assets/macos/build/sunshine-enhanced.icns")
    set(CPACK_PACKAGE_ICON "${CPACK_BUNDLE_ICON}")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/")
    set(CPACK_DMG_VOLUME_NAME "${MACOS_BUNDLE_NAME}")
    # The app carries the license; don't make people agree to it before the disk image opens.
    set(CPACK_DMG_SLA_USE_RESOURCE_FILE_LICENSE OFF)
    set(CPACK_DMG_DS_STORE_SETUP_SCRIPT "${PROJECT_SOURCE_DIR}/src_assets/macos/build/dmg-finder-layout.applescript")
