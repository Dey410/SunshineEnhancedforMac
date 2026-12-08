/**
 * @file src/mic_stream_policy.h
 * @brief Framework-free parts of receiving a client's microphone: its packets, their order, and
 *        the buffer that evens out network jitter before the audio device plays them.
 * @details The wire format is the one Foundation Sunshine and VoidLink use: each UDP datagram has
 *          a 12-byte header (flags, packet type 0x61, then sequence number, timestamp and SSRC,
 *          little-endian) and one 20 ms Opus frame, encrypted with AES-128-CBC when the stream
 *          encrypts its microphone.
 */
#pragma once

// standard includes
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace mic_stream_policy {
  /// The x-ss-general.encryption* flag for an encrypted microphone, beside moonlight-common-c's
  /// SS_ENC_CONTROL_V2, SS_ENC_VIDEO and SS_ENC_AUDIO.
  inline constexpr std::uint32_t encryption_flag = 0x08;

  /// The packet type of a microphone datagram that carries Opus.
  inline constexpr std::uint8_t packet_type_opus = 0x61;

  /// The size of a microphone datagram's header.
  inline constexpr std::size_t header_size = 12;

  /// The sample rate the host decodes the microphone at.
  inline constexpr int sample_rate = 48000;

  /// The samples in one 20 ms frame, the frame size clients send.
  inline constexpr std::size_t frame_samples = 960;

  /// The most frames concealed for one gap in the sequence; a longer gap starts over instead.
  inline constexpr unsigned max_concealed_frames = 5;

  /// How far behind the next expected packet a packet may be and still count as late, rather
  /// than as the client starting its sequence over.
  inline constexpr int max_late_packets = 64;

  /// What a microphone datagram's header says.
  struct header_t {
    std::uint16_t sequence {};  ///< The packet's sequence number.
    std::uint32_t timestamp {};  ///< The client's clock when it sent the packet, in milliseconds.
    std::uint32_t ssrc {};  ///< The client's stream identifier.
  };

  /**
   * @brief Reads a microphone datagram's header.
   * @param datagram The whole datagram.
   * @return The header, or nothing if the datagram isn't a microphone packet with a payload.
   */
  std::optional<header_t> parse_header(std::span<const std::uint8_t> datagram);

  /**
   * @brief The AES-CBC initialization vector of an encrypted packet.
   * @param key_id The stream's key ID, from the launch's rikeyid.
   * @param sequence The packet's sequence number.
   * @return The key ID plus the sequence number, big-endian, then zeros.
   */
  std::array<std::uint8_t, 16> packet_iv(std::uint32_t key_id, std::uint16_t sequence);

  /// What to do with a packet, by its place in the sequence.
  struct order_t {
    bool play = false;  ///< Decode and play it; a late or repeated packet is dropped.
    unsigned concealed = 0;  ///< How many lost frames to conceal before it.
  };

  /**
   * @brief Puts a client's packets in order: plays each new one, conceals short gaps, and drops
   *        packets that arrive late or twice.
   */
  class sequencer_t {
  public:
    /**
     * @brief Decides what to do with the next packet that arrived.
     * @param sequence Its sequence number.
     * @return What to do with it.
     */
    order_t accept(std::uint16_t sequence);

  private:
    std::optional<std::uint16_t> next_;
  };

  /// What the playout buffer has done since it was made.
  struct playout_stats_t {
    std::uint64_t underruns = 0;  ///< Times the device asked for more audio than was buffered.
    std::uint64_t overflow_samples = 0;  ///< Samples dropped because the buffer was full.
    std::uint64_t skipped_samples = 0;  ///< Samples skipped to keep the delay down.
  };

  /**
   * @brief Buffers decoded audio between the network thread and the audio device's thread.
   * @details One thread pushes and one thread pulls, without locks. Pulling waits until the
   *          buffer holds the target delay before it plays, plays silence when it runs dry and
   *          then waits for the target again, and skips ahead when the buffer grows past the
   *          largest delay, so the delay stays near the target.
   */
  class playout_t {
  public:
    /**
     * @brief Makes a buffer.
     * @param capacity The most samples it holds.
     * @param target The delay, in samples, to fill before playing.
     * @param max_delay The delay, in samples, past which pulling skips back to the target.
     */
    playout_t(std::size_t capacity, std::size_t target, std::size_t max_delay);

    /**
     * @brief Adds samples, from the network thread; what doesn't fit is dropped.
     * @param samples The samples.
     * @return How many it added.
     */
    std::size_t push(std::span<const float> samples);

    /**
     * @brief Takes samples, from the audio device's thread; silence fills what isn't there.
     * @param out Receives the samples.
     * @return How many came from the buffer rather than silence.
     */
    std::size_t pull(std::span<float> out);

    /// Asks the next pull to drop what is buffered and wait for the target delay again.
    void reset();

    /// The samples buffered now.
    std::size_t buffered() const;

    /// What the buffer has done.
    playout_stats_t stats() const;

  private:
    std::vector<float> samples_;
    std::size_t target_;
    std::size_t max_delay_;
    std::atomic<std::size_t> written_ {0};
    std::atomic<std::size_t> read_ {0};
    std::atomic_bool reset_ {false};
    bool waiting_ = true;
    std::atomic<std::uint64_t> underruns_ {0};
    std::atomic<std::uint64_t> overflow_samples_ {0};
    std::atomic<std::uint64_t> skipped_samples_ {0};
  };
}  // namespace mic_stream_policy
