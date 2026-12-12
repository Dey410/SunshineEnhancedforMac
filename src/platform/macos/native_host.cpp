/**
 * @file src/platform/macos/native_host.cpp
 * @brief Runs Sunshine Enhanced as the service of the native macOS app, which starts it as a child process.
 */
// header include
#include "native_host.h"

// standard includes
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

// platform includes
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

// lib includes
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

namespace platf::native_host {
  namespace {
    constexpr std::size_t min_token_length = 32;
    constexpr std::size_t max_token_length = 128;
    constexpr std::size_t max_line_length = 4096;
    constexpr std::size_t max_app_line_length = 16 * 1024 * 1024;  ///< Fits a routing table of thousands of entries.
    constexpr int token_timeout_ms = 10000;

    /**
     * @brief The state of the connection to the app, shared by the API, the watcher and the event publishers.
     */
    struct state_t {
      std::mutex mutex;  ///< Guards fd, the wake pipe, watcher and writes to the socket.
      int fd = -1;  ///< The app's socket, or -1.
      int wake_read = -1;  ///< The wake pipe's end the watcher waits on, or -1.
      int wake_write = -1;  ///< The wake pipe's end stop() writes to, or -1.
      std::string token;  ///< The app's token; set before active turns true and never changed while active.
      std::atomic_bool active {false};  ///< Whether start() succeeded and stop() has not run.
      std::atomic_bool stopping {false};  ///< Whether stop() asked the watcher to end.
      std::thread watcher;  ///< Reads the app's answers and waits for it to close its end.

      std::mutex requests_mutex;  ///< Guards reading, next_request and requests.
      std::condition_variable answered;  ///< Signaled when an answer arrives or the watcher ends.
      bool reading = false;  ///< Whether the watcher still reads the socket, so answers can still arrive.
      std::uint64_t next_request = 1;  ///< The number of the next routing table request.
      std::map<std::uint64_t, std::optional<std::vector<std::byte>>> requests;  ///< Requests waiting, with their answers once they arrive.
    };

    /**
     * @brief The one connection to the app.
     * @details Never destroyed, so a process that exits without calling stop() doesn't destroy a
     *          joinable thread.
     * @return The state.
     */
    state_t &state() {
      static auto *const instance = new state_t;
      return *instance;
    }

    bool is_hex(const std::string_view text) {
      return std::ranges::all_of(text, [](const char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
      });
    }

    std::string json_line(const nlohmann::json &message) {
      // Device names come from clients: replace invalid UTF-8 rather than throw.
      return message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    }

    /**
     * @brief Read one line, waiting at most a timeout in total.
     * @param fd The descriptor to read.
     * @param timeout_ms How long to wait in total.
     * @return The line without its newline, or nullopt on timeout, end of file, error, or an overlong line.
     */
    std::optional<std::string> read_line(const int fd, const int timeout_ms) {
      std::string line;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
      while (line.size() < max_line_length) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
          return std::nullopt;
        }
        pollfd waiting {fd, POLLIN, 0};
        const int ready = poll(&waiting, 1, static_cast<int>(left));
        if (ready < 0 && errno == EINTR) {
          continue;
        }
        if (ready <= 0) {
          return std::nullopt;
        }
        char c = 0;
        const auto got = read(fd, &c, 1);
        if (got < 0 && errno == EINTR) {
          continue;
        }
        if (got <= 0) {
          return std::nullopt;
        }
        if (c == '\n') {
          return line;
        }
        line.push_back(c);
      }
      return std::nullopt;
    }

    void write_line(const std::string &line) {
      auto &s = state();
      std::lock_guard lock {s.mutex};
      if (s.fd < 0) {
        return;
      }
      std::size_t written = 0;
      while (written < line.size()) {
        const auto sent = write(s.fd, line.data() + written, line.size() - written);
        if (sent < 0 && errno == EINTR) {
          continue;
        }
        if (sent <= 0) {
          return;  // The app is gone; the watcher reports it.
        }
        written += static_cast<std::size_t>(sent);
      }
    }

    /**
     * @brief Decode standard base64, with its padding.
     * @param text The base64.
     * @return The bytes, or nullopt when the text isn't base64.
     */
    std::optional<std::vector<std::byte>> decode_base64(const std::string_view text) {
      if (text.size() % 4 != 0) {
        return std::nullopt;
      }
      std::vector<std::byte> bytes(text.size() / 4 * 3);
      if (text.empty()) {
        return bytes;
      }
      const int decoded = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(bytes.data()), reinterpret_cast<const unsigned char *>(text.data()), static_cast<int>(text.size()));
      if (decoded < 0) {
        return std::nullopt;
      }
      // EVP_DecodeBlock counts the padding as zero bytes.
      std::size_t padding = 0;
      if (text.ends_with("==")) {
        padding = 2;
      } else if (text.ends_with('=')) {
        padding = 1;
      }
      bytes.resize(static_cast<std::size_t>(decoded) - padding);
      return bytes;
    }

    /**
     * @brief Act on one line from the app: hand an answer to the request waiting for it.
     * @param line The line, without its newline. Lines that answer nothing are ignored.
     */
    void handle_app_line(const std::string_view line) {
      auto answer = parse_routes_line(line);
      if (!answer) {
        return;
      }
      auto &s = state();
      std::lock_guard lock {s.requests_mutex};
      const auto request = s.requests.find(answer->id);
      if (request == s.requests.end() || request->second) {
        return;  // It already gave up waiting, or this repeats an answer.
      }
      request->second = std::move(answer->dump);
      s.answered.notify_all();
    }

    /**
     * @brief Read the app's lines until it closes its end or stop() writes to the wake pipe.
     * @details Never blocks in a read: macOS can lose the wakeup when another thread calls shutdown()
     *          just as a read starts to block, which left stop() waiting for this thread forever.
     * @param fd The app's socket.
     * @param wake_fd The wake pipe's read end.
     * @param on_app_gone Called at the end, unless stop() asked for it.
     */
    void watch(const int fd, const int wake_fd, const std::function<void()> on_app_gone) {
      std::string line;
      bool discarding = false;  // The current line grew too long; drop it up to its newline.
      char buffer[4096];
      while (true) {
        pollfd waiting[] {{fd, POLLIN, 0}, {wake_fd, POLLIN, 0}};
        if (poll(waiting, std::size(waiting), -1) < 0) {
          if (errno == EINTR) {
            continue;
          }
          break;
        }
        if (waiting[1].revents != 0) {
          break;
        }
        const auto got = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (got < 0 && (errno == EINTR || errno == EAGAIN)) {
          continue;
        }
        if (got <= 0) {
          break;
        }
        for (const char c : std::string_view {buffer, static_cast<std::size_t>(got)}) {
          if (c == '\n') {
            if (!discarding) {
              handle_app_line(line);
            }
            line.clear();
            discarding = false;
          } else if (!discarding) {
            line.push_back(c);
            if (line.size() > max_app_line_length) {
              line.clear();
              line.shrink_to_fit();
              discarding = true;
            }
          }
        }
      }
      auto &s = state();
      {
        std::lock_guard lock {s.requests_mutex};
        s.reading = false;
        s.answered.notify_all();
      }
      if (!s.stopping.load(std::memory_order_acquire) && on_app_gone) {
        on_app_gone();
      }
    }
  }  // namespace

  std::optional<int> parse_fd_flag(const std::string_view arg) {
    if (!arg.starts_with(fd_flag)) {
      return std::nullopt;
    }
    const auto digits = arg.substr(fd_flag.size());
    int fd = -1;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), fd);
    if (digits.empty() || error != std::errc {} || end != digits.data() + digits.size() || fd <= STDERR_FILENO) {
      return std::nullopt;
    }
    return fd;
  }

  std::optional<std::string> parse_token_line(const std::string_view line) {
    const auto message = nlohmann::json::parse(line, nullptr, false);
    if (!message.is_object() || !message.contains("token") || !message["token"].is_string()) {
      return std::nullopt;
    }
    auto token = message["token"].get<std::string>();
    if (token.size() < min_token_length || token.size() > max_token_length || !is_hex(token)) {
      return std::nullopt;
    }
    return token;
  }

  std::string ready_line(const std::uint16_t https_port, const std::string_view cert_sha256) {
    return json_line({{"type", "ready"}, {"https_port", https_port}, {"cert_sha256", cert_sha256}});
  }

  std::string event_line(const std::string_view type, const std::string_view name) {
    return json_line({{"type", type}, {"name", name}});
  }

  std::string routes_request_line(const std::uint64_t id) {
    return json_line({{"type", "routes_request"}, {"id", id}});
  }

  std::optional<routes_answer_t> parse_routes_line(const std::string_view line) {
    const auto message = nlohmann::json::parse(line, nullptr, false);
    if (!message.is_object() || message.value("type", nlohmann::json()) != "routes") {
      return std::nullopt;
    }
    const auto id = message.find("id");
    const auto dump = message.find("dump");
    if (id == message.end() || !id->is_number_unsigned() || dump == message.end() || !dump->is_string()) {
      return std::nullopt;
    }
    auto bytes = decode_base64(dump->get<std::string>());
    if (!bytes) {
      return std::nullopt;
    }
    return routes_answer_t {id->get<std::uint64_t>(), std::move(*bytes)};
  }

  bool is_loopback(const std::string_view address) {
    return address.starts_with("127.") || address == "::1" || address.starts_with("::ffff:127.");
  }

  bool bearer_matches(const std::string_view token, const std::string_view authorization) {
    constexpr std::string_view scheme = "Bearer ";
    if (token.empty() || authorization.size() != scheme.size() + token.size() || !authorization.starts_with(scheme)) {
      return false;
    }
    return CRYPTO_memcmp(authorization.data() + scheme.size(), token.data(), token.size()) == 0;
  }

  std::string certificate_sha256(const std::string_view pem) {
    BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if (!bio) {
      return {};
    }
    X509 *cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
    BIO_free(bio);
    if (!cert) {
      return {};
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    const bool ok = X509_digest(cert, EVP_sha256(), digest, &length) == 1;
    X509_free(cert);
    if (!ok) {
      return {};
    }
    std::string hex;
    hex.reserve(length * 2);
    for (unsigned int i = 0; i < length; ++i) {
      char pair[3];
      std::snprintf(pair, sizeof(pair), "%02x", digest[i]);
      hex += pair;
    }
    return hex;
  }

  bool start(const int fd, std::function<void()> on_app_gone) {
    auto &s = state();
    if (s.active.load(std::memory_order_acquire)) {
      return false;
    }
    // Apps and helpers Sunshine Enhanced launches must not hold the socket open after it exits.
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    // Writing after the app is gone must fail, not kill the process with SIGPIPE.
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));

    const auto line = read_line(fd, token_timeout_ms);
    const auto token = line ? parse_token_line(*line) : std::nullopt;
    int wake[2];
    if (!token || pipe(wake) != 0) {
      close(fd);
      return false;
    }
    for (const int end : wake) {
      fcntl(end, F_SETFD, FD_CLOEXEC);
    }

    std::lock_guard lock {s.mutex};
    s.fd = fd;
    s.wake_read = wake[0];
    s.wake_write = wake[1];
    s.token = *token;
    s.stopping.store(false, std::memory_order_release);
    {
      std::lock_guard requests_lock {s.requests_mutex};
      s.reading = true;
    }
    s.active.store(true, std::memory_order_release);
    s.watcher = std::thread(watch, fd, s.wake_read, std::move(on_app_gone));
    return true;
  }

  bool active() {
    return state().active.load(std::memory_order_acquire);
  }

  void send_ready(const std::uint16_t https_port, const std::string_view cert_pem) {
    if (active()) {
      write_line(ready_line(https_port, certificate_sha256(cert_pem)));
    }
  }

  void publish(const std::string_view type, const std::string_view name) {
    if (active()) {
      write_line(event_line(type, name));
    }
  }

  std::optional<std::vector<std::byte>> routing_table(const std::chrono::milliseconds timeout) {
    if (!active()) {
      return std::nullopt;
    }
    auto &s = state();
    std::uint64_t id = 0;
    {
      std::lock_guard lock {s.requests_mutex};
      if (!s.reading) {
        return std::nullopt;
      }
      id = s.next_request++;
      s.requests.emplace(id, std::nullopt);
    }
    write_line(routes_request_line(id));

    std::unique_lock lock {s.requests_mutex};
    s.answered.wait_for(lock, timeout, [&s, id] {
      return !s.reading || s.requests[id].has_value();
    });
    auto answer = std::move(s.requests[id]);
    s.requests.erase(id);
    return answer;
  }

  bool accepts(const std::string_view remote_address, const std::string_view authorization) {
    return active() && is_loopback(remote_address) && bearer_matches(state().token, authorization);
  }

  void stop() {
    auto &s = state();
    std::thread watcher;
    {
      std::lock_guard lock {s.mutex};
      if (s.fd < 0) {
        return;
      }
      s.stopping.store(true, std::memory_order_release);
      s.active.store(false, std::memory_order_release);
      write(s.wake_write, "", 1);  // wakes the watcher's poll
      watcher = std::move(s.watcher);
    }
    if (watcher.joinable()) {
      if (watcher.get_id() == std::this_thread::get_id()) {
        watcher.detach();
      } else {
        watcher.join();
      }
    }
    std::lock_guard lock {s.mutex};
    for (int *const end : {&s.fd, &s.wake_read, &s.wake_write}) {
      close(*end);
      *end = -1;
    }
    s.token.clear();
  }
}  // namespace platf::native_host
