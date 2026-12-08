/**
 * @file src/usb_stream_tunnel.h
 * @brief VoidLink's wired streaming: GameStream over an iPad's USB cable, through usbmux.
 * @details Ported from Foundation Sunshine's Windows tunnel (AlkaidLab/foundation-sunshine,
 *          GPL-3.0, src/usb_stream_tunnel.cpp), which defines the protocol VoidLink speaks; see
 *          docs/usb_stream_tunnel.md. The host polls usbmux for iPads on USB, connects to the
 *          listener VoidLink opens on the iPad's loopback, and offers this host. VoidLink then
 *          asks for channels: each relays one GameStream port to this host's loopback, or carries
 *          the video stream directly, without UDP.
 */
#pragma once

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/jthread.h"

namespace usb_stream_tunnel {
  /// The services VoidLink reaches, in this order: HTTP, HTTPS, RTSP, video, control, audio, and microphone.
  using ports_t = std::array<std::uint16_t, 7>;

  /// The HTTPS launch and resume header that names the direct video channel the stream uses.
  inline constexpr std::string_view video_launch_header = "X-SS-USB-Direct-Video";

  /// The RTSP ANNOUNCE attribute a client sets to receive video over the direct channel.
  inline constexpr std::string_view announce_video_version = "x-ml-video.usbStreamVersion";

  /// Where macOS's usbmuxd listens.
  inline constexpr std::string_view default_mux_path = "/var/run/usbmuxd";

  /// The port VoidLink listens on, on the iPad's loopback.
  inline constexpr std::uint16_t app_port = 41849;

  /// The service index that opens the direct video channel instead of relaying a port.
  inline constexpr unsigned direct_video_service = 7;

  /// The largest datagram a channel carries: a two-byte length frames each one.
  inline constexpr std::size_t max_datagram = 65507;

  /// How the tunnel finds iPads and what it offers them.
  struct options_t {
    std::string host_id;  ///< This host's unique ID, as serverinfo reports it.
    std::string host_name;  ///< This host's name, as serverinfo reports it.
    std::string local_address;  ///< The loopback address the GameStream services accept connections on.
    ports_t ports {};  ///< The GameStream ports, in ports_t order.
    std::string mux_path {default_mux_path};  ///< usbmuxd's socket.
    std::uint16_t device_port = app_port;  ///< The port VoidLink listens on.
    std::chrono::milliseconds discovery_interval {2000};  ///< How often to ask usbmux for iPads.
    std::function<std::string()> make_id;  ///< Makes a new random ID, 36 characters long, for sessions and video tokens.
  };

  /**
   * @brief The direct video channel of one stream: video datagrams queue here and go to the
   *        iPad over USB, each after a two-byte length.
   * @details The stream's broadcast thread enqueues; the USB writer drains. A writer that falls
   *          behind by more than the queue's limit makes enqueue() fail and drop what is queued,
   *          so the stream can ask for a new IDR frame instead of sending stale video.
   */
  class video_channel {
  public:
    /// The most bytes queued and in flight together.
    static constexpr std::size_t max_queue_bytes = 8 * 1024 * 1024;

    /**
     * @brief Queues a batch of framed datagrams.
     * @param batch The batch, from append_video_datagram().
     * @return Whether it was queued: not when the channel is closed, the batch is empty, or the
     *         queue is full, which also drops what was queued.
     */
    bool enqueue(std::vector<char> batch);

    /**
     * @brief Takes the next batch, waiting up to 100 ms for one.
     * @param batch Receives the batch.
     * @return Whether there was one.
     */
    bool next_batch(std::vector<char> &batch);

    /**
     * @brief Marks a batch from next_batch() as written.
     * @param bytes The batch's size.
     */
    void complete_batch(std::size_t bytes);

    /// Whether the channel is open.
    bool active() const;

    /**
     * @brief Waits for VoidLink to start reading the channel.
     * @param timeout How long to wait.
     * @return Whether it started and the channel is still open.
     */
    bool wait_for_reader(std::chrono::milliseconds timeout);

    /// Records that VoidLink started reading.
    void reader_started();

    /// Closes the channel and drops what is queued.
    void close();

    std::atomic_bool claimed {false};  ///< A launch or resume took the channel's token.

  private:
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::vector<char>> queue_;
    std::size_t queued_bytes_ = 0;
    std::size_t in_flight_bytes_ = 0;
    bool closed_ = false;
    bool reader_started_ = false;
  };

  /**
   * @brief Takes the direct video channel a token names. Each token works once.
   * @param token The token from the launch or resume request's video_launch_header.
   * @return The channel, or null if no open channel has the token.
   */
  std::shared_ptr<video_channel> claim_video(std::string_view token);

  /**
   * @brief Publishes a direct video channel under a token, as the USB writer does when VoidLink
   *        opens one.
   * @param token The token.
   * @param channel The channel.
   * @return Whether the token was free.
   */
  bool offer_video(const std::string &token, const std::shared_ptr<video_channel> &channel);

  /**
   * @brief Withdraws a token, if no launch took it.
   * @param token The token.
   */
  void withdraw_video(const std::string &token);

  /**
   * @brief Appends one video datagram, after its two-byte big-endian length.
   * @param batch The batch to append to.
   * @param prefix The encryption prefix, or empty.
   * @param payload The datagram.
   * @return Whether it fit in a datagram.
   */
  bool append_video_datagram(std::vector<char> &batch, std::string_view prefix, std::string_view payload);

  /// What a stream with a direct video channel does with a video frame.
  enum class video_gate_e {
    send,  ///< Send it.
    drop,  ///< Drop it: the channel fell behind, and only an IDR frame can resume the video.
    stop,  ///< End the stream: the channel closed.
  };

  /**
   * @brief Decides what to do with a frame on a direct video channel, and clears the wait for an
   *        IDR frame once one comes.
   * @param channel_active Whether the channel is open.
   * @param waiting_idr Whether the stream waits for an IDR frame; cleared when frame_is_idr.
   * @param frame_is_idr Whether the frame is an IDR frame.
   * @return What to do.
   */
  video_gate_e gate_video_frame(bool channel_active, std::atomic_bool &waiting_idr, bool frame_is_idr);

  /**
   * @brief Whether RTSP ANNOUNCE may set up a stream with a direct video channel.
   * @param channel_active Whether the launch's channel is open.
   * @param announced_version The client's announce_video_version, if it set one.
   * @param packet_size The client's video packet size.
   * @return Whether the stream can use the channel: the client asks for version 1 and its packets
   *         fit in a framed datagram.
   */
  bool announce_accepts_video(bool channel_active, std::optional<std::string_view> announced_version, int packet_size);

  /// A channel VoidLink asks for: `OPEN <id> <service>`.
  struct open_command_t {
    std::uint32_t id {};  ///< VoidLink's ID for the channel, not 0.
    unsigned service {};  ///< The service index, up to direct_video_service.
  };

  /**
   * @brief Parses one control line from VoidLink, without its newline.
   * @param line The line.
   * @return The command, or nothing if the line is malformed, which ends the offer.
   */
  std::optional<open_command_t> parse_open(std::string_view line);

  /**
   * @brief The loopback address the tunnel reaches GameStream services on.
   * @param bind_address The configured bind address.
   * @return 127.0.0.1 for an empty or 0.0.0.0 bind address, ::1 for ::, and the address otherwise.
   */
  std::string loopback_target(std::string_view bind_address);

  /**
   * @brief Finds iPads on USB and serves their tunnels until asked to stop.
   * @details Polls usbmux every options_t::discovery_interval, offers this host to each iPad on
   *          USB where VoidLink is listening, and relays the channels VoidLink opens. A failure
   *          with one iPad ends only its offer, which the next poll makes again.
   * @param stop Asks the tunnel to stop.
   * @param options Where to look and what to offer.
   */
  void run(util::stop_token stop, options_t options);
}  // namespace usb_stream_tunnel
