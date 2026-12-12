/**
 * @file tests/unit/test_input.cpp
 * @brief Regression tests for input packet validation hardening.
 */
#include "../tests_common.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <sstream>
#include <tuple>

extern "C" {
#include <moonlight-common-c/src/Input.h>
}

#include <src/input_validation_policy.h>
#include <src/steam_controller_protocol.h>
#include <src/controller_speaker_pcm.h>
#include <src/voidlink_input.h>

namespace {

  template<typename Packet>
  std::vector<std::uint8_t> packet_bytes(Packet packet, std::size_t actual_size = sizeof(Packet)) {
    std::vector<std::uint8_t> bytes(actual_size);
    std::memcpy(bytes.data(), &packet, std::min(actual_size, sizeof(Packet)));
    return bytes;
  }

  void write_u32_be(std::vector<std::uint8_t> &bytes, const std::size_t offset, const std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 16);
    bytes[offset + 2] = static_cast<std::uint8_t>(value >> 8);
    bytes[offset + 3] = static_cast<std::uint8_t>(value);
  }

  void write_u32_le(std::vector<std::uint8_t> &bytes, const std::size_t offset, const std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
    bytes[offset + 2] = static_cast<std::uint8_t>(value >> 16);
    bytes[offset + 3] = static_cast<std::uint8_t>(value >> 24);
  }

}  // namespace

TEST(InputValidation, RejectsShortPacketHeader) {
  EXPECT_FALSE(input::validation::validate_packet(std::vector<std::uint8_t> {0x00, 0x01, 0x02}));
}

TEST(InputValidation, RejectsDeclaredSizeMismatch) {
  NV_KEYBOARD_PACKET packet {};
  auto bytes = packet_bytes(packet, sizeof(packet) - 1);
  write_u32_be(bytes, 0, sizeof(NV_KEYBOARD_PACKET) - sizeof(packet.header.size));
  write_u32_le(bytes, sizeof(packet.header.size), KEY_DOWN_EVENT_MAGIC);
  EXPECT_FALSE(input::validation::validate_packet(bytes));
}

TEST(InputValidation, AcceptsBoundedUnicodePayloadAndRejectsOversizedOne) {
  NV_UNICODE_PACKET packet {};
  auto valid = packet_bytes(packet, sizeof(packet.header) + 5);
  write_u32_be(valid, 0, sizeof(packet.header.magic) + 5);
  write_u32_le(valid, sizeof(packet.header.size), UTF8_TEXT_EVENT_MAGIC);
  std::memcpy(valid.data() + sizeof(packet.header), "hello", 5);
  EXPECT_TRUE(input::validation::validate_packet(valid));

  auto invalid = packet_bytes(packet, sizeof(packet));
  write_u32_be(invalid, 0, sizeof(packet.header.magic) + UTF8_TEXT_EVENT_MAX_COUNT + 1);
  write_u32_le(invalid, sizeof(packet.header.size), UTF8_TEXT_EVENT_MAGIC);
  EXPECT_FALSE(input::validation::validate_packet(invalid));
}

TEST(InputValidation, RejectsUnknownMagic) {
  NV_INPUT_HEADER packet {};
  auto bytes = packet_bytes(packet);
  write_u32_be(bytes, 0, sizeof(packet.magic));
  write_u32_le(bytes, sizeof(packet.size), 0xDEADBEEF);
  EXPECT_FALSE(input::validation::validate_packet(bytes));
}

TEST(InputTouchMapping, NormalizesUsingPlatformOffsetContract) {
  input::validation::touch_port_t touch_port {
    1920,
    0,
    1920,
    1080,
    1.0f,
    1.0f,
  };
  std::pair<float, float> coords {960.0f, 540.0f};

  auto monitor_port = input::validation::normalize_touch_port(touch_port, coords);

  ASSERT_TRUE(monitor_port.has_value());
  EXPECT_EQ(monitor_port->offset_x, 1920);
  EXPECT_EQ(monitor_port->offset_y, 0);
  EXPECT_EQ(monitor_port->width, 1920);
  EXPECT_EQ(monitor_port->height, 1080);
  EXPECT_FLOAT_EQ(coords.first, 0.5f);
  EXPECT_FLOAT_EQ(coords.second, 0.5f);
}

TEST(InputValidation, SpeakerBindingIsExactBoundedAndLegacyArrivalUnchanged) {
  std::vector<std::uint8_t> binding {0,0,0,16,9,0,0,0x55,15,0,1,0,8,7,6,5,4,3,2,1};
  ASSERT_TRUE(input::validation::validate_packet(binding));
  auto parsed = controller_speaker_pcm::parse_binding(binding);
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->first, 15);
  EXPECT_EQ(parsed->second, 0x0102030405060708ULL);
  auto truncated = binding;
  truncated.pop_back();
  write_u32_be(truncated, 0, truncated.size() - 4);
  EXPECT_FALSE(input::validation::validate_packet(truncated));
  binding.push_back(0);
  write_u32_be(binding, 0, binding.size() - 4);
  EXPECT_FALSE(input::validation::validate_packet(binding));
  SS_CONTROLLER_ARRIVAL_PACKET legacy {};
  auto arrival = packet_bytes(legacy);
  write_u32_be(arrival, 0, arrival.size() - 4);
  write_u32_le(arrival, 4, SS_CONTROLLER_ARRIVAL_MAGIC);
  EXPECT_TRUE(input::validation::validate_packet(arrival));
}

TEST(InputValidation, SpeakerBindingOwnerIsSingleUseSessionScopedAndFailClosed) {
  std::vector<std::uint8_t> binding {0,0,0,16,9,0,0,0x55,15,0,1,0,8,7,6,5,4,3,2,1};
  controller_speaker_pcm::owner_bindings pending;
  EXPECT_EQ(pending.take(15), 0u); // Legacy/unbound arrival.
  EXPECT_FALSE(pending.bind(binding, [](auto) { return false; })); // Already allocated.
  EXPECT_EQ(pending.take(15), 0u);
  EXPECT_TRUE(pending.bind(binding, [](auto) { return true; }));
  EXPECT_EQ(pending.take(15), 0x0102030405060708ULL);
  EXPECT_EQ(pending.take(15), 0u); // Cannot leak into a later legacy arrival.
  EXPECT_TRUE(pending.bind(binding, [](auto) { return true; }));
  controller_speaker_pcm::owner_bindings reconnect;
  EXPECT_EQ(reconnect.take(15), 0u);
  for (auto offset : {8, 10, 12}) {
    auto malformed = binding;
    if (offset == 8) malformed[8] = 16;
    else if (offset == 10) malformed[10] = 2;
    else std::fill(malformed.begin() + 12, malformed.end(), 0);
    EXPECT_FALSE(controller_speaker_pcm::parse_binding(malformed));
  }
}

TEST(InputValidation, SteamAttributesRequireExactWireSize) {
  SS_STEAM_CONTROLLER_ATTRIBUTES_PACKET packet {};
  auto bytes = packet_bytes(packet);
  write_u32_be(bytes, 0, bytes.size() - 4);
  write_u32_le(bytes, 4, SS_STEAM_CONTROLLER_ATTRIBUTES_MAGIC);
  EXPECT_TRUE(input::validation::validate_packet(bytes));
  bytes.pop_back();
  write_u32_be(bytes, 0, bytes.size() - 4);
  EXPECT_FALSE(input::validation::validate_packet(bytes));
  bytes.resize(sizeof(packet) + 1);
  write_u32_be(bytes, 0, bytes.size() - 4);
  EXPECT_FALSE(input::validation::validate_packet(bytes));
}

namespace {
  std::vector<std::uint8_t> voidlink_packet(std::uint32_t magic, std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    write_u32_be(bytes, 0, size - 4);
    write_u32_le(bytes, 4, magic);
    return bytes;
  }
}  // namespace

TEST(VoidLink, ExactSizesAndLegacyPen) {
  using input::validation::validate_packet;
  for (auto magic : {0x5500000Bu, 0x5500000Cu, 0x5500000Eu, 0x55000003u}) {
    const int size = magic == voidlink::pen ? 40 : magic == SS_PEN_MAGIC ? 36 : 13;
    for (auto n : {size - 1, size, size + 1}) {
      auto packet = voidlink_packet(magic, n);
      packet[8] = 1;
      EXPECT_EQ(bool(validate_packet(packet)), n == size);
      write_u32_be(packet, 0, n - 3);
      EXPECT_FALSE(validate_packet(packet));
    }
  }
  EXPECT_FALSE(validate_packet(voidlink_packet(0x5500000Du, 17)));
}

TEST(VoidLink, GesturePhasesAndSignedIncrements) {
  for (auto magic : {voidlink::magnify, voidlink::rotate}) {
    auto bytes = voidlink_packet(magic, 13);
    for (int phase = 0; phase < 256; ++phase) {
      bytes[8] = phase;
      EXPECT_EQ(bool(input::validation::validate_packet(bytes)), phase == 1 || phase == 2 || phase == 4 || phase == 8);
    }
    bytes[8] = 2;
    auto valid = [&](float amount) {
      write_u32_le(bytes, 9, std::bit_cast<std::uint32_t>(amount));
      return bool(input::validation::validate_packet(bytes));
    };
    EXPECT_TRUE(valid(-0.25f));
    EXPECT_EQ(voidlink::number(bytes, 9), -0.25f);
    EXPECT_FALSE(valid(std::numeric_limits<float>::infinity()));
    EXPECT_FALSE(valid(std::numeric_limits<float>::quiet_NaN()));
    EXPECT_EQ(valid(-1.f), magic == voidlink::rotate);
    EXPECT_TRUE(valid(180.f));
    if (magic == voidlink::rotate) {
      EXPECT_FALSE(valid(-181.f));
      EXPECT_FALSE(valid(181.f));
    }
  }
}

TEST(VoidLink, SeparateAzimuthRollAndLegacyFallback) {
  auto bytes = voidlink_packet(voidlink::pen, 40);
  bytes[8] = 1;
  bytes[9] = 1;
  bytes[24] = 90;
  bytes[26] = 45;
  bytes[36] = 14;
  bytes[37] = 1;  // 270 degrees, little-endian
  ASSERT_TRUE(input::validation::validate_packet(bytes));
  EXPECT_EQ(voidlink::angle(bytes, 24), 90);
  EXPECT_EQ(voidlink::angle(bytes, 36), 270);
  EXPECT_EQ(voidlink::tablet_rotation(45, 270), 90);
  EXPECT_EQ(voidlink::tablet_rotation(45, 90), 270);
  EXPECT_EQ(voidlink::tablet_rotation(45, 0), 0);
  EXPECT_EQ(voidlink::tablet_rotation(45, 0xffff), 45);
  EXPECT_EQ(voidlink::tablet_rotation(0xffff, 0xffff), 0);
  bytes[24] = bytes[25] = bytes[26] = bytes[36] = bytes[37] = 0xff;
  EXPECT_TRUE(input::validation::validate_packet(bytes));
}

TEST(VoidLink, RejectMalformedExtendedPenFields) {
  for (auto offset : {8, 9, 10, 11, 25, 26, 27, 37, 38, 39}) {
    auto bytes = voidlink_packet(voidlink::pen, 40);
    bytes[offset] = 0xfe;
    EXPECT_FALSE(input::validation::validate_packet(bytes)) << offset;
  }
  for (auto offset : {12, 16, 20, 28, 32}) {
    auto bytes = voidlink_packet(voidlink::pen, 40);
    for (auto value : {-0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      write_u32_le(bytes, offset, std::bit_cast<std::uint32_t>(value));
      EXPECT_FALSE(input::validation::validate_packet(bytes)) << offset;
    }
  }
}

TEST(VoidLink, OverlappingGesturesCancelAndDisconnectExactlyOnce) {
  voidlink::trackpad_t pad;
  using event = std::tuple<bool, voidlink::phase_e, float>;
  std::vector<event> events;
  auto emit = [&](bool rotate, voidlink::phase_e phase, float value) {
    events.emplace_back(rotate, phase, value);
    return true;
  };
  pad.update(false, voidlink::change, .5f, emit);
  pad.update(false, voidlink::begin, 0, emit);
  pad.update(false, voidlink::begin, 0, emit);
  pad.update(true, voidlink::begin, 0, emit);
  pad.update(true, voidlink::change, -15.f, emit);
  pad.update(false, voidlink::cancel, .1f, emit);
  pad.update(false, voidlink::end, 0, emit);
  pad.cancel_all(emit);
  pad.cancel_all(emit);
  EXPECT_EQ(events, (std::vector<event> {
    {false, voidlink::begin, 0}, {true, voidlink::begin, 0}, {true, voidlink::change, -15.f},
    {false, voidlink::cancel, 0}, {true, voidlink::cancel, 0},
  }));
  EXPECT_FALSE(pad.zooming || pad.rotating);
}

TEST(VoidLink, NormalEndAndDisconnectArePerSession) {
  voidlink::trackpad_t first, second;
  int ended = 0, cancelled = 0;
  auto emit = [&](bool, voidlink::phase_e phase, float) {
    ended += phase == voidlink::end;
    cancelled += phase == voidlink::cancel;
    return true;
  };
  first.update(false, voidlink::begin, 0, emit);
  first.update(true, voidlink::begin, 0, emit);
  second.update(true, voidlink::begin, 0, emit);
  first.cancel_all(emit);
  EXPECT_EQ(cancelled, 2);
  EXPECT_TRUE(second.rotating);
  second.update(true, voidlink::end, 0, emit);
  second.cancel_all(emit);
  EXPECT_EQ(ended, 1);
  EXPECT_EQ(cancelled, 2);
}

TEST(VoidLink, AdvertiseOnlyAvailableInput) {
  auto offer = [](bool available, bool pen, bool mouse) {
    std::ostringstream out;
    voidlink::write_capabilities(out, available, pen, mouse);
    return out.str();
  };
  EXPECT_TRUE(offer(false, true, true).empty());
  EXPECT_TRUE(offer(true, false, false).empty());
  EXPECT_EQ(offer(true, true, false), "a=x-ss-general.penBarrelRoll:1\n");
  EXPECT_EQ(offer(true, false, true), "a=x-ss-general.macTrackpadSimulation:1\na=x-ss-general.macTrackpadRotate:1\n");
  EXPECT_EQ(offer(true, true, true), offer(true, true, false) + offer(true, false, true));
}
