# macos specific compile definitions

add_compile_definitions(SUNSHINE_PLATFORM="macos")

set(MACOS_BUNDLE_NAME "Sunshine Enhanced for Mac")
set(MACOS_DEVICE_BRAND "Sunshine Enhanced")

# Bundle layout for macOS app builds
set(SUNSHINE_ASSETS_DIR "${MACOS_BUNDLE_NAME}.app/Contents/Resources/assets")
set(SUNSHINE_ASSETS_DIR_DEF "../Resources/assets")

set(MACOS_LINK_DIRECTORIES
        /opt/homebrew/lib
        /opt/local/lib
        /usr/local/lib)

foreach(dir ${MACOS_LINK_DIRECTORIES})
    # Honor CMAKE_IGNORE_PREFIX_PATH (e.g. /opt/local) so a stale package manager's
    # libraries can't shadow the SDK's by bare name (-lcurl, -liconv).
    get_filename_component(_prefix "${dir}" DIRECTORY)
    if(EXISTS ${dir} AND NOT _prefix IN_LIST CMAKE_IGNORE_PREFIX_PATH)
        link_directories(${dir})
    endif()
endforeach()

if(NOT BOOST_USE_STATIC AND NOT FETCH_CONTENT_BOOST_USED)
    ADD_DEFINITIONS(-DBOOST_LOG_DYN_LINK)
endif()

list(APPEND SUNSHINE_EXTERNAL_LIBRARIES
        ZLIB::ZLIB
        ${APP_KIT_LIBRARY}
        ${APP_SERVICES_LIBRARY}
        ${AUDIO_TOOLBOX_LIBRARY}
        ${AUDIO_UNIT_LIBRARY}
        ${AV_FOUNDATION_LIBRARY}
        ${CARBON_LIBRARY}
        ${CORE_AUDIO_LIBRARY}
        ${CORE_MEDIA_LIBRARY}
        ${CORE_VIDEO_LIBRARY}
        ${FOUNDATION_LIBRARY}
        ${IO_KIT_LIBRARY}
        ${QUARTZ_CORE_LIBRARY}
        ${SCREEN_CAPTURE_KIT_LIBRARY}
        ${SECURITY_LIBRARY}
        ${SERVICE_MANAGEMENT_LIBRARY}
        ${VIDEO_TOOLBOX_LIBRARY})

set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/src/platform/macos/permissions.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/quit_handler.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/sc_video.m"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touch_feedback.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_display.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/vt_encoder.mm"
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

# The touch helper (tools/macos_touch_helper) owns the macOS 27 virtual touchscreen. Its code
# signing identifier is fixed here, not taken from anyone's App ID: the signing script signs it
# with this identifier whatever bundle id the signer's provisioning profile names.
set(TOUCH_HELPER_IDENTIFIER "${PROJECT_FQDN}.touch-helper")
set(TOUCH_HELPER_BUNDLE_NAME "${CMAKE_PROJECT_NAME}Touch")
set(TOUCH_HELPER_EXECUTABLE_NAME "${CMAKE_PROJECT_NAME}Touch")
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen.cpp" PROPERTIES COMPILE_DEFINITIONS
        "TOUCH_HELPER_IDENTIFIER=\"${TOUCH_HELPER_IDENTIFIER}\";TOUCH_HELPER_BUNDLE_NAME=\"${TOUCH_HELPER_BUNDLE_NAME}\";TOUCH_HELPER_EXECUTABLE_NAME=\"${TOUCH_HELPER_EXECUTABLE_NAME}\"")

# The virtual speaker: a Core Audio driver, built from BlackHole, that adds an output device named
# "iPad (Sunshine Enhanced)". The host streams only what plays through it, so the Mac's Sound settings
# decide where audio goes. The driver derives the device's UID from its driver name.
set(VIRTUAL_SPEAKER_IDENTIFIER "${PROJECT_FQDN}.virtual-speaker")
set(VIRTUAL_SPEAKER_BUNDLE_NAME "${CMAKE_PROJECT_NAME}Speaker")
set(VIRTUAL_SPEAKER_DEVICE_NAME "iPad (${MACOS_DEVICE_BRAND})")
set(VIRTUAL_SPEAKER_BOX_UID "${VIRTUAL_SPEAKER_BUNDLE_NAME}_Box_UID")
set(VIRTUAL_SPEAKER_DEVICE_UID "${VIRTUAL_SPEAKER_BUNDLE_NAME}_UID")
set(VIRTUAL_SPEAKER_FACTORY_UUID "C299FE1F-8B71-40F1-9228-29AE69DFFE9A")
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_speaker.cpp" PROPERTIES COMPILE_DEFINITIONS
        "VIRTUAL_SPEAKER_BOX_UID=\"${VIRTUAL_SPEAKER_BOX_UID}\";VIRTUAL_SPEAKER_DEVICE_UID=\"${VIRTUAL_SPEAKER_DEVICE_UID}\"")

# The virtual microphone: a second BlackHole driver. Its visible device, "iPad Microphone
# (Sunshine Enhanced)", is input only; its hidden mirror device is output only and shares the visible
# device's buffer, so what the host plays into the mirror is what apps record from the microphone.
set(VIRTUAL_MICROPHONE_IDENTIFIER "${PROJECT_FQDN}.virtual-microphone")
set(VIRTUAL_MICROPHONE_BUNDLE_NAME "${CMAKE_PROJECT_NAME}Microphone")
set(VIRTUAL_MICROPHONE_DEVICE_NAME "iPad Microphone (${MACOS_DEVICE_BRAND})")
set(VIRTUAL_MICROPHONE_BOX_UID "${VIRTUAL_MICROPHONE_BUNDLE_NAME}_Box_UID")
set(VIRTUAL_MICROPHONE_DEVICE_UID "${VIRTUAL_MICROPHONE_BUNDLE_NAME}_UID")
set(VIRTUAL_MICROPHONE_MIRROR_UID "${VIRTUAL_MICROPHONE_BUNDLE_NAME}_2_UID")
set(VIRTUAL_MICROPHONE_FACTORY_UUID "ADD42E6C-C518-45AC-BC8C-F82F55345626")
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_microphone.cpp" PROPERTIES COMPILE_DEFINITIONS
        "VIRTUAL_MICROPHONE_BOX_UID=\"${VIRTUAL_MICROPHONE_BOX_UID}\";VIRTUAL_MICROPHONE_DEVICE_UID=\"${VIRTUAL_MICROPHONE_DEVICE_UID}\";VIRTUAL_MICROPHONE_MIRROR_UID=\"${VIRTUAL_MICROPHONE_MIRROR_UID}\"")

# The native app, Sunshine Enhanced for Mac, is the bundle's main executable: a SwiftUI app that
# starts this project's binary (Contents/MacOS/${MACOS_BUNDLE_NAME}) as its child process.
# SwiftPM builds it into NATIVE_APP_SCRATCH_DIR, and its strings compile into NATIVE_APP_STRINGS_DIR,
# for cmake/targets/macos.cmake to copy into the build tree and cmake/packaging/macos.cmake to install.
set(NATIVE_APP_EXECUTABLE_NAME "SunshineEnhanced")
set(NATIVE_APP_PACKAGE_DIR "${CMAKE_SOURCE_DIR}/macos/SunshineEnhanced")
set(NATIVE_APP_SCRATCH_DIR "${CMAKE_BINARY_DIR}/native_app")
set(NATIVE_APP_BINARY "${NATIVE_APP_SCRATCH_DIR}/release/${NATIVE_APP_EXECUTABLE_NAME}")
set(NATIVE_APP_STRINGS_DIR "${CMAKE_BINARY_DIR}/native_app_strings")
set(NATIVE_APP_LANGUAGES "en" "zh-Hans")

set(APPLE_PLIST_TEMPLATE "${SUNSHINE_SOURCE_ASSETS_DIR}/macos/build/Info.plist.in")
set(APPLE_PLIST_FILE "${CMAKE_BINARY_DIR}/Info.plist")
configure_file("${APPLE_PLIST_TEMPLATE}" "${APPLE_PLIST_FILE}" @ONLY)

# The launchd agent behind the menu bar's Open at Login. SMAppService looks it up by file name.
set(APPLE_LAUNCH_AGENT_FILE "${CMAKE_BINARY_DIR}/${PROJECT_FQDN}.plist")
configure_file("${SUNSHINE_SOURCE_ASSETS_DIR}/macos/build/LaunchAgent.plist.in" "${APPLE_LAUNCH_AGENT_FILE}" @ONLY)

set(PLATFORM_TARGET_FILES
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_audio.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_audio.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_audio_policy.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_audio_policy.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_img_t.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_video.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/av_video.m"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/connection_path.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/connection_path.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/display.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/display_off.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/display_off.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/display_policy.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/display_policy.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/frame_pacer.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/input.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/microphone.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/misc.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/misc.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/native_host.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/native_host.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/host_stats.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/nv12_zero_device.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/nv12_zero_device.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/permissions.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/permissions.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/publish.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/quit_handler.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/quit_handler.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/sc_video.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/sc_video.m"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/text_input_policy.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/text_input_policy.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touch_feedback.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touch_feedback.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touch_gesture.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touch_gesture.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen_policy.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/touchscreen_policy.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_display.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_display.mm"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_speaker.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_speaker.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/vt_encoder.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/vt_encoder.mm"
        "${CMAKE_SOURCE_DIR}/third-party/TPCircularBuffer/TPCircularBuffer.c"
        "${CMAKE_SOURCE_DIR}/third-party/TPCircularBuffer/TPCircularBuffer.h"
        ${APPLE_PLIST_FILE})

if(SUNSHINE_ENABLE_TRAY)
    list(APPEND SUNSHINE_EXTERNAL_LIBRARIES
            ${COCOA})
    # Used instead of third-party/tray/src/tray_darwin.m, which exits the process from tray_exit()
    # and calls AppKit off the main thread (see the file header).
    set_source_files_properties("${CMAKE_SOURCE_DIR}/src/platform/macos/tray.mm"
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    list(APPEND PLATFORM_TARGET_FILES
            "${CMAKE_SOURCE_DIR}/src/platform/macos/tray.mm")
endif()

list(APPEND PLATFORM_TARGET_FILES "${CMAKE_SOURCE_DIR}/src/platform/macos/managed_app_focus.mm")

# VoidLink's wired streaming reaches iPads through macOS's usbmuxd.
list(APPEND PLATFORM_TARGET_FILES
        "${CMAKE_SOURCE_DIR}/src/usb_stream_tunnel.cpp"
        "${CMAKE_SOURCE_DIR}/src/usb_stream_tunnel.h")

# Clients' microphones play into the virtual microphone.
list(APPEND PLATFORM_TARGET_FILES
        "${CMAKE_SOURCE_DIR}/src/mic_stream.cpp"
        "${CMAKE_SOURCE_DIR}/src/mic_stream.h"
        "${CMAKE_SOURCE_DIR}/src/mic_stream_policy.cpp"
        "${CMAKE_SOURCE_DIR}/src/mic_stream_policy.h"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_microphone.cpp"
        "${CMAKE_SOURCE_DIR}/src/platform/macos/virtual_microphone.h")
