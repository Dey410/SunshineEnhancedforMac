/**
 * @file src/platform/macos/av_audio_policy.cpp
 * @brief CoreAudio-independent buffer and converter policy.
 */
#include "av_audio_policy.h"

#include <algorithm>
#include <cmath>

namespace platf::av_audio_policy {
  std::size_t ring_buffer_bytes(std::uint32_t channels) {
    return static_cast<std::size_t>(ring_frames) * channels * sizeof(float);
  }

  std::optional<double> loss_reporter_t::add(double lost_ms, std::chrono::steady_clock::time_point now) {
    _pending_ms += lost_ms;
    if (_pending_ms <= 0 || now - _last_report < _interval) {
      return std::nullopt;
    }
    const auto lost = _pending_ms;
    _last_report = now;
    _pending_ms = 0;
    return lost;
  }

  std::size_t converter_chunk_t::bytes() const {
    return static_cast<std::size_t>(frames) * channels * sizeof(float);
  }

  converter_chunk_t next_converter_chunk(converter_input_t &input, std::uint32_t requested_frames) {
    if (!input.data || input.channels == 0 || input.provided_frames >= input.total_frames) {
      return {};
    }
    const auto frames = std::min(requested_frames, input.total_frames - input.provided_frames);
    auto *data = input.data + static_cast<std::size_t>(input.provided_frames) * input.channels;
    input.provided_frames += frames;
    return {data, frames, input.channels};
  }

  float volume_gain(bool has_volume, float scalar, float decibels, bool muted) {
    if (muted) {
      return 0.0f;
    }
    if (!has_volume) {
      return 1.0f;
    }
    if (scalar <= 0.0f) {
      return 0.0f;
    }
    return std::clamp(std::pow(10.0f, decibels / 20.0f), 0.0f, 1.0f);
  }

  void apply_gain(std::span<float> samples, float gain) {
    if (gain >= 1.0f) {
      return;
    }
    for (auto &sample : samples) {
      sample *= gain;
    }
  }

  bool should_restore_output(const std::string &current, const std::string &speaker, const std::string &saved) {
    return !speaker.empty() && current == speaker && saved != speaker;
  }

  std::string host_output(const std::string &current, const std::string &speaker, const std::string &fallback) {
    return !speaker.empty() && current == speaker ? fallback : current;
  }

  void buffer_t::initialize(std::uint32_t channels) {
    cleanup();
    _capacity_bytes = ring_buffer_bytes(channels);
    _samples.reserve(_capacity_bytes / sizeof(float));
    _initialized = true;
  }

  void buffer_t::cleanup() {
    _samples.clear();
    _samples.shrink_to_fit();
    _capacity_bytes = 0;
    _initialized = false;
  }

  bool buffer_t::initialized() const {
    return _initialized;
  }

  std::size_t buffer_t::capacity() const {
    return _capacity_bytes;
  }

  std::size_t buffer_t::available() const {
    return _samples.size() * sizeof(float);
  }

  void buffer_t::append(std::span<const float> samples) {
    if (!_initialized) {
      return;
    }
    const auto remaining = (_capacity_bytes / sizeof(float)) - _samples.size();
    const auto count = std::min(remaining, samples.size());
    _samples.insert(_samples.end(), samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(count));
  }

  const std::vector<float> &buffer_t::samples() const {
    return _samples;
  }
}  // namespace platf::av_audio_policy
