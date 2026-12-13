/**
 * @file src/foundation_display_request.h
 * @brief The display a Foundation Sunshine client asks for when it starts a stream.
 * @details VoidLink offers a display target (virtual or physical) and a strategy in a host's
 *          settings, but only for a host it takes for Foundation Sunshine
 *          (AlkaidLab/foundation-sunshine): one whose `SunshineVersion` in serverinfo ends with
 *          compatibility_marker. It then lists the host's displays from `/displays` and sends its
 *          choice with each launch and resume as `useVdd`, `display_name` and `customScreenMode`.
 *          This host answers to the marker, so it reads those parameters here.
 */
#pragma once

// standard includes
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// local includes
#include "config.h"

namespace foundation_display {
  /**
   * @brief What a host's `SunshineVersion` ends with when it is Foundation Sunshine, or answers like it.
   * @details VoidLink and Moonlight V+ compare the end of the string; nothing else in it counts.
   */
  constexpr std::string_view compatibility_marker = "杂鱼";

  /** @brief The display a stream should use. */
  enum class target_e {
    inherit,  ///< Whatever this host's settings, the app and the paired device's settings pick.
    virtual_display,  ///< This host's virtual display, even if the settings turn it off.
    physical,  ///< A physical display, and no virtual display.
  };

  /** @brief A client's display request, as one launch or resume carries it. */
  struct request_t {
    target_e target = target_e::inherit;
    std::string physical_display;  ///< For physical: the display's ID, as `/displays` lists it.
    std::optional<config::video_t::virtual_display_layout_e> layout;  ///< The virtual display's layout, if asked for.
    bool invalid_display = false;  ///< A display was named, but not by an ID this host gives out.
  };

  /**
   * @brief Whether a value is a display ID as `/displays` gives it: a CGDirectDisplayID in decimal.
   * @param value The ID as the client sent it.
   */
  inline bool is_display_id(const std::string_view value) {
    if (value.empty() || value.size() > 10 || !std::all_of(value.begin(), value.end(), [](const char c) {
          return c >= '0' && c <= '9';
        })) {
      return false;
    }
    std::uint32_t id = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), id);
    return error == std::errc {} && end == value.data() + value.size() && id != 0;
  }

  /**
   * @brief The virtual display layout for a Foundation display strategy (`customScreenMode`).
   * @details Foundation numbers its strategies as its display preparation: 2 makes the display
   *          primary, 3 makes it the only display, and 4 adds it as a secondary display. VoidLink
   *          sends -1 for Auto, which leaves the layout to this host.
   * @param value The parameter's value.
   * @return The layout, or nullopt to leave it to this host.
   */
  inline std::optional<config::video_t::virtual_display_layout_e> layout_from_screen_mode(const std::string_view value) {
    using enum config::video_t::virtual_display_layout_e;
    if (value == "2") return extended_primary;
    if (value == "3") return exclusive;
    if (value == "4") return extended;
    return std::nullopt;
  }

  /**
   * @brief Read a client's display request.
   * @details `useVdd=1` asks for the virtual display, and wins over a display name. Otherwise a
   *          display name asks for that physical display. `useVdd=0` on its own asks for nothing,
   *          as Foundation reads a missing parameter as 0.
   * @param use_vdd The `useVdd` parameter, or empty.
   * @param display_name The `display_name` parameter, or empty.
   * @param custom_screen_mode The `customScreenMode` parameter, or empty.
   */
  inline request_t parse(const std::string_view use_vdd, const std::string_view display_name, const std::string_view custom_screen_mode) {
    request_t request;
    request.layout = layout_from_screen_mode(custom_screen_mode);
    if (use_vdd == "1") {
      request.target = target_e::virtual_display;
    } else if (is_display_id(display_name)) {
      request.target = target_e::physical;
      request.physical_display = std::string {display_name};
    } else if (!display_name.empty()) {
      request.invalid_display = true;
    }
    return request;
  }

  /**
   * @brief Whether the stream should have a virtual display, as the request asks.
   * @return True or false for an explicit target, or nullopt to follow this host's settings.
   */
  inline std::optional<bool> wants_virtual_display(const request_t &request) {
    switch (request.target) {
      case target_e::virtual_display:
        return true;
      case target_e::physical:
        return false;
      case target_e::inherit:
        break;
    }
    return std::nullopt;
  }
}  // namespace foundation_display
