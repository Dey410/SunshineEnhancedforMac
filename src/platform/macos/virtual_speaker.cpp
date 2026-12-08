/**
 * @file src/platform/macos/virtual_speaker.cpp
 * @brief Definitions for the virtual speaker, the "iPad (Sunshine Enhanced)" output device.
 */
// local includes
#include "virtual_speaker.h"

// standard includes
#include <array>
#include <mutex>
#include <thread>
#include <vector>

// local includes
#include "src/platform/macos/av_audio_policy.h"

// The build passes the UIDs from cmake/compile_definitions/macos.cmake, where the driver's names
// are set; unit tests that compile this file alone get the same defaults.
#ifndef VIRTUAL_SPEAKER_BOX_UID
  #define VIRTUAL_SPEAKER_BOX_UID "SunshineEnhancedSpeaker_Box_UID"
#endif
#ifndef VIRTUAL_SPEAKER_DEVICE_UID
  #define VIRTUAL_SPEAKER_DEVICE_UID "SunshineEnhancedSpeaker_UID"
#endif

namespace platf::macos_virtual_speaker {
  namespace {
    constexpr AudioObjectPropertyAddress global(const AudioObjectPropertySelector selector) {
      return {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    }

    constexpr AudioObjectPropertyAddress output(const AudioObjectPropertySelector selector) {
      return {selector, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    }

    template<typename T>
    bool get(const AudioObjectID object, const AudioObjectPropertyAddress &address, T &value) {
      UInt32 size = sizeof(T);
      return object != kAudioObjectUnknown && AudioObjectHasProperty(object, &address) &&
             AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr;
    }

    template<typename T>
    bool set(const AudioObjectID object, const AudioObjectPropertyAddress &address, const T &value) {
      return AudioObjectSetPropertyData(object, &address, 0, nullptr, sizeof(T), &value) == noErr;
    }

    AudioObjectID system_device(const AudioObjectPropertySelector selector) {
      AudioObjectID device = kAudioObjectUnknown;
      get(kAudioObjectSystemObject, global(selector), device);
      return device;
    }

    std::vector<AudioObjectID> devices() {
      const auto address = global(kAudioHardwarePropertyDevices);
      UInt32 size = 0;
      if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr) {
        return {};
      }
      std::vector<AudioObjectID> list(size / sizeof(AudioObjectID));
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, list.data()) != noErr) {
        return {};
      }
      list.resize(size / sizeof(AudioObjectID));
      return list;
    }

    bool has_output(const AudioObjectID device) {
      const auto address = output(kAudioDevicePropertyStreams);
      UInt32 size = 0;
      return AudioObjectGetPropertyDataSize(device, &address, 0, nullptr, &size) == noErr && size > 0;
    }

    std::array<AudioObjectPropertyAddress, 3> volume_addresses() {
      return {
        output(kAudioDevicePropertyVolumeScalar),
        output(kAudioDevicePropertyVolumeDecibels),
        output(kAudioDevicePropertyMute),
      };
    }

    std::mutex speaker_box_mutex;
    int speaker_box_users = 0;
  }  // namespace

  const std::string &box_uid() {
    static const std::string uid {VIRTUAL_SPEAKER_BOX_UID};
    return uid;
  }

  const std::string &device_uid() {
    static const std::string uid {VIRTUAL_SPEAKER_DEVICE_UID};
    return uid;
  }

  AudioObjectID find_box(const std::string &uid) {
    if (uid.empty()) {
      return kAudioObjectUnknown;
    }
    const auto string = CFStringCreateWithCString(kCFAllocatorDefault, uid.c_str(), kCFStringEncodingUTF8);
    if (!string) {
      return kAudioObjectUnknown;
    }
    AudioObjectID box = kAudioObjectUnknown;
    const auto address = global(kAudioHardwarePropertyTranslateUIDToBox);
    UInt32 size = sizeof(box);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(string), &string, &size, &box) != noErr) {
      box = kAudioObjectUnknown;
    }
    CFRelease(string);
    return box;
  }

  bool set_box_acquired(const std::string &uid, const bool acquired) {
    const auto box = find_box(uid);
    if (box == kAudioObjectUnknown) {
      return false;
    }
    const UInt32 value = acquired ? 1 : 0;
    return set(box, global(kAudioBoxPropertyAcquired), value);
  }

  bool wait_for_device(const std::string &uid, const std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (find_device(uid) == kAudioObjectUnknown) {
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds {15});
    }
    return true;
  }

  bool acquire_device() {
    std::lock_guard lock {speaker_box_mutex};
    if (find_device(device_uid()) != kAudioObjectUnknown) {
      // Already visible (either acquired by us or an older static driver); keep ownership tracked
      // if our dynamic box exists.
      if (find_box(box_uid()) != kAudioObjectUnknown) {
        set_box_acquired(box_uid(), true);
        ++speaker_box_users;
        return true;
      }
      return false;
    }
    if (!set_box_acquired(box_uid(), true)) {
      return false;
    }
    if (!wait_for_device(device_uid())) {
      set_box_acquired(box_uid(), false);
      return false;
    }
    ++speaker_box_users;
    return true;
  }

  void release_device() {
    std::lock_guard lock {speaker_box_mutex};
    if (speaker_box_users > 0) {
      --speaker_box_users;
    }
    if (speaker_box_users == 0) {
      set_box_acquired(box_uid(), false);
    }
  }

  AudioObjectID find_device(const std::string &uid) {
    if (uid.empty()) {
      return kAudioObjectUnknown;
    }
    const auto string = CFStringCreateWithCString(kCFAllocatorDefault, uid.c_str(), kCFStringEncodingUTF8);
    if (!string) {
      return kAudioObjectUnknown;
    }
    AudioObjectID device = kAudioObjectUnknown;
    const auto address = global(kAudioHardwarePropertyTranslateUIDToDevice);
    UInt32 size = sizeof(device);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(string), &string, &size, &device) != noErr) {
      device = kAudioObjectUnknown;
    }
    CFRelease(string);
    return device;
  }

  std::string uid_of(const AudioObjectID device) {
    CFStringRef uid = nullptr;
    if (!get(device, global(kAudioDevicePropertyDeviceUID), uid) || !uid) {
      return {};
    }
    std::array<char, 512> buffer {};
    const bool ok = CFStringGetCString(uid, buffer.data(), buffer.size(), kCFStringEncodingUTF8);
    CFRelease(uid);
    return ok ? std::string {buffer.data()} : std::string {};
  }

  std::string default_output_uid() {
    return uid_of(system_device(kAudioHardwarePropertyDefaultOutputDevice));
  }

  std::string fallback_output_uid() {
    std::string fallback;
    for (const auto device : devices()) {
      UInt32 hidden = 0;
      get(device, global(kAudioDevicePropertyIsHidden), hidden);
      const auto uid = uid_of(device);
      if (hidden || uid.empty() || uid == device_uid() || !has_output(device)) {
        continue;
      }
      UInt32 transport = 0;
      get(device, global(kAudioDevicePropertyTransportType), transport);
      if (transport == kAudioDeviceTransportTypeBuiltIn) {
        return uid;
      }
      if (fallback.empty()) {
        fallback = uid;
      }
    }
    return fallback;
  }

  bool set_default_output(const std::string &uid) {
    const auto device = find_device(uid);
    if (device == kAudioObjectUnknown) {
      return false;
    }
    const auto previous = system_device(kAudioHardwarePropertyDefaultOutputDevice);
    const auto alerts = system_device(kAudioHardwarePropertyDefaultSystemOutputDevice);
    if (device != previous && !set(kAudioObjectSystemObject, global(kAudioHardwarePropertyDefaultOutputDevice), device)) {
      return false;
    }
    if (alerts == previous && alerts != device) {
      set(kAudioObjectSystemObject, global(kAudioHardwarePropertyDefaultSystemOutputDevice), device);
    }
    return true;
  }

  gain_follower_t::gain_follower_t(const AudioObjectID device):
      device_ {device} {
    if (device_ == kAudioObjectUnknown) {
      return;
    }
    for (const auto &address : volume_addresses()) {
      AudioObjectAddPropertyListener(device_, &address, changed, this);
    }
    refresh();
  }

  gain_follower_t::~gain_follower_t() {
    if (device_ == kAudioObjectUnknown) {
      return;
    }
    for (const auto &address : volume_addresses()) {
      AudioObjectRemovePropertyListener(device_, &address, changed, this);
    }
  }

  void gain_follower_t::refresh() {
    Float32 scalar = 1.0f;
    Float32 decibels = 0.0f;
    UInt32 muted = 0;
    const bool has_volume = get(device_, output(kAudioDevicePropertyVolumeScalar), scalar) &&
                            get(device_, output(kAudioDevicePropertyVolumeDecibels), decibels);
    get(device_, output(kAudioDevicePropertyMute), muted);
    gain_.store(av_audio_policy::volume_gain(has_volume, scalar, decibels, muted != 0), std::memory_order_relaxed);
  }

  OSStatus gain_follower_t::changed(AudioObjectID, UInt32, const AudioObjectPropertyAddress *, void *self) {
    static_cast<gain_follower_t *>(self)->refresh();
    return noErr;
  }
}  // namespace platf::macos_virtual_speaker
