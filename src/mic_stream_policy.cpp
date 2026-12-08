/**
 * @file src/mic_stream_policy.cpp
 * @brief Definitions for the framework-free parts of receiving a client's microphone.
 */
// local includes
#include "mic_stream_policy.h"

// standard includes
#include <algorithm>

namespace mic_stream_policy {
  namespace {
    std::uint32_t little_endian(std::span<const std::uint8_t> bytes) {
      std::uint32_t value = 0;
      for (std::size_t i = 0; i < bytes.size(); ++i) {
        value |= std::uint32_t(bytes[i]) << (8 * i);
      }
      return value;
    }
  }  // namespace

  std::optional<header_t> parse_header(std::span<const std::uint8_t> datagram) {
    if (datagram.size() <= header_size || datagram[1] != packet_type_opus) {
      return std::nullopt;
    }
    return header_t {
      static_cast<std::uint16_t>(little_endian(datagram.subspan(2, 2))),
      little_endian(datagram.subspan(4, 4)),
      little_endian(datagram.subspan(8, 4)),
    };
  }

  std::array<std::uint8_t, 16> packet_iv(std::uint32_t key_id, std::uint16_t sequence) {
    const std::uint32_t value = key_id + sequence;
    return {
      static_cast<std::uint8_t>(value >> 24),
      static_cast<std::uint8_t>(value >> 16),
      static_cast<std::uint8_t>(value >> 8),
      static_cast<std::uint8_t>(value),
    };
  }

  order_t sequencer_t::accept(std::uint16_t sequence) {
    if (!next_) {
      next_ = static_cast<std::uint16_t>(sequence + 1);
      return {true, 0};
    }
    const auto distance = static_cast<std::int16_t>(static_cast<std::uint16_t>(sequence - *next_));
    if (distance < 0 && distance >= -max_late_packets) {
      return {};
    }
    next_ = static_cast<std::uint16_t>(sequence + 1);
    if (distance > 0 && distance <= static_cast<int>(max_concealed_frames)) {
      return {true, static_cast<unsigned>(distance)};
    }
    return {true, 0};
  }

  playout_t::playout_t(std::size_t capacity, std::size_t target, std::size_t max_delay):
      samples_(std::max<std::size_t>(capacity, 1)),
      target_ {std::min(target, samples_.size())},
      max_delay_ {std::clamp(max_delay, target_, samples_.size())} {
  }

  std::size_t playout_t::push(std::span<const float> samples) {
    const auto written = written_.load(std::memory_order_relaxed);
    const auto read = read_.load(std::memory_order_acquire);
    const auto space = samples_.size() - (written - read);
    const auto count = std::min(space, samples.size());
    for (std::size_t i = 0; i < count; ++i) {
      samples_[(written + i) % samples_.size()] = samples[i];
    }
    written_.store(written + count, std::memory_order_release);
    if (count < samples.size()) {
      overflow_samples_.fetch_add(samples.size() - count, std::memory_order_relaxed);
    }
    return count;
  }

  std::size_t playout_t::pull(std::span<float> out) {
    const auto written = written_.load(std::memory_order_acquire);
    auto read = read_.load(std::memory_order_relaxed);
    if (reset_.exchange(false, std::memory_order_acq_rel)) {
      read = written;
      waiting_ = true;
    }
    auto available = written - read;
    if (waiting_ && available >= std::max<std::size_t>(target_, 1)) {
      waiting_ = false;
    }
    if (!waiting_ && available > max_delay_) {
      const auto skip = available - target_;
      read += skip;
      available -= skip;
      skipped_samples_.fetch_add(skip, std::memory_order_relaxed);
    }
    std::size_t count = 0;
    if (!waiting_) {
      count = std::min(available, out.size());
      for (std::size_t i = 0; i < count; ++i) {
        out[i] = samples_[(read + i) % samples_.size()];
      }
      read += count;
      if (count < out.size()) {
        underruns_.fetch_add(1, std::memory_order_relaxed);
        waiting_ = true;
      }
    }
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(count), out.end(), 0.0f);
    read_.store(read, std::memory_order_release);
    return count;
  }

  void playout_t::reset() {
    reset_.store(true, std::memory_order_release);
  }

  std::size_t playout_t::buffered() const {
    return written_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire);
  }

  playout_stats_t playout_t::stats() const {
    return {
      underruns_.load(std::memory_order_relaxed),
      overflow_samples_.load(std::memory_order_relaxed),
      skipped_samples_.load(std::memory_order_relaxed),
    };
  }
}  // namespace mic_stream_policy
