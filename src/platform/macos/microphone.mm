/**
 * @file src/platform/macos/microphone.mm
 * @brief Definitions for microphone capture on macOS.
 */
// standard includes
#include <memory>
#include <span>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/av_audio.h"
#include "src/platform/macos/av_audio_policy.h"
#include "src/platform/macos/virtual_speaker.h"

namespace platf {
  using namespace std::literals;

  namespace virtual_speaker = macos_virtual_speaker;

  struct av_mic_t: public mic_t {
    AVAudio *av_audio_capture {};
    std::unique_ptr<virtual_speaker::gain_follower_t> gain;  ///< The virtual speaker's volume, when capturing it.
    double bytes_per_ms = 0;  ///< Ring buffer bytes per millisecond of audio, for reporting lost audio.
    av_audio_policy::loss_reporter_t losses;  ///< Reports audio lost to a full ring buffer.

    ~av_mic_t() override {
      [av_audio_capture release];
    }

    capture_e sample(std::vector<float> &sample_in) override {
      const uint32_t neededBytes = static_cast<uint32_t>(sample_in.size() * sizeof(float));
      uint8_t *dst = reinterpret_cast<uint8_t *>(sample_in.data());

      uint32_t remaining = neededBytes;

      while (remaining > 0) {
        uint32_t avail = 0;
        void *tail = TPCircularBufferTail(&av_audio_capture->audioSampleBuffer, &avail);

        if (avail == 0) {
          // Using 5 second timeout to prevent indefinite hanging
          dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC);
          if (dispatch_semaphore_wait(av_audio_capture->audioSemaphore, timeout) != 0) {
            BOOST_LOG(warning) << "Audio sample timeout - no audio data received within 5 seconds"sv;

            // Fill with silence and return to prevent hanging
            std::fill(sample_in.begin(), sample_in.end(), 0.0f);
            return capture_e::timeout;
          }
          continue;
        }

        const uint32_t toCopy = (avail < remaining) ? avail : remaining;
        std::memcpy(dst, tail, toCopy);

        TPCircularBufferConsume(&av_audio_capture->audioSampleBuffer, toCopy);

        dst += toCopy;
        remaining -= toCopy;
      }

      if (gain) {
        av_audio_policy::apply_gain(std::span<float> {sample_in}, gain->gain());
      }
      const auto dropped_bytes = [av_audio_capture takeDroppedBytes];
      if (const auto lost = losses.add(bytes_per_ms > 0 ? dropped_bytes / bytes_per_ms : 0, std::chrono::steady_clock::now())) {
        BOOST_LOG(warning) << "Lost "sv << static_cast<int>(*lost) << " ms of audio: capture fell behind and the ring buffer filled"sv;
      }
      return capture_e::ok;
    }
  };

  struct macos_audio_control_t: public audio_control_t {
    AVCaptureDevice *audio_capture_device {};
    bool acquired_speaker_ = false;

  public:
    ~macos_audio_control_t() override {
      if (acquired_speaker_) {
        virtual_speaker::release_device();
      }
    }
    /**
     * @brief Moves the Mac's output to the virtual speaker when the stream picks it.
     * @param sink The UID of the device the stream plays through.
     * @return 0 on success, -1 if the output couldn't move.
     */
    int set_sink(const std::string &sink) override {
      if (sink != virtual_speaker::device_uid()) {
        return 0;
      }
      if (!virtual_speaker::set_default_output(sink)) {
        BOOST_LOG(error) << "Couldn't make the virtual speaker the Mac's output"sv;
        return -1;
      }
      BOOST_LOG(info) << "Playing the Mac's audio through the virtual speaker"sv;
      return 0;
    }

    /**
     * @brief Moves the Mac's output back after the stream, unless the user chose another device.
     * @param sink The UID of the output device before the stream.
     * @return 0.
     */
    int restore_sink(const std::string &sink) override {
      if (!av_audio_policy::should_restore_output(virtual_speaker::default_output_uid(), virtual_speaker::device_uid(), sink)) {
        return 0;
      }
      if (virtual_speaker::set_default_output(sink)) {
        BOOST_LOG(info) << "Playing the Mac's audio through "sv << sink << " again"sv;
        return 0;
      }
      const auto fallback = virtual_speaker::fallback_output_uid();
      if (virtual_speaker::set_default_output(fallback)) {
        BOOST_LOG(info) << "Playing the Mac's audio through "sv << fallback << ", as "sv << sink << " is gone"sv;
      } else {
        BOOST_LOG(warning) << "Couldn't move the Mac's output away from the virtual speaker"sv;
      }
      return 0;
    }

    std::unique_ptr<mic_t> microphone(const std::uint8_t *mapping, int channels, std::uint32_t sample_rate, std::uint32_t frame_size, bool continuous_audio, bool host_audio_enabled) override {
      auto mic = std::make_unique<av_mic_t>();
      mic->av_audio_capture = [[AVAudio alloc] init];
      mic->bytes_per_ms = sample_rate * channels * sizeof(float) / 1000.0;

      // Set the host audio enabled flag from the stream configuration
      mic->av_audio_capture.hostAudioEnabled = host_audio_enabled ? YES : NO;
      BOOST_LOG(debug) << "Set hostAudioEnabled to: "sv << (host_audio_enabled ? "YES" : "NO");

      const auto speaker_device = config::audio.sink.empty() ? virtual_speaker::find_device(virtual_speaker::device_uid()) : kAudioObjectUnknown;
      if (speaker_device != kAudioObjectUnknown) {
        // Stream only what plays through the virtual speaker, so the Sound settings choose
        BOOST_LOG(info) << "Streaming the audio that plays through the virtual speaker"sv;
        mic->av_audio_capture.tapDeviceUID = [NSString stringWithUTF8String:virtual_speaker::device_uid().c_str()];
        if ([mic->av_audio_capture setupSystemTap:sample_rate frameSize:frame_size channels:channels]) {
          BOOST_LOG(error) << "Failed to tap the virtual speaker."sv;
          return nullptr;
        }
        mic->gain = std::make_unique<virtual_speaker::gain_follower_t>(speaker_device);
      } else if (config::audio.sink.empty()) {
        // Use macOS system-wide audio tap
        BOOST_LOG(info) << "Using macOS system audio tap for capture."sv;
        BOOST_LOG(info) << "Sample rate: "sv << sample_rate << ", Frame size: "sv << frame_size << ", Channels: "sv << channels;

        if ([mic->av_audio_capture setupSystemTap:sample_rate frameSize:frame_size channels:channels]) {
          BOOST_LOG(error) << "Failed to setup system audio tap."sv;
          return nullptr;
        }
      } else {
        // Use specified macOS audio sink
        const char *audio_sink = config::audio.sink.c_str();
        BOOST_LOG(info) << "Using configured audio sink "sv << audio_sink << " for capture."sv;

        if ((audio_capture_device = [AVAudio findMicrophone:[NSString stringWithUTF8String:audio_sink]]) == nullptr) {
          BOOST_LOG(error) << "opening microphone '"sv << audio_sink << "' failed. Please set a valid input source in the Sunshine config."sv;
          BOOST_LOG(error) << "Available inputs:"sv;

          for (NSString *name in [AVAudio microphoneNames]) {
            BOOST_LOG(error) << "\t"sv << [name UTF8String];
          }

          return nullptr;
        }

        if ([mic->av_audio_capture setupMicrophone:audio_capture_device sampleRate:sample_rate frameSize:frame_size channels:channels]) {
          BOOST_LOG(error) << "Failed to setup microphone."sv;
          return nullptr;
        }
      }

      return mic;
    }

    /**
     * @brief Whether an output device is connected.
     * @param sink The device's UID; empty means the default output.
     * @return Whether it can be played through.
     */
    bool is_sink_available(const std::string &sink) override {
      return sink.empty() || virtual_speaker::find_device(sink) != kAudioObjectUnknown;
    }

    /**
     * @brief The Mac's output now, and the virtual speaker when it is installed.
     * @details With the virtual speaker as the null sink, a stream that doesn't play audio on the
     *          host moves the Mac's output to it, and moves it back when the stream ends.
     * @return The sinks.
     */
    std::optional<sink_t> sink_info() override {
      if (config::audio.sink.empty() && !acquired_speaker_) {
        acquired_speaker_ = virtual_speaker::acquire_device();
      }
      sink_t sink;
      sink.host = av_audio_policy::host_output(virtual_speaker::default_output_uid(), virtual_speaker::device_uid(), virtual_speaker::fallback_output_uid());
      if (virtual_speaker::find_device(virtual_speaker::device_uid()) != kAudioObjectUnknown) {
        const auto &uid = virtual_speaker::device_uid();
        sink.null = sink_t::null_t {uid, uid, uid};
      }
      return sink;
    }
  };

  std::unique_ptr<audio_control_t> audio_control() {
    return std::make_unique<macos_audio_control_t>();
  }
}  // namespace platf
