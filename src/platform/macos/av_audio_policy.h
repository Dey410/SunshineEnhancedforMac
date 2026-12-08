/**
 * @file src/platform/macos/av_audio_policy.h
 * @brief CoreAudio-independent buffer and converter policy.
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace platf::av_audio_policy {
  /**
   * @brief Frames of audio the capture ring buffer holds: 200 ms at 48 kHz.
   * @details The capture thread can run well over 100 ms late under load, and a write into a full
   *          ring loses the whole write, so the ring is sized for the capture thread's stalls
   *          rather than for one packet. It adds no latency: the capture thread drains the ring as
   *          audio arrives.
   */
  constexpr std::uint32_t ring_frames = 9600;

  /**
   * @brief The capture ring buffer's size.
   *
   * @param channels Channels per frame.
   * @return Bytes for ring_frames frames of 32-bit float samples.
   */
  std::size_t ring_buffer_bytes(std::uint32_t channels);

  /**
   * @brief Adds up audio lost to a full ring buffer, and says when to report it, at most every
   *        interval, so a steady loss doesn't flood the log.
   */
  class loss_reporter_t {
  public:
    /**
     * @brief Makes a reporter.
     *
     * @param interval The least time between reports.
     */
    explicit loss_reporter_t(std::chrono::steady_clock::duration interval = std::chrono::seconds {10}):
        _interval {interval} {
    }

    /**
     * @brief Adds lost audio.
     *
     * @param lost_ms Audio lost since the last call, in milliseconds.
     * @param now The current time.
     * @return The audio lost since the last report, when it is time to report it.
     */
    std::optional<double> add(double lost_ms, std::chrono::steady_clock::time_point now);

  private:
    std::chrono::steady_clock::duration _interval;
    std::chrono::steady_clock::time_point _last_report {};
    double _pending_ms = 0;
  };

  struct converter_input_t {
    float *data = nullptr;
    std::uint32_t total_frames = 0;
    std::uint32_t provided_frames = 0;
    std::uint32_t channels = 0;
  };

  struct converter_chunk_t {
    float *data = nullptr;
    std::uint32_t frames = 0;
    std::uint32_t channels = 0;
    std::size_t bytes() const;
  };

  converter_chunk_t next_converter_chunk(converter_input_t &input, std::uint32_t requested_frames);

  /**
   * @brief The gain an output device's volume control asks for.
   * @details The virtual speaker is tapped before its volume applies, so the host applies it.
   *
   * @param has_volume Whether the device has a volume control.
   * @param scalar The volume slider's position, from 0 to 1.
   * @param decibels The volume in decibels, at most 0.
   * @param muted Whether the device is muted.
   * @return The gain, from 0 (silent) to 1 (unchanged).
   */
  float volume_gain(bool has_volume, float scalar, float decibels, bool muted);

  /**
   * @brief Scales samples by a gain.
   *
   * @param samples The samples to scale in place.
   * @param gain The gain, from 0 to 1; a gain of 1 leaves them unchanged.
   */
  void apply_gain(std::span<float> samples, float gain);

  /**
   * @brief Whether ending a stream should move the Mac's output back from the virtual speaker.
   * @details Only an output the stream chose is moved back: if the user picked another device
   *          while streaming, that choice stays.
   *
   * @param current The UID of the default output now.
   * @param speaker The UID of the virtual speaker.
   * @param saved The UID of the default output before the stream.
   * @return Whether to make saved the default output again.
   */
  bool should_restore_output(const std::string &current, const std::string &speaker, const std::string &saved);

  /**
   * @brief The output a stream counts as the Mac's own, to move back to when it ends.
   * @details When the virtual speaker is already the output, such as after macOS picked it when
   *          the driver was installed, the stream ends on another device, or the Mac stays silent.
   *
   * @param current The UID of the default output now.
   * @param speaker The UID of the virtual speaker.
   * @param fallback The UID of another output device, such as the built-in speakers.
   * @return current, or fallback when current is the virtual speaker.
   */
  std::string host_output(const std::string &current, const std::string &speaker, const std::string &fallback);

  class buffer_t {
  public:
    void initialize(std::uint32_t channels);
    void cleanup();
    bool initialized() const;
    std::size_t capacity() const;
    std::size_t available() const;
    void append(std::span<const float> samples);
    const std::vector<float> &samples() const;

  private:
    bool _initialized = false;
    std::size_t _capacity_bytes = 0;
    std::vector<float> _samples;
  };
}  // namespace platf::av_audio_policy
