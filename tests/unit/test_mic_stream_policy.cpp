/**
 * @file tests/unit/test_mic_stream_policy.cpp
 * @brief Tests for the framework-free parts of receiving a client's microphone.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <cstdint>
#include <numeric>
#include <vector>

// local includes
#include "src/mic_stream_policy.h"

using namespace mic_stream_policy;

namespace {
  std::vector<std::uint8_t> packet(std::uint16_t sequence, std::uint32_t timestamp, std::uint32_t ssrc, std::size_t payload = 1) {
    std::vector<std::uint8_t> datagram {
      0,
      packet_type_opus,
      static_cast<std::uint8_t>(sequence),
      static_cast<std::uint8_t>(sequence >> 8),
      static_cast<std::uint8_t>(timestamp),
      static_cast<std::uint8_t>(timestamp >> 8),
      static_cast<std::uint8_t>(timestamp >> 16),
      static_cast<std::uint8_t>(timestamp >> 24),
      static_cast<std::uint8_t>(ssrc),
      static_cast<std::uint8_t>(ssrc >> 8),
      static_cast<std::uint8_t>(ssrc >> 16),
      static_cast<std::uint8_t>(ssrc >> 24),
    };
    datagram.resize(datagram.size() + payload, 0xAB);
    return datagram;
  }

  std::vector<float> ramp(std::size_t count, float first = 1.0f) {
    std::vector<float> samples(count);
    std::iota(samples.begin(), samples.end(), first);
    return samples;
  }
}  // namespace

TEST(MicStreamPolicy, HeaderReadsLittleEndianFields) {
  const auto header = parse_header(packet(0x1234, 0x89ABCDEF, 0x12345678));
  ASSERT_TRUE(header);
  EXPECT_EQ(header->sequence, 0x1234);
  EXPECT_EQ(header->timestamp, 0x89ABCDEFu);
  EXPECT_EQ(header->ssrc, 0x12345678u);
}

TEST(MicStreamPolicy, HeaderNeedsAPayload) {
  EXPECT_FALSE(parse_header(packet(1, 2, 3, 0)));
  EXPECT_TRUE(parse_header(packet(1, 2, 3, 1)));
}

TEST(MicStreamPolicy, HeaderNeedsTheOpusPacketType) {
  auto datagram = packet(1, 2, 3);
  datagram[1] = 0x60;
  EXPECT_FALSE(parse_header(datagram));
}

TEST(MicStreamPolicy, ShortDatagramIsNoPacket) {
  EXPECT_FALSE(parse_header({}));
  const std::array<std::uint8_t, 4> datagram {0, packet_type_opus, 0, 0};
  EXPECT_FALSE(parse_header(datagram));
}

TEST(MicStreamPolicy, IvIsKeyIdPlusSequenceBigEndian) {
  const auto iv = packet_iv(0x01020304, 0x0100);
  const std::array<std::uint8_t, 16> expected {0x01, 0x02, 0x04, 0x04};
  EXPECT_EQ(iv, expected);
}

TEST(MicStreamPolicy, IvWrapsAround) {
  const auto iv = packet_iv(0xFFFFFFFF, 2);
  const std::array<std::uint8_t, 16> expected {0x00, 0x00, 0x00, 0x01};
  EXPECT_EQ(iv, expected);
}

TEST(MicStreamPolicy, EncryptionFlagFollowsMoonlightsFlags) {
  EXPECT_EQ(encryption_flag, 0x08u);
}

TEST(MicStreamPolicy, SequencerPlaysTheFirstPacket) {
  sequencer_t sequencer;
  const auto order = sequencer.accept(500);
  EXPECT_TRUE(order.play);
  EXPECT_EQ(order.concealed, 0u);
}

TEST(MicStreamPolicy, SequencerPlaysPacketsInOrder) {
  sequencer_t sequencer;
  for (std::uint16_t sequence = 10; sequence < 20; ++sequence) {
    const auto order = sequencer.accept(sequence);
    EXPECT_TRUE(order.play);
    EXPECT_EQ(order.concealed, 0u);
  }
}

TEST(MicStreamPolicy, SequencerWrapsAround) {
  sequencer_t sequencer;
  sequencer.accept(0xFFFE);
  EXPECT_EQ(sequencer.accept(0xFFFF).concealed, 0u);
  const auto order = sequencer.accept(0);
  EXPECT_TRUE(order.play);
  EXPECT_EQ(order.concealed, 0u);
}

TEST(MicStreamPolicy, SequencerConcealsShortGaps) {
  sequencer_t sequencer;
  sequencer.accept(10);
  const auto order = sequencer.accept(13);
  EXPECT_TRUE(order.play);
  EXPECT_EQ(order.concealed, 2u);
}

TEST(MicStreamPolicy, SequencerConcealsUpToTheLimit) {
  sequencer_t sequencer;
  sequencer.accept(10);
  EXPECT_EQ(sequencer.accept(11 + max_concealed_frames).concealed, max_concealed_frames);
}

TEST(MicStreamPolicy, SequencerStartsOverAfterLongGaps) {
  sequencer_t sequencer;
  sequencer.accept(10);
  const auto order = sequencer.accept(12 + max_concealed_frames);
  EXPECT_TRUE(order.play);
  EXPECT_EQ(order.concealed, 0u);
  EXPECT_EQ(sequencer.accept(13 + max_concealed_frames).concealed, 0u);
}

TEST(MicStreamPolicy, SequencerDropsRepeatedPackets) {
  sequencer_t sequencer;
  sequencer.accept(10);
  EXPECT_FALSE(sequencer.accept(10).play);
}

TEST(MicStreamPolicy, SequencerDropsLatePackets) {
  sequencer_t sequencer;
  sequencer.accept(10);
  sequencer.accept(11);
  sequencer.accept(13);
  EXPECT_FALSE(sequencer.accept(12).play);
  EXPECT_TRUE(sequencer.accept(14).play);
}

TEST(MicStreamPolicy, SequencerTakesFarBehindPacketsAsARestart) {
  sequencer_t sequencer;
  sequencer.accept(1000);
  const auto order = sequencer.accept(static_cast<std::uint16_t>(1001 - max_late_packets - 1));
  EXPECT_TRUE(order.play);
  EXPECT_EQ(order.concealed, 0u);
}

TEST(MicStreamPolicy, PlayoutWaitsForTheTarget) {
  playout_t playout {100, 10, 50};
  playout.push(ramp(9));
  std::array<float, 4> out {};
  out.fill(7.0f);
  EXPECT_EQ(playout.pull(out), 0u);
  EXPECT_EQ(out, (std::array<float, 4> {}));
  EXPECT_EQ(playout.buffered(), 9u);

  playout.push(ramp(1, 10.0f));
  EXPECT_EQ(playout.pull(out), 4u);
  EXPECT_EQ(out, (std::array<float, 4> {1.0f, 2.0f, 3.0f, 4.0f}));
  EXPECT_EQ(playout.buffered(), 6u);
}

TEST(MicStreamPolicy, PlayoutFillsUnderrunsWithSilenceAndWaitsAgain) {
  playout_t playout {100, 4, 50};
  playout.push(ramp(6));
  std::array<float, 4> out {};
  EXPECT_EQ(playout.pull(out), 4u);
  EXPECT_EQ(playout.pull(out), 2u);
  EXPECT_EQ(out, (std::array<float, 4> {5.0f, 6.0f, 0.0f, 0.0f}));
  EXPECT_EQ(playout.stats().underruns, 1u);

  // Waits for the target again.
  playout.push(ramp(3));
  EXPECT_EQ(playout.pull(out), 0u);
  playout.push(ramp(1));
  EXPECT_EQ(playout.pull(out), 4u);
}

TEST(MicStreamPolicy, PlayoutSkipsBackToTheTargetWhenTooFarBehind) {
  playout_t playout {100, 4, 10};
  playout.push(ramp(20));
  std::array<float, 2> out {};
  EXPECT_EQ(playout.pull(out), 2u);
  EXPECT_EQ(out, (std::array<float, 2> {17.0f, 18.0f}));
  EXPECT_EQ(playout.stats().skipped_samples, 16u);
  EXPECT_EQ(playout.buffered(), 2u);
}

TEST(MicStreamPolicy, PlayoutDropsWhatDoesNotFit) {
  playout_t playout {8, 2, 8};
  EXPECT_EQ(playout.push(ramp(5)), 5u);
  EXPECT_EQ(playout.push(ramp(5)), 3u);
  EXPECT_EQ(playout.stats().overflow_samples, 2u);
  EXPECT_EQ(playout.buffered(), 8u);
}

TEST(MicStreamPolicy, PlayoutWrapsAroundItsStorage) {
  playout_t playout {8, 1, 8};
  std::array<float, 6> out {};
  playout.push(ramp(6));
  EXPECT_EQ(playout.pull(out), 6u);
  playout.push(ramp(6, 10.0f));
  EXPECT_EQ(playout.pull(out), 6u);
  EXPECT_EQ(out, (std::array<float, 6> {10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f}));
}

TEST(MicStreamPolicy, PlayoutResetDropsWhatIsBufferedAndWaits) {
  playout_t playout {100, 4, 50};
  playout.push(ramp(8));
  std::array<float, 2> out {};
  EXPECT_EQ(playout.pull(out), 2u);
  playout.reset();
  playout.push(ramp(3, 100.0f));
  EXPECT_EQ(playout.pull(out), 0u);
  EXPECT_EQ(playout.buffered(), 0u);
  playout.push(ramp(4, 200.0f));
  EXPECT_EQ(playout.pull(out), 2u);
  EXPECT_EQ(out, (std::array<float, 2> {200.0f, 201.0f}));
}

TEST(MicStreamPolicy, PlayoutClampsItsSettings) {
  playout_t playout {0, 5, 1};
  EXPECT_EQ(playout.push(ramp(2)), 1u);
  std::array<float, 1> out {};
  EXPECT_EQ(playout.pull(out), 1u);
  EXPECT_EQ(out[0], 1.0f);
}
