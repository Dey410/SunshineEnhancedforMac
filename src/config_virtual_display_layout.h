/**
 * @file src/config_virtual_display_layout.h
 * @brief Reads a virtual display layout's name, as the config file, an app, or a client gives it.
 */
#pragma once

// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// local includes
#include "config.h"

namespace config {
  /**
   * @brief The virtual display layout a setting names, as in the config file, an app, or a client.
   * @details Case is ignored. "automatic" is macOS's; elsewhere it means exclusive.
   * @param value The setting's value.
   * @return The layout, or nullopt when the value names none.
   */
  inline std::optional<video_t::virtual_display_layout_e> parse_virtual_display_layout(const std::string_view value) {
    using enum video_t::virtual_display_layout_e;
    std::string normalized {value};
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    constexpr std::array<std::pair<std::string_view, video_t::virtual_display_layout_e>, 5> names {{
      {"exclusive", exclusive},
      {"extended", extended},
      {"extended_primary", extended_primary},
      {"extended_isolated", extended_isolated},
      {"extended_primary_isolated", extended_primary_isolated},
    }};
    for (const auto &[name, layout] : names) {
      if (normalized == name) {
        return layout;
      }
    }
    if (normalized == "automatic") {
#ifdef __APPLE__
      return automatic;
#else
      return exclusive;
#endif
    }
    return std::nullopt;
  }
}  // namespace config
