/**
 * @file src/platform/macos/virtual_microphone.h
 * @brief The virtual microphone, the "iPad Microphone (Sunshine Enhanced)" input device: finding it,
 *        playing a client's microphone into it, and moving the Mac's input to it and back.
 * @details The driver (built from BlackHole, see cmake/targets/macos.cmake) adds two devices that
 *          share one buffer: the visible input-only microphone, and a hidden output-only mirror.
 *          What the host plays into the mirror, apps record from the microphone.
 */
#pragma once

// standard includes
#include <memory>
#include <string>

// local includes
#include "src/mic_stream.h"

namespace platf::macos_virtual_microphone {
  /**
   * @brief The UID of the virtual microphone's AudioBox (present even while hidden).
   * @return The box UID defined by the driver.
   */
  const std::string &box_uid();

  /**
   * @brief The UID of the virtual microphone's input device.
   * @return The UID the driver gives the device apps record from.
   */
  const std::string &device_uid();

  /**
   * @brief The UID of the virtual microphone's hidden output device.
   * @return The UID the driver gives the device the host plays into.
   */
  const std::string &mirror_uid();

  /**
   * @brief Whether the driver is installed.
   * @return Whether both of its devices exist.
   */
  bool installed();

  /**
   * @brief The UID of the Mac's default input device.
   * @return The UID, or empty if there is no input device.
   */
  std::string default_input_uid();

  /**
   * @brief Makes a device the default input.
   * @param uid The device's UID.
   * @return Whether the device is the default input now.
   */
  bool set_default_input(const std::string &uid);

  /**
   * @brief Plays a playout buffer into the virtual microphone, and makes it the Mac's input.
   * @details When the sink closes, the input moves back to the device it replaced, unless the
   *          user chose another device meanwhile.
   * @param playout The buffer to play; it must outlive the sink.
   * @return The sink, or null if the driver isn't installed or the mirror couldn't play.
   */
  std::unique_ptr<mic_stream::sink_t> open_output(mic_stream_policy::playout_t &playout);
}  // namespace platf::macos_virtual_microphone
