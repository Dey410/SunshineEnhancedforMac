/**
 * @file src/rtsp.h
 * @brief Declarations for RTSP streaming.
 */
#pragma once

// standard includes
#include "config.h"
#include "refresh_rate.h"
#include "remote_session.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
// local includes
#include "crypto.h"
#include "thread_safe.h"

// Resolve circular dependencies
namespace stream {
  struct session_t;
}

namespace usb_stream_tunnel {
  class video_channel;
}

namespace rtsp_stream {
  constexpr auto RTSP_SETUP_PORT = 21;

  struct launch_session_t {
    // Pending Linux launches must keep the display awake before capture and
    // until the active capture has acquired its own reference. Deliberately
    // omitted from retained app/display-recovery snapshots.
    std::shared_ptr<void> display_power_guard;
    // Pre-display role snapshot, shared by pending launch and active capture.
    // Native app metadata can retain the original until app termination;
    // display-request/recovery snapshots deliberately omit this owner.
    std::shared_ptr<void> audio_context_guard;
    struct resolution_override_t {
      int width;
      int height;
    };

    uint32_t id;
    remote_session::role_e role {remote_session::role_e::game};
    std::uint64_t role_generation {};
    // Pending launch only, protected by the stream lifecycle mutex. Once a
    // monitor stream is published its join path owns transport-loss handling.
    bool monitor_stream_published = false;
    bool new_monitor_display = false;
    // Bound to this pending launch and then to the admitted stream generation.
    std::string monitor_profile_uuid;
    // The exact topology-owned capture target for Remote Monitor. Empty means
    // no target was verified and must never fall back to a physical display.
    std::optional<std::string> remote_capture_output;
    std::string rtsp_source_address;

    crypto::aes_t gcm_key;
    crypto::aes_t iv;

    std::string av_ping_payload;
    uint32_t control_connect_data;
    // The direct USB video channel the launch or resume claimed (VoidLink's wired streaming);
    // video goes there instead of to a UDP peer. Single use, so recovery snapshots omit it.
    std::shared_ptr<usb_stream_tunnel::video_channel> direct_usb_video;
    // The client set up a microphone stream (RTSP SETUP streamid=mic), so the host plays what
    // it sends into the virtual microphone while the stream runs.
    bool mic_requested = false;

    std::string device_name;
    std::string unique_id;
    std::string client_uuid;
    std::string client_name;
    std::string audio_codec_offered;  ///< Dolby codec offered during DESCRIBE, or empty when using Opus.
    std::optional<std::string> hdr_profile;
    crypto::PERM perm;
    int appid;

    bool input_only;
    bool host_audio;
    int width;
    int height;
    int fps;
    int gcmap;
    bool gcpersist = false;
    input::guide_button_config_t guide_button;
    int playstation_gamepad_mask {};

    struct app_metadata_t {
      std::string id;
      std::string name;
      bool virtual_screen;
      bool has_command;
    };

    std::optional<app_metadata_t> app_metadata;
    int surround_info;
    std::string surround_params;
    bool continuous_audio;
    // The client's `hdrMode=1` launch flag. Every Moonlight client derives this bit from
    // `supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT`, so it is also the only wire signal
    // telling us the client negotiated a 10-bit decoder profile.
    bool enable_hdr;
    // Per-client opt-in: stream an HDR-requesting client as 10-bit SDR instead. The display
    // stays out of HDR and the encode stays Main10, which the client can decode because it
    // asked for HDR in the first place.
    bool prefer_sdr_10bit = false;
    // Explicit HDR-off override. Unlike prefer_sdr_10bit, this does not request Main10.
    bool force_sdr = false;
    bool enable_sops;
    // Moonlight's VRR request passed its launch-time VSync, display-refresh,
    // and adaptive-headroom checks. The renderer may still fall back later.
    bool client_vrr_requested = false;
    bool requested_resolution_only = false;
    std::string virtual_display_catalog_error;
    bool client_display_mode_override;
    // Exact refresh requested by a per-client display-mode override, expressed
    // in millihertz. The existing fps field remains the legacy stream cadence.
    std::uint32_t client_display_refresh_millihz = 0;
    std::uint32_t exact_requested_refresh_millihz = 0;
    bool client_requests_virtual_display;
    // A transport joining another client's running game cannot change host-wide stream settings.
    bool secondary_game_client = false;
    // Present only when the client explicitly selected a virtual or physical display.
    std::optional<bool> client_virtual_display_override;
    bool client_display_warning_requested = false;  ///< Ephemeral intent captured from request-time display snapshots.
    bool virtual_display;
    uint32_t scale_factor = 100;
    bool normal_vdd_capacity_rejected = false;
    bool normal_vdd_identity_newly_reserved = false;
    std::uint64_t normal_vdd_identity_token = 0;
    // Linux resumes retain the running app's display owner across TLS clients.
    // client_uuid remains the authenticated transport identity.
    std::string normal_vdd_owner_uuid;
    // Host/display resolution derived from a launch-time client override. The RTSP
    // negotiated viewport remains in width/height.
    std::optional<resolution_override_t> resolution_override;
    bool virtual_display_failed;
    bool virtual_display_detach_with_app;
    // True only after the NVHTTP display-preparation path has resolved the
    // effective virtual/physical output request for this launch.
    bool virtual_display_request_resolved = false;
    bool capture_display_recovery = false;  ///< Preserve forced recovery over an app output pin.
    std::optional<config::video_t::virtual_display_mode_e> virtual_display_mode_override;
    std::optional<config::video_t::virtual_display_layout_e> virtual_display_layout_override;
    // The display target a Foundation client (VoidLink) asked for: true for the virtual display,
    // false for a physical one, unset to follow the settings. See foundation_display_request.h.
    std::optional<bool> requested_virtual_display;
    std::string requested_physical_display;  ///< With a physical target, the display's ID; empty for the one the settings pick.
    std::string connection_path;  ///< Classified transport path (`usb`, `neighbor`, `router`, `beyond_network`, etc.).
    std::optional<config::video_t::dd_t::config_option_e> dd_config_option_override;
    bool virtual_display_preparation_override = false;  ///< Allow an explicit virtual choice to apply its layout.
    std::optional<bool> display_preparation_client_virtual_override;  ///< Client choice before resumed app policy is seeded.
    std::optional<std::string> output_name_override;
    bool display_config_preapplied = false;
    // Preserve startup-owned displays and deferred setup across app replacement,
    // even when the lock screen prevented APPLY from completing.
    bool display_config_preapply_attempted = false;
    std::array<std::uint8_t, 16> virtual_display_guid_bytes {};
    std::string virtual_display_device_id;
    // A normal Linux game may capture only this reserved output until the user switches monitors.
    std::optional<std::string> exclusive_private_capture;
    std::optional<std::chrono::steady_clock::time_point> virtual_display_ready_since;
    std::optional<bool> virtual_display_hdr_enabled;
    bool virtual_display_recreated_on_demand = false;
    bool virtual_display_needs_resume_apply = false;
    std::optional<std::vector<std::vector<std::string>>> virtual_display_topology_snapshot;

    /// @brief Pre-virtual-display device refresh rates captured before VD creation.
    /// Maps device_id to {numerator, denominator} of the original refresh rate.
    std::optional<std::map<std::string, std::pair<unsigned int, unsigned int>>> pre_virtual_display_refresh_rates;

    std::optional<crypto::cipher::gcm_t> rtsp_cipher;
    std::string rtsp_url_scheme;
    uint32_t rtsp_iv_counter;

    std::list<crypto::command_entry_t> client_do_cmds;
    std::list<crypto::command_entry_t> client_undo_cmds;

    std::string client_cert;


    /**
     * @brief Build an isolated copy for the background RTSP startup worker.
     *
     * stream::session::alloc()/start() run on the startup thread while the io_context
     * thread still owns and reuses the original launch session (reservation,
     * respond() cipher/IV, expiry). The worker must therefore operate on this clone
     * rather than the live original. launch_session_t is non-copyable (the move-only
     * rtsp_cipher), so the fields are copied explicitly.
     *
     * Contract: copy every field that stream::session::alloc() or the cmd_announce()
     * startup lambda reads. If you add such a field, copy it here too -- the
     * RtspStartupSnapshot tests guard this (a dropped `perm` caused Sunshine Enhanced #280,
     * where streaming sessions ran at PERM::_no and silently discarded all input).
     */
    [[nodiscard]] std::shared_ptr<launch_session_t> clone_for_startup() const;
  };

  struct client_disconnect_result_t {
    bool disconnected {};
    std::vector<remote_session::role_e> pending_roles;
    std::vector<std::uint64_t> pending_generations;
  };

  /**
   * @brief Whether the session should put the display (and the stream) into HDR.
   *
   * `prefer_sdr_10bit` deliberately suppresses this: the whole point of that opt-in is to
   * take an HDR request and serve it as 10-bit SDR, so the display must never be switched
   * to HDR for such a session.
   */
  inline bool effective_hdr_requested(
    const bool client_hdr_requested,
    const bool prefer_sdr_10bit,
    const bool force_sdr
  ) {
    return client_hdr_requested && !prefer_sdr_10bit && !force_sdr;
  }

  inline bool effective_hdr_requested(const launch_session_t &session) {
    return effective_hdr_requested(session.enable_hdr, session.prefer_sdr_10bit, session.force_sdr);
  }

  inline bool hdr_capture_required(const launch_session_t &session) {
    return effective_hdr_requested(session);
  }

  /**
   * @brief Whether the session should be encoded as Main10 with an SDR colorspace.
   *
   * Requires the client to have requested HDR, because that flag is also the client's only
   * statement that it negotiated a 10-bit decoder. Promoting a client that asked for SDR
   * would hand a Main10 bitstream to a decoder configured for an 8-bit profile.
   */
  inline bool effective_10bit_sdr_requested(
    const bool prefer_sdr_10bit,
    const bool client_hdr_requested,
    const bool force_sdr
  ) {
    return prefer_sdr_10bit && client_hdr_requested && !force_sdr;
  }

  inline bool effective_10bit_sdr_requested(const launch_session_t &session) {
    return effective_10bit_sdr_requested(session.prefer_sdr_10bit, session.enable_hdr, session.force_sdr);
  }

  inline std::uint32_t effective_display_refresh_millihz(const launch_session_t &session) {
    if (session.client_display_refresh_millihz > 0) {
      return session.client_display_refresh_millihz;
    }
    return refresh_rate::normalize_refresh_millihz(session.fps);
  }

  // Returns false when the per-launch admission registry rejects the request.
  // Encrypted launches are independent; plaintext remains one pending launch
  // per source address because it has no cryptographic routing identity.
  bool launch_session_raise(std::shared_ptr<launch_session_t> launch_session);

  // Surface the actual plaintext admission warning in the topology UI without
  // giving that UI a second, divergent notion of RTSP routing state.
  std::string plaintext_route_warning();
  bool disconnect_game_sessions(bool lifecycle_lock_held = false);
  bool disconnect_remote_role_session(std::string_view client_uuid, remote_session::role_e role, std::uint64_t generation, bool lifecycle_lock_held = false);

  /**
   * @brief Clear state for the specified launch session.
   * @param launch_session_id The ID of the session to clear.
   */
  void launch_session_clear(uint32_t launch_session_id);
  /**
   * @brief Whether an RTSP launch or asynchronous session startup is pending.
   * @param expire_pending False requests a conservative snapshot without expiry callbacks.
   */
  bool has_pending_launch_or_startup(bool expire_pending = true);
  bool has_pending_monitor_launch(std::string_view client_uuid, std::uint64_t generation);

  /**
   * @brief Get the number of active sessions.
   * @return Count of active sessions.
   */
  int session_count();

  /**
   * @brief Get the number of active sessions without reaping stopped sessions.
   *
   * This is intended for observers that must not enter session teardown while
   * they are making a scheduling decision of their own.
   */
  int session_count_no_cleanup();

  std::shared_ptr<stream::session_t>
    find_session(const std::string_view &uuid);

  std::list<std::string>
    get_all_session_uuids();

  std::vector<std::shared_ptr<stream::session_t>>
    get_sessions_snapshot();

  /**
   * @brief Terminates all running streaming sessions.
   */
  void terminate_sessions(bool preserve_pending_launch = false);
  void terminate_sessions_by_cert(std::string_view cert);

  /**
   * @brief Get the client UUIDs for all active sessions.
   */
  std::list<std::string> get_all_session_client_uuids();
  // Read-only observation: never clear, stop or join sessions.
  bool has_running_video_for_client(std::string_view client_uuid);

  /**
   * @brief Stop any active sessions for a given client UUID.
   * @return True if one or more sessions were stopped.
   */
  bool disconnect_client_sessions(const std::string &client_uuid);
  // Preserve abrupt teardown for administrative callers unless the paired-client route opts in.
  // before_removal runs under the lifecycle gate before either transport registry is scanned.
  client_disconnect_result_t disconnect_client_sessions_with_result(
    const std::string &client_uuid, bool graceful = false, const std::function<void()> &before_removal = {}
  );

  /**
   * @brief Runs the RTSP server loop.
   */
  void start();
}  // namespace rtsp_stream
