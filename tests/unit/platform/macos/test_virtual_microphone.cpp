/**
 * @file tests/unit/platform/macos/test_virtual_microphone.cpp
 * @brief Tests for the virtual microphone's Core Audio helpers and its sink.
 * @details These read the Mac's real devices. With the driver installed, opening the sink moves
 *          the Mac's input to the virtual microphone, and closing it moves the input back.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <thread>

// platform includes
#include <CoreAudio/CoreAudio.h>

// local includes
#include "src/platform/macos/virtual_microphone.h"
#include "src/platform/macos/virtual_speaker.h"

using namespace platf::macos_virtual_microphone;
using namespace std::literals;

namespace {
  mic_stream_policy::playout_t make_playout() {
    return {mic_stream_policy::sample_rate, 1, mic_stream_policy::sample_rate};
  }
}  // namespace

TEST(VirtualMicrophone, UidsMatchTheDriver) {
  EXPECT_EQ(box_uid(), "SunshineEnhancedMicrophone_Box_UID");
  EXPECT_EQ(device_uid(), "SunshineEnhancedMicrophone_UID");
  EXPECT_EQ(mirror_uid(), "SunshineEnhancedMicrophone_2_UID");
}

TEST(VirtualMicrophone, InstalledWhenBothDevicesExist) {
  const bool box = platf::macos_virtual_speaker::find_box(box_uid()) != kAudioObjectUnknown;
  const bool devices = platf::macos_virtual_speaker::find_device(device_uid()) != kAudioObjectUnknown &&
                       platf::macos_virtual_speaker::find_device(mirror_uid()) != kAudioObjectUnknown;
  EXPECT_EQ(installed(), box || devices);
}

TEST(VirtualMicrophone, DefaultInputUidFindsItsDevice) {
  const auto uid = default_input_uid();
  if (uid.empty()) {
    GTEST_SKIP() << "This Mac has no input device";
  }
  EXPECT_EQ(platf::macos_virtual_speaker::uid_of(platf::macos_virtual_speaker::find_device(uid)), uid);
}

TEST(VirtualMicrophone, SettingTheCurrentDefaultInputKeepsIt) {
  const auto uid = default_input_uid();
  if (uid.empty()) {
    GTEST_SKIP() << "This Mac has no input device";
  }
  EXPECT_TRUE(set_default_input(uid));
  EXPECT_EQ(default_input_uid(), uid);
}

TEST(VirtualMicrophone, MissingDeviceCannotBeTheDefaultInput) {
  const auto before = default_input_uid();
  EXPECT_FALSE(set_default_input("io.github.Dey410.sunshine-enhanced.no-such-device"));
  EXPECT_EQ(default_input_uid(), before);
}

TEST(VirtualMicrophone, NoSinkWithoutTheDriver) {
  if (installed()) {
    GTEST_SKIP() << "The virtual microphone is installed";
  }
  auto playout = make_playout();
  EXPECT_EQ(open_output(playout), nullptr);
}

TEST(VirtualMicrophone, SinkPlaysAndHoldsTheInputWhileItLives) {
  if (!installed()) {
    GTEST_SKIP() << "The virtual microphone isn't installed";
  }
  const auto before = default_input_uid();
  auto playout = make_playout();
  std::array<float, 4800> tone {};
  tone.fill(0.25f);
  playout.push(tone);

  auto sink = open_output(playout);
  ASSERT_NE(sink, nullptr);
  EXPECT_EQ(default_input_uid(), device_uid());

  // The mirror's device pulls what was buffered.
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (playout.buffered() > 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(5ms);
  }
  EXPECT_EQ(playout.buffered(), 0u);

  sink.reset();
  if (!before.empty()) {
    EXPECT_EQ(default_input_uid(), before);
  }
}
