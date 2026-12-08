/**
 * @file tests/unit/test_usb_stream_tunnel.cpp
 * @brief Tests for VoidLink's wired streaming tunnel: its helpers, and the whole tunnel against a
 *        fake usbmuxd that hands each connection to the iPad to the test.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <nlohmann/json.hpp>

// local includes
#include <src/jthread.h>
#include <src/usb_stream_tunnel.h>

using namespace std::literals;
using usb_stream_tunnel::video_channel;
using usb_stream_tunnel::video_gate_e;

namespace {
  namespace asio = boost::asio;
  using asio::ip::tcp;
  using asio::ip::udp;
  using local_socket = asio::local::stream_protocol::socket;
  using steady = std::chrono::steady_clock;

  /// How long the tests wait for the tunnel to do something.
  constexpr auto io_timeout = 5s;
  /// How long the tests wait to show the tunnel did nothing.
  constexpr auto quiet_period = 300ms;
  /// VoidLink's port, in the network byte order usbmux takes.
  constexpr unsigned mux_app_port = ((usb_stream_tunnel::app_port & 255u) << 8) | (usb_stream_tunnel::app_port >> 8);
  /// The device the fake usbmuxd lists on USB.
  constexpr unsigned usb_device = 7;

  bool would_block(const boost::system::error_code &error) {
    return error == asio::error::would_block || error == asio::error::try_again;
  }

  /// What reading from a non-blocking socket came to.
  enum class read_e {
    complete,  ///< All of it arrived.
    closed,  ///< The peer closed the connection first.
    timed_out,  ///< Not all of it arrived in time.
  };

  template<typename Socket>
  read_e read_exact(Socket &socket, void *bytes, std::size_t size, steady::duration timeout = io_timeout) {
    auto *out = static_cast<char *>(bytes);
    const auto deadline = steady::now() + timeout;
    while (size) {
      boost::system::error_code error;
      const auto count = socket.read_some(asio::buffer(out, size), error);
      if (would_block(error)) {
        if (steady::now() >= deadline) {
          return read_e::timed_out;
        }
        std::this_thread::sleep_for(2ms);
        continue;
      }
      if (error || !count) {
        return read_e::closed;
      }
      out += count;
      size -= count;
    }
    return read_e::complete;
  }

  template<typename Socket>
  void write_all(Socket &socket, std::string_view bytes) {
    const auto deadline = steady::now() + io_timeout;
    while (!bytes.empty()) {
      boost::system::error_code error;
      const auto count = socket.write_some(asio::buffer(bytes.data(), bytes.size()), error);
      if (would_block(error) && steady::now() < deadline) {
        std::this_thread::sleep_for(1ms);
        continue;
      }
      if (error) {
        throw std::runtime_error("write failed: " + error.message());
      }
      bytes.remove_prefix(count);
    }
  }

  /// Reads a header as the tunnel sends one: a two-byte big-endian length, then JSON.
  std::optional<nlohmann::json> read_header(local_socket &socket) {
    std::array<unsigned char, 2> length {};
    if (read_exact(socket, length.data(), length.size()) != read_e::complete) {
      return std::nullopt;
    }
    std::string text((std::size_t(length[0]) << 8) | length[1], '\0');
    if (read_exact(socket, text.data(), text.size()) != read_e::complete) {
      return std::nullopt;
    }
    return nlohmann::json::parse(text);
  }

  /// A datagram as a UDP channel carries it: after a two-byte big-endian length.
  std::string framed(std::string_view payload) {
    std::string bytes {static_cast<char>(payload.size() >> 8), static_cast<char>(payload.size())};
    bytes += payload;
    return bytes;
  }

  /// A Unix socket path, short enough for sockaddr_un, that no other test uses.
  std::string unique_socket_path() {
    static std::atomic_int counter {0};
    const auto name = "vp-usbmux-" + std::to_string(::getpid()) + "-" + std::to_string(++counter) + ".sock";
    auto path = std::filesystem::temp_directory_path() / name;
    if (path.native().size() > 100) {
      path = std::filesystem::path {"/tmp"} / name;
    }
    return path.string();
  }

  /// Makes IDs the way uuid_t::string() does, 36 characters long, never the same twice in a run.
  std::string next_test_id() {
    static std::atomic_int counter {0};
    std::array<char, 40> id {};
    std::snprintf(id.data(), id.size(), "00000000-0000-0000-0000-%012d", ++counter);
    return id.data();
  }

  void put_u32(std::string &bytes, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
      bytes.push_back(static_cast<char>(value >> (8 * i)));
    }
  }

  std::uint32_t get_u32(const char *bytes) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
      value |= std::uint32_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
    }
    return value;
  }

  /// The integer after a plist key, or -1.
  long plist_integer(const std::string &body, std::string_view key) {
    const auto tag = "<key>" + std::string(key) + "</key><integer>";
    const auto at = body.find(tag);
    return at == std::string::npos ? -1 : std::stol(body.substr(at + tag.size()));
  }

  /**
   * @brief Stands in for usbmuxd: lists one iPad on USB and one on the network, and hands the
   *        connection of each Connect it accepts to the test, as the iPad's end of the tunnel.
   */
  class fake_usbmuxd {
  public:
    /// How Connect answers.
    enum class connect_reply_e {
      plist_ok,  ///< A plist result of 0, as current usbmuxd sends.
      binary_ok,  ///< A binary result of 0, as older muxers send.
      refuse,  ///< A plist result of 3: nothing listens on the port.
    };

    explicit fake_usbmuxd(std::string path, connect_reply_e reply = connect_reply_e::plist_ok):
        path_ {std::move(path)},
        reply_ {reply},
        acceptor_ {io_} {
      std::filesystem::remove(path_);
      acceptor_.open();
      acceptor_.bind(asio::local::stream_protocol::endpoint {path_});
      acceptor_.listen();
      acceptor_.non_blocking(true);
      thread_ = std::thread([this] {
        serve();
      });
    }

    fake_usbmuxd(const fake_usbmuxd &) = delete;
    fake_usbmuxd &operator=(const fake_usbmuxd &) = delete;

    ~fake_usbmuxd() {
      stop_ = true;
      thread_.join();
      for (auto &handler : handlers_) {
        handler.join();
      }
      std::filesystem::remove(path_);
    }

    /// Where the fake listens.
    const std::string &path() const {
      return path_;
    }

    /**
     * @brief Takes the next connection the tunnel made to VoidLink's port.
     * @param timeout How long to wait for one.
     * @return The iPad's end of it, or null if none came.
     */
    std::unique_ptr<local_socket> next_tunnel(steady::duration timeout = io_timeout) {
      std::unique_lock lock {mutex_};
      if (!ready_.wait_for(lock, timeout, [this] {
            return !tunnels_.empty();
          })) {
        return nullptr;
      }
      auto tunnel = std::move(tunnels_.front());
      tunnels_.pop_front();
      return tunnel;
    }

    /// How many Connect requests reached the fake.
    int connect_requests() const {
      return connect_requests_.load();
    }

    /// The device and port of the last Connect request.
    std::pair<long, long> last_connect() const {
      std::lock_guard lock {mutex_};
      return last_connect_;
    }

  private:
    static std::string plist(std::string_view dict) {
      return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
             "<plist version=\"1.0\">\n<dict>\n" +
             std::string(dict) + "</dict>\n</plist>\n";
    }

    static void send_message(local_socket &socket, std::uint32_t type, std::string_view body) {
      std::string message;
      put_u32(message, static_cast<std::uint32_t>(16 + body.size()));
      put_u32(message, 1);
      put_u32(message, type);
      put_u32(message, 1);
      message += body;
      write_all(socket, message);
    }

    void serve() {
      while (!stop_) {
        auto socket = std::make_unique<local_socket>(io_);
        boost::system::error_code error;
        acceptor_.accept(*socket, error);
        if (would_block(error)) {
          std::this_thread::sleep_for(2ms);
          continue;
        }
        if (error) {
          return;
        }
        socket->non_blocking(true);
        handlers_.emplace_back([this, socket = std::move(socket)]() mutable {
          try {
            handle(std::move(socket));
          } catch (const std::exception &) {
            // The tunnel closed the connection early.
          }
        });
      }
    }

    void handle(std::unique_ptr<local_socket> socket) {
      std::array<char, 16> header {};
      if (read_exact(*socket, header.data(), header.size()) != read_e::complete) {
        return;
      }
      std::string body(get_u32(header.data()) - header.size(), '\0');
      if (read_exact(*socket, body.data(), body.size()) != read_e::complete) {
        return;
      }
      if (body.find("<key>MessageType</key><string>ListDevices</string>") != std::string::npos) {
        send_message(*socket, 8, plist("<key>DeviceList</key><array>"
                                       "<dict><key>DeviceID</key><integer>9</integer><key>MessageType</key><string>Attached</string>"
                                       "<key>Properties</key><dict><key>ConnectionType</key><string>Network</string>"
                                       "<key>DeviceID</key><integer>9</integer></dict></dict>"
                                       "<dict><key>MessageType</key><string>Attached</string></dict>"
                                       "<string>not a device</string>"
                                       "<dict><key>DeviceID</key><integer>7</integer><key>MessageType</key><string>Attached</string>"
                                       "<key>Properties</key><dict><key>ConnectionType</key><string>USB</string>"
                                       "<key>DeviceID</key><integer>7</integer><key>SerialNumber</key><string>00008027-TEST</string></dict></dict>"
                                       "</array>"));
        return;
      }
      if (body.find("<key>MessageType</key><string>Connect</string>") == std::string::npos) {
        return;
      }
      ++connect_requests_;
      const auto device = plist_integer(body, "DeviceID");
      const auto port = plist_integer(body, "PortNumber");
      {
        std::lock_guard lock {mutex_};
        last_connect_ = {device, port};
      }
      const bool accept = reply_ != connect_reply_e::refuse && device == usb_device && port == mux_app_port;
      if (reply_ == connect_reply_e::binary_ok && accept) {
        std::string result;
        put_u32(result, 0);
        send_message(*socket, 1, result);
      } else {
        send_message(*socket, 8, plist("<key>MessageType</key><string>Result</string><key>Number</key><integer>"s + (accept ? "0" : "3") + "</integer>"));
      }
      if (!accept) {
        return;
      }
      std::lock_guard lock {mutex_};
      tunnels_.push_back(std::move(socket));
      ready_.notify_all();
    }

    std::string path_;
    connect_reply_e reply_;
    asio::io_context io_;
    asio::local::stream_protocol::acceptor acceptor_;
    std::atomic_bool stop_ {false};
    std::atomic_int connect_requests_ {0};
    std::thread thread_;
    std::vector<std::thread> handlers_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::unique_ptr<local_socket>> tunnels_;
    std::pair<long, long> last_connect_ {-1, -1};
  };

  /// A GameStream TCP service that echoes what it receives, one connection at a time.
  class tcp_echo {
  public:
    tcp_echo():
        acceptor_ {io_, {asio::ip::make_address("127.0.0.1"), 0}} {
      acceptor_.non_blocking(true);
      thread_ = std::thread([this] {
        serve();
      });
    }

    ~tcp_echo() {
      stop_ = true;
      thread_.join();
    }

    std::uint16_t port() const {
      return acceptor_.local_endpoint().port();
    }

  private:
    void serve() {
      while (!stop_) {
        tcp::socket socket {io_};
        boost::system::error_code error;
        acceptor_.accept(socket, error);
        if (would_block(error)) {
          std::this_thread::sleep_for(2ms);
          continue;
        }
        if (error) {
          return;
        }
        socket.non_blocking(true);
        std::array<char, 1024> buffer {};
        while (!stop_) {
          const auto count = socket.read_some(asio::buffer(buffer), error);
          if (would_block(error)) {
            std::this_thread::sleep_for(2ms);
            continue;
          }
          if (error || !count) {
            break;
          }
          write_all(socket, std::string_view {buffer.data(), count});
        }
      }
    }

    asio::io_context io_;
    tcp::acceptor acceptor_;
    std::atomic_bool stop_ {false};
    std::thread thread_;
  };

  /// A GameStream UDP service that echoes each datagram to its sender.
  class udp_echo {
  public:
    udp_echo():
        socket_ {io_, {asio::ip::make_address("127.0.0.1"), 0}} {
      socket_.non_blocking(true);
      thread_ = std::thread([this] {
        serve();
      });
    }

    ~udp_echo() {
      stop_ = true;
      thread_.join();
    }

    std::uint16_t port() const {
      return socket_.local_endpoint().port();
    }

  private:
    void serve() {
      std::array<char, 2048> buffer {};
      while (!stop_) {
        udp::endpoint sender;
        boost::system::error_code error;
        const auto count = socket_.receive_from(asio::buffer(buffer), sender, 0, error);
        if (error) {
          std::this_thread::sleep_for(2ms);
          continue;
        }
        socket_.send_to(asio::buffer(buffer.data(), count), sender, 0, error);
      }
    }

    asio::io_context io_;
    udp::socket socket_;
    std::atomic_bool stop_ {false};
    std::thread thread_;
  };

  /// A loopback TCP port nothing listens on.
  std::uint16_t closed_tcp_port() {
    asio::io_context io;
    tcp::acceptor acceptor {io, {asio::ip::make_address("127.0.0.1"), 0}};
    return acceptor.local_endpoint().port();
  }

  usb_stream_tunnel::options_t test_options(const std::string &mux_path, usb_stream_tunnel::ports_t ports = {}) {
    usb_stream_tunnel::options_t options;
    options.host_id = "host-unique-id";
    options.host_name = "Test Mac";
    options.local_address = "127.0.0.1";
    options.ports = ports;
    options.mux_path = mux_path;
    options.discovery_interval = 20ms;
    options.make_id = next_test_id;
    return options;
  }

  template<typename Predicate>
  bool eventually(Predicate predicate, steady::duration timeout = io_timeout) {
    const auto deadline = steady::now() + timeout;
    while (!predicate()) {
      if (steady::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }
}  // namespace

TEST(UsbStreamTunnelParseOpen, ReadsAChannelIdAndService) {
  const auto relay = usb_stream_tunnel::parse_open("OPEN 12 4");
  ASSERT_TRUE(relay);
  EXPECT_EQ(relay->id, 12u);
  EXPECT_EQ(relay->service, 4u);

  const auto video = usb_stream_tunnel::parse_open("OPEN 4294967295 7");
  ASSERT_TRUE(video);
  EXPECT_EQ(video->id, 4294967295u);
  EXPECT_EQ(video->service, usb_stream_tunnel::direct_video_service);
}

TEST(UsbStreamTunnelParseOpen, RejectsMalformedCommands) {
  for (const auto line : {""sv, "OPEN"sv, "OPEN "sv, "open 1 1"sv, "CLOSE 1 1"sv, "OPEN 0 1"sv, "OPEN 1 8"sv, "OPEN 1"sv, "OPEN 1 "sv, "OPEN 1  2"sv, "OPEN 1 2 "sv, "OPEN 1 2x"sv, "OPEN -1 2"sv, "OPEN x 2"sv, "OPEN 4294967296 1"sv, "OPEN 1 2\r"sv, "OPEN 000000000000000000000000001 1"sv}) {
    EXPECT_FALSE(usb_stream_tunnel::parse_open(line)) << line;
  }
}

TEST(UsbStreamTunnelLoopbackTarget, MapsWildcardBindAddressesToLoopback) {
  EXPECT_EQ(usb_stream_tunnel::loopback_target(""), "127.0.0.1");
  EXPECT_EQ(usb_stream_tunnel::loopback_target("0.0.0.0"), "127.0.0.1");
  EXPECT_EQ(usb_stream_tunnel::loopback_target("::"), "::1");
  EXPECT_EQ(usb_stream_tunnel::loopback_target("127.0.0.1"), "127.0.0.1");
  EXPECT_EQ(usb_stream_tunnel::loopback_target("192.168.1.20"), "192.168.1.20");
}

TEST(UsbStreamTunnelVideoDatagram, FramesThePrefixAndPayloadAfterABigEndianLength) {
  std::vector<char> batch {'#'};
  ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, "ab", "cde"));
  EXPECT_EQ(batch, (std::vector<char> {'#', '\0', '\x05', 'a', 'b', 'c', 'd', 'e'}));

  const std::string payload(300, 'p');
  ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, {}, payload));
  ASSERT_EQ(batch.size(), 8u + 2u + payload.size());
  EXPECT_EQ(static_cast<unsigned char>(batch[8]), 0x01);
  EXPECT_EQ(static_cast<unsigned char>(batch[9]), 0x2C);
  EXPECT_EQ(std::string(batch.begin() + 10, batch.end()), payload);
}

TEST(UsbStreamTunnelVideoDatagram, RejectsDatagramsThatDoNotFit) {
  std::vector<char> batch;
  EXPECT_FALSE(usb_stream_tunnel::append_video_datagram(batch, {}, {}));
  EXPECT_FALSE(usb_stream_tunnel::append_video_datagram(batch, "prefix", {}));

  const std::string largest(usb_stream_tunnel::max_datagram, 'x');
  EXPECT_FALSE(usb_stream_tunnel::append_video_datagram(batch, {}, largest + "x"));
  EXPECT_FALSE(usb_stream_tunnel::append_video_datagram(batch, "p", largest));
  EXPECT_TRUE(batch.empty());

  ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, "p", largest.substr(1)));
  ASSERT_EQ(batch.size(), usb_stream_tunnel::max_datagram + 2);
  EXPECT_EQ(static_cast<unsigned char>(batch[0]), 0xFF);
  EXPECT_EQ(static_cast<unsigned char>(batch[1]), 0xE3);
  EXPECT_EQ(batch[2], 'p');
}

TEST(UsbStreamTunnelVideoGate, StopsOnAClosedChannelAndDropsFramesUntilAnIdrFrame) {
  std::atomic_bool waiting_idr {false};
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(false, waiting_idr, true), video_gate_e::stop);
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(true, waiting_idr, false), video_gate_e::send);

  waiting_idr = true;
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(false, waiting_idr, true), video_gate_e::stop);
  EXPECT_TRUE(waiting_idr);
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(true, waiting_idr, false), video_gate_e::drop);
  EXPECT_TRUE(waiting_idr);
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(true, waiting_idr, true), video_gate_e::send);
  EXPECT_FALSE(waiting_idr);
  EXPECT_EQ(usb_stream_tunnel::gate_video_frame(true, waiting_idr, false), video_gate_e::send);
}

TEST(UsbStreamTunnelAnnounce, AcceptsVersionOneOnAnOpenChannelWithPacketsThatFit) {
  EXPECT_TRUE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, 1392));
  EXPECT_TRUE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, 1));
  EXPECT_TRUE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, 65000));

  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(false, "1"sv, 1392));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, std::nullopt, 1392));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, ""sv, 1392));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, "2"sv, 1392));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, 0));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, -1));
  EXPECT_FALSE(usb_stream_tunnel::announce_accepts_video(true, "1"sv, 65001));
}

TEST(UsbStreamTunnelVideoChannel, HandsOutBatchesInOrderUntilClosed) {
  video_channel channel;
  EXPECT_TRUE(channel.active());
  EXPECT_FALSE(channel.enqueue({}));
  EXPECT_TRUE(channel.enqueue({'a'}));
  EXPECT_TRUE(channel.enqueue({'b', 'c'}));

  std::vector<char> batch;
  ASSERT_TRUE(channel.next_batch(batch));
  EXPECT_EQ(batch, (std::vector<char> {'a'}));
  channel.complete_batch(batch.size());
  ASSERT_TRUE(channel.next_batch(batch));
  EXPECT_EQ(batch, (std::vector<char> {'b', 'c'}));
  channel.complete_batch(batch.size());
  EXPECT_FALSE(channel.next_batch(batch));

  EXPECT_TRUE(channel.enqueue({'d'}));
  channel.close();
  EXPECT_FALSE(channel.active());
  EXPECT_FALSE(channel.next_batch(batch));
  EXPECT_FALSE(channel.enqueue({'e'}));
}

TEST(UsbStreamTunnelVideoChannel, DropsTheQueueWhenTheWriterFallsBehind) {
  video_channel channel;
  const std::vector<char> half(video_channel::max_queue_bytes / 2, 'x');
  EXPECT_TRUE(channel.enqueue(half));
  EXPECT_TRUE(channel.enqueue(half));
  EXPECT_FALSE(channel.enqueue({'y'}));

  std::vector<char> batch;
  EXPECT_FALSE(channel.next_batch(batch));
  EXPECT_TRUE(channel.active());
  EXPECT_TRUE(channel.enqueue({'z'}));
  ASSERT_TRUE(channel.next_batch(batch));
  EXPECT_EQ(batch, (std::vector<char> {'z'}));
}

TEST(UsbStreamTunnelVideoChannel, CountsTheBatchBeingWrittenAgainstTheLimit) {
  video_channel channel;
  ASSERT_TRUE(channel.enqueue(std::vector<char>(video_channel::max_queue_bytes, 'x')));
  std::vector<char> batch;
  ASSERT_TRUE(channel.next_batch(batch));
  EXPECT_FALSE(channel.enqueue({'a'}));

  channel.complete_batch(batch.size() + 1);
  EXPECT_TRUE(channel.enqueue(std::vector<char>(video_channel::max_queue_bytes, 'y')));
}

TEST(UsbStreamTunnelVideoChannel, WaitsForTheReaderUntilItStartsOrTheChannelCloses) {
  video_channel channel;
  EXPECT_FALSE(channel.wait_for_reader(10ms));

  std::thread reader {[&channel] {
    std::this_thread::sleep_for(20ms);
    channel.reader_started();
  }};
  EXPECT_TRUE(channel.wait_for_reader(io_timeout));
  reader.join();

  channel.close();
  EXPECT_FALSE(channel.wait_for_reader(10ms));
}

TEST(UsbStreamTunnelVideoChannel, CloseWakesAWaitForTheReader) {
  video_channel channel;
  std::thread closer {[&channel] {
    std::this_thread::sleep_for(20ms);
    channel.close();
  }};
  const auto started = steady::now();
  EXPECT_FALSE(channel.wait_for_reader(io_timeout));
  EXPECT_LT(steady::now() - started, io_timeout);
  closer.join();
}

TEST(UsbStreamTunnelVideoToken, ClaimsAnOfferedChannelOnce) {
  const auto channel = std::make_shared<video_channel>();
  const auto token = next_test_id();
  ASSERT_TRUE(usb_stream_tunnel::offer_video(token, channel));
  EXPECT_FALSE(usb_stream_tunnel::offer_video(token, std::make_shared<video_channel>()));
  EXPECT_FALSE(channel->claimed);

  EXPECT_EQ(usb_stream_tunnel::claim_video(token), channel);
  EXPECT_TRUE(channel->claimed);
  EXPECT_EQ(usb_stream_tunnel::claim_video(token), nullptr);
}

TEST(UsbStreamTunnelVideoToken, RefusesMalformedUnknownWithdrawnClosedAndExpiredTokens) {
  EXPECT_EQ(usb_stream_tunnel::claim_video(""), nullptr);
  EXPECT_EQ(usb_stream_tunnel::claim_video("short"), nullptr);
  EXPECT_EQ(usb_stream_tunnel::claim_video(next_test_id()), nullptr);

  const auto withdrawn = next_test_id();
  const auto channel = std::make_shared<video_channel>();
  ASSERT_TRUE(usb_stream_tunnel::offer_video(withdrawn, channel));
  usb_stream_tunnel::withdraw_video(withdrawn);
  EXPECT_EQ(usb_stream_tunnel::claim_video(withdrawn), nullptr);

  const auto closed = next_test_id();
  ASSERT_TRUE(usb_stream_tunnel::offer_video(closed, channel));
  channel->close();
  EXPECT_EQ(usb_stream_tunnel::claim_video(closed), nullptr);
  EXPECT_FALSE(channel->claimed);

  const auto expired = next_test_id();
  ASSERT_TRUE(usb_stream_tunnel::offer_video(expired, std::make_shared<video_channel>()));
  EXPECT_EQ(usb_stream_tunnel::claim_video(expired), nullptr);
}

TEST(UsbStreamTunnelRun, OffersTheHostAndRelaysTcpUdpAndVideoChannels) {
  tcp_echo tcp_service;
  udp_echo udp_service;
  fake_usbmuxd mux {unique_socket_path()};
  const usb_stream_tunnel::ports_t ports {closed_tcp_port(), tcp_service.port(), tcp_service.port(), udp_service.port(), udp_service.port(), udp_service.port(), udp_service.port()};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path(), ports)};

  // The iPad on USB gets the offer; the one on the network doesn't.
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  EXPECT_EQ(mux.last_connect(), (std::pair<long, long> {usb_device, mux_app_port}));
  const auto offer = read_header(*control);
  ASSERT_TRUE(offer);
  EXPECT_EQ(offer->at("type"), "offer");
  EXPECT_EQ(offer->at("hostId"), "host-unique-id");
  EXPECT_EQ(offer->at("hostName"), "Test Mac");
  EXPECT_EQ(offer->at("ports").get<std::vector<std::uint16_t>>(), std::vector<std::uint16_t>(ports.begin(), ports.end()));
  EXPECT_EQ(offer->at("directVideo"), true);
  const auto session = offer->at("session").get<std::string>();
  EXPECT_EQ(session.size(), 36u);

  // A TCP channel carries bytes as they are.
  write_all(*control, "OPEN 1 1\n");
  const auto tcp_channel = mux.next_tunnel();
  ASSERT_TRUE(tcp_channel);
  const auto tcp_header = read_header(*tcp_channel);
  ASSERT_TRUE(tcp_header);
  EXPECT_EQ(*tcp_header, (nlohmann::json {{"type", "channel"}, {"session", session}, {"id", 1}}));
  write_all(*tcp_channel, "hello over usb");
  std::string echoed(14, '\0');
  ASSERT_EQ(read_exact(*tcp_channel, echoed.data(), echoed.size()), read_e::complete);
  EXPECT_EQ(echoed, "hello over usb");

  // The same id again, and a service nothing listens on, open nothing.
  write_all(*control, "OPEN 1 2\nOPEN 9 0\n");
  EXPECT_FALSE(mux.next_tunnel(quiet_period));

  // A UDP channel carries each datagram after its length, in two writes to show it reassembles them.
  write_all(*control, "OPEN 2 5\n");
  const auto udp_channel = mux.next_tunnel();
  ASSERT_TRUE(udp_channel);
  const auto udp_header = read_header(*udp_channel);
  ASSERT_TRUE(udp_header);
  EXPECT_EQ(udp_header->at("id"), 2);
  const auto ping = framed("ping");
  write_all(*udp_channel, ping.substr(0, 3));
  std::this_thread::sleep_for(10ms);
  write_all(*udp_channel, ping.substr(3));
  std::array<char, 6> pong {};
  ASSERT_EQ(read_exact(*udp_channel, pong.data(), pong.size()), read_e::complete);
  EXPECT_EQ(std::string(pong.begin(), pong.end()), ping);

  // The video channel publishes a single-use token and writes what the stream queues once VoidLink reads.
  write_all(*control, "OPEN 3 7\n");
  const auto video = mux.next_tunnel();
  ASSERT_TRUE(video);
  const auto video_header = read_header(*video);
  ASSERT_TRUE(video_header);
  EXPECT_EQ(video_header->at("type"), "video");
  EXPECT_EQ(video_header->at("session").get<std::string>(), session);
  EXPECT_EQ(video_header->at("id"), 3);
  const auto token = video_header->at("token").get<std::string>();
  const auto channel = usb_stream_tunnel::claim_video(token);
  ASSERT_TRUE(channel);
  EXPECT_FALSE(usb_stream_tunnel::claim_video(token));
  EXPECT_FALSE(channel->wait_for_reader(10ms));
  write_all(*video, "V");
  ASSERT_TRUE(channel->wait_for_reader(io_timeout));

  std::vector<char> batch;
  ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, "PFX", "frame-1"));
  ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, {}, "frame-2"));
  ASSERT_TRUE(channel->enqueue(batch));
  std::string received(batch.size(), '\0');
  ASSERT_EQ(read_exact(*video, received.data(), received.size()), read_e::complete);
  EXPECT_EQ(received, std::string(batch.begin(), batch.end()));

  // VoidLink closing the video connection closes the channel, which ends the stream.
  video->close();
  EXPECT_TRUE(eventually([&channel] {
    return !channel->active();
  }));

  // A malformed command ends the offer and its channels, and the next poll offers the host again.
  write_all(*control, "HELLO\n");
  char byte = 0;
  EXPECT_EQ(read_exact(*control, &byte, 1), read_e::closed);
  EXPECT_EQ(read_exact(*tcp_channel, &byte, 1), read_e::closed);
  EXPECT_EQ(read_exact(*udp_channel, &byte, 1), read_e::closed);
  const auto again = mux.next_tunnel();
  ASSERT_TRUE(again);
  const auto second_offer = read_header(*again);
  ASSERT_TRUE(second_offer);
  EXPECT_EQ(second_offer->at("type"), "offer");
  EXPECT_NE(second_offer->at("session").get<std::string>(), session);

  // Stopping the tunnel closes the offer.
  tunnel.request_stop();
  tunnel.join();
  EXPECT_EQ(read_exact(*again, &byte, 1), read_e::closed);
}

TEST(UsbStreamTunnelRun, ClosesAVideoChannelVoidLinkNeverClaimed) {
  fake_usbmuxd mux {unique_socket_path()};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path())};
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  ASSERT_TRUE(read_header(*control));

  write_all(*control, "OPEN 5 7\n");
  const auto video = mux.next_tunnel();
  ASSERT_TRUE(video);
  const auto header = read_header(*video);
  ASSERT_TRUE(header);

  // Reading before a launch claimed the token closes the channel and withdraws its token.
  write_all(*video, "V");
  char byte = 0;
  EXPECT_EQ(read_exact(*video, &byte, 1), read_e::closed);
  EXPECT_EQ(usb_stream_tunnel::claim_video(header->at("token").get<std::string>()), nullptr);
}

TEST(UsbStreamTunnelRun, WritesQueuedVideoAsFastAsVoidLinkReadsIt) {
  fake_usbmuxd mux {unique_socket_path()};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path())};
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  ASSERT_TRUE(read_header(*control));
  write_all(*control, "OPEN 4 7\n");
  const auto video = mux.next_tunnel();
  ASSERT_TRUE(video);
  const auto header = read_header(*video);
  ASSERT_TRUE(header);
  const auto channel = usb_stream_tunnel::claim_video(header->at("token").get<std::string>());
  ASSERT_TRUE(channel);
  write_all(*video, "V");
  ASSERT_TRUE(channel->wait_for_reader(io_timeout));

  // About 4 MB of 60 KB frames, what a few seconds of scrolling sends. Sleeping 5 ms whenever
  // usbmuxd's 8 KB socket buffer was full held this to about 11 Mbit/s, over 2.5 s; waiting for
  // the socket to take more moves it as fast as the reader reads.
  std::string expected;
  for (int frame = 0; frame < 64; ++frame) {
    std::vector<char> batch;
    ASSERT_TRUE(usb_stream_tunnel::append_video_datagram(batch, {}, std::string(60'000, static_cast<char>('a' + frame % 26))));
    expected.append(batch.begin(), batch.end());
    ASSERT_TRUE(channel->enqueue(std::move(batch)));
  }
  std::string received(expected.size(), '\0');
  const auto started = steady::now();
  ASSERT_EQ(read_exact(*video, received.data(), received.size()), read_e::complete);
  EXPECT_LT(steady::now() - started, 1s);
  EXPECT_EQ(received, expected);
}

TEST(UsbStreamTunnelRun, EndsAnOfferWhoseCommandNeverEnds) {
  fake_usbmuxd mux {unique_socket_path()};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path())};
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  ASSERT_TRUE(read_header(*control));

  write_all(*control, std::string(40, 'O'));
  char byte = 0;
  EXPECT_EQ(read_exact(*control, &byte, 1), read_e::closed);
}

TEST(UsbStreamTunnelRun, AcceptsABinaryConnectResult) {
  fake_usbmuxd mux {unique_socket_path(), fake_usbmuxd::connect_reply_e::binary_ok};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path())};
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  const auto offer = read_header(*control);
  ASSERT_TRUE(offer);
  EXPECT_EQ(offer->at("type"), "offer");
}

TEST(UsbStreamTunnelRun, KeepsAskingAnIpadWhereVoidLinkIsNotListening) {
  fake_usbmuxd mux {unique_socket_path(), fake_usbmuxd::connect_reply_e::refuse};
  util::jthread tunnel {usb_stream_tunnel::run, test_options(mux.path())};
  EXPECT_TRUE(eventually([&mux] {
    return mux.connect_requests() >= 3;
  }));
  EXPECT_FALSE(mux.next_tunnel(10ms));
}

TEST(UsbStreamTunnelRun, FindsUsbmuxOnceItStarts) {
  const auto path = unique_socket_path();
  std::filesystem::remove(path);
  util::jthread tunnel {usb_stream_tunnel::run, test_options(path)};
  std::this_thread::sleep_for(100ms);

  fake_usbmuxd mux {path};
  const auto control = mux.next_tunnel();
  ASSERT_TRUE(control);
  const auto offer = read_header(*control);
  ASSERT_TRUE(offer);
  EXPECT_EQ(offer->at("type"), "offer");
}

TEST(UsbStreamTunnelRun, StopsPromptlyWhileUsbmuxIsUnavailable) {
  auto options = test_options(unique_socket_path());
  options.discovery_interval = 10s;
  util::jthread tunnel {usb_stream_tunnel::run, std::move(options)};
  std::this_thread::sleep_for(50ms);

  const auto started = steady::now();
  tunnel.request_stop();
  tunnel.join();
  EXPECT_LT(steady::now() - started, 1s);
}

TEST(UsbStreamTunnelRun, RefusesAnUnusableLocalAddressOrMissingIdMaker) {
  for (const auto address : {"0.0.0.0", "::", "not an address", "224.0.0.1"}) {
    auto options = test_options(unique_socket_path());
    options.local_address = address;
    // With no way to stop it, run() returning at all shows it refused to start.
    usb_stream_tunnel::run(util::stop_token {}, options);
  }
  auto options = test_options(unique_socket_path());
  options.make_id = nullptr;
  usb_stream_tunnel::run(util::stop_token {}, options);
  SUCCEED();
}
