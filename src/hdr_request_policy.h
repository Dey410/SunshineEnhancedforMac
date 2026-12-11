/**
 * @file src/hdr_request_policy.h
 * @brief Platform-neutral launch-time HDR request override policy.
 */
#pragma once

#include "config.h"

#include <optional>

namespace rtsp_stream::hdr_request_policy {

  // Applications can choose SDR/HDR independently of the paired device default.
  // Keep the client HDR/decoder request unchanged: SDR clients must remain 8-bit.
  [[nodiscard]] constexpr bool resolve_prefer_10bit_sdr(
    const bool client_preference,
    const std::optional<bool> app_preference
  ) {
    return app_preference.value_or(client_preference);
  }

}  // namespace rtsp_stream::hdr_request_policy
