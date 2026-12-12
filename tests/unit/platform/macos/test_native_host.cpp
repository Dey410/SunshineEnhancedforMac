/**
 * @file tests/unit/platform/macos/test_native_host.cpp
 * @brief Tests for running Sunshine Enhanced as the native macOS app's service.
 * @details The connection tests play the app over a real socket pair: they send the token, read
 *          what Sunshine Enhanced answers, answer its routing table requests, and close their end to see
 *          Sunshine Enhanced notice.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <set>
#include <string>
#include <vector>

// platform includes
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "src/platform/macos/native_host.h"

using namespace platf::native_host;

namespace {
  const std::string test_token = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

  // A throwaway self-signed certificate; its fingerprint is from `openssl x509 -fingerprint -sha256`.
  constexpr std::string_view test_cert_pem = R"(-----BEGIN CERTIFICATE-----
MIIBbDCCARKgAwIBAgIUMiLSA9eQHXQzWo1guz5vvTBAcmMwCgYIKoZIzj0EAwIw
GzEZMBcGA1UEAwwQbmF0aXZlLWhvc3QtdGVzdDAgFw0yNjEyMDQxMTQyMDNaGA8y
MTI2MTExMDExNDIwM1owGzEZMBcGA1UEAwwQbmF0aXZlLWhvc3QtdGVzdDBZMBMG
ByqGSM49AgEGCCqGSM49AwEHA0IABNYlC1w9JqOoiqAQzqeRsm7pdTssZvvfh7Di
09t0I7kpwXV/BgujlYqA2H/mLl4er8U9cn6mfS060Tp2UM5VKgKjMjAwMB0GA1Ud
DgQWBBRKr787uCD7aQFBzywjSiZKYPkjnzAPBgNVHRMBAf8EBTADAQH/MAoGCCqG
SM49BAMCA0gAMEUCIHEtt9kaH2vOoukCtQPjk8CtwQFJ9ftMPm8QiIMQY0jtAiEA
1WgrRNvgqv1J7lV5R7G6/G22lAEbVZVWqkPiwz9fYaI=
-----END CERTIFICATE-----
)";
  constexpr std::string_view test_cert_sha256 = "a0c40da354d5d02981377eaf1a4e6aadc531b088abfcde25a1a0b6620c6ddfef";

  /**
   * @brief Write all of a string to a descriptor.
   * @param fd The descriptor.
   * @param text What to write.
   */
  void write_all(const int fd, const std::string &text) {
    std::size_t written = 0;
    while (written < text.size()) {
      const auto sent = write(fd, text.data() + written, text.size() - written);
      ASSERT_GT(sent, 0);
      written += static_cast<std::size_t>(sent);
    }
  }

  /**
   * @brief Read one line from a descriptor, giving up after a second.
   * @param fd The descriptor.
   * @return The line without its newline, or empty on timeout or end of file.
   */
  std::string read_line_from(const int fd) {
    std::string line;
    while (true) {
      pollfd waiting {fd, POLLIN, 0};
      if (poll(&waiting, 1, 1000) <= 0) {
        return {};
      }
      char c = 0;
      if (read(fd, &c, 1) != 1) {
        return {};
      }
      if (c == '\n') {
        return line;
      }
      line.push_back(c);
    }
  }

  /**
   * @brief Whether a descriptor has anything to read right now.
   * @param fd The descriptor.
   * @return True when a read wouldn't block.
   */
  bool readable_now(const int fd) {
    pollfd waiting {fd, POLLIN, 0};
    return poll(&waiting, 1, 0) > 0;
  }

  /**
   * @brief The descriptors this process has open.
   * @return Their numbers.
   */
  std::set<int> open_descriptors() {
    std::set<int> open;
    for (int fd = 0; fd < getdtablesize(); ++fd) {
      if (fcntl(fd, F_GETFD) != -1) {
        open.insert(fd);
      }
    }
    return open;
  }

  /**
   * @brief Bytes from small numbers, for comparing dumps.
   * @param values The bytes' values.
   * @return The bytes.
   */
  std::vector<std::byte> bytes_of(const std::initializer_list<int> values) {
    std::vector<std::byte> bytes;
    for (const int value : values) {
      bytes.push_back(static_cast<std::byte>(value));
    }
    return bytes;
  }

  /**
   * @brief Read a routing table request as the app does.
   * @param fd The app's end.
   * @return The request's number, or nullopt when the next line is no such request.
   */
  std::optional<std::uint64_t> read_routes_request(const int fd) {
    const auto message = nlohmann::json::parse(read_line_from(fd), nullptr, false);
    if (!message.is_object() || message.value("type", "") != "routes_request" || !message["id"].is_number_unsigned()) {
      return std::nullopt;
    }
    return message["id"].get<std::uint64_t>();
  }

  /**
   * @brief The app's answer to a routing table request.
   * @param id The request's number.
   * @param dump_base64 The dump, in base64.
   * @return The line, ending in a newline.
   */
  std::string routes_answer(const std::uint64_t id, const std::string_view dump_base64) {
    return nlohmann::json {{"type", "routes"}, {"id", id}, {"dump", dump_base64}}.dump() + "\n";
  }

  /**
   * @brief A socket pair whose first end plays the app and whose second end is Sunshine Enhanced's.
   */
  class NativeHostConnection: public ::testing::Test {
  protected:
    void SetUp() override {
      int fds[2];
      ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
      app_fd = fds[0];
      host_fd = fds[1];
    }

    void TearDown() override {
      stop();  // closes host_fd when start() took it
      if (fcntl(host_fd, F_GETFD) != -1) {
        close(host_fd);  // start() never took it
      }
      if (app_fd >= 0) {
        close(app_fd);
      }
    }

    /**
     * @brief Send the token as the app does, then start serving it.
     * @param on_app_gone Called when the app's end closes.
     * @return What start() returned.
     */
    bool start_with_token(std::function<void()> on_app_gone = {}) {
      write_all(app_fd, R"({"token":")" + test_token + "\"}\n");
      return start(host_fd, std::move(on_app_gone));
    }

    int app_fd = -1;  ///< The app's end.
    int host_fd = -1;  ///< Sunshine Enhanced's end, handed to start().
  };
}  // namespace

TEST(NativeHostProtocol, FdFlagNamesTheSocket) {
  EXPECT_EQ(parse_fd_flag("--native-host-fd=3"), 3);
  EXPECT_EQ(parse_fd_flag("--native-host-fd=1024"), 1024);
}

TEST(NativeHostProtocol, FdFlagRejectsAnythingElse) {
  EXPECT_FALSE(parse_fd_flag("--native-host-fd="));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=abc"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=3x"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=-4"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=99999999999999999999"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=3 "));
  EXPECT_FALSE(parse_fd_flag("--native-host=3"));
  EXPECT_FALSE(parse_fd_flag("port=47989"));
  EXPECT_FALSE(parse_fd_flag(""));
}

TEST(NativeHostProtocol, FdFlagNeverTakesStandardStreams) {
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=0"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=1"));
  EXPECT_FALSE(parse_fd_flag("--native-host-fd=2"));
}

TEST(NativeHostProtocol, TokenLineGivesTheToken) {
  EXPECT_EQ(parse_token_line(R"({"token":")" + test_token + "\"}"), test_token);
  EXPECT_EQ(parse_token_line(R"({"token":"ABCDEF0123456789abcdef0123456789"})"), "ABCDEF0123456789abcdef0123456789");
}

TEST(NativeHostProtocol, TokenLineRejectsWeakOrMalformedTokens) {
  EXPECT_FALSE(parse_token_line(R"({"token":"0123456789abcdef0123456789abcde"})"));  // 31 digits
  EXPECT_FALSE(parse_token_line(R"({"token":")" + std::string(129, 'a') + "\"}"));
  EXPECT_FALSE(parse_token_line(R"({"token":"0123456789abcdef0123456789abcdeg"})"));
  EXPECT_FALSE(parse_token_line(R"({"token":12345})"));
  EXPECT_FALSE(parse_token_line(R"({"other":"0123456789abcdef0123456789abcdef"})"));
  EXPECT_FALSE(parse_token_line(R"(["0123456789abcdef0123456789abcdef"])"));
  EXPECT_FALSE(parse_token_line("not json"));
  EXPECT_FALSE(parse_token_line(""));
}

TEST(NativeHostProtocol, ReadyLineSaysWhereTheApiListens) {
  const auto line = ready_line(47990, test_cert_sha256);
  ASSERT_FALSE(line.empty());
  EXPECT_EQ(line.back(), '\n');
  EXPECT_EQ(line.find('\n'), line.size() - 1);
  const auto message = nlohmann::json::parse(line);
  EXPECT_EQ(message["type"], "ready");
  EXPECT_EQ(message["https_port"], 47990);
  EXPECT_EQ(message["cert_sha256"], test_cert_sha256);
}

TEST(NativeHostProtocol, EventLineCarriesTypeAndName) {
  const auto message = nlohmann::json::parse(event_line("stream_started", "桌面"));
  EXPECT_EQ(message["type"], "stream_started");
  EXPECT_EQ(message["name"], "桌面");
}

TEST(NativeHostProtocol, EventLineSurvivesInvalidUtf8FromClients) {
  const std::string broken = "iPad\xff\xfe";
  std::string line;
  ASSERT_NO_THROW(line = event_line("paired", broken));
  const auto message = nlohmann::json::parse(line);
  EXPECT_EQ(message["type"], "paired");
  EXPECT_TRUE(message["name"].get<std::string>().starts_with("iPad"));
}

TEST(NativeHostProtocol, RoutesRequestLineCarriesItsNumber) {
  const auto line = routes_request_line(7);
  ASSERT_TRUE(line.ends_with('\n'));
  const auto message = nlohmann::json::parse(line);
  EXPECT_EQ(message["type"], "routes_request");
  EXPECT_EQ(message["id"], 7);
}

TEST(NativeHostProtocol, RoutesLineGivesTheDump) {
  const auto answer = parse_routes_line(R"({"type":"routes","id":3,"dump":"AAEC/w=="})");
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->id, 3u);
  EXPECT_EQ(answer->dump, bytes_of({0x00, 0x01, 0x02, 0xff}));
  EXPECT_EQ(parse_routes_line(R"({"type":"routes","id":4,"dump":"AAECAwQ="})")->dump, bytes_of({0, 1, 2, 3, 4}));
  EXPECT_EQ(parse_routes_line(R"({"type":"routes","id":5,"dump":"AAEC"})")->dump, bytes_of({0, 1, 2}));
  EXPECT_TRUE(parse_routes_line(R"({"type":"routes","id":6,"dump":""})")->dump.empty());
}

TEST(NativeHostProtocol, RoutesLineRejectsAnythingElse) {
  EXPECT_FALSE(parse_routes_line(""));
  EXPECT_FALSE(parse_routes_line("not json"));
  EXPECT_FALSE(parse_routes_line(R"(["routes",1,"AAEC"])"));
  EXPECT_FALSE(parse_routes_line(R"({"id":1,"dump":"AAEC"})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"token","id":1,"dump":"AAEC"})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","dump":"AAEC"})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":-1,"dump":"AAEC"})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":"1","dump":"AAEC"})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":1})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":1,"dump":[0,1,2]})"));
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":1,"dump":"AAE"})"));  // not a multiple of four
  EXPECT_FALSE(parse_routes_line(R"({"type":"routes","id":1,"dump":"AA!C"})"));  // not base64
}

TEST(NativeHostProtocol, LoopbackAddresses) {
  EXPECT_TRUE(is_loopback("127.0.0.1"));
  EXPECT_TRUE(is_loopback("127.1.2.3"));
  EXPECT_TRUE(is_loopback("::1"));
  EXPECT_TRUE(is_loopback("::ffff:127.0.0.1"));
  EXPECT_FALSE(is_loopback("192.168.1.31"));
  EXPECT_FALSE(is_loopback("10.0.0.127"));
  EXPECT_FALSE(is_loopback("::ffff:192.168.1.31"));
  EXPECT_FALSE(is_loopback("2001:db8::20"));
  EXPECT_FALSE(is_loopback("::"));
  EXPECT_FALSE(is_loopback(""));
}

TEST(NativeHostProtocol, BearerMatchesOnlyTheExactHeader) {
  EXPECT_TRUE(bearer_matches(test_token, "Bearer " + test_token));
  EXPECT_FALSE(bearer_matches(test_token, "bearer " + test_token));
  EXPECT_FALSE(bearer_matches(test_token, "Bearer  " + test_token));
  EXPECT_FALSE(bearer_matches(test_token, "Bearer " + test_token + " "));
  EXPECT_FALSE(bearer_matches(test_token, "Bearer " + test_token.substr(1)));
  EXPECT_FALSE(bearer_matches(test_token, "Bearer " + std::string(test_token.size(), '0')));
  EXPECT_FALSE(bearer_matches(test_token, "Basic " + test_token));
  EXPECT_FALSE(bearer_matches(test_token, ""));
}

TEST(NativeHostProtocol, EmptyTokenMatchesNothing) {
  EXPECT_FALSE(bearer_matches("", "Bearer "));
  EXPECT_FALSE(bearer_matches("", ""));
}

TEST(NativeHostProtocol, CertificateFingerprintMatchesOpenssl) {
  EXPECT_EQ(certificate_sha256(test_cert_pem), test_cert_sha256);
}

TEST(NativeHostProtocol, CertificateFingerprintOfNoCertificateIsEmpty) {
  EXPECT_EQ(certificate_sha256(""), "");
  EXPECT_EQ(certificate_sha256("-----BEGIN CERTIFICATE-----\nnot base64\n-----END CERTIFICATE-----\n"), "");
}

TEST(NativeHostProtocol, RestartUsesItsOwnExitStatus) {
  EXPECT_EQ(restart_exit_code, 75);
  EXPECT_NE(restart_exit_code, 0);
}

TEST_F(NativeHostConnection, ValidTokenStartsServing) {
  ASSERT_TRUE(start_with_token());
  EXPECT_TRUE(active());
}

TEST_F(NativeHostConnection, SocketIsNotInheritedByLaunchedProcesses) {
  ASSERT_TRUE(start_with_token());
  EXPECT_NE(fcntl(host_fd, F_GETFD) & FD_CLOEXEC, 0);
}

TEST_F(NativeHostConnection, ItsOwnDescriptorsAreNotInheritedAndEndWithIt) {
  auto before = open_descriptors();
  ASSERT_TRUE(start_with_token());
  for (const int fd : open_descriptors()) {
    if (!before.contains(fd)) {
      EXPECT_NE(fcntl(fd, F_GETFD) & FD_CLOEXEC, 0) << "descriptor " << fd;
    }
  }
  stop();
  before.erase(host_fd);
  EXPECT_EQ(open_descriptors(), before);
}

TEST_F(NativeHostConnection, AcceptsTheTokenOnlyOverLoopback) {
  ASSERT_TRUE(start_with_token());
  EXPECT_TRUE(accepts("127.0.0.1", "Bearer " + test_token));
  EXPECT_TRUE(accepts("::1", "Bearer " + test_token));
  EXPECT_FALSE(accepts("192.168.1.31", "Bearer " + test_token));
  EXPECT_FALSE(accepts("127.0.0.1", "Bearer " + std::string(test_token.size(), 'f')));
  EXPECT_FALSE(accepts("127.0.0.1", ""));
}

TEST_F(NativeHostConnection, ReadyLineReachesTheApp) {
  ASSERT_TRUE(start_with_token());
  send_ready(47990, test_cert_pem);
  const auto message = nlohmann::json::parse(read_line_from(app_fd));
  EXPECT_EQ(message["type"], "ready");
  EXPECT_EQ(message["https_port"], 47990);
  EXPECT_EQ(message["cert_sha256"], test_cert_sha256);
}

TEST_F(NativeHostConnection, EventsReachTheAppInOrder) {
  ASSERT_TRUE(start_with_token());
  publish("stream_started", "桌面 · 扩展屏");
  publish("pin_required");
  const auto first = nlohmann::json::parse(read_line_from(app_fd));
  const auto second = nlohmann::json::parse(read_line_from(app_fd));
  EXPECT_EQ(first["type"], "stream_started");
  EXPECT_EQ(first["name"], "桌面 · 扩展屏");
  EXPECT_EQ(second["type"], "pin_required");
  EXPECT_EQ(second["name"], "");
}

TEST_F(NativeHostConnection, BadTokenRefusesAndClosesTheSocket) {
  write_all(app_fd, "{\"token\":\"short\"}\n");
  EXPECT_FALSE(start(host_fd, {}));
  EXPECT_FALSE(active());
  errno = 0;
  EXPECT_EQ(fcntl(host_fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST_F(NativeHostConnection, AppClosingBeforeItsTokenRefuses) {
  close(app_fd);
  app_fd = -1;
  EXPECT_FALSE(start(host_fd, {}));
  EXPECT_FALSE(active());
}

TEST_F(NativeHostConnection, OverlongFirstLineRefuses) {
  write_all(app_fd, std::string(5000, 'a'));
  EXPECT_FALSE(start(host_fd, {}));
  EXPECT_FALSE(active());
}

TEST_F(NativeHostConnection, SecondStartWhileServingRefuses) {
  ASSERT_TRUE(start_with_token());
  int other[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, other), 0);
  EXPECT_FALSE(start(other[1], {}));
  close(other[0]);
  close(other[1]);
  EXPECT_TRUE(active());
}

TEST_F(NativeHostConnection, AppGoingAwayIsReported) {
  std::promise<void> gone;
  auto reported = gone.get_future();
  ASSERT_TRUE(start_with_token([&gone] {
    gone.set_value();
  }));
  close(app_fd);
  app_fd = -1;
  EXPECT_EQ(reported.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  stop();  // joins the watcher before the promise goes away
}

TEST_F(NativeHostConnection, ExtraBytesFromTheAppAreIgnored) {
  std::promise<void> gone;
  auto reported = gone.get_future();
  ASSERT_TRUE(start_with_token([&gone] {
    gone.set_value();
  }));
  write_all(app_fd, "anything else\n");
  EXPECT_EQ(reported.wait_for(std::chrono::milliseconds(200)), std::future_status::timeout);
  EXPECT_TRUE(active());
  stop();  // joins the watcher before the promise goes away
}

TEST_F(NativeHostConnection, PublishingAfterTheAppLeftDoesNotCrash) {
  std::promise<void> gone;
  auto reported = gone.get_future();
  ASSERT_TRUE(start_with_token([&gone] {
    gone.set_value();
  }));
  close(app_fd);
  app_fd = -1;
  ASSERT_EQ(reported.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  publish("stream_stopped", "桌面");  // writes into a closed socket: no SIGPIPE, no throw
  stop();  // joins the watcher before the promise goes away
  EXPECT_FALSE(active());
}

TEST_F(NativeHostConnection, StopEndsServingWithoutReportingTheAppGone) {
  bool reported = false;
  ASSERT_TRUE(start_with_token([&reported] {
    reported = true;
  }));
  stop();
  EXPECT_FALSE(active());
  EXPECT_FALSE(accepts("127.0.0.1", "Bearer " + test_token));
  EXPECT_FALSE(reported);
  EXPECT_EQ(read_line_from(app_fd), "");  // Sunshine Enhanced's end is closed
}

TEST_F(NativeHostConnection, StopRightAfterStartNeverHangs) {
  // Vary the delay so some stops land just as the watcher starts to wait. A lost wakeup hangs here.
  for (int round = 0; round < 3000; ++round) {
    ASSERT_TRUE(start_with_token());
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(round % 60);
    while (std::chrono::steady_clock::now() < until) {
    }
    stop();
    close(app_fd);
    SetUp();
  }
}

TEST_F(NativeHostConnection, StopFromTheAppGoneCallbackWorks) {
  std::promise<void> stopped;
  auto done = stopped.get_future();
  ASSERT_TRUE(start_with_token([&stopped] {
    stop();
    stopped.set_value_at_thread_exit();  // the watcher is detached: wait for it to be through
  }));
  close(app_fd);
  app_fd = -1;
  ASSERT_EQ(done.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_FALSE(active());
  EXPECT_EQ(fcntl(host_fd, F_GETFD), -1);
}

TEST_F(NativeHostConnection, NothingIsSentWhileNotServing) {
  send_ready(47990, test_cert_pem);
  publish("stream_started", "桌面");
  EXPECT_FALSE(readable_now(app_fd));
  EXPECT_FALSE(accepts("127.0.0.1", "Bearer " + test_token));
}

TEST_F(NativeHostConnection, StopWithoutStartDoesNothing) {
  stop();
  EXPECT_FALSE(active());
}

TEST_F(NativeHostConnection, RoutingTableComesFromTheApp) {
  ASSERT_TRUE(start_with_token());
  auto table = std::async(std::launch::async, [] {
    return routing_table(std::chrono::seconds(5));
  });
  const auto id = read_routes_request(app_fd);
  ASSERT_TRUE(id);
  write_all(app_fd, routes_answer(*id, "AAEC/w=="));
  ASSERT_EQ(table.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_EQ(table.get(), bytes_of({0x00, 0x01, 0x02, 0xff}));
}

TEST_F(NativeHostConnection, UnansweredRoutingTableRequestGivesUp) {
  ASSERT_TRUE(start_with_token());
  EXPECT_FALSE(routing_table(std::chrono::milliseconds(50)));
  EXPECT_TRUE(read_routes_request(app_fd));  // it did ask
  EXPECT_TRUE(active());
}

TEST_F(NativeHostConnection, OnlyTheAnswerToARequestCounts) {
  ASSERT_TRUE(start_with_token());
  auto unanswered = std::async(std::launch::async, [] {
    return routing_table(std::chrono::milliseconds(300));
  });
  const auto first = read_routes_request(app_fd);
  ASSERT_TRUE(first);
  write_all(app_fd, routes_answer(*first + 100, "AAEC") + "anything else\n" + R"({"type":"routes","id":1})"
                                                                              "\n");
  EXPECT_FALSE(unanswered.get());

  // An answer that comes too late is dropped, and the next request gets its own.
  write_all(app_fd, routes_answer(*first, "AAEC"));
  auto answered = std::async(std::launch::async, [] {
    return routing_table(std::chrono::seconds(5));
  });
  const auto second = read_routes_request(app_fd);
  ASSERT_TRUE(second);
  EXPECT_NE(*second, *first);
  write_all(app_fd, routes_answer(*second, "AAECAw=="));
  EXPECT_EQ(answered.get(), bytes_of({0, 1, 2, 3}));
}

TEST_F(NativeHostConnection, OverlongLineFromTheAppIsDropped) {
  ASSERT_TRUE(start_with_token());
  auto table = std::async(std::launch::async, [] {
    return routing_table(std::chrono::seconds(10));
  });
  const auto id = read_routes_request(app_fd);
  ASSERT_TRUE(id);
  // Longer than any line Sunshine Enhanced keeps, ending in what would otherwise be a valid answer.
  write_all(app_fd, std::string(16 * 1024 * 1024 + 1, ' ') + routes_answer(*id, "AAEC"));
  write_all(app_fd, routes_answer(*id, "AAECAw=="));
  EXPECT_EQ(table.get(), bytes_of({0, 1, 2, 3}));
}

TEST_F(NativeHostConnection, RoutingTableRequestEndsWhenTheAppGoes) {
  std::promise<void> gone;
  auto reported = gone.get_future();
  ASSERT_TRUE(start_with_token([&gone] {
    gone.set_value();
  }));
  auto table = std::async(std::launch::async, [] {
    return routing_table(std::chrono::seconds(30));
  });
  ASSERT_TRUE(read_routes_request(app_fd));
  close(app_fd);
  app_fd = -1;
  ASSERT_EQ(table.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_FALSE(table.get());
  ASSERT_EQ(reported.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_FALSE(routing_table(std::chrono::seconds(30)));  // nobody is left to answer: no wait
  stop();  // joins the watcher before the promise goes away
}

TEST_F(NativeHostConnection, NoRoutingTableWhileNotServing) {
  EXPECT_FALSE(routing_table(std::chrono::milliseconds(10)));
  EXPECT_FALSE(readable_now(app_fd));
}
