/**
 * @file tests/unit/platform/macos/test_virtual_speaker.cpp
 * @brief Tests for the virtual speaker's Core Audio device helpers.
 * @details These read the Mac's real devices, and never change which device plays: the only
 *          default output they set is the one already set.
 */
// test includes
#include "../../../tests_common.h"

// local includes
#include "src/platform/macos/virtual_speaker.h"

using namespace platf::macos_virtual_speaker;

TEST(VirtualSpeaker, DeviceUidMatchesTheDriver) {
  EXPECT_EQ(device_uid(), "SunshineEnhancedSpeaker_UID");
}

TEST(VirtualSpeaker, UnknownUidHasNoDevice) {
  EXPECT_EQ(find_device(""), kAudioObjectUnknown);
  EXPECT_EQ(find_device("io.github.Dey410.sunshine-enhanced.no-such-device"), kAudioObjectUnknown);
}

TEST(VirtualSpeaker, UnknownDeviceHasNoUid) {
  EXPECT_EQ(uid_of(kAudioObjectUnknown), "");
}

TEST(VirtualSpeaker, DefaultOutputUidFindsItsDevice) {
  const auto uid = default_output_uid();
  if (uid.empty()) {
    GTEST_SKIP() << "This Mac has no output device";
  }
  EXPECT_EQ(uid_of(find_device(uid)), uid);
}

TEST(VirtualSpeaker, SettingTheCurrentDefaultOutputKeepsIt) {
  const auto uid = default_output_uid();
  if (uid.empty()) {
    GTEST_SKIP() << "This Mac has no output device";
  }
  EXPECT_TRUE(set_default_output(uid));
  EXPECT_EQ(default_output_uid(), uid);
}

TEST(VirtualSpeaker, MissingDeviceCannotBeTheDefaultOutput) {
  const auto before = default_output_uid();
  EXPECT_FALSE(set_default_output("io.github.Dey410.sunshine-enhanced.no-such-device"));
  EXPECT_EQ(default_output_uid(), before);
}

TEST(VirtualSpeaker, FallbackOutputIsARealOutputOtherThanTheSpeaker) {
  const auto uid = fallback_output_uid();
  if (uid.empty()) {
    GTEST_SKIP() << "This Mac has no other output device";
  }
  EXPECT_NE(uid, device_uid());
  EXPECT_NE(find_device(uid), kAudioObjectUnknown);
}

TEST(VirtualSpeaker, GainOfNoDeviceIsUnchanged) {
  gain_follower_t follower {kAudioObjectUnknown};
  EXPECT_EQ(follower.gain(), 1.0f);
  follower.refresh();
  EXPECT_EQ(follower.gain(), 1.0f);
}

TEST(VirtualSpeaker, GainOfTheDefaultOutputIsInRange) {
  const auto device = find_device(default_output_uid());
  if (device == kAudioObjectUnknown) {
    GTEST_SKIP() << "This Mac has no output device";
  }
  gain_follower_t follower {device};
  EXPECT_GE(follower.gain(), 0.0f);
  EXPECT_LE(follower.gain(), 1.0f);
}
