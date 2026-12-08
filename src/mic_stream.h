/**
 * @file src/mic_stream.h
 * @brief Receives clients' microphones: one UDP socket for every stream that negotiated one,
 *        decrypted and decoded into a playout buffer that a sink plays.
 * @details A stream registers when it starts and its registration ends with it. The socket is
 *          open while any stream is registered. Packets go to the stream whose client sent them,
 *          found by the client's address and, when several streams share it, by which stream's
 *          key decrypts them. The sink opens when the first audio arrives and closes when the
 *          last stream ends. See mic_stream_policy.h for the wire format.
 */
#pragma once

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

// local includes
#include "src/mic_stream_policy.h"

namespace mic_stream {
  /// Plays the playout buffer while it lives, for example into a virtual microphone.
  class sink_t {
  public:
    virtual ~sink_t() = default;
  };

  /// Opens a sink that plays a playout buffer, or returns null if it can't.
  using open_sink_t = std::function<std::unique_ptr<sink_t>(mic_stream_policy::playout_t &playout)>;

  /// Where to receive microphone packets.
  struct endpoint_t {
    std::string address;  ///< The address to bind, such as 0.0.0.0 or ::.
    std::uint16_t port = 0;  ///< The port to bind; 0 picks a free one.
  };

  /// What the receiver needs from the host.
  struct options_t {
    std::function<endpoint_t()> endpoint;  ///< Where to receive, asked each time the socket opens.
    open_sink_t open_sink;  ///< Opens the sink when the first audio arrives.
  };

  /// A stream whose client may send its microphone.
  struct client_t {
    std::uint32_t session_id = 0;  ///< The stream's launch session, for logs.
    std::string address;  ///< The client's address.
    std::optional<std::array<std::uint8_t, 16>> key;  ///< The AES-128 key, when the stream encrypts its microphone.
    std::uint32_t key_id = 0;  ///< The stream's key ID, from the launch's rikeyid.
  };

  class receiver_t;

  namespace detail {
    struct receiver_state_t;
  }  // namespace detail

  /// A stream's registration: while it lives, the receiver plays the stream's microphone.
  class registration_t {
  public:
    /// Ends the registration.
    ~registration_t();

    registration_t(const registration_t &) = delete;
    registration_t &operator=(const registration_t &) = delete;

    /**
     * @brief Whether this stream decoded a microphone packet within the given recency window.
     * @param window Maximum age of the latest played packet to consider the microphone active.
     * @return True when audio arrived within `window`.
     */
    bool is_active(std::chrono::milliseconds window = std::chrono::seconds(2)) const;

    /// Lock-free handle to the monotonic steady_clock nanosecond timestamp of the last played packet (0 if none).
    std::shared_ptr<const std::atomic<std::int64_t>> last_played_ns() const {
      return last_played_ns_;
    }

  private:
    friend class receiver_t;

    registration_t(receiver_t &receiver, std::uint64_t id, std::shared_ptr<std::atomic<std::int64_t>> last_played_ns):
        receiver_ {receiver},
        id_ {id},
        last_played_ns_ {std::move(last_played_ns)} {
    }

    receiver_t &receiver_;
    std::uint64_t id_;
    std::shared_ptr<std::atomic<std::int64_t>> last_played_ns_;
  };

  /// What the receiver has seen since its socket opened.
  struct stats_t {
    std::uint64_t packets = 0;  ///< Datagrams received.
    std::uint64_t invalid = 0;  ///< Datagrams that weren't microphone packets.
    std::uint64_t unknown_source = 0;  ///< Packets from no registered client's address.
    std::uint64_t undecodable = 0;  ///< Packets no registered client's key and Opus decoder took.
    std::uint64_t late = 0;  ///< Packets dropped as late or repeated.
    std::uint64_t played = 0;  ///< Packets decoded into the playout buffer.
    std::uint64_t concealed = 0;  ///< Lost frames concealed.
  };

  /**
   * @brief Receives microphone packets for the streams registered with it.
   */
  class receiver_t {
  public:
    /// The delay the playout buffer fills before playing: 60 ms.
    static constexpr std::size_t target_delay = 3 * mic_stream_policy::frame_samples;
    /// The delay past which the playout buffer skips back to the target: 160 ms.
    static constexpr std::size_t max_delay = 8 * mic_stream_policy::frame_samples;

    /**
     * @brief Makes a receiver; its socket opens with the first registration.
     * @param options What it needs from the host.
     */
    explicit receiver_t(options_t options);

    /// Closes the socket and the sink.
    ~receiver_t();

    receiver_t(const receiver_t &) = delete;
    receiver_t &operator=(const receiver_t &) = delete;

    /**
     * @brief Registers a stream, opening the socket if it's the first.
     * @param client The stream.
     * @return The registration; the stream stays registered while it lives.
     */
    std::unique_ptr<registration_t> add(client_t client);

    /// The port the socket is bound to, or 0 while it's closed.
    std::uint16_t port() const;

    /// What the receiver has seen since its socket last opened.
    stats_t stats() const;

    /// The playout buffer the sink plays.
    mic_stream_policy::playout_t &playout() {
      return playout_;
    }

  private:
    friend class registration_t;

    void remove(std::uint64_t id);

    options_t options_;
    mic_stream_policy::playout_t playout_;
    mutable std::mutex lifecycle_mutex_;
    std::uint64_t next_id_ = 0;
    std::unique_ptr<detail::receiver_state_t> state_;
  };
}  // namespace mic_stream
