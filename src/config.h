/**
 * @file src/config.h
 * @brief Declarations for the configuration of Sunshine.
 */
#pragma once

// standard includes
#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// local includes
#include "config_display_transition.h"
#include "hardware_metrics_config.h"
#include "input_session_config.h"

namespace config {
  constexpr int SUNSHINE_VIRTUAL_DISPLAY_MAX_PERMANENT_COUNT = 4;

  // Valid range for the packetsize limit (stream_t::packetsize)
  constexpr int PACKETSIZE_MIN = 200;
  constexpr int PACKETSIZE_MAX = 65535;
  constexpr int PACKETSIZE_SMALL = 500;
  constexpr int PACKETSIZE_LARGE = 1456;

  // track modified config options
  inline std::unordered_map<std::string, std::string> modified_config_settings;
  // when a stream is active, we defer some settings until all sessions end
  inline std::unordered_map<std::string, std::string> pending_config_settings;

  inline constexpr std::array redacted_config = {
    "csrf_allowed_origins"
  };

  void log_config_settings(const std::unordered_map<std::string, std::string> &vars, bool save);

  struct video_t {
    enum class virtual_display_mode_e {
      disabled,  ///< Use physical display (output_name)
      per_client,  ///< Create unique virtual display per client
      shared  ///< Use single shared virtual display for all clients
    };

    enum class virtual_display_layout_e {
      exclusive,  ///< Deactivate all other displays (only the virtual display stays visible)
      extended,  ///< Keep other displays active and extend the desktop with the virtual display
      extended_primary,  ///< Extend the desktop and force the virtual display to be primary
      extended_isolated,  ///< Extend the desktop and move the virtual display far away from other monitors
      extended_primary_isolated,  ///< Extend the desktop, force the virtual display to be primary, and isolate it
      automatic  ///< macOS: extend the desktop for a client on the Mac's own network or USB, otherwise exclusive
    };

    bool limit_framerate;

    int hevc_mode;
    int av1_mode;

    int min_threads;  // Minimum number of threads/slices for CPU encoding

    struct {
      std::string sw_preset;
      std::string sw_tune;
      std::optional<int> svtav1_preset;
    } sw;

    struct {
      int vt_allow_sw;
      int vt_require_sw;
      int vt_realtime;
      int vt_coder;
    } vt;

    std::string encoder;
    std::string adapter_name;
    std::string adapter_pnp_id;
    std::string output_name;

    virtual_display_mode_e virtual_display_mode;
    virtual_display_layout_e virtual_display_layout;
    bool virtual_display_keep_while_paused;  ///< macOS: keep the virtual display, so the other displays stay off, while a game is paused.

    bool remote_monitor_mute_audio;  ///< Do not capture or transmit audio for Remote Monitor sessions.
    bool remote_monitor_disconnect_on_stream_end;  ///< Release a Remote Monitor when its RTSP stream ends.
    bool remote_monitor_disconnect_on_client_disconnect;  ///< Release a Remote Monitor when its paired client transport disconnects.
    bool remote_monitor_terminate_on_first_request;  ///< Let extra clients terminate the active game with one Terminate request.
    bool remote_monitor_confirm_app_replacement;  ///< Require confirmation before an ungated launch replaces the active game.

    struct dd_t {
      enum class config_option_e {
        disabled,  ///< Disable the configuration for the device.
        verify_only,
        ensure_active,
        ensure_primary,
        ensure_only_display
      };

      config_option_e configuration_option;
      bool config_revert_on_disconnect;  ///< Specify whether to revert display configuration on client disconnect.
      int paused_virtual_display_timeout_secs;  ///< Optional delay before virtual display cleanup while stream is paused (0 keeps alive).
      int virtual_display_scale_percent;  ///< Virtual-display scale percent (-1 is automatic; 0 preserves the compositor's choice).
    } dd;

    int max_bitrate;  // Maximum bitrate, sets ceiling in kbps for bitrate requested from client
    double minimum_fps_target;  ///< Idle-frame timing target in FPS. Default 20, range 0-1000; 0 uses the capture/encoder path fallback (see configuration docs).
    std::string fallback_mode;
  };

  struct audio_t {
    std::string sink;
    std::string virtual_sink;
    bool stream;
    bool keep_default;
    bool auto_capture;
    std::string format {"opus"};  ///< Encoded stream format: Opus, AC-3, or E-AC-3.
    bool high_quality_audio {false};  ///< Higher bitrate for negotiated Dolby streams; ignored for Opus.
    bool stream_mic {true};  ///< Play clients' microphones into the virtual microphone (macOS).
  };

  constexpr int ENCRYPTION_MODE_NEVER = 0;  // Never use video encryption, even if the client supports it
  constexpr int ENCRYPTION_MODE_OPPORTUNISTIC = 1;  // Use video encryption if available, but stream without it if not supported
  constexpr int ENCRYPTION_MODE_MANDATORY = 2;  // Always use video encryption and refuse clients that can't encrypt

  struct stream_t {
    std::chrono::milliseconds ping_timeout;

    std::string file_apps;

    int fec_percentage;  ///< Standard FEC percentage (0-255); 0 disables FEC.
    int video_max_batch_size_kb;
    bool pacing_batch_demand_limit;  ///< Experimental per-call demand-based video batch sizing (default off).
    bool pacing_group_demand_limit;  ///< Experimental per-frame demand pacing and batch bound (default off).
    bool host_adaptive_pacing;  ///< Experimental loss-responsive packet spacing for ordinary video, never changing encoder bitrate or FPS (default off).

    // Video encryption settings for LAN and WAN streams
    int lan_encryption_mode;
    int wan_encryption_mode;

    // Ceiling on video UDP payload pacing (kbps), including FEC, packet headers
    // and encryption prefixes. Reject nominal demand that cannot fit; never
    // raise the ceiling. 0 retains legacy/adaptive pacing without admission.
    int pacing_max_bitrate_kbps;

    // Limit the packetsize to avoid fragmentation on a low MTU link. 0 = off.
    int packetsize;
  };

  struct nvhttp_t {
    // Could be any of the following values:
    // pc|lan|wan
    std::string origin_web_ui_allowed;

    std::string pkey;
    std::string cert;

    std::string sunshine_name;

    std::string file_state;
    std::string vibeshine_file_state;

    std::string external_ip;

    bool usb_wired_streaming_enabled;  ///< Offer this host to VoidLink on iPads connected by USB (macOS).
  };

  struct input_t {
    std::unordered_map<int, int> keybindings;

    // Raw client virtual key (0 disables) and client-relative controller slot.
    int guide_button_key;
    int guide_button_controller;
    std::chrono::milliseconds back_button_timeout;
    std::chrono::milliseconds key_repeat_delay;
    std::chrono::duration<double> key_repeat_period;

    std::string gamepad;
    // Strength lift for streamed native actuator waveforms; 1.0 is unchanged.
    double dualsense_haptics_gain;

    bool keyboard;
    bool mouse;
    bool controller;

    bool high_resolution_scrolling;
    bool native_pen_touch;

    bool enable_input_only_mode;
  };

  namespace flag {
    enum flag_e : std::size_t {
      PIN_STDIN = 0,  ///< Read PIN from stdin instead of http
      FRESH_STATE,  ///< Do not load or save state
      FORCE_VIDEO_HEADER_REPLACE,  ///< force replacing headers inside video data
      UPNP,  ///< Try Universal Plug 'n Play
      CONST_PIN,  ///< Use "universal" pin
      FLAG_SIZE  ///< Number of flags
    };
  }  // namespace flag

  struct prep_cmd_t {
    prep_cmd_t(std::string &&do_cmd, std::string &&undo_cmd, bool &&elevated):
        do_cmd(std::move(do_cmd)),
        undo_cmd(std::move(undo_cmd)),
        elevated(std::move(elevated)) {
    }

    explicit prep_cmd_t(std::string &&do_cmd, bool &&elevated):
        do_cmd(std::move(do_cmd)),
        elevated(std::move(elevated)) {
    }

    bool operator==(const prep_cmd_t &) const = default;

    std::string do_cmd;
    std::string undo_cmd;
    bool elevated;
  };

  struct server_cmd_t {
    server_cmd_t(std::string &&cmd_name, std::string &&cmd_val, bool &&elevated):
        cmd_name(std::move(cmd_name)),
        cmd_val(std::move(cmd_val)),
        elevated(std::move(elevated)) {
    }

    std::string cmd_name;
    std::string cmd_val;
    bool elevated;
  };

  struct sunshine_t {
    bool hide_tray_controls;
    bool enable_pairing;
    bool enable_discovery;
    bool envvar_compatibility_mode;
    std::string locale;
    int min_log_level;
    std::bitset<flag::FLAG_SIZE> flags;
    std::string credentials_file;

    std::string username;
    std::string password;
    std::string salt;

    std::string config_file;

    struct cmd_t {
      std::string name;
      int argc;
      char **argv;
    } cmd;

    std::uint16_t port;
    std::string address_family;
    std::string bind_address;

    std::string log_file;
    bool notify_pre_releases;
    bool legacy_ordering;
    bool system_tray;
    std::vector<prep_cmd_t> prep_cmds;
    std::vector<prep_cmd_t> state_cmds;
    std::vector<server_cmd_t> server_cmds;
    std::chrono::seconds session_token_ttl;  ///< Session token time-to-live (seconds)
    std::chrono::seconds remember_me_refresh_token_ttl;  ///< Trusted device (remember-me) refresh TTL
    // Interval in seconds between automatic update checks (0 disables periodic checks)
    int update_check_interval_seconds {86400};
    bool session_history_enabled {true};  ///< Persist stream/session history to SQLite
    int session_history_ttl_days {0};  ///< Delete ended sessions older than this many days (0 disables age pruning)
    int session_history_db_size_limit_mb {0};  ///< Approximate live DB quota in MiB (0 disables size pruning)
    std::vector<std::string> csrf_allowed_origins;
    bool hardware_metrics {false};  ///< Allow paired streaming clients to request hardware metrics
    int hardware_metrics_interval {1000};  ///< Minimum client sample interval, in milliseconds
    bool realtime_stats_enabled {true};  ///< Sample live host stats (CPU/GPU/RAM/VRAM) for the web UI
    int realtime_stats_poll_interval_ms {2000};  ///< Host stats sampler interval in milliseconds
    bool lid_close_ends_streams {true};  ///< macOS: end streams when a MacBook's lid closes, even if the Mac stays awake.
    bool display_off_on_client_disconnect {false};  ///< macOS: turn the displays off after the last stream ends because its client disconnected.
  };

  extern video_t video;
  extern audio_t audio;
  extern stream_t stream;
  // One snapshot of the last completed apply; 0 preserves ENet defaults.
  std::chrono::milliseconds get_control_peer_timeout();
  extern nvhttp_t nvhttp;
  extern input_t input;
  extern sunshine_t sunshine;

  // Only the last completed apply_config publishes this lock-free snapshot.
  hardware_metrics_settings_t get_hardware_metrics_settings();

  int parse(int argc, char *argv[]);
  std::unordered_map<std::string, std::string> parse_config(const std::string_view &file_content);

  /**
   * Merge one raw configuration layer into another while treating the Windows
   * capture-adapter name and persistent PnP identity as a single value.
   *
   * A layer that supplies adapter_name without adapter_pnp_id intentionally
   * selects legacy name-only behavior and clears an inherited PnP identity.
   * adapter_pnp_id without adapter_name is ignored.
   */
  void merge_config_overrides(
    std::unordered_map<std::string, std::string> &base,
    const std::unordered_map<std::string, std::string> &overrides
  );
  bool adapter_config_overrides_compatible_with_active(
    const std::unordered_map<std::string, std::string> &requested_overrides
  );

  // Resolve only this session's app/client layers over file + CLI settings.
  // Never inherit the shared capture owner's process-wide runtime overrides.
  ::input::guide_button_config_t guide_button_config_for_session(
    const std::unordered_map<std::string, std::string> &app_overrides = {},
    const std::unordered_map<std::string, std::string> &client_overrides = {}
  );

  // Hot-reload helpers
  // The optional caller-scoped hook runs after effective settings are installed
  // and before this apply dispatches REVERT. It cannot veto REVERT and must not
  // recursively enter the configuration gate.
  void apply_config_now(const display_transition::before_mutation_f &before_display_mutation = {});
  void mark_deferred_reload();
  void maybe_apply_deferred();

  // Gate helpers so session start/resume can hold a shared lock while apply holds a unique lock.
  std::shared_lock<std::shared_mutex> acquire_apply_read_gate();
  // Catalog refresh shares the same gate and uses nonblocking admission.
  std::shared_mutex &apply_gate_mutex();
  void record_active_adapter_config();

  // Runtime, non-persisted config overrides (e.g. per-application overrides).
  // Values use the same raw representation as the config file (strings for string keys,
  // JSON dumps for non-string keys).
  void set_runtime_config_overrides(std::unordered_map<std::string, std::string> overrides);
  void clear_runtime_config_overrides();
  std::unordered_map<std::string, std::string> runtime_config_overrides_snapshot();
  bool has_runtime_config_override(std::string_view key);
  bool runtime_config_override_enabled(std::string_view key);
  bool has_runtime_config_overrides();

  void set_runtime_output_name_override(std::optional<std::string> output_name);
  std::optional<std::string> runtime_output_name_override();
  /** Connector claimed by the exclusive Linux game that owns the current output override. */
  std::optional<std::string> exclusive_private_capture_output();
  std::string get_active_output_name();

  // A recovery worker can publish a temporary virtual-output override.  The
  // lease makes rollback conditional so an older recovery cannot erase an
  // override installed by a newer session.
  using runtime_output_override_lease_t = std::uint64_t;
  runtime_output_override_lease_t set_runtime_output_name_override_with_lease(std::string output_name, std::optional<std::string> exclusive_private_capture = std::nullopt);
  // Only a retained private selection can be replaced on physical resume.
  runtime_output_override_lease_t replace_retained_private_capture(std::optional<std::string> physical_output);
  bool clear_runtime_output_name_override_if_lease(runtime_output_override_lease_t lease);

}  // namespace config
