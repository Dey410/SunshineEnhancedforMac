/**
 * @file src/platform/macos/display_policy.cpp
 * @brief Definitions for the CoreGraphics-independent display decisions.
 */
// standard includes
#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
#include <system_error>
#include <utility>

// local includes
#include "display_policy.h"

namespace platf::macos_display_policy {
  namespace {
    bool contains(const std::vector<display_id_t> &ids, const display_id_t id) {
      return std::find(ids.begin(), ids.end(), id) != ids.end();
    }
  }  // namespace

  lid_close_plan_t plan_lid_close(const bool end_streams_on_lid_close, const std::vector<stream_role_e> &streams, const bool app_running) {
    lid_close_plan_t plan;
    if (!end_streams_on_lid_close || streams.empty()) {
      return plan;
    }
    // The app's own streams end as when it exits; Remote Monitor and Remote Input streams outlive
    // it, so they're ended directly.
    plan.quit_app = app_running;
    for (std::size_t i = 0; i < streams.size(); ++i) {
      if (!app_running || streams[i] == stream_role_e::remote) {
        plan.end_streams.push_back(i);
      }
    }
    return plan;
  }

  exclusive_plan_t plan_exclusive_layout(const std::vector<display_id_t> &active, const std::vector<display_id_t> &keep_on, const std::vector<display_id_t> &tracked, const bool defer_untracked) {
    exclusive_plan_t plan;
    for (const auto id : active) {
      if (contains(keep_on, id) || contains(plan.turn_off, id)) {
        continue;
      }
      const bool untracked = !contains(tracked, id);
      if (untracked && defer_untracked) {
        continue;
      }
      plan.turn_off.push_back(id);
      if (untracked) {
        plan.newly_tracked.push_back(id);
      }
    }
    return plan;
  }

  cover_result_e cover_and_turn_off(const safeguard_ops_t &ops, restore_helper_t &helper, const std::vector<display_id_t> &previously_covered, const std::vector<display_id_t> &covered, const std::vector<display_id_t> &turn_off) {
    // Put the marker back as it was: it may now be partly written. If that fails too, it lists
    // displays that are already on, which the next launch skips.
    const auto restore_marker = [&]() {
      if (previously_covered.empty()) {
        ops.remove_marker();
      } else {
        (void) ops.write_marker(previously_covered);
      }
    };

    if (!ops.write_marker(covered)) {
      restore_marker();
      return cover_result_e::safeguards_failed;
    }
    auto next = ops.start_helper(covered);
    if (!next.running()) {
      restore_marker();
      return cover_result_e::safeguards_failed;
    }
    if (!ops.turn_off(turn_off)) {
      // Nothing more is off, so the current helper still covers everything.
      ops.stop_helper(next, true);
      restore_marker();
      return cover_result_e::turn_off_failed;
    }
    auto previous = std::exchange(helper, next);
    if (previous.running()) {
      ops.stop_helper(previous, true);
    }
    return cover_result_e::turned_off;
  }

  bool turn_back_on(const turn_on_ops_t &ops, const std::vector<display_id_t> &ids, const std::chrono::milliseconds timeout) {
    const auto still_off = [&]() {
      std::vector<display_id_t> off;
      for (const auto id : ids) {
        if (!contains(off, id) && !ops.is_active(id) && !ops.is_gone(id)) {
          off.push_back(id);
        }
      }
      return off;
    };
    const auto all_back = [&still_off]() {
      return still_off().empty();
    };

    // One request per display: one that fails, like one removed since, would otherwise fail them all.
    // Enabling a display that's already on fails too, so those are skipped.
    auto off = still_off();
    if (off.empty()) {
      return true;
    }
    for (const auto id : off) {
      (void) ops.enable(id);
    }
    const auto first_wait = timeout * 2 / 3;
    if (ops.wait(all_back, first_wait)) {
      return true;
    }
    for (const auto id : still_off()) {
      (void) ops.enable(id);
    }
    return ops.wait(all_back, timeout - first_wait);
  }

  int scale_percent(const int configured_percent, const int width, const int height) {
    if (configured_percent < 0) {
      return width > 1920 || height > 1200 ? 200 : 100;
    }
    return std::max(configured_percent, 100);
  }

  display_size_t virtual_display_size(const int width, const int height, const int percent) {
    display_size_t size;
    size.hidpi = percent > 100;
    if (!size.hidpi) {
      size.width = size.pixel_width = width;
      size.height = size.pixel_height = height;
      return size;
    }
    size.width = std::max(1, width * 100 / percent);
    size.height = std::max(1, height * 100 / percent);
    size.pixel_width = size.width * 2;
    size.pixel_height = size.height * 2;
    return size;
  }

  bool needs_wake(const bool displays_look_awake, const std::optional<std::uint32_t> system_capabilities) {
    return !displays_look_awake || (system_capabilities && (*system_capabilities & graphics_capability) == 0);
  }

  std::uint32_t free_serial(const std::uint32_t preferred, const std::vector<std::uint32_t> &in_use) {
    constexpr std::uint32_t top_byte = 0x01000000;
    for (std::uint32_t variant = 0; variant < 256; ++variant) {
      const std::uint32_t candidate = preferred + variant * top_byte;
      if (std::find(in_use.begin(), in_use.end(), candidate) == in_use.end()) {
        return candidate;
      }
    }
    return preferred;
  }

  std::optional<std::uint32_t> make_with_free_serial(const std::uint32_t serial, const serial_ops_t &ops) {
    if (ops.make(serial)) {
      return serial;
    }
    const auto in_use = [&ops](const std::uint32_t candidate) {
      const auto serials = ops.serials_in_use();
      return std::find(serials.begin(), serials.end(), candidate) != serials.end();
    };
    if (!in_use(serial)) {
      return std::nullopt;  // macOS refused it for another reason.
    }

    ops.wake();
    if (ops.wait([&in_use, serial]() {
          return !in_use(serial);
        }) &&
        ops.make(serial)) {
      return serial;
    }

    const auto other = free_serial(serial, ops.serials_in_use());
    if (other != serial && ops.make(other)) {
      return other;
    }
    return std::nullopt;
  }

  std::optional<display_id_t> parse_display_identity(const std::string_view output_name) {
    display_id_t id = 0;
    const auto end = output_name.data() + output_name.size();
    const auto [last, error] = std::from_chars(output_name.data(), end, id);
    if (output_name.empty() || error != std::errc {} || last != end || id == 0) {
      return std::nullopt;
    }
    return id;
  }

  display_id_t pointer_display(const std::optional<display_id_t> stream_display, const std::function<bool(display_id_t)> &is_remote_display, const display_id_t streamed_display) {
    if (stream_display && is_remote_display(*stream_display)) {
      return *stream_display;
    }
    return streamed_display;
  }

  attempt_budget_t::attempt_budget_t(const std::size_t limit, const clock::duration window):
      limit {limit},
      window {window} {
  }

  bool attempt_budget_t::try_spend(const clock::time_point now) {
    while (!attempts.empty() && now - attempts.front() >= window) {
      attempts.pop_front();
    }
    if (attempts.size() >= limit) {
      return false;
    }
    attempts.push_back(now);
    return true;
  }

  void attempt_budget_t::reset() {
    attempts.clear();
  }

  display_presence_t::display_presence_t(const clock::duration grace):
      grace {grace} {
  }

  bool display_presence_t::lost(const bool online, const clock::time_point now) {
    if (online) {
      offline_since.reset();
      return false;
    }
    if (!offline_since) {
      offline_since = now;
    }
    return now - *offline_since >= grace;
  }

  std::vector<remembered_position_t> parse_positions(const std::string_view text) {
    std::vector<remembered_position_t> positions;
    std::istringstream lines {std::string {text}};
    for (std::string line; std::getline(lines, line);) {
      std::istringstream fields {line};
      remembered_position_t position;
      int main = 0;
      std::string rest;
      if (fields >> position.anchor >> position.offset.x >> position.offset.y >> main && !(fields >> rest) && (main == 0 || main == 1)) {
        position.main = main == 1;
        remember_position(positions, position);
      }
    }
    return positions;
  }

  std::string format_positions(const std::vector<remembered_position_t> &positions) {
    std::string text;
    for (const auto &position : positions) {
      text += position.anchor + ' ' + std::to_string(position.offset.x) + ' ' + std::to_string(position.offset.y) + ' ' + (position.main ? '1' : '0') + '\n';
    }
    return text;
  }

  bool remember_position(std::vector<remembered_position_t> &positions, const remembered_position_t &position) {
    const auto existing = std::find_if(positions.begin(), positions.end(), [&](const remembered_position_t &candidate) {
      return candidate.anchor == position.anchor;
    });
    if (existing == positions.end()) {
      positions.push_back(position);
      return true;
    }
    if (*existing == position) {
      return false;
    }
    *existing = position;
    return true;
  }

  std::optional<remembered_position_t> position_against(const std::vector<remembered_position_t> &positions, const std::string_view anchor) {
    const auto found = std::find_if(positions.begin(), positions.end(), [&](const remembered_position_t &position) {
      return position.anchor == anchor;
    });
    return found == positions.end() ? std::nullopt : std::optional {*found};
  }

  namespace {
    std::optional<point_t> origin_of(const std::vector<placed_display_t> &arrangement, const display_id_t id) {
      const auto found = std::find_if(arrangement.begin(), arrangement.end(), [id](const placed_display_t &display) {
        return display.id == id;
      });
      return found == arrangement.end() ? std::nullopt : std::optional {found->origin};
    }
  }  // namespace

  std::optional<remembered_position_t> observe_position(const std::vector<placed_display_t> &arrangement, const display_id_t virtual_display, const display_id_t anchor, std::string anchor_identity) {
    const auto virtual_origin = origin_of(arrangement, virtual_display);
    const auto anchor_origin = origin_of(arrangement, anchor);
    if (!virtual_origin || !anchor_origin) {
      return std::nullopt;
    }
    return remembered_position_t {
      .anchor = std::move(anchor_identity),
      .offset = {virtual_origin->x - anchor_origin->x, virtual_origin->y - anchor_origin->y},
      .main = *virtual_origin == point_t {},
    };
  }

  std::vector<placed_display_t> moves_to_position(const std::vector<placed_display_t> &arrangement, const display_id_t virtual_display, const display_id_t anchor, const remembered_position_t &position) {
    const auto anchor_origin = origin_of(arrangement, anchor);
    if (!anchor_origin || !origin_of(arrangement, virtual_display)) {
      return {};
    }
    const point_t target {anchor_origin->x + position.offset.x, anchor_origin->y + position.offset.y};
    // The main display is the one at (0, 0): to make the virtual display main, move everything
    // so that its place lands there.
    const point_t shift = position.main ? point_t {-target.x, -target.y} : point_t {};
    std::vector<placed_display_t> moves;
    for (const auto &display : arrangement) {
      const auto origin = display.id == virtual_display ? point_t {target.x + shift.x, target.y + shift.y} :
                                                          point_t {display.origin.x + shift.x, display.origin.y + shift.y};
      if (origin != display.origin) {
        moves.push_back({display.id, origin});
      }
    }
    return moves;
  }
  bool same_display_mode(const display_mode_snapshot_t &a, const display_mode_snapshot_t &b) {
    return a.pixel_width == b.pixel_width &&
           a.pixel_height == b.pixel_height &&
           a.width == b.width &&
           a.height == b.height &&
           std::abs(a.refresh_hz - b.refresh_hz) < 0.5;
  }

  bool hdr_state_drifted(const std::optional<bool> saved, const std::optional<bool> current) {
    return saved.has_value() && current.has_value() && *saved != *current;
  }
}  // namespace platf::macos_display_policy
