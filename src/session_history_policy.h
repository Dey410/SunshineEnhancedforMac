/**
 * @file src/session_history_policy.h
 * @brief Pure scheduling and retention policy for session history writes.
 */
#pragma once

#include "session_history.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>

namespace session_history::policy {
  enum class queue_kind_e { control, priority, regular, sample };
  enum class enqueue_result_e { accepted, queue_full };

  struct queue_limits_t {
    std::size_t control = 0;
    std::size_t priority = 0;
    std::size_t regular = 0;
    std::size_t sample = 0;
  };

  /**
   * @brief RFC 3550-style transit-time jitter estimator for per-frame host delivery.
   * @details Tracks variations in end-to-end host transit duration
   *          (send_complete - capture) using the standard 1/16 EWMA:
   *            D = transit_i - transit_{i-1}
   *            J <- J + (|D| - J) / 16
   *          Because transit time measures pipeline + wire-send latency rather
   *          than raw inter-frame gaps, on-demand / variable-frame-rate idle
   *          pauses (e.g. minimum_fps_target = 2 on a static desktop) do not
   *          inflate jitter, while genuine encoder stalls or socket backpressure
   *          surface immediately and decay cleanly once streaming stabilizes.
   */
  struct transit_jitter_tracker_t {
    bool has_prev = false;
    double prev_transit_ms = 0.0;
    double jitter_ms = 0.0;

    double observe(double transit_ms);
    void reset();
  };

  /**
   * @brief Sliding-window, VFR-aware fallback jitter estimator for aggregate ticks.
   * @details Used when per-frame capture-to-send transit timing is unavailable
   *          (e.g. WebRTC sessions or captures without frame timestamps). Keeps
   *          a bounded sliding window of recent active ticks instead of an
   *          unbounded session-lifetime variance, and ignores low-FPS static
   *          screen intervals so idle stretches neither spike nor permanently
   *          poison reported jitter.
   */
  struct windowed_interval_jitter_t {
    static constexpr std::size_t max_window_samples = 15;
    static constexpr double active_fps_ratio = 0.65;
    static constexpr int idle_reset_ticks = 3;

    std::deque<double> intervals_ms;
    int consecutive_idle_ticks = 0;
    double last_jitter_ms = 0.0;

    double observe_tick(double dt_seconds, double dframes, int target_fps);
    void reset();
  };

  /**
   * @brief Snapshot supplied by the writer when reporting its externally
   * visible health. Kept value-only so status semantics can be verified
   * without starting the writer thread or opening a filesystem database.
   */
  struct status_inputs_t {
    bool running = false;
    bool has_write_db = false;
    bool degraded = false;
    std::uint64_t dropped_samples = 0;
    std::uint64_t failed_writes = 0;
    std::size_t pending_control_commands = 0;
    std::size_t pending_priority_commands = 0;
    std::size_t pending_regular_commands = 0;
    std::size_t pending_samples = 0;
  };

  enqueue_result_e accept(queue_kind_e kind, std::size_t current_size, const queue_limits_t &limits);
  bool flushes_before_barrier(
    queue_kind_e candidate_kind,
    std::string_view candidate_uuid,
    std::uint64_t candidate_sequence,
    std::string_view barrier_uuid,
    std::uint64_t barrier_sequence);
  double retention_cutoff_unix(int ttl_days, double now_unix);
  history_status_t make_status(const status_inputs_t &inputs);
}  // namespace session_history::policy
