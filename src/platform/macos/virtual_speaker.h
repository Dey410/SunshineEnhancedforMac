/**
 * @file src/platform/macos/virtual_speaker.h
 * @brief The virtual speaker, the "iPad (Sunshine Enhanced)" output device: finding it, moving the Mac's
 *        output to it and back, and following its volume.
 * @details The driver (built from BlackHole, see cmake/targets/macos.cmake) adds an output-only
 *          device. The host taps what plays through it, so choosing it in the Mac's Sound
 *          settings sends audio to the client, and choosing any other device keeps audio on the
 *          Mac.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <string>

// platform includes
#include <CoreAudio/CoreAudio.h>

namespace platf::macos_virtual_speaker {
  /**
   * @brief The UID of the virtual speaker's AudioBox (present even while the device is hidden).
   * @return The box UID defined by the driver.
   */
  const std::string &box_uid();

  /**
   * @brief The UID of the virtual speaker's device.
   * @return The UID the driver gives its device.
   */
  const std::string &device_uid();

  /**
   * @brief Finds an AudioBox by its UID.
   * @param uid The box's UID.
   * @return The box object, or kAudioObjectUnknown if there is none.
   */
  AudioObjectID find_box(const std::string &uid);

  /**
   * @brief Acquires or releases an AudioBox to dynamically show or hide its virtual audio devices.
   * @param box_uid The box's UID.
   * @param acquired True to publish the devices, false to hide them.
   * @return True if the box was found and updated.
   */
  bool set_box_acquired(const std::string &box_uid, bool acquired);

  /**
   * @brief Waits briefly for a freshly published virtual audio device to appear in Core Audio.
   * @param uid The device's UID.
   * @param timeout Maximum wait duration.
   * @return True if the device became available before timeout.
   */
  bool wait_for_device(const std::string &uid, std::chrono::milliseconds timeout = std::chrono::milliseconds {1500});

  /**
   * @brief Ref-counted acquire of the virtual speaker device for an active stream.
   * @return True if the virtual speaker device is now visible and ready.
   */
  bool acquire_device();

  /**
   * @brief Ref-counted release of the virtual speaker device; hides it once the last user finishes.
   */
  void release_device();

  /**
   * @brief Finds an audio device by its UID.
   * @param uid The device's UID.
   * @return The device, or kAudioObjectUnknown if there is none.
   */
  AudioObjectID find_device(const std::string &uid);

  /**
   * @brief The UID of an audio device.
   * @param device The device.
   * @return Its UID, or empty if it has none.
   */
  std::string uid_of(AudioObjectID device);

  /**
   * @brief The UID of the Mac's default output device.
   * @return The UID, or empty if there is no output device.
   */
  std::string default_output_uid();

  /**
   * @brief The UID of an output device to fall back to when leaving the virtual speaker.
   * @details Prefers the built-in speakers, then any other visible output device.
   * @return The UID, or empty if there is no other output device.
   */
  std::string fallback_output_uid();

  /**
   * @brief Makes a device the default output.
   * @details The alert sound output moves too when it followed the default output, as choosing
   *          a device in the Sound settings does.
   * @param uid The device's UID.
   * @return Whether the device is the default output now.
   */
  bool set_default_output(const std::string &uid);

  /**
   * @brief Follows a device's output volume and mute as a gain to apply to its audio.
   * @details The tap captures the virtual speaker's audio before its volume applies, so the host
   *          applies it, and the Mac's volume keys work while streaming.
   */
  class gain_follower_t {
  public:
    /**
     * @brief Starts following a device.
     * @param device The device; with kAudioObjectUnknown, the gain stays 1.
     */
    explicit gain_follower_t(AudioObjectID device);

    /// Stops following the device.
    ~gain_follower_t();

    gain_follower_t(const gain_follower_t &) = delete;
    gain_follower_t &operator=(const gain_follower_t &) = delete;

    /**
     * @brief The gain the device's volume and mute ask for now.
     * @return The gain, from 0 (silent) to 1 (unchanged).
     */
    float gain() const {
      return gain_.load(std::memory_order_relaxed);
    }

    /// Reads the device's volume and mute again.
    void refresh();

  private:
    static OSStatus changed(AudioObjectID object, UInt32 count, const AudioObjectPropertyAddress *addresses, void *self);

    AudioObjectID device_;
    std::atomic<float> gain_ {1.0f};
  };
}  // namespace platf::macos_virtual_speaker
