/**
 * @file src/session_history_policy.cpp
 * @brief Pure scheduling and retention policy for session history writes.
 */

#include "session_history_policy.h"

#include <algorithm>
#include <cmath>

namespace session_history::policy {
  double transit_jitter_tracker_t::observe(double transit_ms) {
    if (!std::isfinite(transit_ms) || transit_ms < 0.0) {
      return jitter_ms;
    }
    if (!has_prev) {
      has_prev = true;
      prev_transit_ms = transit_ms;
      return jitter_ms;
    }
    const double diff = std::abs(transit_ms - prev_transit_ms);
    prev_transit_ms = transit_ms;
    jitter_ms += (diff - jitter_ms) / 16.0;
    return jitter_ms;
  }

  void transit_jitter_tracker_t::reset() {
    has_prev = false;
    prev_transit_ms = 0.0;
    jitter_ms = 0.0;
  }

  double windowed_interval_jitter_t::observe_tick(double dt_seconds, double dframes, int target_fps) {
    if (!(dt_seconds > 0.01) || !std::isfinite(dt_seconds) || !std::isfinite(dframes)) {
      return last_jitter_ms;
    }
    const double actual_fps = dframes / dt_seconds;
    const bool is_idle_or_vfr = (dframes <= 0.0) ||
                                (target_fps > 0 && actual_fps < static_cast<double>(target_fps) * active_fps_ratio);
    if (is_idle_or_vfr) {
      ++consecutive_idle_ticks;
      if (consecutive_idle_ticks >= idle_reset_ticks) {
        intervals_ms.clear();
        last_jitter_ms = 0.0;
      }
      return last_jitter_ms;
    }

    consecutive_idle_ticks = 0;
    const double interval_ms = (dt_seconds * 1000.0) / dframes;
    intervals_ms.push_back(interval_ms);
    if (intervals_ms.size() > max_window_samples) {
      intervals_ms.pop_front();
    }

    if (intervals_ms.size() < 2) {
      last_jitter_ms = 0.0;
      return last_jitter_ms;
    }

    double sum = 0.0;
    for (double v : intervals_ms) {
      sum += v;
    }
    const double mean = sum / static_cast<double>(intervals_ms.size());
    double sum_sq = 0.0;
    for (double v : intervals_ms) {
      const double d = v - mean;
      sum_sq += d * d;
    }
    last_jitter_ms = std::sqrt(sum_sq / static_cast<double>(intervals_ms.size() - 1));
    return last_jitter_ms;
  }

  void windowed_interval_jitter_t::reset() {
    intervals_ms.clear();
    consecutive_idle_ticks = 0;
    last_jitter_ms = 0.0;
  }

  enqueue_result_e accept(queue_kind_e kind, std::size_t current_size, const queue_limits_t &limits) {
    std::size_t limit = 0;
    switch (kind) {
      case queue_kind_e::control:
        limit = limits.control;
        break;
      case queue_kind_e::priority:
        limit = limits.priority;
        break;
      case queue_kind_e::regular:
        limit = limits.regular;
        break;
      case queue_kind_e::sample:
        limit = limits.sample;
        break;
    }
    return current_size < limit ? enqueue_result_e::accepted : enqueue_result_e::queue_full;
  }

  bool flushes_before_barrier(
    queue_kind_e candidate_kind,
    std::string_view candidate_uuid,
    std::uint64_t candidate_sequence,
    std::string_view barrier_uuid,
    std::uint64_t barrier_sequence) {
    return
      (candidate_kind == queue_kind_e::sample || candidate_kind == queue_kind_e::priority) &&
      !barrier_uuid.empty() &&
      candidate_uuid == barrier_uuid &&
      candidate_sequence < barrier_sequence;
  }

  double retention_cutoff_unix(int ttl_days, double now_unix) {
    return ttl_days > 0 ? now_unix - (static_cast<double>(ttl_days) * 24.0 * 60.0 * 60.0) : 0.0;
  }

  history_status_t make_status(const status_inputs_t &inputs) {
    return {
      .available = inputs.running && inputs.has_write_db,
      .degraded = inputs.degraded,
      .dropped_samples = inputs.dropped_samples,
      .failed_writes = inputs.failed_writes,
      .pending_control_commands = inputs.pending_control_commands,
      .pending_priority_commands = inputs.pending_priority_commands,
      .pending_regular_commands = inputs.pending_regular_commands,
      .pending_samples = inputs.pending_samples,
    };
  }
}  // namespace session_history::policy
