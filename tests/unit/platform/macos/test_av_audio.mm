/**
 * @file tests/unit/platform/macos/test_av_audio.mm
 * @brief Platform-audio-independent AV buffer policy tests.
 */
#ifdef __APPLE__

  #include "../../../tests_common.h"

  #include <src/platform/macos/av_audio_policy.h>

  #include <array>
  #include <chrono>
  #include <numeric>

using namespace platf::av_audio_policy;

class AVAudioBufferTest: public testing::TestWithParam<std::uint32_t> {};

INSTANTIATE_TEST_SUITE_P(
  ChannelLayouts,
  AVAudioBufferTest,
  testing::Values(1u, 2u, 8u, 32u)
);

TEST_P(AVAudioBufferTest, InitializeSizesBufferForChannelCount) {
  buffer_t buffer;
  buffer.initialize(GetParam());

  EXPECT_TRUE(buffer.initialized());
  EXPECT_EQ(buffer.capacity(), ring_buffer_bytes(GetParam()));
  EXPECT_EQ(buffer.available(), 0u);
}

TEST(AVAudioBufferPolicy, LifecycleSupportsReinitializeAndRepeatedCleanup) {
  buffer_t buffer;
  EXPECT_FALSE(buffer.initialized());

  buffer.initialize(1);
  const auto mono_capacity = buffer.capacity();
  buffer.initialize(2);
  EXPECT_TRUE(buffer.initialized());
  EXPECT_EQ(buffer.capacity(), mono_capacity * 2);

  buffer.cleanup();
  EXPECT_FALSE(buffer.initialized());
  EXPECT_EQ(buffer.capacity(), 0u);
  EXPECT_EQ(buffer.available(), 0u);
  buffer.cleanup();
  EXPECT_FALSE(buffer.initialized());
}

TEST(AVAudioBufferPolicy, AppendsDeterministicSamplesAndCapsAtCapacity) {
  buffer_t buffer;
  buffer.initialize(1);
  std::vector<float> samples(buffer.capacity() / sizeof(float) + 16);
  std::iota(samples.begin(), samples.end(), 0.0f);

  buffer.append(samples);

  EXPECT_EQ(buffer.available(), buffer.capacity());
  ASSERT_FALSE(buffer.samples().empty());
  EXPECT_FLOAT_EQ(buffer.samples().front(), 0.0f);
  EXPECT_FLOAT_EQ(buffer.samples().back(), static_cast<float>(buffer.samples().size() - 1));
}

TEST(AVAudioBufferPolicy, AppendBeforeInitializationIsIgnored) {
  buffer_t buffer;
  const std::array<float, 2> samples {1.0f, 2.0f};
  buffer.append(samples);
  EXPECT_EQ(buffer.available(), 0u);
}

TEST(AVAudioConverterPolicy, ReturnsRequestedFramesAndAdvancesInput) {
  std::vector<float> samples(256 * 2);
  std::iota(samples.begin(), samples.end(), 0.0f);
  converter_input_t input {samples.data(), 256, 0, 2};

  const auto first = next_converter_chunk(input, 128);
  EXPECT_EQ(first.data, samples.data());
  EXPECT_EQ(first.frames, 128u);
  EXPECT_EQ(first.channels, 2u);
  EXPECT_EQ(first.bytes(), 128u * 2u * sizeof(float));
  EXPECT_EQ(input.provided_frames, 128u);

  const auto second = next_converter_chunk(input, 256);
  EXPECT_EQ(second.data, samples.data() + 256);
  EXPECT_EQ(second.frames, 128u);
  EXPECT_EQ(input.provided_frames, 256u);
}

TEST(AVAudioConverterPolicy, EmptyInvalidAndExhaustedInputReturnNoFrames) {
  converter_input_t empty {};
  EXPECT_EQ(next_converter_chunk(empty, 128).frames, 0u);

  std::array<float, 4> samples {};
  converter_input_t no_channels {samples.data(), 2, 0, 0};
  EXPECT_EQ(next_converter_chunk(no_channels, 2).frames, 0u);

  converter_input_t exhausted {samples.data(), 2, 2, 2};
  EXPECT_EQ(next_converter_chunk(exhausted, 2).frames, 0u);
}

TEST(AVAudioVolumePolicy, MutedIsSilentWhateverTheVolume) {
  EXPECT_EQ(volume_gain(true, 1.0f, 0.0f, true), 0.0f);
  EXPECT_EQ(volume_gain(false, 1.0f, 0.0f, true), 0.0f);
}

TEST(AVAudioVolumePolicy, DeviceWithoutVolumeKeepsAudioUnchanged) {
  EXPECT_EQ(volume_gain(false, 0.0f, -64.0f, false), 1.0f);
}

TEST(AVAudioVolumePolicy, SliderAtZeroIsSilent) {
  EXPECT_EQ(volume_gain(true, 0.0f, -64.0f, false), 0.0f);
}

TEST(AVAudioVolumePolicy, DecibelsBecomeLinearGain) {
  EXPECT_FLOAT_EQ(volume_gain(true, 1.0f, 0.0f, false), 1.0f);
  EXPECT_NEAR(volume_gain(true, 0.5f, -20.0f, false), 0.1f, 1e-6f);
  EXPECT_NEAR(volume_gain(true, 0.75f, -6.0f, false), 0.501187f, 1e-5f);
}

TEST(AVAudioVolumePolicy, GainNeverAmplifies) {
  EXPECT_EQ(volume_gain(true, 1.0f, 6.0f, false), 1.0f);
}

TEST(AVAudioVolumePolicy, ApplyGainScalesEverySample) {
  std::array<float, 4> samples {1.0f, -0.5f, 0.25f, 0.0f};
  apply_gain(samples, 0.5f);
  EXPECT_EQ(samples, (std::array<float, 4> {0.5f, -0.25f, 0.125f, 0.0f}));
}

TEST(AVAudioVolumePolicy, ApplyFullGainLeavesSamples) {
  std::array<float, 2> samples {0.75f, -0.75f};
  apply_gain(samples, 1.0f);
  EXPECT_EQ(samples, (std::array<float, 2> {0.75f, -0.75f}));
}

TEST(AVAudioVolumePolicy, ApplyZeroGainSilences) {
  std::array<float, 2> samples {0.75f, -0.75f};
  apply_gain(samples, 0.0f);
  EXPECT_EQ(samples, (std::array<float, 2> {0.0f, -0.0f}));
}

TEST(AVAudioOutputPolicy, RestoresTheOutputTheStreamChose) {
  EXPECT_TRUE(should_restore_output("speaker", "speaker", "built-in"));
}

TEST(AVAudioOutputPolicy, RestoresToAFallbackWhenNothingWasSaved) {
  EXPECT_TRUE(should_restore_output("speaker", "speaker", ""));
}

TEST(AVAudioOutputPolicy, KeepsADeviceTheUserChoseWhileStreaming) {
  EXPECT_FALSE(should_restore_output("monitor", "speaker", "built-in"));
}

TEST(AVAudioOutputPolicy, KeepsTheSpeakerWhenItWasTheOutputBefore) {
  EXPECT_FALSE(should_restore_output("speaker", "speaker", "speaker"));
}

TEST(AVAudioOutputPolicy, NothingToRestoreWithoutTheSpeaker) {
  EXPECT_FALSE(should_restore_output("", "", "built-in"));
}

TEST(AVAudioOutputPolicy, HostOutputIsTheCurrentOutput) {
  EXPECT_EQ(host_output("monitor", "speaker", "built-in"), "monitor");
}

TEST(AVAudioOutputPolicy, HostOutputLeavesTheSpeakerForTheFallback) {
  EXPECT_EQ(host_output("speaker", "speaker", "built-in"), "built-in");
}

TEST(AVAudioOutputPolicy, HostOutputWithoutTheSpeakerIsTheCurrentOutput) {
  EXPECT_EQ(host_output("", "", "built-in"), "");
}

TEST(AVAudioBufferPolicy, RingHoldsTwoHundredMillisecondsAt48kHz) {
  EXPECT_EQ(ring_buffer_bytes(2), 9600u * 2u * sizeof(float));
  EXPECT_EQ(ring_buffer_bytes(6) / (6 * sizeof(float)) * 1000 / 48000, 200u);
}

TEST(AVAudioLossReporter, NoLossNoReport) {
  loss_reporter_t reporter;
  const auto now = std::chrono::steady_clock::now();
  EXPECT_FALSE(reporter.add(0, now));
}

TEST(AVAudioLossReporter, FirstLossReportsAtOnce) {
  loss_reporter_t reporter;
  const auto report = reporter.add(25, std::chrono::steady_clock::now());
  ASSERT_TRUE(report);
  EXPECT_DOUBLE_EQ(*report, 25);
}

TEST(AVAudioLossReporter, LossesWithinTheIntervalAddUp) {
  loss_reporter_t reporter {std::chrono::seconds {10}};
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(reporter.add(5, start));
  EXPECT_FALSE(reporter.add(10, start + std::chrono::seconds {3}));
  EXPECT_FALSE(reporter.add(20, start + std::chrono::seconds {6}));
  const auto report = reporter.add(0, start + std::chrono::seconds {10});
  ASSERT_TRUE(report);
  EXPECT_DOUBLE_EQ(*report, 30);
}

TEST(AVAudioLossReporter, ReportClearsThePendingLoss) {
  loss_reporter_t reporter {std::chrono::seconds {1}};
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(reporter.add(5, start));
  EXPECT_FALSE(reporter.add(0, start + std::chrono::seconds {2}));
}

#endif  // __APPLE__
