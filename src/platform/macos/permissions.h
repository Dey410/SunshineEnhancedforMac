/**
 * @file src/platform/macos/permissions.h
 * @brief Reports macOS privacy permissions needed by Sunshine Enhanced's streaming service.
 */
#pragma once

// standard includes
#include <cstddef>
#include <span>
#include <string_view>

namespace platf::macos_permissions {
  /**
   * @brief Status of one macOS privacy permission.
   */
  enum class state_e {
    granted,  ///< Allowed by macOS.
    denied,  ///< Not allowed, or hidden from this process.
    unknown,  ///< Could not be determined right now (for example, offline).
    system_managed,  ///< Managed in System Settings without a synchronous preflight API.
  };

  /**
   * @brief Current status of the macOS permissions relevant to streaming.
   */
  struct snapshot_t {
    state_e screen_recording = state_e::unknown;  ///< Screen Recording (`CGPreflightScreenCaptureAccess`).
    state_e system_audio = state_e::system_managed;  ///< System Audio Recording (Core Audio tap) or legacy microphone input.
    state_e accessibility = state_e::unknown;  ///< Accessibility (`CGPreflightPostEventAccess`).
    state_e local_network = state_e::unknown;  ///< Local Network access inferred from neighbor link addresses.
  };

  /**
   * @brief Stable JSON string for a permission state.
   * @param state The permission state.
   * @return `"granted"`, `"denied"`, `"unknown"`, or `"system_managed"`.
   */
  std::string_view to_string(state_e state) noexcept;

  /**
   * @brief Infer Local Network permission from a raw BSD routing table dump.
   * @details macOS hides neighbor hardware addresses from processes without Local Network access:
   *          IPv4 ARP neighbors are omitted and IPv6/neighbor MACs read `02:00:00:00:00:00`.
   *          When a real non-local neighbor hardware address is present, permission is `granted`.
   *          When a placeholder MAC is seen, or routes exist (meaning the Mac is on a network) with
   *          no real neighbor MAC visible, permission is `denied`. Otherwise `unknown`.
   * @param dump Raw routing messages from `sysctl(CTL_NET, PF_ROUTE, ...)`.
   * @return The inferred Local Network state.
   */
  state_e local_network_state_from_routes(std::span<const std::byte> dump);

  /**
   * @brief Query the service's current macOS permission snapshot.
   * @param uses_legacy_audio_sink True when `audio_sink` selects a legacy input device captured via AVFoundation.
   * @return Current permission states.
   */
  snapshot_t current(bool uses_legacy_audio_sink = false);
}  // namespace platf::macos_permissions
