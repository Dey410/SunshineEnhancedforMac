/**
 * @file tests/unit/test_mic_stream.cpp
 * @brief Tests for the microphone receiver: real Opus packets, encrypted as clients encrypt
 *        them, sent over UDP on the loopback interface to a receiver with a fake sink.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <thread>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <openssl/evp.h>
#include <opus/opus.h>

// local includes
#include "src/mic_stream.h"

using namespace std::literals;
using namespace mic_stream;
namespace asio = boost::asio;
using asio::ip::udp;

namespace {
  using key_t = std::array<std::uint8_t, 16>;

  constexpr key_t key_a {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  constexpr key_t key_b {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
  constexpr std::uint32_t key_id = 0x11223344;

  struct fake_sink_t: sink_t {
    explicit fake_sink_t(std::atomic_int &closed):
        closed_ {closed} {
    }

    ~fake_sink_t() override {
      ++closed_;
    }

    std::atomic_int &closed_;
  };

  /// Counts the sinks the receiver opens and closes.
  struct sinks_t {
    std::atomic_int opened {0};
    std::atomic_int closed {0};
    bool fail = false;

    open_sink_t opener() {
      return [this](mic_stream_policy::playout_t &) -> std::unique_ptr<sink_t> {
        ++opened;
        if (fail) {
          return nullptr;
        }
        return std::make_unique<fake_sink_t>(closed);
      };
    }
  };

  /// Encodes 20 ms frames of a tone, as a client's microphone would.
  class encoder_t {
  public:
    encoder_t() {
      int status = OPUS_OK;
      encoder_ = opus_encoder_create(mic_stream_policy::sample_rate, 1, OPUS_APPLICATION_VOIP, &status);
      EXPECT_EQ(status, OPUS_OK);
    }

    ~encoder_t() {
      opus_encoder_destroy(encoder_);
    }

    encoder_t(const encoder_t &) = delete;
    encoder_t &operator=(const encoder_t &) = delete;

    std::vector<std::uint8_t> frame() {
      std::array<float, mic_stream_policy::frame_samples> pcm {};
      for (auto &sample : pcm) {
        sample = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(phase_++) / mic_stream_policy::sample_rate));
      }
      std::vector<std::uint8_t> packet(1400);
      const auto size = opus_encode_float(encoder_, pcm.data(), static_cast<int>(pcm.size()), packet.data(), static_cast<opus_int32>(packet.size()));
      EXPECT_GT(size, 0);
      packet.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
      return packet;
    }

  private:
    OpusEncoder *encoder_ = nullptr;
    std::uint64_t phase_ = 0;
  };

  std::vector<std::uint8_t> encrypt(const key_t &key, std::uint16_t sequence, const std::vector<std::uint8_t> &plaintext) {
    const auto iv = mic_stream_policy::packet_iv(key_id, sequence);
    std::vector<std::uint8_t> ciphertext(plaintext.size() + 16);
    auto *context = EVP_CIPHER_CTX_new();
    int update = 0;
    int finished = 0;
    EVP_EncryptInit_ex(context, EVP_aes_128_cbc(), nullptr, key.data(), iv.data());
    EVP_EncryptUpdate(context, ciphertext.data(), &update, plaintext.data(), static_cast<int>(plaintext.size()));
    EVP_EncryptFinal_ex(context, ciphertext.data() + update, &finished);
    EVP_CIPHER_CTX_free(context);
    ciphertext.resize(static_cast<std::size_t>(update + finished));
    return ciphertext;
  }

  std::vector<std::uint8_t> datagram(std::uint16_t sequence, const std::vector<std::uint8_t> &payload) {
    std::vector<std::uint8_t> bytes {
      0,
      mic_stream_policy::packet_type_opus,
      static_cast<std::uint8_t>(sequence),
      static_cast<std::uint8_t>(sequence >> 8),
      0,
      0,
      0,
      0,
      0x78,
      0x56,
      0x34,
      0x12,
    };
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
  }

  client_t client(std::optional<key_t> key = std::nullopt, std::string address = "127.0.0.1") {
    return {7, std::move(address), key, key_id};
  }

  /// Sends datagrams to the receiver from the loopback interface.
  class sender_t {
  public:
    explicit sender_t(std::uint16_t port, const asio::ip::address &to = asio::ip::make_address("127.0.0.1")):
        target_ {to, port} {
      socket_.open(to.is_v6() ? udp::v6() : udp::v4());
    }

    void send(const std::vector<std::uint8_t> &bytes) {
      socket_.send_to(asio::buffer(bytes), target_);
    }

  private:
    asio::io_context io_;
    udp::socket socket_ {io_};
    udp::endpoint target_;
  };

  options_t options(sinks_t &sinks, std::string address = "127.0.0.1", std::uint16_t port = 0) {
    return {
      [address, port] {
        return endpoint_t {address, port};
      },
      sinks.opener(),
    };
  }

  bool wait_for(const std::function<bool()> &done) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > deadline) {
        return false;
      }
      std::this_thread::sleep_for(2ms);
    }
    return true;
  }

  bool wait_for_packets(const receiver_t &receiver, std::uint64_t count) {
    return wait_for([&] {
      return receiver.stats().packets >= count;
    });
  }
}  // namespace

TEST(MicStream, SocketOpensWithTheFirstStreamAndClosesWithTheLast) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  EXPECT_EQ(receiver.port(), 0);

  auto first = receiver.add(client());
  const auto port = receiver.port();
  EXPECT_NE(port, 0);
  auto second = receiver.add(client());
  EXPECT_EQ(receiver.port(), port);

  first.reset();
  EXPECT_EQ(receiver.port(), port);
  second.reset();
  EXPECT_EQ(receiver.port(), 0);
  EXPECT_EQ(receiver.stats().packets, 0u);
}

TEST(MicStream, PlaysUnencryptedPackets) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  sender_t sender {receiver.port()};
  encoder_t encoder;

  for (std::uint16_t sequence = 0; sequence < 3; ++sequence) {
    sender.send(datagram(sequence, encoder.frame()));
  }
  ASSERT_TRUE(wait_for_packets(receiver, 3));
  const auto stats = receiver.stats();
  EXPECT_EQ(stats.played, 3u);
  EXPECT_EQ(stats.undecodable, 0u);
  EXPECT_EQ(receiver.playout().buffered(), 3 * mic_stream_policy::frame_samples);
  EXPECT_EQ(sinks.opened, 1);
  EXPECT_EQ(sinks.closed, 0);

  registration.reset();
  EXPECT_EQ(sinks.closed, 1);
}

TEST(MicStream, PlaysEncryptedPackets) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client(key_a));
  sender_t sender {receiver.port()};
  encoder_t encoder;

  for (std::uint16_t sequence = 100; sequence < 104; ++sequence) {
    sender.send(datagram(sequence, encrypt(key_a, sequence, encoder.frame())));
  }
  ASSERT_TRUE(wait_for_packets(receiver, 4));
  EXPECT_EQ(receiver.stats().played, 4u);
  EXPECT_EQ(sinks.opened, 1);
}

TEST(MicStream, PacketsUnderAnotherKeyAreUndecodable) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client(key_a));
  sender_t sender {receiver.port()};
  encoder_t encoder;

  sender.send(datagram(1, encrypt(key_b, 1, encoder.frame())));
  sender.send(datagram(2, {1, 2, 3, 4, 5}));
  ASSERT_TRUE(wait_for_packets(receiver, 2));
  const auto stats = receiver.stats();
  EXPECT_EQ(stats.undecodable, 2u);
  EXPECT_EQ(stats.played, 0u);
  EXPECT_EQ(sinks.opened, 0);
}

TEST(MicStream, UnencryptedPacketsThatAreNotOpusAreUndecodable) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  sender_t sender {receiver.port()};

  sender.send(datagram(1, {0xFF}));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(receiver.stats().undecodable, 1u);
}

TEST(MicStream, PacketsFromOtherAddressesAreIgnored) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client(std::nullopt, "192.0.2.1"));
  sender_t sender {receiver.port()};
  encoder_t encoder;

  sender.send(datagram(1, encoder.frame()));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(receiver.stats().unknown_source, 1u);
  EXPECT_EQ(receiver.stats().played, 0u);
}

TEST(MicStream, DatagramsThatAreNotMicrophonePacketsAreInvalid) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  sender_t sender {receiver.port()};

  sender.send({1, 2, 3});
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(receiver.stats().invalid, 1u);
}

TEST(MicStream, ConcealsLostPacketsAndDropsLateOnes) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  sender_t sender {receiver.port()};
  encoder_t encoder;

  const auto frame = encoder.frame();
  for (const std::uint16_t sequence : {0, 1, 3, 2}) {
    sender.send(datagram(sequence, frame));
  }
  ASSERT_TRUE(wait_for_packets(receiver, 4));
  const auto stats = receiver.stats();
  EXPECT_EQ(stats.played, 3u);
  EXPECT_EQ(stats.concealed, 1u);
  EXPECT_EQ(stats.late, 1u);
  EXPECT_EQ(receiver.playout().buffered(), 4 * mic_stream_policy::frame_samples);
}

TEST(MicStream, StreamsFromOneAddressAreToldApartByTheirKeys) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto older = receiver.add(client(key_a));
  auto newer = receiver.add(client(key_b));
  sender_t sender {receiver.port()};
  encoder_t encoder;

  sender.send(datagram(1, encrypt(key_a, 1, encoder.frame())));
  sender.send(datagram(1, encrypt(key_b, 1, encoder.frame())));
  ASSERT_TRUE(wait_for_packets(receiver, 2));
  // Each stream has its own sequence, so both packets play.
  EXPECT_EQ(receiver.stats().played, 2u);
  EXPECT_EQ(receiver.stats().late, 0u);
}

TEST(MicStream, ASinkThatFailsIsNotRetriedUntilTheSocketReopens) {
  sinks_t sinks;
  sinks.fail = true;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  encoder_t encoder;
  {
    sender_t sender {receiver.port()};
    sender.send(datagram(1, encoder.frame()));
    sender.send(datagram(2, encoder.frame()));
    ASSERT_TRUE(wait_for_packets(receiver, 2));
  }
  EXPECT_EQ(receiver.stats().played, 2u);
  EXPECT_EQ(sinks.opened, 1);

  registration.reset();
  sinks.fail = false;
  registration = receiver.add(client());
  sender_t sender {receiver.port()};
  sender.send(datagram(3, encoder.frame()));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(sinks.opened, 2);
}

TEST(MicStream, StatsStartOverWhenTheSocketReopens) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  {
    sender_t sender {receiver.port()};
    sender.send({1, 2, 3});
    ASSERT_TRUE(wait_for_packets(receiver, 1));
  }
  registration.reset();
  EXPECT_EQ(receiver.stats().packets, 0u);
  registration = receiver.add(client());
  EXPECT_EQ(receiver.stats().packets, 0u);
}

TEST(MicStream, DualStackSocketTakesIpv4Clients) {
  sinks_t sinks;
  receiver_t receiver {options(sinks, "::")};
  auto registration = receiver.add(client());
  if (receiver.port() == 0) {
    GTEST_SKIP() << "This Mac can't open an IPv6 socket";
  }
  sender_t sender {receiver.port()};
  encoder_t encoder;

  sender.send(datagram(1, encoder.frame()));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(receiver.stats().played, 1u);
}

TEST(MicStream, Ipv4MappedClientAddressMatchesIpv4Packets) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client(std::nullopt, "::ffff:127.0.0.1"));
  sender_t sender {receiver.port()};
  encoder_t encoder;

  sender.send(datagram(1, encoder.frame()));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_EQ(receiver.stats().played, 1u);
}

TEST(MicStream, InvalidBindAddressLeavesTheSocketClosed) {
  sinks_t sinks;
  receiver_t receiver {options(sinks, "not an address")};
  auto registration = receiver.add(client());
  EXPECT_EQ(receiver.port(), 0);
  registration.reset();
  EXPECT_EQ(receiver.port(), 0);
}

TEST(MicStream, PortInUseLeavesTheSocketClosed) {
  asio::io_context io;
  udp::socket taken {io, udp::endpoint {asio::ip::make_address("127.0.0.1"), 0}};
  sinks_t sinks;
  receiver_t receiver {options(sinks, "127.0.0.1", taken.local_endpoint().port())};
  auto registration = receiver.add(client());
  EXPECT_EQ(receiver.port(), 0);
}

TEST(MicStream, MissingEndpointLeavesTheSocketClosed) {
  sinks_t sinks;
  receiver_t receiver {{nullptr, sinks.opener()}};
  auto registration = receiver.add(client());
  // An empty address is invalid, so the socket stays closed rather than binding somewhere unknown.
  EXPECT_EQ(receiver.port(), 0);
}

TEST(MicStream, ReceiverClosesItsSocketWhenDestroyedFirst) {
  sinks_t sinks;
  auto receiver = std::make_unique<receiver_t>(options(sinks));
  auto registration = receiver->add(client());
  {
    sender_t sender {receiver->port()};
    encoder_t encoder;
    sender.send(datagram(1, encoder.frame()));
    ASSERT_TRUE(wait_for_packets(*receiver, 1));
  }
  // The registration is released without ending: the receiver went first.
  registration.release();
  receiver.reset();
  EXPECT_EQ(sinks.closed, 1);
}

TEST(MicStream, RegistrationReportsActiveAfterPlayedPacket) {
  sinks_t sinks;
  receiver_t receiver {options(sinks)};
  auto registration = receiver.add(client());
  ASSERT_NE(registration, nullptr);
  ASSERT_NE(registration->last_played_ns(), nullptr);
  sender_t sender {receiver.port()};
  encoder_t encoder;

  EXPECT_FALSE(registration->is_active());
  EXPECT_EQ(registration->last_played_ns()->load(std::memory_order_relaxed), 0);

  // Undecodable payloads must not mark the microphone as active.
  sender.send(datagram(1, {0xFF}));
  ASSERT_TRUE(wait_for_packets(receiver, 1));
  EXPECT_FALSE(registration->is_active());

  // A valid Opus frame marks the registration active within the default window.
  sender.send(datagram(2, encoder.frame()));
  ASSERT_TRUE(wait_for_packets(receiver, 2));
  EXPECT_GT(registration->last_played_ns()->load(std::memory_order_relaxed), 0);
  EXPECT_TRUE(registration->is_active(2s));
  EXPECT_FALSE(registration->is_active(0ms));
}
