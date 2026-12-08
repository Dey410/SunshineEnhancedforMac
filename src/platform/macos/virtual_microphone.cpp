/**
 * @file src/platform/macos/virtual_microphone.cpp
 * @brief Definitions for the virtual microphone, the "iPad Microphone (Sunshine Enhanced)" input device.
 */
// local includes
#include "virtual_microphone.h"

// standard includes
#include <algorithm>
#include <mutex>
#include <string_view>

// platform includes
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

// local includes
#include "src/logging.h"
#include "src/platform/macos/av_audio_policy.h"
#include "src/platform/macos/virtual_speaker.h"

// The build passes the UIDs from cmake/compile_definitions/macos.cmake, where the driver's names
// are set; unit tests that compile this file alone get the same defaults.
#ifndef VIRTUAL_MICROPHONE_BOX_UID
  #define VIRTUAL_MICROPHONE_BOX_UID "SunshineEnhancedMicrophone_Box_UID"
#endif
#ifndef VIRTUAL_MICROPHONE_DEVICE_UID
  #define VIRTUAL_MICROPHONE_DEVICE_UID "SunshineEnhancedMicrophone_UID"
#endif
#ifndef VIRTUAL_MICROPHONE_MIRROR_UID
  #define VIRTUAL_MICROPHONE_MIRROR_UID "SunshineEnhancedMicrophone_2_UID"
#endif

using namespace std::literals;

namespace platf::macos_virtual_microphone {
  namespace {
    constexpr AudioObjectPropertyAddress default_input_address {
      kAudioHardwarePropertyDefaultInputDevice,
      kAudioObjectPropertyScopeGlobal,
      kAudioObjectPropertyElementMain,
    };

    AudioObjectID default_input() {
      AudioObjectID device = kAudioObjectUnknown;
      UInt32 size = sizeof(device);
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &default_input_address, 0, nullptr, &size, &device) != noErr) {
        return kAudioObjectUnknown;
      }
      return device;
    }

    std::mutex mic_box_mutex;
    int mic_box_users = 0;

    bool acquire_mic_box() {
      std::lock_guard lock {mic_box_mutex};
      if (macos_virtual_speaker::find_device(device_uid()) != kAudioObjectUnknown &&
          macos_virtual_speaker::find_device(mirror_uid()) != kAudioObjectUnknown) {
        if (macos_virtual_speaker::find_box(box_uid()) != kAudioObjectUnknown) {
          macos_virtual_speaker::set_box_acquired(box_uid(), true);
          ++mic_box_users;
          return true;
        }
        return false;
      }
      if (!macos_virtual_speaker::set_box_acquired(box_uid(), true)) {
        return false;
      }
      const bool ready = macos_virtual_speaker::wait_for_device(device_uid()) &&
                         macos_virtual_speaker::wait_for_device(mirror_uid());
      if (!ready) {
        macos_virtual_speaker::set_box_acquired(box_uid(), false);
        return false;
      }
      ++mic_box_users;
      return true;
    }

    void release_mic_box() {
      std::lock_guard lock {mic_box_mutex};
      if (mic_box_users > 0) {
        --mic_box_users;
      }
      if (mic_box_users == 0) {
        macos_virtual_speaker::set_box_acquired(box_uid(), false);
      }
    }

    /// Plays a playout buffer into the mirror while it lives, and holds the Mac's input on the microphone.
    class output_t: public mic_stream::sink_t {
    public:
      explicit output_t(mic_stream_policy::playout_t &playout, const bool acquired_box):
          playout_ {playout},
          acquired_box_ {acquired_box} {
      }

      ~output_t() override {
        if (unit_) {
          AudioOutputUnitStop(unit_);
          AudioUnitUninitialize(unit_);
          AudioComponentInstanceDispose(unit_);
        }
        if (switched_ && !saved_input_.empty() && av_audio_policy::should_restore_output(default_input_uid(), device_uid(), saved_input_)) {
          if (set_default_input(saved_input_)) {
            BOOST_LOG(info) << "Microphone: the Mac records from "sv << saved_input_ << " again"sv;
          } else {
            BOOST_LOG(warning) << "Microphone: couldn't move the Mac's input back to "sv << saved_input_;
          }
        }
        if (acquired_box_) {
          release_mic_box();
        }
      }

      output_t(const output_t &) = delete;
      output_t &operator=(const output_t &) = delete;

      bool start(const AudioObjectID mirror) {
        AudioComponentDescription description {kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
        const auto component = AudioComponentFindNext(nullptr, &description);
        if (!component || AudioComponentInstanceNew(component, &unit_) != noErr) {
          unit_ = nullptr;
          return fail("no audio output unit"sv, noErr);
        }
        if (const auto status = AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &mirror, sizeof(mirror)); status != noErr) {
          return fail("couldn't choose the mirror device"sv, status);
        }
        AudioStreamBasicDescription format {};
        format.mSampleRate = mic_stream_policy::sample_rate;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
        format.mBytesPerPacket = sizeof(float);
        format.mFramesPerPacket = 1;
        format.mBytesPerFrame = sizeof(float);
        format.mChannelsPerFrame = 1;
        format.mBitsPerChannel = 32;
        if (const auto status = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format)); status != noErr) {
          return fail("couldn't set the audio format"sv, status);
        }
        AURenderCallbackStruct callback {render, this};
        if (const auto status = AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof(callback)); status != noErr) {
          return fail("couldn't set the render callback"sv, status);
        }
        if (const auto status = AudioUnitInitialize(unit_); status != noErr) {
          return fail("couldn't initialize the audio output unit"sv, status);
        }
        if (const auto status = AudioOutputUnitStart(unit_); status != noErr) {
          return fail("couldn't start the audio output unit"sv, status);
        }

        saved_input_ = default_input_uid();
        if (saved_input_ == device_uid()) {
          return true;
        }
        switched_ = set_default_input(device_uid());
        if (switched_) {
          BOOST_LOG(info) << "Microphone: the Mac records from the virtual microphone"sv
                          << (saved_input_.empty() ? ""s : " instead of "s + saved_input_);
        } else {
          BOOST_LOG(warning) << "Microphone: couldn't make the virtual microphone the Mac's input; choose it in the Sound settings"sv;
        }
        return true;
      }

    private:
      bool fail(const std::string_view what, const OSStatus status) {
        BOOST_LOG(error) << "Microphone: "sv << what << " ("sv << status << ')';
        return false;
      }

      static OSStatus render(void *self, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *, UInt32, UInt32 frames, AudioBufferList *data) {
        auto &playout = static_cast<output_t *>(self)->playout_;
        bool silent = true;
        for (UInt32 i = 0; i < data->mNumberBuffers; ++i) {
          auto &buffer = data->mBuffers[i];
          auto *samples = static_cast<float *>(buffer.mData);
          const auto count = std::min<std::size_t>(frames, buffer.mDataByteSize / sizeof(float));
          if (i == 0) {
            silent = playout.pull({samples, count}) == 0;
          } else {
            std::fill_n(samples, count, 0.0f);
          }
        }
        if (silent) {
          *flags |= kAudioUnitRenderAction_OutputIsSilence;
        }
        return noErr;
      }

      mic_stream_policy::playout_t &playout_;
      AudioComponentInstance unit_ = nullptr;
      std::string saved_input_;
      bool switched_ = false;
      bool acquired_box_ = false;
    };
  }  // namespace

  const std::string &box_uid() {
    static const std::string uid {VIRTUAL_MICROPHONE_BOX_UID};
    return uid;
  }

  const std::string &device_uid() {
    static const std::string uid {VIRTUAL_MICROPHONE_DEVICE_UID};
    return uid;
  }

  const std::string &mirror_uid() {
    static const std::string uid {VIRTUAL_MICROPHONE_MIRROR_UID};
    return uid;
  }

  bool installed() {
    if (macos_virtual_speaker::find_box(box_uid()) != kAudioObjectUnknown) {
      return true;
    }
    return macos_virtual_speaker::find_device(device_uid()) != kAudioObjectUnknown &&
           macos_virtual_speaker::find_device(mirror_uid()) != kAudioObjectUnknown;
  }

  std::string default_input_uid() {
    return macos_virtual_speaker::uid_of(default_input());
  }

  bool set_default_input(const std::string &uid) {
    const auto device = macos_virtual_speaker::find_device(uid);
    if (device == kAudioObjectUnknown) {
      return false;
    }
    if (device == default_input()) {
      return true;
    }
    return AudioObjectSetPropertyData(kAudioObjectSystemObject, &default_input_address, 0, nullptr, sizeof(device), &device) == noErr;
  }

  std::unique_ptr<mic_stream::sink_t> open_output(mic_stream_policy::playout_t &playout) {
    const bool acquired = acquire_mic_box();
    const auto mirror = macos_virtual_speaker::find_device(mirror_uid());
    if (mirror == kAudioObjectUnknown || macos_virtual_speaker::find_device(device_uid()) == kAudioObjectUnknown) {
      if (acquired) {
        release_mic_box();
      }
      BOOST_LOG(warning) << "Microphone: the virtual microphone isn't installed"sv;
      return nullptr;
    }
    auto output = std::make_unique<output_t>(playout, acquired);
    if (!output->start(mirror)) {
      return nullptr;
    }
    return output;
  }
}  // namespace platf::macos_virtual_microphone
