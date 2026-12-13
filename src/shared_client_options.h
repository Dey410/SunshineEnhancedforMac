/**
 * @file src/shared_client_options.h
 * @brief The options paired devices have in common while they are shared.
 */
#pragma once

#include "crypto.h"

#include <cstdint>
#include <string>
#include <vector>

namespace nvhttp::shared_options {
  inline constexpr auto scale_key = "dd_virtual_display_scale";

  // Viewing, file transfer and server commands stay what each device was granted.
  inline constexpr auto permission_mask =
    static_cast<std::uint32_t>(crypto::PERM::input_touch) | static_cast<std::uint32_t>(crypto::PERM::input_pen) |
    static_cast<std::uint32_t>(crypto::PERM::input_mouse) | static_cast<std::uint32_t>(crypto::PERM::input_kbd) |
    static_cast<std::uint32_t>(crypto::PERM::clipboard_set) | static_cast<std::uint32_t>(crypto::PERM::clipboard_read) |
    static_cast<std::uint32_t>(crypto::PERM::launch);

  /**
   * @brief Give a device another one's options.
   *
   * Its name, access switch, commands and history stay its own. A device with no permission at all
   * was revoked, so it neither gains any here nor has any to pass on.
   * @return Whether anything changed.
   */
  inline bool copy(const crypto::named_cert_t &from, crypto::named_cert_t &to) {
    bool changed = false;
    const auto assign = [&changed](auto &target, const auto &value) {
      if (target == value) return;
      target = value;
      changed = true;
    };
    assign(to.display_mode, from.display_mode);
    assign(to.virtual_display_layout_override, from.virtual_display_layout_override);
    assign(to.prefer_10bit_sdr, from.prefer_10bit_sdr);
    assign(to.allow_sleep, from.allow_sleep);

    if (const auto scale = from.config_overrides.find(scale_key); scale != from.config_overrides.end()) {
      assign(to.config_overrides[scale_key], scale->second);
    } else if (to.config_overrides.erase(scale_key) > 0) {
      changed = true;
    }

    if (!!from.perm && !!to.perm) {
      assign(to.perm, static_cast<crypto::PERM>((static_cast<std::uint32_t>(to.perm) & ~permission_mask) |
                                                (static_cast<std::uint32_t>(from.perm) & permission_mask)));
    }
    return changed;
  }

  /**
   * @brief The device a newly paired one takes its options from, or null if there is none.
   */
  inline crypto::p_named_cert_t source(const std::vector<crypto::p_named_cert_t> &devices) {
    for (const auto &device : devices) {
      if (device && !!device->perm) return device;
    }
    return {};
  }
}  // namespace nvhttp::shared_options
