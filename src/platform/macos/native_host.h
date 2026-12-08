/**
 * @file src/platform/macos/native_host.h
 * @brief Runs Sunshine Enhanced as the service of the native macOS app, which starts it as a child process.
 * @details The app passes one end of a socket pair as `--native-host-fd=<fd>`. Over it the app sends
 *          one JSON line with an access token, and Sunshine Enhanced answers with one JSON line saying where
 *          its HTTPS API listens and which certificate it presents, then one JSON line per event the
 *          menu bar used to show. When the app goes away the socket reads end of file, and Sunshine Enhanced
 *          shuts down instead of running on without its app.
 *
 *          Sunshine Enhanced can also ask the app for this Mac's routing table. macOS shows other devices'
 *          hardware addresses only to code with Local Network access, and it grants that access by
 *          the bundle's main executable, which is the app, so the service reads the table through it.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platf::native_host {
  /**
   * @brief The command-line flag that names the app's socket.
   */
  constexpr std::string_view fd_flag = "--native-host-fd=";

  /**
   * @brief The exit status that asks the app to start Sunshine Enhanced again, used for restarts.
   * @details Sunshine Enhanced restarts itself by executing its own binary again when it runs alone. As the
   *          app's service it exits with this status instead, so the app owns the new process.
   */
  constexpr int restart_exit_code = 75;

  /**
   * @brief Read the app's socket from a command-line argument.
   * @param arg One command-line argument.
   * @return The file descriptor, or nullopt when the argument is not the flag or names no usable descriptor.
   *         Standard input, output and error (0 to 2) are never accepted.
   */
  std::optional<int> parse_fd_flag(std::string_view arg);

  /**
   * @brief Read the access token from the app's first line.
   * @param line The line, without its newline.
   * @return The token, or nullopt when the line is not `{"token":"..."}` with 32 to 128 hexadecimal digits.
   */
  std::optional<std::string> parse_token_line(std::string_view line);

  /**
   * @brief The line that tells the app where the HTTPS API listens.
   * @param https_port The port of the HTTPS API.
   * @param cert_sha256 The SHA-256 of the certificate the API presents, in lowercase hexadecimal.
   * @return The line, ending in a newline.
   */
  std::string ready_line(std::uint16_t https_port, std::string_view cert_sha256);

  /**
   * @brief The line that tells the app about an event.
   * @param type What happened, such as `stream_started`.
   * @param name The app or device it concerns, or empty.
   * @return The line, ending in a newline.
   */
  std::string event_line(std::string_view type, std::string_view name);

  /**
   * @brief The line that asks the app for this Mac's routing table.
   * @param id The request's number, which the answer repeats.
   * @return The line, ending in a newline.
   */
  std::string routes_request_line(std::uint64_t id);

  /**
   * @brief The app's answer to a routing table request.
   */
  struct routes_answer_t {
    std::uint64_t id;  ///< The number of the request it answers.
    std::vector<std::byte> dump;  ///< The routing messages, as sysctl NET_RT_DUMP and NET_RT_FLAGS return them.
  };

  /**
   * @brief Read the app's answer to a routing table request.
   * @param line The line, without its newline.
   * @return The answer, or nullopt when the line is not `{"type":"routes","id":<number>,"dump":"<base64>"}`.
   */
  std::optional<routes_answer_t> parse_routes_line(std::string_view line);

  /**
   * @brief Whether an address belongs to this Mac's loopback interface.
   * @param address A normalized IPv4 or IPv6 address, as the HTTPS server reports it.
   * @return True for 127.0.0.0/8, ::1, and IPv4-mapped loopback addresses.
   */
  bool is_loopback(std::string_view address);

  /**
   * @brief Whether an Authorization header carries a token.
   * @details Compares in constant time, so the comparison doesn't reveal how much of a guess matched.
   * @param token The expected token. An empty token matches nothing.
   * @param authorization The request's Authorization header.
   * @return True when the header is exactly `Bearer <token>`.
   */
  bool bearer_matches(std::string_view token, std::string_view authorization);

  /**
   * @brief The SHA-256 of a PEM certificate's DER encoding, as the app sees it in the TLS handshake.
   * @param pem The certificate in PEM.
   * @return Lowercase hexadecimal, or empty when the PEM holds no certificate.
   */
  std::string certificate_sha256(std::string_view pem);

  /**
   * @brief Start serving the app: read its token from the socket and watch the socket for its end.
   * @param fd The app's socket.
   * @param on_app_gone Called once, from a background thread, when the app closes its end.
   * @return True when the app sent a valid token in time; false otherwise, and the socket is closed.
   */
  bool start(int fd, std::function<void()> on_app_gone);

  /**
   * @brief Whether Sunshine Enhanced runs as the app's service.
   * @return True between a successful start() and stop().
   */
  bool active();

  /**
   * @brief Tell the app where the HTTPS API listens. Does nothing when not active.
   * @param https_port The port of the HTTPS API.
   * @param cert_pem The certificate the API presents, in PEM.
   */
  void send_ready(std::uint16_t https_port, std::string_view cert_pem);

  /**
   * @brief Tell the app about an event. Does nothing when not active.
   * @param type What happened, such as `stream_started`.
   * @param name The app or device it concerns, or empty.
   */
  void publish(std::string_view type, std::string_view name = {});

  /**
   * @brief Ask the app for this Mac's routing table, which it reads with its Local Network access.
   * @param timeout How long to wait for the answer.
   * @return The routing messages, or nullopt when not active, when the app has gone, or when no
   *         answer came in time.
   */
  std::optional<std::vector<std::byte>> routing_table(std::chrono::milliseconds timeout);

  /**
   * @brief Whether a request carries the app's token over loopback.
   * @param remote_address The request's normalized remote address.
   * @param authorization The request's Authorization header.
   * @return True only while active, from loopback, with the exact token.
   */
  bool accepts(std::string_view remote_address, std::string_view authorization);

  /**
   * @brief Stop watching the socket and close it. The app-gone callback is not called after this.
   */
  void stop();
}  // namespace platf::native_host
