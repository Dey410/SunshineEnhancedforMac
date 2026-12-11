/**
 * @file src/refresh_rate.h
 * @brief Saturating refresh-rate conversions between hertz and millihertz.
 */
#pragma once

#include <cstdint>
#include <limits>

namespace refresh_rate {

  inline std::uint32_t saturating_refresh_millihz(std::uint32_t millihz, int multiplier) {
    if (millihz == 0 || multiplier <= 1) {
      return millihz;
    }
    if (millihz > std::numeric_limits<std::uint32_t>::max() / static_cast<std::uint32_t>(multiplier)) {
      return std::numeric_limits<std::uint32_t>::max();
    }
    return millihz * static_cast<std::uint32_t>(multiplier);
  }

  /**
   * @brief Interpret a value as millihertz when it is at least 1000, else as hertz.
   */
  inline std::uint32_t normalize_refresh_millihz(int value) {
    if (value <= 0) {
      return 0;
    }
    const auto raw = static_cast<std::uint32_t>(value);
    return raw >= 1000 ? raw : saturating_refresh_millihz(raw, 1000);
  }

  inline int rounded_fps_from_millihz(std::uint32_t millihz) {
    constexpr std::uint32_t kMillihzPerHertz = 1000;
    const auto rounded = (static_cast<std::uint64_t>(millihz) + kMillihzPerHertz / 2) / kMillihzPerHertz;
    return rounded > static_cast<std::uint64_t>(std::numeric_limits<int>::max()) ?
             std::numeric_limits<int>::max() :
             static_cast<int>(rounded);
  }

}  // namespace refresh_rate
