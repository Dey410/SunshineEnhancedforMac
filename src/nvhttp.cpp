/**
 * @file src/nvhttp.cpp
 * @brief Definitions for the nvhttp (GameStream) server.
 */
// macros
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// lib includes
#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "app_display_policy.h"
#include "audio.h"
#include "config.h"
#include "config_virtual_display_layout.h"
#include "confighttp.h"
#include "host_stream_control.h"
#include "display_device.h"
#include "display_helper_integration.h"
#include "file_handler.h"
#include "globals.h"
#include "hardware_metrics.h"
#include "hdr_request_policy.h"
#include "httpcommon.h"
#include "http_pairing_policy.h"
#include "tls_client_identity_native.h"
#include "hdr_request_policy.h"
#include "jthread.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "power_action.h"
#include "power_action_http.h"
#include "nvhttp_bitrate_policy.h"
#include "nvhttp_dispatch.h"
#include "remote_session.h"
#include "remote_display_topology.h"
#include "platform/common.h"
#include "pyrowave_protocol.h"
#include "pyrowave_udp_probe.h"
#include "state_storage.h"
#include "paired_state_policy.h"
#include "state_storage_policy.h"
#include "update.h"
#include "update_notification_state.h"
#include "session_display_policy.h"
#include "single_flight.h"
#include "state_storage_policy.h"
#include "platform/macos/virtual_display.h"
#include "usb_stream_tunnel.h"

#include "process.h"
#include "rtsp.h"
#include "rtsp_pending_policy.h"
#include "stream.h"
#include "system_tray.h"
#include "video.h"
#include "webrtc_stream.h"
#include "zwpad.h"

using namespace std::literals;

namespace nvhttp {

  namespace {
    struct remote_role_owner_t {
      remote_session::role_e role {remote_session::role_e::none};
      std::uint64_t generation {};
      std::string client_uuid;
      std::optional<remote_session::monitor_profile_t> monitor_profile;
      std::string display_uuid;
      std::size_t monitor_slot {};
      remote_session::monitor_slot_state_e monitor_state {};
      std::optional<crypto::sha256_t> launch_fingerprint;
      std::string rtsp_scheme;
      bool session_ids {};
      std::string release_after_drain;
      bool unpair_after_drain {};
    };

    std::mutex remote_role_owners_mutex;
    std::unordered_map<std::string, remote_role_owner_t> remote_role_owners;

    std::uint64_t active_session_generation(const proc::active_session_guard_t &session) {
      if (!session.has_active_app) return 0;
      const auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(session.launch_started_at.time_since_epoch()).count();
      return ticks > 0 ? static_cast<std::uint64_t>(ticks) : 0;
    }

    // Display creation/topology apply is deliberately synchronous and can
    // outlive Moonlight's patience for a launch response. Serialize synthetic
    // state transitions so a retry cannot make its dispatch decision against
    // half-published ownership or race an explicit disconnect.
    std::mutex remote_http_control_transition_mutex;
    // Serialize Input owner retirement with the destructive part of its
    // completion callback. Never hold this across transport joins or config apply.
    std::mutex remote_input_cleanup_mutex;

    std::string remote_role_owner_key(std::string_view uuid, remote_session::role_e role) {
      return std::string {uuid} + ':' + std::to_string(static_cast<unsigned int>(role));
    }

    std::vector<remote_role_owner_t> remote_monitor_owners(std::string_view client_uuid) {
      std::vector<remote_role_owner_t> monitors;
      std::lock_guard lock {remote_role_owners_mutex};
      for (const auto &[_, owner] : remote_role_owners) {
        if (owner.role == remote_session::role_e::monitor && owner.client_uuid == client_uuid) monitors.push_back(owner);
      }
      std::ranges::sort(monitors, {}, &remote_role_owner_t::monitor_slot);
      return monitors;
    }

    auto find_monitor_owner_locked(std::string_view client_uuid, std::uint64_t generation) {
      return std::ranges::find_if(remote_role_owners, [&](const auto &entry) {
        const auto &owner = entry.second;
        return owner.role == remote_session::role_e::monitor && owner.client_uuid == client_uuid && owner.generation == generation;
      });
    }

    std::string remote_monitor_display_uuid(const std::string &client_uuid, std::size_t slot) {
      if (slot == 0) return client_uuid;
      const auto digest = crypto::hash(std::format("remote-monitor:{}:{}", client_uuid, slot));
      uuid_util::uuid_t uuid {};
      std::copy_n(digest.begin(), sizeof(uuid.b8), uuid.b8);
      uuid.b8[6] = (uuid.b8[6] & 0x0f) | 0x80;
      uuid.b8[8] = (uuid.b8[8] & 0x3f) | 0x80;
      return uuid.string();
    }

    struct remote_role_gate_snapshot_t {
      remote_session::owner_t owner;
      bool active {};
    };

    remote_role_gate_snapshot_t remote_role_gate_snapshot_for_client(std::string_view uuid) {
      remote_role_gate_snapshot_t result;
      std::optional<remote_role_owner_t> caller_owner;
      {
        std::lock_guard lock {remote_role_owners_mutex};
        result.active = !remote_role_owners.empty();
        for (const auto &[_, owner] : remote_role_owners) {
          if (owner.role == remote_session::role_e::monitor && owner.client_uuid == uuid &&
              (!caller_owner || owner.monitor_slot < caller_owner->monitor_slot)) caller_owner = owner;
        }
        if (!caller_owner) {
          const auto input = remote_role_owners.find(remote_role_owner_key(uuid, remote_session::role_e::input));
          if (input != remote_role_owners.end()) caller_owner = input->second;
        }
      }
      if (!caller_owner) return result;
      result.owner.role = caller_owner->role;
      if (caller_owner->role == remote_session::role_e::monitor) {
        const auto state = remote_session::monitor_runtime_snapshot(caller_owner->display_uuid, caller_owner->generation);
        result.owner.retained = state.accepted;
        result.owner.ready = state.ready;
        result.owner.retryable = state.retryable;
        if (!state.output.empty()) result.owner.output = state.output;
        const auto &profile = caller_owner->monitor_profile;
        result.owner.builtin_monitor = profile && !profile->target &&
                                       remote_session::identify(0, profile->uuid) == remote_session::control_e::monitor;
      }
      return result;
    }

    void remember_remote_monitor(remote_role_owner_t owner) {
      std::lock_guard lock {remote_role_owners_mutex};
      const auto key = remote_role_owner_key(owner.display_uuid, owner.role);
      remote_role_owners.insert_or_assign(key, std::move(owner));
    }

    void remember_remote_owner(std::string_view uuid, remote_session::role_e role, std::uint64_t generation) {
      std::lock_guard lock {remote_role_owners_mutex};
      remote_role_owners.insert_or_assign(remote_role_owner_key(uuid, role), remote_role_owner_t {role, generation, std::string {uuid}});
    }

    std::optional<std::uint64_t> remote_owner_generation(std::string_view uuid, remote_session::role_e role) {
      std::lock_guard lock {remote_role_owners_mutex};
      const auto it = remote_role_owners.find(remote_role_owner_key(uuid, role));
      return it == remote_role_owners.end() ? std::nullopt : std::make_optional(it->second.generation);
    }

    bool forget_remote_owner(std::string_view uuid, remote_session::role_e role, std::uint64_t generation) {
      std::lock_guard lock {remote_role_owners_mutex};
      const auto key = remote_role_owner_key(uuid, role);
      const auto it = remote_role_owners.find(key);
      if (it == remote_role_owners.end() || it->second.generation != generation) {
        return false;
      }
      remote_role_owners.erase(it);
      return true;
    }

    void forget_all_remote_clients() {
      std::lock_guard lock {remote_role_owners_mutex};
      remote_role_owners.clear();
    }

    bool has_stream_session_activity(bool expire_pending = true) {
      // RTSP removes STOPPING sessions from session_count() before stream::session::join()
      // returns; pending launches/creations reserve the process-wide runtime layer
      // before either protocol publishes an active session.
      return rtsp_stream::has_pending_launch_or_startup(expire_pending) ||
             rtsp_stream::session_count_no_cleanup() > 0 ||
             stream::session::running_sessions.load(std::memory_order_acquire) != 0 ||
             stream::session::teardown_sessions.load(std::memory_order_acquire) != 0 ||
             webrtc_stream::has_active_or_pending_sessions() ||
             webrtc_stream::has_capture_active() ||
             webrtc_stream::has_teardown_in_progress();
    }
  }  // namespace

  static constexpr std::string_view EMPTY_PROPERTY_TREE_ERROR_MSG = "Property tree is empty. Probably, control flow got interrupted by an unexpected C++ exception. This is a bug in SunshineEnhanced. Moonlight-qt will report Malformed XML (missing root element)."sv;

  void notify_remote_input_transport_lost(const std::string_view client_uuid, const std::uint64_t generation) {
    host_stream_control::activity_guard_t activity;
    if (!activity) {
      return;
    }
    bool cleared_overrides = false;
    {
      std::lock_guard cleanup_lock {remote_input_cleanup_mutex};
      // Match ownership and complete destructive cleanup before a retry may
      // prepare its replacement. A generation already retired by /launch has
      // no claim on that replacement, even before its pending record exists.
      if (!forget_remote_owner(client_uuid, remote_session::role_e::input, generation)) {
        return;
      }
      // Do not expire other pending launches while holding the cleanup gate:
      // their callbacks reenter here. A paused game still owns its overrides.
      if (!has_stream_session_activity(false) && proc::proc.current_app_id() <= 0 &&
          remote_display_topology::instance().managed_client_identity_count() == 0) {
        config::clear_runtime_config_overrides();
        cleared_overrides = true;
      }
    }
    // Config apply can wait for a launch's read gate, so it must not retain
    // the cleanup gate. It reads the current (possibly replaced) overrides.
    if (cleared_overrides) {
      config::apply_config_now();
    }
  }

  bool can_start_remote_monitor(const std::string_view client_uuid, const std::uint64_t generation, const bool session_ids) {
    std::lock_guard lock {remote_role_owners_mutex};
    using state = remote_session::monitor_slot_state_e;
    return std::ranges::none_of(remote_role_owners, [&](const auto &entry) {
      const auto &peer = entry.second;
      return peer.role == remote_session::role_e::monitor && peer.client_uuid == client_uuid &&
             peer.generation != generation &&
             (peer.monitor_state == state::streaming || peer.monitor_state == state::stopping) &&
             (!session_ids || !peer.session_ids);
    });
  }

  void notify_remote_monitor_started(const std::string_view client_uuid, const std::uint64_t generation, const bool session_ids) {
    std::lock_guard lock {remote_role_owners_mutex};
    const auto it = find_monitor_owner_locked(client_uuid, generation);
    if (it != remote_role_owners.end() && it->second.monitor_state == remote_session::monitor_slot_state_e::starting) {
      it->second.session_ids = session_ids;
      it->second.monitor_state = remote_session::monitor_slot_state_e::streaming;
    }
  }

  void notify_remote_monitor_stopping(const std::string_view client_uuid, const std::uint64_t generation) {
    std::lock_guard lock {remote_role_owners_mutex};
    const auto it = find_monitor_owner_locked(client_uuid, generation);
    if (it != remote_role_owners.end()) it->second.monitor_state = remote_session::monitor_slot_state_e::stopping;
  }

  bool end_remote_monitor_transport(const std::string_view client_uuid, const std::uint64_t generation, const std::string_view release_reason) {
    std::string display_uuid;
    std::string reason {release_reason};
    bool unpair = false;
    {
      std::lock_guard lock {remote_role_owners_mutex};
      const auto it = find_monitor_owner_locked(client_uuid, generation);
      if (it == remote_role_owners.end()) return !release_reason.empty();
      auto &owner = it->second;
      display_uuid = owner.display_uuid;
      owner.monitor_state = remote_session::monitor_slot_state_e::retained;
      owner.launch_fingerprint.reset();
      if (reason.empty()) reason = owner.release_after_drain;
      unpair = owner.unpair_after_drain;
    }
    if (unpair) {
      remote_session::notify_monitor_unpair(display_uuid);
    } else if (reason.empty()) {
      remote_session::notify_monitor_transport_lost(display_uuid, generation);
      return false;
    } else if (!remote_session::release_monitor(display_uuid, generation, reason)) {
      return false;
    }
    return forget_remote_owner(display_uuid, remote_session::role_e::monitor, generation);
  }

  namespace {
    // Called under the lifecycle gate after RTSP cancellation. A session may
    // already be detached from the RTSP registry while its capture drains.
    bool request_remote_monitor_release(std::string_view client_uuid, std::uint64_t generation, std::string_view reason, bool unpair = false) {
      {
        std::lock_guard lock {remote_role_owners_mutex};
        const auto it = find_monitor_owner_locked(client_uuid, generation);
        if (it == remote_role_owners.end()) return true;
        auto &owner = it->second;
        owner.unpair_after_drain |= unpair;
        using state = remote_session::monitor_slot_state_e;
        if (owner.monitor_state == state::streaming || owner.monitor_state == state::stopping) {
          owner.release_after_drain = reason;
          return true;
        }
      }
      return end_remote_monitor_transport(client_uuid, generation, reason);
    }

    void unpair_remote_monitors(std::string_view uuid) {
      std::unique_lock lifecycle_lock {stream_lifecycle_mutex()};
      const auto monitors = remote_monitor_owners(uuid);
      if (std::ranges::none_of(monitors, [&](const auto &owner) { return owner.display_uuid == uuid; })) {
        remote_session::notify_monitor_unpair(uuid);
      }
      for (const auto &owner : monitors) {
        request_remote_monitor_release(uuid, owner.generation, "Remote Monitor client unpaired", true);
      }
      {
        std::lock_guard lock {remote_role_owners_mutex};
        remote_role_owners.erase(remote_role_owner_key(uuid, remote_session::role_e::input));
      }
      remote_session::clear_app_replacement_confirmation(uuid);
    }
  }  // namespace

  bool has_remote_role_owner() {
    std::lock_guard lock {remote_role_owners_mutex};
    return !remote_role_owners.empty();
  }

  void reconcile_remote_monitor_owners() {
    std::vector<remote_role_owner_t> monitors;
    {
      std::lock_guard lock {remote_role_owners_mutex};
      for (const auto &[_, owner] : remote_role_owners) {
        if (owner.role == remote_session::role_e::monitor) monitors.push_back(owner);
      }
    }
    for (const auto &owner : monitors) {
      if (!remote_session::monitor_runtime_snapshot(owner.display_uuid, owner.generation).accepted) {
        forget_remote_owner(owner.display_uuid, owner.role, owner.generation);
      }
    }
  }

  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  using p_named_cert_t = crypto::p_named_cert_t;
  using PERM = crypto::PERM;
  using verified_client_t = std::optional<crypto::named_cert_t>;

  namespace {
    // Settles the layout for the whole session: Automatic picks one from how the client connected.
    void resolve_macos_layout(rtsp_stream::launch_session_t &session) {
      const auto resolved = platf::macos_virtual_display::resolve_layout_details(
        session.virtual_display_layout_override.value_or(config::video.virtual_display_layout),
        session.rtsp_source_address,
        session.direct_usb_video != nullptr
      );
      session.virtual_display_layout_override = resolved.layout;
      session.connection_path = resolved.connection_path;
    }

    // The display a launching client asked for, for bringing its virtual display up early.
    video::config_t requested_display_config(const rtsp_stream::launch_session_t &session) {
      const auto millihz = session.client_display_refresh_millihz > 0 ?
                             session.client_display_refresh_millihz :
                           session.exact_requested_refresh_millihz > 0 ?
                             session.exact_requested_refresh_millihz :
                           session.fps > 0 ?
                             framegen::saturating_refresh_millihz(static_cast<std::uint32_t>(session.fps), 1000) : 0u;
      video::config_t config {};
      config.width = session.width;
      config.height = session.height;
      config.framerate = framegen::rounded_fps_from_millihz(millihz);
      config.framerateX100 = static_cast<int>(std::lround(millihz / 10.0));
      // An HDR stream needs the display to be HDR from the start.
      config.dynamicRange = rtsp_stream::effective_hdr_requested(session) ? 1 : 0;
      return config;
    }

    std::int64_t now_seconds() {
      return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch()
      )
        .count();
    }
  }  // namespace

  struct client_t {
    std::vector<p_named_cert_t> named_devices;
    std::string remote_display_layout_json {R"({"version":1,"placements":{}})"};
  };

  struct pair_session_t;

  crypto::cert_chain_t cert_chain;
  static std::shared_ptr<safe::queue_t<crypto::x509_t>> pending_cert_queue =
    std::make_shared<safe::queue_t<crypto::x509_t>>(30);
  static std::string one_time_pin;
  static std::string otp_passphrase;
  static std::string otp_device_name;
  static std::chrono::time_point<std::chrono::steady_clock> otp_creation_time;

  namespace {
    void refresh_remote_monitor_baseline(bool) {
      remote_display_topology::instance().set_physical_baseline(platf::macos_virtual_display::remote_baseline());
    }

    void register_remote_monitor_runtime() {
      remote_display_topology::instance().set_runtime_callbacks({
        .create_or_reclaim = platf::macos_virtual_display::remote_create_or_reclaim,
        .resolve_mode = platf::macos_virtual_display::remote_resolve_mode,
        .apply_composed_topology = platf::macos_virtual_display::remote_apply_composed_topology,
        .exact_target_has_current_mode_and_dxgi = platf::macos_virtual_display::remote_exact_capture_output,
        .remove_owned_display = platf::macos_virtual_display::remote_remove_owned_display,
        .layout_size = platf::macos_virtual_display::remote_layout_size,
      });
      remote_display_topology::instance().set_plaintext_rtsp_warning_provider([](const std::string &) {
        return rtsp_stream::plaintext_route_warning();
      });
      remote_session::register_monitor_runtime_hooks({
        .activate_or_resume = [](std::string_view uuid, std::string_view label, std::string_view requested_mode, const bool hdr_requested, std::uint64_t generation) -> remote_session::monitor_runtime_state_t {
          remote_display_topology::mode_t mode;
          if (std::sscanf(std::string {requested_mode}.c_str(), "%dx%d@%d", &mode.width, &mode.height, &mode.refresh_hz) != 3 || mode.width <= 0 || mode.height <= 0 || mode.refresh_hz <= 0) {
            return remote_session::monitor_runtime_state_t {.retryable = true, .error = "Remote Monitor requested an invalid display mode."};
          }
          mode.hdr = hdr_requested;
          refresh_remote_monitor_baseline(has_stream_session_activity());
          const auto state = remote_display_topology::instance().activate_or_resume(std::string {uuid}, std::string {label}, mode, generation);
          return {.accepted = state.accepted, .ready = state.ready, .retryable = state.retryable, .output = state.output, .error = state.error, .hdr_enabled = state.hdr_enabled};
        },
        .snapshot = [](std::string_view uuid, std::uint64_t generation) {
          const auto state = remote_display_topology::instance().snapshot(std::string {uuid}, generation);
          return remote_session::monitor_runtime_state_t {.accepted = state.accepted, .ready = state.ready, .retryable = state.retryable, .output = state.output, .error = state.error, .hdr_enabled = state.hdr_enabled};
        },
        .explicit_release = [](std::string_view uuid, std::uint64_t generation, std::string_view reason) {
          return remote_display_topology::instance().explicit_release(std::string {uuid}, generation, std::string {reason});
        },
        .transport_lost = [](std::string_view uuid, std::uint64_t generation) {
          remote_display_topology::instance().transport_lost(std::string {uuid}, generation);
        },
        .unpair = [](std::string_view uuid) {
          remote_display_topology::instance().unpair_client(std::string {uuid});
        },
        .shutdown = [] {
          remote_display_topology::instance().shutdown();
        },
      });
    }
  }  // namespace


  using https_server_t = SunshineHTTPSServer;
  using http_server_t = SimpleWeb::Server<SimpleWeb::HTTP>;

  struct conf_intern_t {
    std::string servercert;
    std::string pkey;
  } conf_intern;

  struct http_encoder_capabilities_t {
    // Keep verification paired with the advertised values. On Windows, the
    // helper may use a temporary adapter identity that is cleared on return.
    video::advertised_encoder_capabilities_t advertised;
    bool probe_complete;
  };

  namespace {
    void log_http_encoder_capabilities(
      const video::advertised_encoder_capabilities_t &caps,
      bool probe_complete,
      std::string_view adapter_identity,
      std::string_view reason
    ) {
      if (!debug.open_record()) {
        return;
      }
      const auto message = std::format(
        "HTTP encoder capabilities: adapter='{}', probe_complete={}, hdr={}, hevc_mode={}, av1_mode={}, pyrowave_mode={}, yuv444=[{},{},{}], source={}.",
        adapter_identity,
        probe_complete,
        caps.hevc_mode == 3 || caps.av1_mode == 3,
        caps.hevc_mode,
        caps.av1_mode,
        caps.pyrowave_mode,
        caps.yuv444_for_codec[0],
        caps.yuv444_for_codec[1],
        caps.yuv444_for_codec[2],
        reason
      );
      // Discovery and web UI polling share this snapshot. Serialize comparison
      // and emission so concurrent identical responses produce one Debug line.
      static std::mutex mutex;
      static std::string last_message;
      std::lock_guard lock {mutex};
      auto &logger = message == last_message ? verbose : debug;
      BOOST_LOG(logger) << message;
      last_message = message;
    }
  }  // namespace

  namespace {
    http_encoder_capabilities_t advertised_encoder_capabilities_for_http() {
      std::string adapter_identity;
      const auto publish = [&adapter_identity](video::advertised_encoder_capabilities_t caps, const std::string_view reason) {
        const bool probe_complete = video::has_successful_encoder_probe();
        log_http_encoder_capabilities(caps, probe_complete, adapter_identity, reason);
        return http_encoder_capabilities_t {
          .advertised = std::move(caps),
          .probe_complete = probe_complete,
        };
      };

      if (video::has_successful_encoder_probe()) {
        return publish(video::advertised_encoder_capabilities(false, nullptr, &adapter_identity), "matching-cache");
      }

      std::unique_lock<std::mutex> lifecycle_lock(stream_lifecycle_mutex(), std::try_to_lock);
      if (!lifecycle_lock.owns_lock()) {
        return publish(video::advertised_encoder_capabilities(false, nullptr, &adapter_identity), "lifecycle-gate");
      }
      if (video::has_successful_encoder_probe()) {
        return publish(video::advertised_encoder_capabilities(false, nullptr, &adapter_identity), "matching-cache-after-gate");
      }
      if (has_stream_session_activity()) {
        return publish(video::advertised_encoder_capabilities(false, nullptr, &adapter_identity), "active-or-stopping-session");
      }

      return publish(video::advertised_encoder_capabilities(true, nullptr, &adapter_identity), "idle-probe");
    }
  }  // namespace

  web_stream_capabilities_t get_web_stream_capabilities() {
    const auto snapshot = advertised_encoder_capabilities_for_http();
    const auto &caps = snapshot.advertised;
    const bool probe_complete = snapshot.probe_complete;
    return {
      .probe_complete = probe_complete,
      .h264 = probe_complete,
      .hevc = probe_complete && caps.hevc_mode >= 2,
      .av1 = probe_complete && caps.av1_mode >= 2,
      .hevc_hdr = probe_complete && caps.hevc_mode >= 3,
      .av1_hdr = probe_complete && caps.av1_mode >= 3,
    };
  }

    // uniqueID, session
    std::unordered_map<std::string, pair_session_t> map_id_sess;
    std::mutex pairing_sessions_mutex;
    constexpr auto pairing_session_expiry = std::chrono::minutes(10);
    client_t client_root;
    std::mutex client_mutex;
    // Serialize layout writes with pairing removal through coordinator updates.
    std::mutex display_layout_mutex;
    std::atomic_bool authorization_state_ready {false};
    std::atomic<uint32_t> session_id_counter;


    using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Response>;
    using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Request>;
    using resp_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response>;
    using req_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request>;

    enum class op_e {
      ADD,  ///< Add certificate
      REMOVE  ///< Remove certificate
    };

    client_t client_root_snapshot() {
      std::lock_guard<std::mutex> lock(client_mutex);
      client_t snapshot;
      snapshot.named_devices.reserve(client_root.named_devices.size());
      for (const auto &named_cert : client_root.named_devices) {
        if (named_cert) {
          snapshot.named_devices.emplace_back(std::make_shared<crypto::named_cert_t>(*named_cert));
        }
      }
      snapshot.remote_display_layout_json = client_root.remote_display_layout_json;
      return snapshot;
    }

    std::string get_arg(const args_t &args, const char *name, const char *default_value) {
      auto it = args.find(name);
      if (it == std::end(args)) {
        if (default_value != nullptr) {
          return std::string(default_value);
        }


        throw std::out_of_range(name);
      }
      return it->second;
    }


    // Helper function to extract command entries from a JSON object.
    cmd_list_t extract_command_entries(const nlohmann::json &j, const std::string &key) {
      cmd_list_t commands;


      if (j.contains(key)) {
        try {
          for (const auto &item : j.at(key)) {
            try {
              std::string cmd = item.at("cmd").get<std::string>();
              bool elevated = util::get_non_string_json_value<bool>(item, "elevated", false);
              commands.push_back({cmd, elevated});
            } catch (const std::exception &e) {
              BOOST_LOG(warning) << "Error parsing command entry: " << e.what();
            }
          }
        } catch (const std::exception &e) {
          BOOST_LOG(warning) << "Error retrieving key \"" << key << "\": " << e.what();
        }
      } else {
        BOOST_LOG(debug) << "Key \"" << key << "\" not found in the JSON.";

      }

      return commands;
    }


    std::optional<config::video_t::virtual_display_mode_e> parse_virtual_display_mode_override(const std::string &value) {
      if (value.empty()) {
        return std::nullopt;
      }
      const auto normalized = boost::algorithm::to_lower_copy(value);
      if (normalized == "disabled") {
        return config::video_t::virtual_display_mode_e::disabled;
      }
      if (normalized == "per_client") {
        return config::video_t::virtual_display_mode_e::per_client;
      }
      if (normalized == "shared") {
        return config::video_t::virtual_display_mode_e::shared;
      }
      return std::nullopt;
    }


    std::optional<config::video_t::virtual_display_layout_e> parse_virtual_display_layout_override(const std::string &value) {
      return config::parse_virtual_display_layout(value);
    }

  using tls_identity::exact_certificate_identity;

  bool build_paired_client_records(
    const client_t &client,
    std::vector<std::string> &certificate_identities,
    std::vector<pairing_policy::paired_client_record_view_t> &records,
    std::vector<crypto::x509_t> *parsed_certificates = nullptr
  ) {
    const auto views = tls_identity::native_client_views(client.named_devices);
    if (!views) {
      certificate_identities.clear();
      records.clear();
      if (parsed_certificates) parsed_certificates->clear();
      return false;
    }
    return tls_identity::build_paired_client_records(
      *views, certificate_identities, records, parsed_certificates);
  }

    bool primary_bootstrap(statefile::json_load_result_e status, const nlohmann::json &snapshot) {
      if (status == statefile::json_load_result_e::missing) return true;
      if (status != statefile::json_load_result_e::loaded || !snapshot.is_object() ||
          (snapshot.contains("root") && !snapshot["root"].is_object())) return false;
      pt::ptree tree;
      std::istringstream input(snapshot.dump());
      pt::read_json(input, tree);
      return statefile::policy::valid_primary_state(tree, true) && !statefile::policy::valid_primary_state(tree, false);
    }

    bool save_state_snapshot_locked(const client_t &client, bool allow_missing_state = false) {
      if (!authorization_state_ready.load(std::memory_order_acquire)) return false;
      const auto &vibeshine_path = statefile::vibeshine_state_path();
      const bool share_state_file = statefile::share_state_file();

      nlohmann::json root;
      // This selector is authoritative. A refusal must never be bypassed by
      // independently choosing an older paired backup over changed credentials.
      const auto primary = statefile::load_primary_state(root);
      if (primary != statefile::json_load_result_e::loaded &&
          !(allow_missing_state && primary == statefile::json_load_result_e::missing)) {
        BOOST_LOG(error) << "Refusing to replace unavailable Sunshine Enhanced pairing state.";
        return false;
      }

      root["root"]["uniqueid"] = http::unique_id;
      root["root"]["remote_display_layout"] = client.remote_display_layout_json;
      const auto notifications = update::notification::snapshot(update::state);
      if (share_state_file) {
        update::notification::write_root(root["root"], notifications);
      }

      nlohmann::json named_cert_nodes = nlohmann::json::array();

      std::unordered_set<std::string> unique_certs;
      std::unordered_map<std::string, int> name_counts;

      for (auto &named_cert_p : client.named_devices) {
        if (unique_certs.insert(named_cert_p->cert).second) {
          nlohmann::json named_cert_node = nlohmann::json::object();
          std::string base_name = named_cert_p->name;
          size_t pos = base_name.find(" (");
          if (pos != std::string::npos) {
            base_name = base_name.substr(0, pos);
          }
          int count = name_counts[base_name]++;
          std::string final_name = base_name;
          if (count > 0) {
            final_name += " (" + std::to_string(count + 1) + ")";
          }
          named_cert_node["name"] = final_name;
          named_cert_node["cert"] = named_cert_p->cert;
          named_cert_node["uuid"] = named_cert_p->uuid;
          named_cert_node["display_mode"] = named_cert_p->display_mode;
          if (!named_cert_p->virtual_display_mode_override.empty()) {
            named_cert_node["virtual_display_mode"] = named_cert_p->virtual_display_mode_override;
          }
          if (!named_cert_p->virtual_display_layout_override.empty()) {
            named_cert_node["virtual_display_layout"] = named_cert_p->virtual_display_layout_override;
          }
          if (!named_cert_p->hdr_profile.empty()) {
            named_cert_node["hdr_profile"] = named_cert_p->hdr_profile;
          }
          if (!named_cert_p->output_name_override.empty()) {
            named_cert_node["output_name_override"] = named_cert_p->output_name_override;
          }
          named_cert_node["perm"] = static_cast<uint32_t>(named_cert_p->perm);
          named_cert_node["enabled"] = named_cert_p->enabled;
          named_cert_node["enable_legacy_ordering"] = named_cert_p->enable_legacy_ordering;
          named_cert_node["allow_client_commands"] = named_cert_p->allow_client_commands;
          named_cert_node["allow_sleep"] = named_cert_p->allow_sleep;
          named_cert_node["always_use_virtual_display"] = named_cert_p->always_use_virtual_display;
          named_cert_node["requested_resolution_only"] = named_cert_p->requested_resolution_only;
          if (named_cert_p->prefer_10bit_sdr) {
            named_cert_node["prefer_10bit_sdr"] = true;
          }
          if (named_cert_p->last_seen.has_value()) {
            named_cert_node["last_seen"] = *named_cert_p->last_seen;
          }
          if (named_cert_p->paired_at.has_value()) {
            named_cert_node["paired_at"] = *named_cert_p->paired_at;
          }
          if (!named_cert_p->config_overrides.empty()) {
            named_cert_node["config_overrides"] = named_cert_p->config_overrides;
          }

          if (!named_cert_p->do_cmds.empty()) {
            nlohmann::json do_cmds_node = nlohmann::json::array();
            for (const auto &cmd : named_cert_p->do_cmds) {
              do_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
            }
            named_cert_node["do"] = do_cmds_node;
          }

          if (!named_cert_p->undo_cmds.empty()) {
            nlohmann::json undo_cmds_node = nlohmann::json::array();
            for (const auto &cmd : named_cert_p->undo_cmds) {
              undo_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
            }
            named_cert_node["undo"] = undo_cmds_node;
          }

          named_cert_nodes.push_back(named_cert_node);
        }
      }

      root["root"]["named_devices"] = named_cert_nodes;
      root["root"].erase("devices");  // Legacy certificates now have canonical records.

      try {
        if (!state_policy::normalize_snapshot(root)) return false;
        statefile::write_sunshine_state_atomic(root);
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "Couldn't write Sunshine Enhanced pairing state: " << e.what();
        return false;
      }

      if (!share_state_file) {
        auto ensure_root = [](pt::ptree &tree) -> pt::ptree & {
          auto it = tree.find("root");
          if (it == tree.not_found()) {
            auto inserted = tree.insert(tree.end(), std::make_pair(std::string("root"), pt::ptree {}));
            return inserted->second;
          }
          return it->second;
        };

        pt::ptree vibeshine_tree;
        if (!statefile::load_json_for_update(vibeshine_path, vibeshine_tree)) return true;

        auto &vibe_root = ensure_root(vibeshine_tree);
        update::notification::write_root(vibe_root, notifications);

        try {
          statefile::write_json_atomic(vibeshine_path, vibeshine_tree);
        } catch (const std::exception &e) {
          BOOST_LOG(error) << "Couldn't write "sv << vibeshine_path << ": "sv << e.what();
        }
      }
      return true;
    }

    bool save_state() {
      if (config::sunshine.flags[config::flag::FRESH_STATE]) return true;
      statefile::migrate_recent_state_keys();
      // Match load_state lock order and snapshot only after gaining the state lock.
      std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
      return save_state_snapshot_locked(client_root_snapshot());
    }

    bool load_state() {
      statefile::migrate_recent_state_keys();
      const auto &vibeshine_path = statefile::vibeshine_state_path();
      const bool share_state_file = statefile::share_state_file();
      std::lock_guard layout_lock(display_layout_mutex);
      std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
      struct parsed_state_t {
        client_t client;
        nlohmann::json layout;
        std::vector<statefile::policy::collapsed_pairing_record_t> collapsed;
      };
      const auto parse_state = [](nlohmann::json &tree) -> std::optional<parsed_state_t> {
        try {
          // Named records retain their UUID, permission mask and client commands;
          // a matching legacy alias must never create another authorized client.
          std::vector<statefile::policy::collapsed_pairing_record_t> collapsed;
          if (!state_policy::normalize_snapshot(tree, [](const std::string &pem) {
                return exact_certificate_identity(crypto::x509(pem));
              }, false, &collapsed)) {
            BOOST_LOG(error) << "Sunshine Enhanced pairing state contains invalid client certificates.";
            return std::nullopt;
          }
          const auto &root = tree["root"];
          client_t client;
          client.remote_display_layout_json = root.value("remote_display_layout", client.remote_display_layout_json);

          if (root.contains("devices")) {
            for (auto &device_node : root["devices"]) {
              if (device_node.contains("certs")) {
                for (auto &el : device_node["certs"]) {
                  auto named_cert_p = std::make_shared<crypto::named_cert_t>();
                  named_cert_p->name = "";
                  named_cert_p->cert = el.get<std::string>();
                  named_cert_p->uuid = uuid_util::uuid_t::generate().string();
                  named_cert_p->display_mode = "";
                  named_cert_p->output_name_override.clear();
                  named_cert_p->perm = PERM::_all;
                  named_cert_p->enable_legacy_ordering = true;
                  named_cert_p->allow_client_commands = true;
                  named_cert_p->always_use_virtual_display = false;
                  named_cert_p->prefer_10bit_sdr = false;
                  client.named_devices.emplace_back(named_cert_p);
                }
              }
            }
          }


          if (root.contains("named_devices")) {
            for (auto &el : root["named_devices"]) {
              auto named_cert_p = std::make_shared<crypto::named_cert_t>();
              named_cert_p->name = el.value("name", "");
              named_cert_p->cert = el.value("cert", "");
              named_cert_p->uuid = el.value("uuid", "");
              named_cert_p->display_mode = el.value("display_mode", "");
              named_cert_p->hdr_profile = el.value("hdr_profile", "");
              named_cert_p->output_name_override = el.value("output_name_override", "");
              named_cert_p->virtual_display_mode_override = el.value("virtual_display_mode", "");
              named_cert_p->virtual_display_layout_override = el.value("virtual_display_layout", "");
              named_cert_p->perm = (PERM) (util::get_non_string_json_value<uint32_t>(el, "perm", (uint32_t) PERM::_all)) & PERM::_all;
              named_cert_p->enabled = util::get_non_string_json_value<bool>(el, "enabled", true);
              named_cert_p->enable_legacy_ordering = util::get_non_string_json_value<bool>(el, "enable_legacy_ordering", true);
              named_cert_p->allow_client_commands = util::get_non_string_json_value<bool>(el, "allow_client_commands", true);
              named_cert_p->allow_sleep = el.contains("allow_sleep") && el["allow_sleep"].is_boolean() && el["allow_sleep"].get<bool>();
              named_cert_p->always_use_virtual_display = util::get_non_string_json_value<bool>(el, "always_use_virtual_display", false);
              named_cert_p->requested_resolution_only = util::get_non_string_json_value<bool>(el, "requested_resolution_only", false);
              named_cert_p->prefer_10bit_sdr =
                el.contains("prefer_10bit_sdr") && !el["prefer_10bit_sdr"].is_null() &&
                util::get_non_string_json_value<bool>(el, "prefer_10bit_sdr", false);
              if (el.contains("last_seen") && !el["last_seen"].is_null()) {
                named_cert_p->last_seen = util::get_non_string_json_value<std::int64_t>(el, "last_seen", 0);
              } else {
                named_cert_p->last_seen.reset();
              }
              if (el.contains("paired_at") && !el["paired_at"].is_null()) {
                named_cert_p->paired_at = util::get_non_string_json_value<std::int64_t>(el, "paired_at", 0);
              } else {
                named_cert_p->paired_at.reset();
              }
              named_cert_p->config_overrides.clear();
              if (el.contains("config_overrides") && el["config_overrides"].is_object()) {
                for (const auto &entry : el["config_overrides"].items()) {
                  if (entry.key().empty()) {
                    continue;
                  }
                  named_cert_p->config_overrides[entry.key()] = entry.value().get<std::string>();
                }
              }
              {
                std::unordered_map<std::string, std::string> normalized_overrides;
                config::merge_config_overrides(normalized_overrides, named_cert_p->config_overrides);
                named_cert_p->config_overrides = std::move(normalized_overrides);
              }
              named_cert_p->do_cmds = extract_command_entries(el, "do");
              named_cert_p->undo_cmds = extract_command_entries(el, "undo");
              client.named_devices.emplace_back(named_cert_p);
            }
          }


          std::vector<std::string> identities;
          std::vector<pairing_policy::paired_client_record_view_t> records;
          if (!build_paired_client_records(client, identities, records)) return std::nullopt;

          // The next normal save persists the repaired layout. Use all paired
          // UUIDs, including disabled clients, and leave physical anchors alone.
          std::unordered_set<std::string_view> paired_clients;
          paired_clients.reserve(records.size());
          for (const auto &record : records) {
            paired_clients.insert(record.uuid);
          }
          auto remote_display_layout = remote_display_topology::reconcile_saved_layout(
            nlohmann::json::parse(client.remote_display_layout_json, nullptr, false), paired_clients
          );
          client.remote_display_layout_json = remote_display_layout.dump();
          return parsed_state_t {std::move(client), std::move(remote_display_layout), std::move(collapsed)};
        } catch (...) {
          BOOST_LOG(error) << "Sunshine Enhanced pairing state is malformed.";
          return std::nullopt;
        }
      };
      nlohmann::json tree;
      const auto primary = statefile::load_primary_state(tree);
      if (primary == statefile::json_load_result_e::failed) return false;
      const auto original_tree = tree;
      auto parsed = primary == statefile::json_load_result_e::loaded ? parse_state(tree) : std::nullopt;
      if (!parsed) {
        if (primary_bootstrap(primary, tree) && http::credentials_created_this_run) {
          http::uuid = uuid_util::uuid_t::generate();
          http::unique_id = http::uuid.string();
          authorization_state_ready.store(true, std::memory_order_release);
          if (!save_state_snapshot_locked(client_t {}, true)) {
            authorization_state_ready.store(false, std::memory_order_release);
            return false;
          }
          update::notification::apply(update::state, {});
          return true;
        }
        BOOST_LOG(error) << "No valid Sunshine Enhanced pairing snapshot; refusing to create a replacement identity.";
        return false;
      }
      if (!parsed->collapsed.empty()) {
        BOOST_LOG(warning) << "Pairing state had " << parsed->collapsed.size()
                           << " duplicate record(s) from older pairings. Keeping the first record for each certificate.";
        for (const auto &record : parsed->collapsed) {
          BOOST_LOG(warning) << "Pairing state: kept client UUID " << record.kept_uuid << " (record " << record.kept_index
                             << "), removed duplicate UUID " << record.dropped_uuid << " (record " << record.dropped_index << ')';
        }
        const auto original_path = statefile::sunshine_state_path() + ".before-dedupe.bak";
        std::error_code ec;
        if (!fs::exists(original_path, ec) && !ec) {
          try {
            statefile::write_json_atomic(original_path, original_tree);
            BOOST_LOG(info) << "Saved the original pairing state to " << original_path;
          } catch (const std::exception &e) {
            BOOST_LOG(warning) << "Could not save the original pairing state to " << original_path << ": " << e.what();
          }
        }
      }
      // Selection has already restored and validated any recovered snapshot.
      try {
        statefile::write_json_atomic(statefile::sunshine_state_backup_path(), tree);
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Could not persist Sunshine Enhanced recovery snapshot: " << e.what();
      }
      const auto &root = tree["root"];
      http::unique_id = root["uniqueid"].get<std::string>();
      http::uuid = uuid_util::uuid_t::parse(http::unique_id);
      if (share_state_file) {
        update::notification::apply(update::state, update::notification::read_root(root));
      } else if (!vibeshine_path.empty()) {

        try {
          pt::ptree vibeshine_tree;
          if (statefile::load_json(vibeshine_path, vibeshine_tree) != statefile::json_load_result_e::loaded) {
            throw std::runtime_error("notification state is unavailable");
          }
          update::notification::apply(update::state, update::notification::read_file(vibeshine_tree));

        } catch (const std::exception &e) {
          BOOST_LOG(warning) << "Couldn't read "sv << vibeshine_path << " for notification state: "sv << e.what();
          update::notification::apply(update::state, {});

        }
      } else {
        update::notification::apply(update::state, {});
      }

      {
        std::lock_guard<std::mutex> lock(client_mutex);
        cert_chain.clear();
        for (auto &named_cert : parsed->client.named_devices) cert_chain.add(named_cert);
        client_root = std::move(parsed->client);
      }
      remote_display_topology::instance().set_layout(std::move(parsed->layout));
      authorization_state_ready.store(true, std::memory_order_release);
      return true;
    }

    bool add_authorized_client(const p_named_cert_t &named_cert_p) {
      const bool transient = config::sunshine.flags[config::flag::FRESH_STATE];
      if (!transient) statefile::migrate_recent_state_keys();
      std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
      std::lock_guard<std::mutex> client_lock(client_mutex);
      if (!transient && !authorization_state_ready.load(std::memory_order_acquire)) return false;
      auto candidate = crypto::x509(named_cert_p->cert);
      if (!candidate) return false;
      auto existing = std::find_if(client_root.named_devices.begin(), client_root.named_devices.end(), [&](const auto &record) {
        auto certificate = crypto::x509(record->cert);
        return certificate && X509_cmp(candidate.get(), certificate.get()) == 0;
      });
      if (existing != client_root.named_devices.end()) {
        // A verified re-pair restores a disabled client's default access while
        // retaining its stable UUID, commands and display preferences.
        if ((*existing)->perm == PERM::_no || !(*existing)->enabled) {
          const auto previous_permissions = (*existing)->perm;
          const auto previously_enabled = (*existing)->enabled;
          if ((*existing)->perm == PERM::_no) (*existing)->perm = PERM::_default;
          (*existing)->enabled = true;
          if (!transient && !save_state_snapshot_locked(client_root)) {
            (*existing)->perm = previous_permissions;
            (*existing)->enabled = previously_enabled;
            return false;
          }
        }
        *named_cert_p = **existing;
        return true;
      }
      if (client_root.named_devices.size() >= pairing_policy::max_paired_clients) return false;
      client_root.named_devices.push_back(named_cert_p);
      std::vector<std::string> identities;
      std::vector<pairing_policy::paired_client_record_view_t> records;
      if (!build_paired_client_records(client_root, identities, records)) {
        client_root.named_devices.pop_back();
        return false;
      }
      if (!transient && !save_state_snapshot_locked(client_root)) {
        client_root.named_devices.pop_back();
        return false;
      }
      cert_chain.add(client_root.named_devices.back());
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
      system_tray::update_tray_paired(named_cert_p->name);
#endif
      return true;
    }

    struct resolved_client_identity_t {
      std::string uuid;
      std::string name;
    };

    tls_identity::native_store_t tls_client_identities;
    remote_session::cached_game_tiles_t cached_running_game_tiles;

  bool paired_client_uuid_enabled(const std::string_view uuid, const PERM expected_permissions) {
    std::lock_guard<std::mutex> lock(client_mutex);
    // Preserve the final current-mask check after launch preparation.
    return tls_identity::current_native_permissions_match(client_root.named_devices, uuid, expected_permissions);
  }

    void forget_tls_client_identity(req_https_t request) {
      tls_client_identities.reset(request);
    }

  void forget_tls_client_identities_for_uuid(const std::string_view uuid) {
    tls_client_identities.revoke(uuid);
  }

  void clear_tls_client_identities() {
    tls_client_identities.clear();
  }

    std::optional<resolved_client_identity_t> get_remembered_tls_client_identity(req_https_t request) {
      std::lock_guard<std::mutex> client_lock(client_mutex);
      if (auto current = tls_client_identities.resolve_snapshot(request, client_root.named_devices)) {
        return resolved_client_identity_t {current->uuid, current->name};
      }
      return std::nullopt;
    }

    std::mutex launch_request_mutex;
    // Configured-app process transitions are serialized independently from
    // RTSP admission. Synthetic remote controls use per-entry admission and
    // do not take this mutex.
    remote_session::normal_app_transition_gate_t normal_http_app_transition_mutex;
    std::mutex stream_lifecycle_gate;

    std::mutex &stream_lifecycle_mutex() {
      return stream_lifecycle_gate;
    }

    std::unique_lock<std::mutex> acquire_stream_start_lifecycle_lock() {
      bool waited_for_teardown = false;
      for (;;) {
        std::unique_lock<std::mutex> lifecycle_lock {stream_lifecycle_gate};
        if (stream::session::teardown_sessions.load(std::memory_order_acquire) == 0) {
          if (waited_for_teardown) {
            BOOST_LOG(debug) << "Stream start: prior RTSP teardown completed; lifecycle gate acquired.";
          }
          return lifecycle_lock;
        }

        if (!waited_for_teardown) {
          waited_for_teardown = true;
          BOOST_LOG(debug) << "Stream start: yielding lifecycle gate to prior RTSP teardown.";
        }
        lifecycle_lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }

    std::string resolve_known_client_uuid_from_launch_id(const std::string &launch_unique_id) {
      if (launch_unique_id.empty()) {
        return {};
      }

      std::lock_guard<std::mutex> lock(client_mutex);
      for (const auto &named_cert : client_root.named_devices) {
        if (named_cert && named_cert->uuid == launch_unique_id) {
          return launch_unique_id;
        }
      }

      BOOST_LOG(debug) << "Ignoring unmatched launch uniqueid for per-client settings.";
      return {};
    }

    bool is_placeholder_client_name(const std::string &name) {
      const auto trimmed = boost::algorithm::trim_copy(name);
      return boost::iequals(trimmed, "self");
    }

    std::string display_client_name_for_session(const std::string &paired_name, const std::string &device_name, const std::string &host_name) {
      const auto paired = boost::algorithm::trim_copy(paired_name);
      const auto device = boost::algorithm::trim_copy(device_name);
      const auto host = boost::algorithm::trim_copy(host_name);

      if (!paired.empty() && !is_placeholder_client_name(paired)) {
        return paired;
      }
      if (!device.empty() && !is_placeholder_client_name(device)) {
        return device;
      }
      if (!host.empty() && !is_placeholder_client_name(host)) {
        return host;
      }
      return "Sunshine"s;
    }

    std::string client_name_for_uuid(const std::string &uuid) {
      if (uuid.empty()) {
        return {};
      }

      std::lock_guard<std::mutex> lock(client_mutex);
      for (const auto &named_cert : client_root.named_devices) {
        if (named_cert && named_cert->uuid == uuid) {
          return named_cert->name;
        }
      }
      return {};
    }

    resolved_client_identity_t resolve_client_identity(req_https_t request, const verified_client_t &verified_client) {
      if (auto remembered = get_remembered_tls_client_identity(request)) {
        return *remembered;
      }

      resolved_client_identity_t identity;
      if (verified_client) {
        identity.uuid = verified_client->uuid;
        identity.name = verified_client->name;
      }
      return identity;
    }

    /**
     * @brief Capture display-warning intent from the same snapshots used by session assembly.
     * @param args Original request; only literal virtualDisplay=0 requests this warning.
     * @param client Authenticated paired-client snapshot used to assemble display fields.
     * @param app Application snapshot used to assemble display fields, or no application.
     * @return Whether removing only the explicit wire disable would request a virtual mode.
     * @note Capture before preparation; never re-read mutable settings after admission.
     */
    template<class Client, class App>
    bool client_display_warning_requested(const args_t &args, const Client &client, const App &app) {
      if (get_arg(args, "virtualDisplay", "") != "0") return false;
      std::optional<config::video_t::virtual_display_mode_e> mode;
      std::optional<std::string> output;
      bool client_requests_virtual = false;
      if (client) {
        client_requests_virtual = client->always_use_virtual_display;
        if (!client->output_name_override.empty()) output = client->output_name_override;
        mode = parse_virtual_display_mode_override(client->virtual_display_mode_override);
      }
      if (app) {
        if (!mode) mode = app->virtual_display_mode_override;
        if (!output) output = app->output_name_override;
      }
      auto output_choice = proc::display_policy::app_override_e::inherit;
      if (output) {
        const auto trimmed = boost::algorithm::trim_copy(*output);
        output_choice = !trimmed.empty() && VDISPLAY::policy::is_virtual_display_selection(trimmed, true) ?
                          proc::display_policy::app_override_e::virtual_display : proc::display_policy::app_override_e::physical;
      }
      // Layout-only and legacy app flags do not consistently request creation on
      // both Launch and Resume. Do not attribute those paths to the wire disable.
      const bool mode_requests_virtual = mode.value_or(config::video.virtual_display_mode) !=
                                         config::video_t::virtual_display_mode_e::disabled;
      return proc::display_policy::resolve_virtual_display_request(mode_requests_virtual, output_choice) || client_requests_virtual;
    }

    /**
     * @brief Add one nonfatal warning to the response of a stream that is starting.
     * @param tree Launch or resume response; any status other than 200 is left alone.
     * @param code Stable identifier a client may map to its own translated text.
     * @param message Plain text for clients without their own text for the code;
     *        older clients ignore it. Keep it short: at most 512 UTF-8 bytes.
     * @note A warning never changes whether the stream starts. Clients accept one
     *       warning per response, so the first one added wins.
     */
    void add_client_warning(pt::ptree &tree, const std::string_view code, const std::string_view message) {
      if (tree.get<int>("root.<xmlattr>.status_code", 0) != 200 || tree.get_child_optional("root.clientWarning")) {
        return;
      }
      tree.put("root.clientWarning", std::string {code});
      // XML 1.0 forbids most control characters, and a strict client could reject
      // the whole response for one. Keep line breaks; tabs and CRs become spaces.
      std::string text;
      text.reserve(message.size());
      for (const char ch : message) {
        if (ch == '\n' || static_cast<unsigned char>(ch) >= 0x20) {
          text.push_back(ch);
        } else if (ch == '\t' || ch == '\r') {
          text.push_back(' ');
        }
      }
      // Clients drop longer text, so send only a message they can show.
      constexpr std::size_t max_message_bytes = 512;
      if (!text.empty() && text.size() <= max_message_bytes) {
        tree.put("root.clientWarningMessage", text);
      }
    }

    /**
     * @brief Append the captured warning only after successful normal RTSP admission.
     * @param tree Successful response; existing fields remain unchanged.
     * @param session Prepared session with immutable request-time warning intent.
     * @param joining_existing Whether an existing capture output is being joined.
     */
    void add_client_display_warning(pt::ptree &tree, const rtsp_stream::launch_session_t &session, bool joining_existing) {
      if (!session.client_display_warning_requested || joining_existing ||
          session.input_only || session.role != remote_session::role_e::game || session.virtual_display || session.virtual_display_failed ||
          tree.get<int>("root.<xmlattr>.status_code", 0) != 200) {
        return;
      }
      add_client_warning(
        tree,
        "virtual_display_disabled_by_client",
        "Your client disabled the virtual display requested by the host. Streaming continues with the existing display. "
        "To use a virtual display, enable it in your client."
      );
    }

    /**
     * @brief Resolve preparation after all launch or resumed-app display fields are present.
     * @param session Session carrying the original client display-policy choice.
     * @param client Verified paired-client snapshot for this request.
     */
    void finalize_display_preparation(rtsp_stream::launch_session_t &session, const verified_client_t &client) {
      const auto client_virtual = session.display_preparation_client_virtual_override;
      const auto preparation = proc::display_policy::resolve_preparation(
        config::video.dd.configuration_option,
        session.dd_config_option_override,
        proc::display_policy::preparation_override(client->config_overrides),
        client_virtual.value_or(false),
        client_virtual.value_or(proc::display_policy::virtual_display_override(session).value_or(
          session.app_metadata && session.app_metadata->virtual_screen
        ))
      );
      session.dd_config_option_override = preparation.option;
      session.virtual_display_preparation_override = preparation.virtual_override;
    }

    bool system_remote_app_removed(remote_session::control_e control) {
    if (control != remote_session::control_e::input && control != remote_session::control_e::monitor) return false;
    return true;  // macOS has neither: the desktop apps extend or replace the Mac's displays instead
    }

    std::vector<remote_session::app_t> remote_configured_catalogue(const std::vector<proc::ctx_t> &configured_apps) {
      std::vector<remote_session::app_t> result;
      result.reserve(configured_apps.size());
      for (const auto &configured : configured_apps) {
        result.push_back({static_cast<std::int32_t>(util::from_view(configured.id)), configured.uuid, configured.name, false, configured.remote_monitor_profile, configured.id_aliases});
      }
      return result;
    }

    static std::shared_ptr<rtsp_stream::launch_session_t> make_launch_session_from_snapshot(
      bool host_audio,
      bool input_only,
      const args_t &args,
      const verified_client_t &verified_client,
      const resolved_client_identity_t *resolved_client_identity,
      req_https_t request,
      bool use_app_color_preference = true,
      bool include_identity_log_fields = true
    ) {
      auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();

      launch_session->id = ++session_id_counter;
      launch_session->appid = 0;
      launch_session->gen1_framegen_fix = false;
      launch_session->gen2_framegen_fix = false;
      launch_session->frame_generation_enabled = false;
      launch_session->lossless_scaling_framegen = false;
      launch_session->framegen_refresh_rate.reset();
      launch_session->framegen_refresh_millihz.reset();
      launch_session->framegen_refresh_multiplier = 1;
      launch_session->framegen_fixed_refresh = false;
      launch_session->lossless_scaling_target_fps.reset();
      launch_session->lossless_scaling_rtss_limit.reset();
      launch_session->frame_generation_provider = "lossless-scaling";
      launch_session->client_vrr_requested = false;
      const auto identity_uuid = resolved_client_identity ? resolved_client_identity->uuid : (verified_client ? verified_client->uuid : std::string());
      const auto identity_name = resolved_client_identity ? resolved_client_identity->name : (verified_client ? verified_client->name : std::string());
      launch_session->device_name = identity_name.empty() ? config::nvhttp.sunshine_name : identity_name;
      launch_session->virtual_display = false;
      launch_session->virtual_display_guid_bytes.fill(0);
      launch_session->virtual_display_device_id.clear();
      launch_session->virtual_display_ready_since.reset();
      launch_session->virtual_display_hdr_enabled.reset();
      launch_session->app_metadata.reset();
      launch_session->client_uuid = identity_uuid;
      launch_session->client_name = identity_name;
      launch_session->hdr_profile.reset();
      launch_session->client_display_mode_override = false;
      launch_session->client_display_refresh_millihz = 0;
      launch_session->client_requests_virtual_display = false;
      launch_session->client_virtual_display_override.reset();
      launch_session->resolution_override.reset();
      launch_session->scale_factor = 100;
      launch_session->virtual_display_failed = false;


      auto client_name_arg = get_arg(args, "clientName", "");
      if (!client_name_arg.empty()) {
        if (launch_session->client_name.empty()) {
          launch_session->client_name = client_name_arg;

        }
        launch_session->device_name = client_name_arg;
      }

      // A launch uniqueid is client supplied and cannot authorize a caller.
      // The paired TLS certificate is the only identity used for a session
      // role, per-client settings, or monitor ownership.
      const auto launch_client_uuid = resolve_known_client_uuid_from_launch_id(get_arg(args, "uniqueid", ""));
      if (!launch_client_uuid.empty() && launch_client_uuid != launch_session->client_uuid) {
        BOOST_LOG(warning) << "Ignoring launch uniqueid that conflicts with the authenticated TLS client identity.";
      }

      // If launched from client
      if (launch_session->client_uuid != http::unique_id) {
        auto rikey = util::from_hex_vec(get_arg(args, "rikey"), true);
        std::copy(rikey.cbegin(), rikey.cend(), std::back_inserter(launch_session->gcm_key));

        launch_session->host_audio = host_audio;

        // Encrypted RTSP is enabled with client reported corever >= 1
        auto corever = util::from_view(get_arg(args, "corever", "0"));
        if (corever >= 1) {
          launch_session->rtsp_cipher = crypto::cipher::gcm_t {
            launch_session->gcm_key,
            false
          };
          launch_session->rtsp_iv_counter = 0;
        }
        launch_session->rtsp_url_scheme = launch_session->rtsp_cipher ? "rtspenc://"s : "rtsp://"s;

        // Generate the unique identifiers for this connection that we will send later during RTSP handshake
        unsigned char raw_payload[8];
        RAND_bytes(raw_payload, sizeof(raw_payload));
        launch_session->av_ping_payload = util::hex_vec(raw_payload);
        RAND_bytes((unsigned char *) &launch_session->control_connect_data, sizeof(launch_session->control_connect_data));

        launch_session->iv.resize(16);
        uint32_t prepend_iv = util::endian::big<uint32_t>(static_cast<uint32_t>(util::from_view(get_arg(args, "rikeyid"))));
        auto prepend_iv_p = (uint8_t *) &prepend_iv;
        std::copy(prepend_iv_p, prepend_iv_p + sizeof(prepend_iv), std::begin(launch_session->iv));
      }

      struct parsed_display_mode_t {
        int width = 0;
        int height = 0;
        std::uint32_t refresh_millihz = 0;
      };
      const auto parse_display_mode = [](const std::string &mode_text) -> std::optional<parsed_display_mode_t> {
        constexpr std::uint32_t kMinRefreshMillihz = 10'000;
        constexpr std::uint32_t kMaxRefreshMillihz = 1'000'000;
        const auto parse_unsigned = [](std::string_view value, std::uint32_t maximum, std::uint32_t &result) {
          if (value.empty()) {
            return false;
          }
          std::uint64_t parsed = 0;
          for (const char ch : value) {
            if (ch < '0' || ch > '9') {
              return false;
            }
            const auto digit = static_cast<std::uint32_t>(ch - '0');
            if (parsed > (maximum - digit) / 10) {
              return false;
            }
            parsed = parsed * 10 + digit;
          }
          result = static_cast<std::uint32_t>(parsed);
          return true;
        };

        const auto first_separator = mode_text.find('x');
        const auto second_separator = first_separator == std::string::npos ? std::string::npos : mode_text.find('x', first_separator + 1);
        if (first_separator == std::string::npos || second_separator == std::string::npos ||
            mode_text.find('x', second_separator + 1) != std::string::npos) {
          return std::nullopt;
        }

        std::uint32_t width = 0;
        std::uint32_t height = 0;
        if (!parse_unsigned(std::string_view(mode_text).substr(0, first_separator), static_cast<std::uint32_t>(std::numeric_limits<int>::max()), width) ||
            !parse_unsigned(std::string_view(mode_text).substr(first_separator + 1, second_separator - first_separator - 1), static_cast<std::uint32_t>(std::numeric_limits<int>::max()), height)) {
          return std::nullopt;
        }

        const std::string_view refresh_text {mode_text.data() + second_separator + 1, mode_text.size() - second_separator - 1};
        const auto decimal_point = refresh_text.find('.');
        std::uint32_t refresh_millihz = 0;
        if (decimal_point == std::string_view::npos) {
          std::uint32_t raw_refresh = 0;
          if (!parse_unsigned(refresh_text, kMaxRefreshMillihz, raw_refresh)) {
            return std::nullopt;
          }
          // Sunshine Enhanced's legacy mode values at or above 1000 are already millihertz.
          refresh_millihz = raw_refresh >= 1000 ? raw_refresh : raw_refresh * 1000;
        } else {
          if (refresh_text.find('.', decimal_point + 1) != std::string_view::npos) {
            return std::nullopt;
          }
          std::uint32_t whole_hertz = 0;
          std::uint32_t fractional_millihz = 0;
          const auto fractional = refresh_text.substr(decimal_point + 1);
          if (fractional.empty() || fractional.size() > 3 ||
              !parse_unsigned(refresh_text.substr(0, decimal_point), 1000, whole_hertz) ||
              !parse_unsigned(fractional, 999, fractional_millihz)) {
            return std::nullopt;
          }
          const auto scale = fractional.size() == 1 ? 100u : fractional.size() == 2 ? 10u : 1u;
          refresh_millihz = whole_hertz * 1000 + fractional_millihz * scale;
        }

        if (width == 0 || height == 0 || refresh_millihz < kMinRefreshMillihz || refresh_millihz > kMaxRefreshMillihz) {
          return std::nullopt;
        }
        return parsed_display_mode_t {
          .width = static_cast<int>(width),
          .height = static_cast<int>(height),
          .refresh_millihz = refresh_millihz,
        };
      };

      const auto requested_mode_text = get_arg(args, "mode", config::video.fallback_mode.c_str());
      if (const auto requested_mode = parse_display_mode(requested_mode_text)) {
        launch_session->exact_requested_refresh_millihz = requested_mode->refresh_millihz;
        launch_session->width = requested_mode->width;
        launch_session->height = requested_mode->height;
        launch_session->fps = static_cast<int>(requested_mode->refresh_millihz);
      } else {
        if (include_identity_log_fields) {
          BOOST_LOG(warning) << "Failed to parse requested display mode '" << requested_mode_text << "'; using 1920x1080x60.";
        } else {
          BOOST_LOG(warning) << "Failed to parse the requested display mode; using the fallback.";
        }
        launch_session->width = 1920;
        launch_session->height = 1080;
        launch_session->fps = 60000;
      }
      if (include_identity_log_fields) {
        BOOST_LOG(info) << "Display mode for client ["sv << verified_client->name << "] requested to ["sv << requested_mode_text << ']';
      } else {
        BOOST_LOG(info) << "Requested display mode accepted.";
      }

      if (verified_client->display_mode.empty()) {
        launch_session->client_display_mode_override = false;
      } else if (const auto display_mode = parse_display_mode(verified_client->display_mode)) {
        // The per-client display mode controls the presentation/RTSS rate, but
        // does not overwrite the client-selected stream cadence.
        launch_session->width = display_mode->width;
        launch_session->height = display_mode->height;
        launch_session->client_display_mode_override = true;
        launch_session->client_display_refresh_millihz = display_mode->refresh_millihz;
        if (include_identity_log_fields) {
          BOOST_LOG(info) << "Display mode for client ["sv << verified_client->name << "] overridden to ["sv << verified_client->display_mode << ']';
        } else {
          BOOST_LOG(info) << "Applied paired-client display mode override.";
        }
      } else {
        if (include_identity_log_fields) {
          BOOST_LOG(warning) << "Failed to parse client display mode override: " << verified_client->display_mode;
        } else {
          BOOST_LOG(warning) << "Failed to parse the paired-client display mode override.";
        }
        launch_session->client_display_mode_override = false;
      }

      if (!verified_client->virtual_display_mode_override.empty()) {
        if (const auto parsed_mode = parse_virtual_display_mode_override(verified_client->virtual_display_mode_override)) {
          launch_session->virtual_display_mode_override = *parsed_mode;
        }
      }
      if (!verified_client->virtual_display_layout_override.empty()) {
        if (const auto parsed_layout = parse_virtual_display_layout_override(verified_client->virtual_display_layout_override)) {
          launch_session->virtual_display_layout_override = *parsed_layout;
        }
      }
      launch_session->client_requests_virtual_display = verified_client->always_use_virtual_display;
      launch_session->requested_resolution_only = verified_client->requested_resolution_only;
      if (!verified_client->hdr_profile.empty()) {
        launch_session->hdr_profile = verified_client->hdr_profile;
      }
      launch_session->unique_id = get_arg(args, "uniqueid", "unknown");
      launch_session->perm = verified_client->perm;
      const auto launch_appid_arg = get_arg(args, "appid", "0");
      const auto launch_appuuid_arg = get_arg(args, "appuuid", "");
      const auto launch_identity_control = remote_session::identify(
        util::from_view(launch_appid_arg), launch_appuuid_arg, proc::proc.current_app_id(), remote_configured_catalogue(proc::proc.get_apps())
      );
      auto launch_app_ctx = launch_identity_control == remote_session::control_e::none ?
        proc::proc.resolve_app(launch_appid_arg, launch_appuuid_arg) : std::nullopt;
      launch_session->client_display_warning_requested = client_display_warning_requested(args, verified_client, launch_app_ctx);
      int app_scale_factor = 100;
      launch_session->appid = launch_app_ctx ? (int) util::from_view(launch_app_ctx->id) : (int) util::from_view(launch_appid_arg);
      if (!verified_client->output_name_override.empty()) {
        launch_session->output_name_override = verified_client->output_name_override;
      }

      if (const auto virtual_display_arg = args.find("virtualDisplay"); virtual_display_arg != std::end(args)) {
        launch_session->client_virtual_display_override = util::from_view(virtual_display_arg->second) != 0;
        if (!*launch_session->client_virtual_display_override) {
          launch_session->virtual_display_mode_override = config::video_t::virtual_display_mode_e::disabled;
        }
      }
      launch_session->display_preparation_client_virtual_override = proc::display_policy::virtual_display_override(*launch_session);

      const auto original_client_name = boost::algorithm::trim_copy(launch_session->client_name);
      if (!original_client_name.empty() && is_placeholder_client_name(original_client_name)) {
        const auto resolved_display_client_name =
          display_client_name_for_session(launch_session->client_name, launch_session->device_name, config::nvhttp.sunshine_name);
        if (include_identity_log_fields) {
          BOOST_LOG(warning) << "Resolved paired client name '" << launch_session->client_name
                             << "' is not safe for display identity; using '" << resolved_display_client_name << "' instead.";
        } else {
          BOOST_LOG(warning) << "Resolved an unsafe paired-client display name to a host-derived label.";
        }
        launch_session->client_name = resolved_display_client_name;
      } else {
        launch_session->client_name = original_client_name;
      }

      if (launch_app_ctx || (launch_identity_control == remote_session::control_e::none && launch_session->appid > 0)) {
        try {
          if (auto app_ctx = launch_app_ctx ? launch_app_ctx : proc::proc.resolve_app(launch_session->appid)) {
            launch_session->appid = (int) util::from_view(app_ctx->id);
            app_scale_factor = app_ctx->scale_factor;
            launch_session->gen1_framegen_fix = app_ctx->gen1_framegen_fix;
            launch_session->gen2_framegen_fix = app_ctx->gen2_framegen_fix;
            launch_session->frame_generation_enabled = app_ctx->frame_generation_enabled;
            launch_session->lossless_scaling_framegen = app_ctx->lossless_scaling_framegen;
            launch_session->lossless_scaling_target_fps = app_ctx->lossless_scaling_target_fps;
            launch_session->lossless_scaling_rtss_limit = app_ctx->lossless_scaling_rtss_limit;
            launch_session->frame_generation_provider = app_ctx->frame_generation_provider;
            rtsp_stream::launch_session_t::app_metadata_t metadata;
            metadata.id = app_ctx->id;
            metadata.name = app_ctx->name;
            metadata.virtual_screen = app_ctx->virtual_screen || app_ctx->virtual_display;
            metadata.has_command = !app_ctx->cmd.empty();
            metadata.has_playnite = !app_ctx->playnite_id.empty();
            metadata.playnite_fullscreen = app_ctx->playnite_fullscreen;
            launch_session->client_display_warning_requested = client_display_warning_requested(args, verified_client, app_ctx);
            launch_session->virtual_display = app_ctx->virtual_screen;
            if (!launch_session->virtual_display_mode_override && app_ctx->virtual_display_mode_override) {
              launch_session->virtual_display_mode_override = app_ctx->virtual_display_mode_override;
            }
            if (!launch_session->virtual_display_layout_override && app_ctx->virtual_display_layout_override) {
              launch_session->virtual_display_layout_override = app_ctx->virtual_display_layout_override;
            }
            if (!launch_session->dd_config_option_override) {
              launch_session->dd_config_option_override = app_ctx->dd_config_option_override;
              if (!launch_session->dd_config_option_override) {
                launch_session->dd_config_option_override = proc::display_policy::preparation_override(app_ctx->config_overrides);
              }
            }
            if (!launch_session->output_name_override && app_ctx->output_name_override) {
              launch_session->output_name_override = *app_ctx->output_name_override;
            }
            launch_session->app_metadata = std::move(metadata);
            proc::display_policy::apply_builtin_virtual_display(*launch_session, app_ctx->uuid, config::video);
          }
        } catch (...) {
        }
      }

      // Resolve display preparation after client and application fields.
      finalize_display_preparation(*launch_session, verified_client);

      launch_session->framegen_refresh_rate.reset();
      launch_session->framegen_refresh_millihz.reset();
      launch_session->framegen_refresh_multiplier = 1;
      launch_session->framegen_fixed_refresh = false;
      launch_session->enable_sops = util::from_view(get_arg(args, "sops", "0"));
      launch_session->surround_info = static_cast<int>(util::from_view(get_arg(args, "surroundAudioInfo", "196610")));
      launch_session->surround_params = (get_arg(args, "surroundParams", ""));
      launch_session->continuous_audio = util::from_view(get_arg(args, "continuousAudio", "0"));
      launch_session->gcmap = static_cast<int>(util::from_view(get_arg(args, "gcmap", "0")));
      launch_session->gcpersist = util::from_view(get_arg(args, "gcpersist", "0")) != 0;
      const auto playstation_gamepad_mask =
        (int) util::from_view(get_arg(args, "psmap", "0"));
      launch_session->playstation_gamepad_mask =
        playstation_gamepad_mask > 0 ?
          playstation_gamepad_mask & launch_session->gcmap & 0xFFFF :
          0;
      launch_session->enable_hdr = util::from_view(get_arg(args, "hdrMode", "0"));
      launch_session->client_vrr_requested = util::from_view(get_arg(args, "clientVrrRequested", "0"));
      auto color_app_ctx = launch_app_ctx;
      const auto current_color_app_id = proc::proc.current_app_id();
      const auto color_control = launch_identity_control;
      if (!color_app_ctx && ((launch_session->appid <= 0 && launch_appuuid_arg.empty()) ||
                             color_control == remote_session::control_e::resume ||
                             color_control == remote_session::control_e::running_game)) {
        color_app_ctx = proc::proc.resolve_app(current_color_app_id);
      }
      // This transport owns its input settings even when another client owns
      // the shared capture/runtime config. Resume requests inherit the running app.
      launch_session->guide_button = config::guide_button_config_for_session(
        color_app_ctx ? color_app_ctx->config_overrides : std::unordered_map<std::string, std::string> {},
        verified_client->config_overrides
      );
      launch_session->prefer_sdr_10bit = rtsp_stream::hdr_request_policy::resolve_prefer_10bit_sdr(
        verified_client->prefer_10bit_sdr,
        use_app_color_preference && color_app_ctx ? color_app_ctx->prefer_10bit_sdr : std::nullopt
      );

      const auto client_scale_factor = util::from_view(get_arg(args, "scaleFactor", "100"));
      launch_session->scale_factor = client_scale_factor > 0 &&
                                             client_scale_factor <= std::numeric_limits<std::uint32_t>::max() ?
                                       static_cast<std::uint32_t>(client_scale_factor) :
                                       100u;
      const auto effective_scale_factor = app_scale_factor != 100 ?
                                            static_cast<std::int64_t>(app_scale_factor) :
                                            client_scale_factor;
      if (effective_scale_factor > 0 && effective_scale_factor != 100 && launch_session->width > 0 && launch_session->height > 0) {
        const auto scale_dimension = [effective_scale_factor](const int dimension) -> std::optional<int> {
          const auto unsigned_dimension = static_cast<std::uint64_t>(dimension);
          const auto unsigned_scale_factor = static_cast<std::uint64_t>(effective_scale_factor);
          if (unsigned_dimension > std::numeric_limits<std::uint64_t>::max() / unsigned_scale_factor) {
            return std::nullopt;
          }

          const auto scaled_dimension = (unsigned_dimension * unsigned_scale_factor) / 100u;
          const auto even_dimension = scaled_dimension & ~1ull;
          if (even_dimension == 0 || even_dimension > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            return std::nullopt;
          }
          return static_cast<int>(even_dimension);
        };

        if (const auto width = scale_dimension(launch_session->width), height = scale_dimension(launch_session->height); width && height) {
          launch_session->resolution_override = rtsp_stream::launch_session_t::resolution_override_t {
            .width = *width,
            .height = *height,
          };
          if (include_identity_log_fields) {
            BOOST_LOG(info) << "Using launch resolution override " << *width << "x" << *height
                            << " for effective scale factor=" << effective_scale_factor << ".";
          } else {
            BOOST_LOG(info) << "Applied launch resolution override.";
          }
        } else {
          if (include_identity_log_fields) {
            BOOST_LOG(warning) << "Ignoring invalid effective scale factor=" << effective_scale_factor
                               << " for requested mode " << launch_session->width << "x" << launch_session->height << ".";
          } else {
            BOOST_LOG(warning) << "Ignoring an invalid launch resolution override.";
          }
        }
      }

      // Encrypted RTSP is enabled with client reported corever >= 1.
      const auto corever = util::from_view(get_arg(args, "corever", "0"));
      if (corever >= 1) {
        launch_session->rtsp_cipher = crypto::cipher::gcm_t {
          launch_session->gcm_key,
          false
        };
        launch_session->rtsp_iv_counter = 0;
      }
      launch_session->rtsp_url_scheme = launch_session->rtsp_cipher ? "rtspenc://"s : "rtsp://"s;
      if (request) {
        launch_session->rtsp_source_address = request->remote_endpoint().address().to_string();
      }

      launch_session->client_do_cmds = verified_client->do_cmds;
      launch_session->client_undo_cmds = verified_client->undo_cmds;

      launch_session->input_only = input_only;

      launch_session->iv.resize(16);
      uint32_t prepend_iv = util::endian::big<uint32_t>(static_cast<uint32_t>(util::from_view(get_arg(args, "rikeyid"))));
      auto prepend_iv_p = (uint8_t *) &prepend_iv;
      std::copy(prepend_iv_p, prepend_iv_p + sizeof(prepend_iv), std::begin(launch_session->iv));


      return launch_session;
    }

    std::shared_ptr<rtsp_stream::launch_session_t> make_launch_session(
      bool host_audio,
      bool input_only,
      const args_t &args,
      const crypto::named_cert_t *named_cert_p,
      const resolved_client_identity_t *resolved_client_identity
    ) {
      verified_client_t verified_client;
      if (named_cert_p) {
        verified_client = *named_cert_p;
      }
      return make_launch_session_from_snapshot(host_audio, input_only, args, verified_client, resolved_client_identity, nullptr);
    }

    void remove_session(const pair_session_t &sess) {
      const std::string unique_id = sess.client.uniqueID;
      map_id_sess.erase(unique_id);
    }

    /**
     * @brief Answer the client still waiting on a pending pairing request and close that connection.
     * @param session The pending session whose getservercert response is still open.
     * @param status_code The HTTP-style status code to report.
     * @param status_message The status message to report.
     */
    void close_pending_pairing_response(pair_session_t &session, const int status_code, const std::string_view status_message) {
      pt::ptree tree;
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", status_code);
      tree.put("root.<xmlattr>.status_message", std::string(status_message));
      std::ostringstream data;
      pt::write_xml(data, tree);
      auto &response = session.async_insert_pin.response;
      try {
        if (response.has_left() && response.left()) {
          response.left()->close_connection_after_response = true;
          response.left()->write(data.str());
        } else if (response.has_right() && response.right()) {
          response.right()->close_connection_after_response = true;
          response.right()->write(data.str());
        }
      } catch (const std::exception &error) {
        BOOST_LOG(debug) << "Closing a pending pairing response failed: " << error.what();
      } catch (...) {
        BOOST_LOG(debug) << "Closing a pending pairing response failed";
      }
    }

    void expire_pairing_sessions_locked(const std::chrono::steady_clock::time_point now) {
      for (auto session = map_id_sess.begin(); session != map_id_sess.end();) {
        if (now - session->second.created_at <= pairing_session_expiry) {
          ++session;
          continue;
        }
        close_pending_pairing_response(session->second, 408, "Pairing request expired"sv);
        session = map_id_sess.erase(session);
      }
    }

    void fail_pair(pair_session_t &sess, pt::ptree &tree, const std::string status_msg) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", status_msg);
      remove_session(sess);  // Security measure, delete the session when something went wrong and force a re-pair
      BOOST_LOG(warning) << "Pair attempt failed due to " << status_msg;
    }

    void getservercert(pair_session_t &sess, pt::ptree &tree, const std::string &pin) {
      if (sess.last_phase != PAIR_PHASE::NONE) {
        fail_pair(sess, tree, "Out of order call to getservercert");
        return;
      }
      sess.last_phase = PAIR_PHASE::GETSERVERCERT;

      if (sess.async_insert_pin.salt.size() < 32) {
        fail_pair(sess, tree, "Salt too short");
        return;
      }

      std::string_view salt_view {sess.async_insert_pin.salt.data(), 32};

      auto salt = util::from_hex<std::array<uint8_t, 16>>(salt_view, true);

      auto key = crypto::gen_aes_key(salt, pin);
      sess.cipher_key = std::make_unique<crypto::aes_t>(key);

      tree.put("root.paired", 1);
      tree.put("root.plaincert", util::hex_vec(conf_intern.servercert, true));
      tree.put("root.<xmlattr>.status_code", 200);
    }

    void clientchallenge(pair_session_t &sess, pt::ptree &tree, const std::string &challenge) {
      if (sess.last_phase != PAIR_PHASE::GETSERVERCERT) {
        fail_pair(sess, tree, "Out of order call to clientchallenge");
        return;
      }
      sess.last_phase = PAIR_PHASE::CLIENTCHALLENGE;

      if (!sess.cipher_key) {
        fail_pair(sess, tree, "Cipher key not set");
        return;
      }
      crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

      std::vector<uint8_t> decrypted;
      cipher.decrypt(challenge, decrypted);

      auto x509 = crypto::x509(conf_intern.servercert);
      auto sign = crypto::signature(x509);
      auto serversecret = crypto::rand(16);

      decrypted.insert(std::end(decrypted), std::begin(sign), std::end(sign));
      decrypted.insert(std::end(decrypted), std::begin(serversecret), std::end(serversecret));

      auto hash = crypto::hash({(char *) decrypted.data(), decrypted.size()});
      auto serverchallenge = crypto::rand(16);

      std::string plaintext;
      plaintext.reserve(hash.size() + serverchallenge.size());

      plaintext.insert(std::end(plaintext), std::begin(hash), std::end(hash));
      plaintext.insert(std::end(plaintext), std::begin(serverchallenge), std::end(serverchallenge));

      std::vector<uint8_t> encrypted;
      cipher.encrypt(plaintext, encrypted);

      sess.serversecret = std::move(serversecret);
      sess.serverchallenge = std::move(serverchallenge);

      tree.put("root.paired", 1);
      tree.put("root.challengeresponse", util::hex_vec(encrypted, true));
      tree.put("root.<xmlattr>.status_code", 200);
    }

    void serverchallengeresp(pair_session_t &sess, pt::ptree &tree, const std::string &encrypted_response) {
      if (sess.last_phase != PAIR_PHASE::CLIENTCHALLENGE) {
        fail_pair(sess, tree, "Out of order call to serverchallengeresp");
        return;
      }
      sess.last_phase = PAIR_PHASE::SERVERCHALLENGERESP;

      if (!sess.cipher_key || sess.serversecret.empty()) {
        fail_pair(sess, tree, "Cipher key or serversecret not set");
        return;
      }

      std::vector<uint8_t> decrypted;
      crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

      cipher.decrypt(encrypted_response, decrypted);

      sess.clienthash = std::move(decrypted);

      auto serversecret = sess.serversecret;
      auto sign = crypto::sign256(crypto::pkey(conf_intern.pkey), serversecret);

      serversecret.insert(std::end(serversecret), std::begin(sign), std::end(sign));

      tree.put("root.pairingsecret", util::hex_vec(serversecret, true));
      tree.put("root.paired", 1);
      tree.put("root.<xmlattr>.status_code", 200);
    }

    void clientpairingsecret(
      pair_session_t &sess,
      const std::shared_ptr<safe::queue_t<crypto::x509_t>> &pending_certs,
      pt::ptree &tree,
      const std::string &client_pairing_secret
    ) {
      if (sess.last_phase != PAIR_PHASE::SERVERCHALLENGERESP) {
        fail_pair(sess, tree, "Out of order call to clientpairingsecret");
        return;
      }
      sess.last_phase = PAIR_PHASE::CLIENTPAIRINGSECRET;

      auto &client = sess.client;

      if (client_pairing_secret.size() <= 16) {
        fail_pair(sess, tree, "Client pairing secret too short");
        return;
      }

      std::string_view secret {client_pairing_secret.data(), 16};
      std::string_view sign {client_pairing_secret.data() + secret.size(), client_pairing_secret.size() - secret.size()};

      auto x509 = crypto::x509(client.cert);
      if (!x509) {
        fail_pair(sess, tree, "Invalid client certificate");
        return;
      }
      auto x509_sign = crypto::signature(x509);

      std::string data;
      data.reserve(sess.serverchallenge.size() + x509_sign.size() + secret.size());

      data.insert(std::end(data), std::begin(sess.serverchallenge), std::end(sess.serverchallenge));
      data.insert(std::end(data), std::begin(x509_sign), std::end(x509_sign));
      data.insert(std::end(data), std::begin(secret), std::end(secret));

      auto hash = crypto::hash(data);

      // if hash not correct, probably MITM
      bool same_hash = hash.size() == sess.clienthash.size() && std::equal(hash.begin(), hash.end(), sess.clienthash.begin());
      auto verify = crypto::verify256(crypto::x509(client.cert), secret, sign);
      if (same_hash && verify) {
        tree.put("root.paired", 1);

        if (is_placeholder_client_name(client.name)) {
          BOOST_LOG(warning) << "PIN submitted with reserved client name '" << client.name << "'; refusing to pair with placeholder identity.";
          remove_session(sess);
          return;
        }

        auto named_cert_p = std::make_shared<crypto::named_cert_t>();
        named_cert_p->name = display_client_name_for_session(client.name, std::string {}, "Moonlight Client"s);
        for (char &c : named_cert_p->name) {
          if (c == '(') {
            c = '[';
          } else if (c == ')') {
            c = ']';
          }
        }
        named_cert_p->cert = std::move(client.cert);
        named_cert_p->uuid = uuid_util::uuid_t::generate().string();
        // If the device is the first one paired with the server, assign full permission.
        bool first_client = false;
        {
          std::lock_guard<std::mutex> lock(client_mutex);
          first_client = client_root.named_devices.empty();
        }
        if (first_client) {
          named_cert_p->perm = PERM::_all;
        } else {
          named_cert_p->perm = PERM::_default;
        }

        named_cert_p->enable_legacy_ordering = true;
        named_cert_p->allow_client_commands = true;
        named_cert_p->always_use_virtual_display = false;
        named_cert_p->output_name_override.clear();
        named_cert_p->paired_at = now_seconds();

        if (!add_authorized_client(named_cert_p)) {
          tree.put("root.paired", 0);
          tree.put("root.<xmlattr>.status_code", 503);
          remove_session(sess);
          return;
        }

        if (pending_certs) {
          pending_certs->raise(crypto::x509(named_cert_p->cert));
        }
      } else {
        tree.put("root.paired", 0);
        BOOST_LOG(warning) << "Pair attempt failed due to same_hash: " << same_hash << ", verify: " << verify;
      }

      remove_session(sess);
      tree.put("root.<xmlattr>.status_code", 200);
    }

    void clientpairingsecret(pair_session_t &sess, pt::ptree &tree, const std::string &client_pairing_secret) {
      clientpairingsecret(sess, pending_cert_queue, tree, client_pairing_secret);
    }

    template<class T>
    struct tunnel;

    template<>
    struct tunnel<SunshineHTTPS> {
      static auto constexpr to_string = "HTTPS"sv;
    };

    template<>
    struct tunnel<SimpleWeb::HTTP> {
      static auto constexpr to_string = "NONE"sv;
    };

    inline verified_client_t get_verified_cert(req_https_t request) {
      std::lock_guard<std::mutex> client_lock(client_mutex);
      return tls_client_identities.resolve_snapshot(request, client_root.named_devices);
    }

    inline PERM client_perm(const verified_client_t &verified_client) {
      return verified_client ? verified_client->perm : PERM::_no;
    }

    inline bool has_client_perm(const verified_client_t &verified_client, PERM perm) {
      return !!(client_perm(verified_client) & perm);
    }

    // Require current certificate-bound authority with View or Launch permission.
    hardware_metrics::access_t hardware_metrics_access(req_https_t request) {
      const auto settings = config::get_hardware_metrics_settings();
      const auto verified_client = get_verified_cert(request);
      return {settings.enabled, verified_client && !verified_client->uuid.empty() && has_client_perm(verified_client, PERM::_allow_view), settings.interval_ms};
    }

    bool hardware_metrics_has_running_video(req_https_t request) {
      const auto verified_client = get_verified_cert(request);
      return has_client_perm(verified_client, PERM::_allow_view) &&
             rtsp_stream::has_running_video_for_client(verified_client->uuid);
    }

    void write_hardware_metrics(resp_https_t response, const hardware_metrics::response_t &result) {
      SimpleWeb::CaseInsensitiveMultimap headers;
      headers.emplace("Content-Type", "application/json");
      headers.emplace("Cache-Control", "no-store");
      response->write(static_cast<SimpleWeb::StatusCode>(result.status), result.body.dump(), headers);
    }

    void hardware_metrics_query(hardware_metrics::service_t &service, resp_https_t response, req_https_t request) {
      auto result = hardware_metrics::query(service, [&] {
        return hardware_metrics_access(request);
      },
                                            [&] {
                                              return hardware_metrics_has_running_video(request);
                                            });
      write_hardware_metrics(std::move(response), result);
    }

  power_action::service_t paired_power_actions {stream_lifecycle_gate};

  power_action::hooks_t power_action_hooks(resp_https_t response, req_https_t request) {
    return {
      .authority = [request] {
        const auto identity = get_verified_cert(request);
        return identity ? power_action::authority_t {identity->uuid, identity->allow_sleep} : power_action::authority_t {};
      },
      .supported = power_action::native_sleep_supported,
      .activity = [] {
        return power_action::activity_t {
          // This hook already holds the lifecycle gate. Logical ownership
          // is sufficient for sleep admission; do not recursively poll it.
          .app = proc::proc.current_app_id() > 0,
          .pending = rtsp_stream::has_pending_launch_or_startup(),
          .rtsp = rtsp_stream::session_count_no_cleanup() > 0,
          .running = stream::session::running_sessions.load(std::memory_order_acquire) != 0,
          .teardown = stream::session::teardown_sessions.load(std::memory_order_acquire) != 0 || webrtc_stream::has_teardown_in_progress(),
          .webrtc = webrtc_stream::has_active_or_pending_sessions(),
          .capture = webrtc_stream::has_capture_active(),
          .remote_owner = has_remote_role_owner(),
        };
      },
      .suspend_if_authorized = [request] {
        std::lock_guard lock(client_mutex);
        const auto identity = tls_client_identities.resolve_snapshot(request, client_root.named_devices);
        if (!identity || !identity->allow_sleep) return false;
        return power_action::native_sleep();
      },
      .respond = [response](const auto &value) { return power_action::write_response(response, value); },
    };
  }

  void get_power_action_capabilities(resp_https_t response, req_https_t request) {
    const auto hooks = power_action_hooks(response, request);
    hooks.respond(paired_power_actions.capabilities(hooks));
  }

  void post_sleep(resp_https_t response, req_https_t request) {
    const auto result = paired_power_actions.sleep(power_action::parse_request(*request), power_action_hooks(response, request));
    if (result == power_action::result_e::response_failed) {
      BOOST_LOG(warning) << "Sleep request was not executed because its acceptance response could not be flushed.";
    } else if (result == power_action::result_e::native_failed) {
      BOOST_LOG(warning) << "Sleep request was accepted but native sleep failed or client authorization was revoked before invocation.";
    }
  }

    // `quiet` keeps high-frequency background polls (e.g. ServerCommand) at debug level
    // so a client that legitimately lacks the permission doesn't flood the log.
    inline void log_permission_denied(
      std::string_view action,
      std::string_view perm_label,
      const verified_client_t &verified_client,
      bool quiet = false,
      bool include_client_name = true
    ) {
      const auto perm = client_perm(verified_client);
      auto &log_target = quiet ? debug : warning;
      if (verified_client) {
        if (include_client_name) {
          BOOST_LOG(log_target) << "Permission " << action << " denied for client [" << verified_client->name << "]: it lacks the \"" << perm_label
                                << "\" permission (current permission mask 0x" << std::hex << (uint32_t) perm << std::dec
                                << "). Grant it in the Web UI under Client Management.";
        } else {
          BOOST_LOG(log_target) << "Permission " << action << " denied: paired client lacks the \"" << perm_label
                                << "\" permission (current permission mask 0x" << std::hex << (uint32_t) perm << std::dec
                                << "). Grant it in the Web UI under Client Management.";
        }
      } else {
        BOOST_LOG(log_target) << "Permission " << action << " denied: HTTPS client certificate not recognized. The device may need to be re-paired.";
      }
    }

    // Sent to Moonlight as the launch/resume/cancel status_message, which most clients
    // show verbatim in their error dialog, so it has to explain the fix rather than just fail.
    inline std::string permission_denied_status_message(const verified_client_t &verified_client, std::string_view perm_label) {
      if (!verified_client) {
        return "Permission denied: this device's certificate is not recognized by the host. Unpair and pair this device again.";
      }
      std::string msg;
      msg.reserve(160);
      msg += "Permission denied: this device lacks the \"";
      msg += perm_label;
      msg += "\" permission. Enable it on the host in the Sunshine Enhanced Web UI under Client Management.";
      return msg;
    }

    template<class T>
    void print_req(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
      BOOST_LOG(verbose) << "HTTP "sv << request->method << ' ' << request->path << " tunnel="sv << tunnel<T>::to_string;

      if (!request->header.empty()) {
        BOOST_LOG(verbose) << "Headers:"sv;
        for (auto &[name, val] : request->header) {
          BOOST_LOG(verbose) << name << " -- " << val;
        }
      }

      auto query = request->parse_query_string();
      if (!query.empty()) {
        BOOST_LOG(verbose) << "Query Params:"sv;
        for (auto &[name, val] : query) {
          BOOST_LOG(verbose) << name << " -- " << val;
        }
      }
    }


    template<class T>
    void not_found(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
      print_req<T>(request);

      pt::ptree tree;
      tree.put("root.<xmlattr>.status_code", 404);

      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(SimpleWeb::StatusCode::client_error_not_found, data.str());
      response->close_connection_after_response = true;

    }

    template<class T>
    void unpair(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
      print_req<T>(request);
      std::lock_guard pairing_lock {pairing_sessions_mutex};

      pt::ptree tree;

      auto fg = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        response->write(data.str());
        response->close_connection_after_response = true;
      });

      auto args = request->parse_query_string();
      auto unique_id = get_arg(args, "uniqueid", "");

      // An unauthenticated unpair request cannot replace the PIN approval target.
      const bool cleaned_pending_pair = false;
      bool removed = false;

      if constexpr (std::is_same_v<T, SunshineHTTPS>) {
        if (auto verified_client = get_verified_cert(request)) {
          removed = unpair_client(verified_client->uuid);
        }
      }

      tree.put("root.unpaired", removed ? 1 : 0);
      tree.put("root.<xmlattr>.status_code", 200);

      if (cleaned_pending_pair) {
        BOOST_LOG(info) << "Cleaned pending pairing session during unpair request";
      }
    }

    template<class T>
    void pair(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
      print_req<T>(request);
      std::lock_guard pairing_lock {pairing_sessions_mutex};

      pt::ptree tree;

      auto fg = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        response->write(data.str());
        response->close_connection_after_response = true;
      });

      if (!config::sunshine.enable_pairing) {
        tree.put("root.<xmlattr>.status_code", 403);
        tree.put("root.<xmlattr>.status_message", "Pairing is disabled for this instance");

        return;
      }

      auto args = request->parse_query_string();
      if (args.find("uniqueid"s) == std::end(args)) {
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Missing uniqueid parameter");

        return;
      }

      auto uniqID {get_arg(args, "uniqueid")};
      if (!pairing_policy::valid_unique_id(uniqID)) {
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Invalid uniqueid");
        return;
      }
      expire_pairing_sessions_locked(std::chrono::steady_clock::now());

      args_t::const_iterator it;
      if (it = args.find("phrase"); it != std::end(args)) {
        if (it->second == "getservercert"sv) {
          const auto client_certificate = get_arg(args, "clientcert", "");
          const auto salt = get_arg(args, "salt", "");
          const auto existing = map_id_sess.find(uniqID);
          const bool replacing = existing != map_id_sess.end();
          const bool same_identity = replacing && pairing_policy::valid_hex_field(client_certificate, 2) &&
                                     existing->second.client.cert == util::from_hex_vec(client_certificate, true);
          const auto admission = pairing_policy::admit_pending_session(uniqID, client_certificate, salt, map_id_sess.size(), replacing, same_identity);
          if (!admission.accepted) {
            tree.put("root.<xmlattr>.status_code", admission.failure_message == "Too many pending pairing sessions"sv ? 429 : 400);
            tree.put("root.<xmlattr>.status_message", admission.failure_message);
            return;
          }
          if (replacing) {
            close_pending_pairing_response(existing->second, 409, "Pairing request replaced by a newer request from the same client"sv);
            map_id_sess.erase(existing);
          }
          pair_session_t sess;

          auto deviceName {get_arg(args, "devicename")};

          if (deviceName == "roth"sv) {
            deviceName = "Legacy Moonlight Client";
          }

          sess.client.uniqueID = std::move(uniqID);
          sess.client.name = std::move(deviceName);
          sess.client.cert = util::from_hex_vec(client_certificate, true);

          BOOST_LOG(verbose) << sess.client.cert;
          auto session_id = sess.client.uniqueID;
          auto [ptr, inserted] = map_id_sess.emplace(std::move(session_id), std::move(sess));
          if (!inserted) {
            tree.put("root.<xmlattr>.status_code", 429);
            tree.put("root.<xmlattr>.status_message", "Too many pending pairing sessions");
            return;
          }

          ptr->second.async_insert_pin.salt = salt;

          auto it = args.find("otpauth");
          if (it != std::end(args)) {
            if (one_time_pin.empty() || (std::chrono::steady_clock::now() - otp_creation_time > OTP_EXPIRE_DURATION)) {
              one_time_pin.clear();
              otp_passphrase.clear();
              otp_device_name.clear();
              tree.put("root.<xmlattr>.status_code", 503);
              tree.put("root.<xmlattr>.status_message", "OTP auth not available.");
            } else {
              auto hash = util::hex(crypto::hash(one_time_pin + ptr->second.async_insert_pin.salt + otp_passphrase), true);

              if (hash.to_string_view() == it->second) {
                if (!otp_device_name.empty()) {
                  ptr->second.client.name = std::move(otp_device_name);
                }

                getservercert(ptr->second, tree, one_time_pin);

                one_time_pin.clear();
                otp_passphrase.clear();
                otp_device_name.clear();
                return;
              }
            }

            // Always return positive, attackers will fail in the next steps.
            getservercert(ptr->second, tree, crypto::rand(16));
            return;
          }

          if (config::sunshine.flags[config::flag::PIN_STDIN]) {
            std::string pin;

            std::cout << "Please insert pin: "sv;
            std::getline(std::cin, pin);

            getservercert(ptr->second, tree, pin);
          } else {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
            system_tray::update_tray_require_pin();
#endif
            ptr->second.async_insert_pin.response = std::move(response);

            fg.disable();
            return;
          }
        } else if (it->second == "pairchallenge"sv) {
          tree.put("root.paired", 1);
          tree.put("root.<xmlattr>.status_code", 200);
          return;
        }
      }

      auto sess_it = map_id_sess.find(uniqID);
      if (sess_it == std::end(map_id_sess)) {
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Invalid uniqueid");
        return;
      }


      if (it = args.find("clientchallenge"); it != std::end(args)) {
        if (!pairing_policy::valid_hex_field(it->second, 2)) {
          tree.put("root.<xmlattr>.status_code", 400);
          tree.put("root.<xmlattr>.status_message", "Invalid clientchallenge");
          return;
        }
        auto challenge = util::from_hex_vec(it->second, true);
        clientchallenge(sess_it->second, tree, challenge);
      } else if (it = args.find("serverchallengeresp"); it != std::end(args)) {
        if (!pairing_policy::valid_hex_field(it->second, 2)) {
          tree.put("root.<xmlattr>.status_code", 400);
          tree.put("root.<xmlattr>.status_message", "Invalid serverchallengeresp");
          return;
        }
        auto encrypted_response = util::from_hex_vec(it->second, true);
        serverchallengeresp(sess_it->second, tree, encrypted_response);
      } else if (it = args.find("clientpairingsecret"); it != std::end(args)) {
        if (!pairing_policy::valid_hex_field(it->second, 34)) {
          tree.put("root.<xmlattr>.status_code", 400);
          tree.put("root.<xmlattr>.status_message", "Invalid clientpairingsecret");
          return;
        }
        auto pairingsecret = util::from_hex_vec(it->second, true);
        clientpairingsecret(sess_it->second, tree, pairingsecret);
      } else {
        tree.put("root.<xmlattr>.status_code", 404);
        tree.put("root.<xmlattr>.status_message", "Invalid pairing request");
      }
    }

    bool pin(std::string pin, std::string name) {
      std::lock_guard pairing_lock {pairing_sessions_mutex};
      expire_pairing_sessions_locked(std::chrono::steady_clock::now());
      pt::ptree tree;
      if (map_id_sess.empty()) {
        BOOST_LOG(warning) << "PIN submitted but no pending pairing session exists";
        return false;
      }

      // ensure pin is 4 digits
      if (pin.size() != 4) {
        tree.put("root.paired", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put(
          "root.<xmlattr>.status_message",
          std::format("Pin must be 4 digits, {} provided", pin.size())
        );
        return false;
      }

      // ensure all pin characters are numeric
      if (!std::all_of(pin.begin(), pin.end(), ::isdigit)) {
        tree.put("root.paired", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Pin must be numeric");
        return false;
      }

      if (map_id_sess.size() != 1 || map_id_sess.begin()->second.last_phase != PAIR_PHASE::NONE) {
        BOOST_LOG(warning) << "PIN submitted but no active pending pairing session is ready";
        return false;
      }
      auto sess_it = map_id_sess.begin();

      auto &sess = sess_it->second;
      if (sess.async_insert_pin.salt.size() < 32) {
        BOOST_LOG(warning) << "PIN submitted but pending pairing session has an invalid salt";
        remove_session(sess);
        return false;
      }

      getservercert(sess, tree, pin);

      if (!name.empty()) {
        sess.client.name = name;
      }

      // response to the request for pin
      std::ostringstream data;
      pt::write_xml(data, tree);

      auto &async_response = sess.async_insert_pin.response;
      // Keep Content-Length on this delayed response; Moonlight waits for a complete body.
      if (async_response.has_left() && async_response.left()) {
        async_response.left()->write(data.str());
      } else if (async_response.has_right() && async_response.right()) {
        async_response.right()->write(data.str());
      } else {
        BOOST_LOG(warning) << "PIN submitted but pending pairing session has no response channel";
        remove_session(sess);
        return false;
      }

      // reset async_response
      async_response = std::decay_t<decltype(async_response.left())>();
      // response to the current request
      return true;
    }

    template<class T>
    void serverinfo(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
      print_req<T>(request);

      int pair_status = 0;
      bool metrics_supported = false;
      bool sleep_allowed = false;
      if constexpr (std::is_same_v<SunshineHTTPS, T>) {
        const auto verified_client = get_verified_cert(request);
        pair_status = !resolve_client_identity(request, verified_client).uuid.empty();
        metrics_supported = hardware_metrics::advertised(hardware_metrics_access(request));
        sleep_allowed = verified_client && verified_client->allow_sleep;
      }

      auto local_endpoint = request->local_endpoint();

      pt::ptree tree;

      tree.put("root.<xmlattr>.status_code", 200);
      tree.put("root.hostname", config::nvhttp.sunshine_name);
      // Lets a client offer controls that fit the host, such as its system shortcuts.
      tree.put("root.HostPlatform", SUNSHINE_PLATFORM);

      tree.put("root.appversion", VERSION);
      tree.put("root.GfeVersion", GFE_VERSION);
      tree.put("root.uniqueid", http::unique_id);
      tree.put("root.HttpsPort", net::map_port(PORT_HTTPS));
      tree.put("root.HardwareMetricsVersion", metrics_supported ? 1 : 0);
      if constexpr (std::is_same_v<SunshineHTTPS, T>) {
        if (pair_status) {
          tree.put("root.PowerActionVersion", 1);
          tree.put("root.SleepSupported", power_action::native_sleep_supported() ? 1 : 0);
          tree.put("root.SleepAllowed", sleep_allowed ? 1 : 0);
        }
      }
      tree.put("root.ExternalPort", net::map_port(PORT_HTTP));

      // Optional Moonlight extension. These describe integration/configuration,
      // not proof that a particular game's limiter was successfully applied.
      // Virtual-display limiting is independent of the manual limiter switch.
      // Report the configured default display path; app/client overrides and
      // per-game provider success are resolved later at launch.
      [[maybe_unused]] const bool automatic_virtual_limiter =
        config::video.virtual_display_mode != config::video_t::virtual_display_mode_e::disabled &&
        config::frame_limiter.virtual_display_limiter_enabled();
      tree.put("root.FrameLimiterSupported", 0);
      tree.put("root.FrameLimiterEnabled", 0);
      tree.put("root.VirtualDisplayFrameLimiterEnabled", 0);
      tree.put("root.FrameLimiterFpsLimitMilliHz", 0);
      tree.put("root.VirtualDisplayCapable", false);
      tree.put("root.VirtualDisplayDriverReady", false);
      tree.put("root.VirtualDisplayHDRCapable", false);

      // Only include the MAC address for requests sent from paired clients over HTTPS.
      // For HTTP requests, use a placeholder MAC address that Moonlight knows to ignore.
      if constexpr (std::is_same_v<SunshineHTTPS, T>) {
        tree.put("root.mac", platf::get_mac_address(net::addr_to_normalized_string(local_endpoint.address())));

        auto verified_client = get_verified_cert(request);
        const auto perm = client_perm(verified_client);

        if (!!(perm & PERM::server_cmd)) {
          pt::ptree &root_node = tree.get_child("root");

          if (config::sunshine.server_cmds.size() > 0) {
            // Broadcast server_cmds
            for (const auto &cmd : config::sunshine.server_cmds) {
              pt::ptree cmd_node;
              cmd_node.put_value(cmd.cmd_name);
              root_node.push_back(std::make_pair("ServerCommand", cmd_node));
            }
          }
        } else {
          log_permission_denied("Get ServerCommand"sv, "Run server commands"sv, verified_client, true);
        }

        tree.put("root.Permission", std::to_string((uint32_t) perm));
      } else {
        tree.put("root.mac", "00:00:00:00:00:00");
        tree.put("root.Permission", "0");
      }

      // Moonlight clients track LAN IPv6 addresses separately from LocalIP which is expected to
      // always be an IPv4 address. If we return that same IPv6 address here, it will clobber the
      // stored LAN IPv4 address. To avoid this, we need to return an IPv4 address in this field
      // when we get a request over IPv6.
      //
      // HACK: We should return the IPv4 address of local interface here, but we don't currently
      // have that implemented. For now, we will emulate the behavior of GFE+GS-IPv6-Forwarder,
      // which returns 127.0.0.1 as LocalIP for IPv6 connections. Moonlight clients with IPv6
      // support know to ignore this bogus address.
      if (local_endpoint.address().is_v6() && !local_endpoint.address().to_v6().is_v4_mapped()) {
        tree.put("root.LocalIP", "127.0.0.1");
      } else {
        tree.put("root.LocalIP", net::addr_to_normalized_string(local_endpoint.address()));
      }

      const auto advertised_video = video::advertised_encoder_capabilities(true);

      tree.put("root.MaxLumaPixelsHEVC", advertised_video.hevc_mode > 1 ? "1869449984" : "0");

      uint32_t codec_mode_flags = SCM_H264;
      if (advertised_video.yuv444_for_codec[0]) {
        codec_mode_flags |= SCM_H264_HIGH8_444;
      }
      if (advertised_video.hevc_mode >= 2) {
        codec_mode_flags |= SCM_HEVC;
        if (advertised_video.yuv444_for_codec[1]) {
          codec_mode_flags |= SCM_HEVC_REXT8_444;
        }
      }
      if (advertised_video.hevc_mode >= 3) {
        codec_mode_flags |= SCM_HEVC_MAIN10;
        if (advertised_video.yuv444_for_codec[1]) {
          codec_mode_flags |= SCM_HEVC_REXT10_444;
        }
      }
      if (advertised_video.av1_mode >= 2) {
        codec_mode_flags |= SCM_AV1_MAIN8;
        if (advertised_video.yuv444_for_codec[2]) {
          codec_mode_flags |= SCM_AV1_HIGH8_444;
        }
      }
      if (advertised_video.av1_mode >= 3) {
        codec_mode_flags |= SCM_AV1_MAIN10;
        if (advertised_video.yuv444_for_codec[2]) {
          codec_mode_flags |= SCM_AV1_HIGH10_444;
        }
      }
      if (advertised_video.pyrowave_mode >= 2) {
        codec_mode_flags |= pyrowave::protocol::SCM_MASK_PYROWAVE;
      }
      tree.put("root.ServerCodecModeSupport", codec_mode_flags);

      tree.put("root.PairStatus", pair_status);
    // This is the host's outbound physical link, not measured end-to-end
    // throughput. Unknown, wireless, and virtual routes report zero.
    if (pair_status && advertised_video.pyrowave_mode >= 2) {
      std::uint64_t link_bps = 0;
      tree.put("root.PyroWaveHostLinkMbps", link_bps / 1'000'000);
      tree.put("root.PyroWaveBandwidthProbeBytes", 32U * 1024U * 1024U);
      tree.put("root.PyroWaveWireBudgetVersion", 1);
      tree.put("root.PyroWaveUdpProbeVersion", 1);
      tree.put("root.PyroWaveUdpHandshakeVersion", 1);
      // UDP probe accepts fps/pacekbps, and RTSP accepts a calibrated pyrowavePaceMbps.
      tree.put("root.PyroWaveUdpProbeBurstVersion", 1);
      tree.put("root.PyroWaveCriticalFecPercentage", config::stream.pyrowave_critical_fec_percentage);
      tree.put("root.PyroWaveMinParityShards", 2);
    }


      if constexpr (std::is_same_v<SunshineHTTPS, T>) {
        const int current_appid = proc::proc.running();
        const auto active_session = proc::proc.active_session_guard();
        const auto verified_client = get_verified_cert(request);
        const auto identity = resolve_client_identity(request, verified_client);
        const auto remote_gate = remote_role_gate_snapshot_for_client(identity.uuid);
        const auto current_app = proc::proc.resolve_app(current_appid);
        const remote_session::caller_t caller {.uuid = identity.uuid, .paired = !identity.uuid.empty()};
        const remote_session::game_t game {
          .running = current_appid > 0 && current_appid != proc::input_only_app_id,
          .owner_uuid = active_session.client_uuid,
          .generation = active_session_generation(active_session),
          .app = current_app ? remote_session::app_t {static_cast<std::int32_t>(util::from_view(current_app->id)), current_app->uuid, current_app->name, false} : remote_session::app_t {},
        };
        bool replacement_confirmation_active = false;
        if (caller.paired) {
          if (remote_gate.active) {
            remote_session::clear_app_replacement_confirmation(caller.uuid);
          } else if (config::video.remote_monitor_confirm_app_replacement) {
            replacement_confirmation_active = remote_session::app_replacement_confirmation_active(caller.uuid, game.generation);
          }
        }
        // Input-only sessions stay on their existing resume path. Other active
        // games are visible only to their owner so another paired caller gets
        // the remote-session controls instead of a globally busy host.
        const bool expose_active_game =
          remote_session::exposes_active_game(caller, game, remote_gate.owner, remote_gate.active, replacement_confirmation_active) &&
          !(config::input.enable_input_only_mode && current_appid != proc::input_only_app_id);
        tree.put("root.currentgame", expose_active_game ? current_appid : 0);
        tree.put("root.currentgameuuid", expose_active_game ? proc::proc.get_running_app_uuid() : "");
        tree.put("root.state", expose_active_game ? "SUNSHINE_SERVER_BUSY" : "SUNSHINE_SERVER_FREE");
      } else {
        tree.put("root.currentgame", 0);
        tree.put("root.currentgameuuid", "");
        tree.put("root.state", "SUNSHINE_SERVER_FREE");
      }

      std::ostringstream data;

      pt::write_xml(data, tree);
      SimpleWeb::CaseInsensitiveMultimap headers;
      headers.emplace("Cache-Control", "no-store, no-cache, must-revalidate");
      headers.emplace("Pragma", "no-cache");
      response->write(SimpleWeb::StatusCode::success_ok, data.str(), headers);
      response->close_connection_after_response = true;
    }

    bool get_client_prefer_10bit_sdr(const std::string &uuid) {
      std::lock_guard<std::mutex> lock(client_mutex);
      for (auto &named_cert : client_root.named_devices) {
        if (named_cert->uuid == uuid) {
          return named_cert->prefer_10bit_sdr;
        }
      }
      return false;
    }

    verified_client_t get_client_snapshot_by_uuid(const std::string &uuid) {
      if (uuid.empty()) {
        return std::nullopt;
      }

      std::lock_guard<std::mutex> lock(client_mutex);
      for (auto &named_cert : client_root.named_devices) {
        if (named_cert->uuid == uuid) {
          return *named_cert;
        }
      }
      return std::nullopt;
    }

    nlohmann::json get_all_clients() {
      nlohmann::json named_cert_nodes = nlohmann::json::array();
      const client_t client = client_root_snapshot();
      std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

      for (auto &named_cert : client.named_devices) {
        nlohmann::json named_cert_node;
        named_cert_node["name"] = named_cert->name;
        named_cert_node["uuid"] = named_cert->uuid;
        named_cert_node["display_mode"] = named_cert->display_mode;
        if (!named_cert->hdr_profile.empty()) {
          named_cert_node["hdr_profile"] = named_cert->hdr_profile;
        }
        named_cert_node["output_name_override"] = named_cert->output_name_override;
        named_cert_node["virtual_display_mode"] = named_cert->virtual_display_mode_override;
        named_cert_node["virtual_display_layout"] = named_cert->virtual_display_layout_override;
        named_cert_node["perm"] = static_cast<uint32_t>(named_cert->perm);
        named_cert_node["enabled"] = named_cert->enabled;
        named_cert_node["enable_legacy_ordering"] = named_cert->enable_legacy_ordering;
        named_cert_node["allow_client_commands"] = named_cert->allow_client_commands;
        named_cert_node["allow_sleep"] = named_cert->allow_sleep;
        named_cert_node["always_use_virtual_display"] = named_cert->always_use_virtual_display;
        named_cert_node["requested_resolution_only"] = named_cert->requested_resolution_only;
        named_cert_node["prefer_10bit_sdr"] = named_cert->prefer_10bit_sdr;
        if (named_cert->last_seen.has_value()) {
          named_cert_node["last_seen"] = *named_cert->last_seen;
        }
        if (named_cert->paired_at.has_value()) {
          named_cert_node["paired_at"] = *named_cert->paired_at;
        }
        if (!named_cert->config_overrides.empty()) {
          named_cert_node["config_overrides"] = named_cert->config_overrides;
        }

        // Add "do" commands if available
        if (!named_cert->do_cmds.empty()) {
          nlohmann::json do_cmds_node = nlohmann::json::array();
          for (const auto &cmd : named_cert->do_cmds) {
            do_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
          }
          named_cert_node["do"] = do_cmds_node;
        }

        // Add "undo" commands if available
        if (!named_cert->undo_cmds.empty()) {
          nlohmann::json undo_cmds_node = nlohmann::json::array();
          for (const auto &cmd : named_cert->undo_cmds) {
            undo_cmds_node.push_back(crypto::command_entry_t::serialize(cmd));
          }
          named_cert_node["undo"] = undo_cmds_node;
        }

        // Determine connection status
        bool connected = false;
        if (connected_uuids.empty()) {
          connected = false;
        } else {
          for (auto it = connected_uuids.begin(); it != connected_uuids.end(); ++it) {
            if (*it == named_cert->uuid) {
              connected = true;
              connected_uuids.erase(it);
              break;
            }
          }
        }
        named_cert_node["connected"] = connected;

        named_cert_nodes.push_back(named_cert_node);
      }

      return named_cert_nodes;
    }

    nlohmann::json get_remote_display_layout() {
      const auto client = client_root_snapshot();
      try {
        return remote_display_topology::normalize_layout(nlohmann::json::parse(client.remote_display_layout_json));
      } catch (...) {
        return {
          {"version", remote_display_topology::layout_version},
          {"placements", nlohmann::json::object()},
        };
      }
    }

    bool set_remote_display_layout(const nlohmann::json &layout, std::string &error) {
      std::lock_guard layout_lock(display_layout_mutex);
      const auto physical_ids = remote_display_topology::instance().physical_node_ids();
      std::vector<std::string> known_clients;
      {
        std::lock_guard<std::mutex> lock(client_mutex);
        for (const auto &client : client_root.named_devices) {
          if (client) {
            known_clients.push_back(client->uuid);
          }
        }
      }
      if (!remote_display_topology::validate_layout(
            layout,
            known_clients,
            physical_ids,
            error)) {
        return false;
      }
      const auto canonical_layout = remote_display_topology::normalize_layout(layout);
      {
        std::lock_guard<std::mutex> lock(client_mutex);
        client_root.remote_display_layout_json = canonical_layout.dump();
      }
      save_state();
      remote_display_topology::instance().set_layout(canonical_layout);
      return true;
    }

    void mark_client_last_seen(const std::string &uuid) {
      if (uuid.empty()) {
        return;
      }

      bool changed = false;
      {
        std::lock_guard<std::mutex> lock(client_mutex);
        for (auto &named_cert : client_root.named_devices) {
          if (named_cert->uuid != uuid) {
            continue;
          }

          const auto now = now_seconds();
          if (named_cert->last_seen.has_value() && *named_cert->last_seen == now) {
            return;
          }
          named_cert->last_seen = now;
          changed = true;
          break;
        }
      }
      if (changed && !config::sunshine.flags[config::flag::FRESH_STATE]) {
        save_state();
      }
    }

    void applist(resp_https_t response, req_https_t request) {
      print_req<SunshineHTTPS>(request);

      pt::ptree tree;

      auto g = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        SimpleWeb::CaseInsensitiveMultimap headers;
        headers.emplace("Cache-Control", "no-store, no-cache, must-revalidate");
        headers.emplace("Pragma", "no-cache");
        response->write(SimpleWeb::StatusCode::success_ok, data.str(), headers);
        response->close_connection_after_response = true;
      });

      auto &apps = tree.add_child("root", pt::ptree {});

      apps.put("<xmlattr>.status_code", 200);

      auto verified_client = get_verified_cert(request);
      if (has_client_perm(verified_client, PERM::_all_actions)) {
        auto current_appid = proc::proc.running();
        // Only expose the special "Terminate" entry (and the "busy minimal list" behavior)
        // when input-only mode is enabled. Otherwise, Moonlight handles terminate/resume UI
        // without needing a fake app entry in the list.
        const bool show_terminate_entry =
          config::input.enable_input_only_mode && current_appid > 0 && current_appid != proc::input_only_app_id;
        const bool should_hide_inactive_apps = show_terminate_entry;

        auto app_list = proc::proc.get_apps();

        std::vector<const proc::ctx_t *> visible_apps;
        visible_apps.reserve(app_list.size());

        for (const auto &app : app_list) {
          auto appid = util::from_view(app.id);
          bool include = true;
          if (should_hide_inactive_apps) {
            if (
              appid != current_appid && appid != proc::input_only_app_id && appid != proc::terminate_app_id
            ) {
              include = false;
            }
          } else if (appid == proc::terminate_app_id) {
            include = show_terminate_entry;
          }

          if (!include) {
            continue;
          }

          visible_apps.push_back(&app);
        }

        auto configured_apps = remote_configured_catalogue(app_list);
        for (std::size_t i = 0; i < configured_apps.size(); ++i) {
          const auto appid = configured_apps[i].id;
          // Preserve visibility policy while reserving hidden IDs and aliases.
          configured_apps[i].catalogue_visible =
            appid != proc::input_only_app_id && appid != proc::terminate_app_id &&
            std::find(visible_apps.begin(), visible_apps.end(), &app_list[i]) != visible_apps.end();
        }

        const auto current_app = proc::proc.resolve_app(current_appid);
        const auto active_session = proc::proc.active_session_guard();
        const auto identity = resolve_client_identity(request, verified_client);
        const remote_session::caller_t caller {
          .uuid = identity.uuid,
          .paired = !identity.uuid.empty(),
          .may_view = has_client_perm(verified_client, PERM::view),
          .may_launch = has_client_perm(verified_client, PERM::launch),
          // Sunshine Enhanced has no separate termination permission; normal app
          // termination is authorized by the launch permission too.
          .may_terminate = has_client_perm(verified_client, PERM::launch),
        };
        const remote_session::game_t game {
          .running = current_appid > 0 && current_appid != proc::input_only_app_id,
          .owner_uuid = active_session.client_uuid,
          .generation = active_session_generation(active_session),
          .app = current_app ? remote_session::app_t {static_cast<std::int32_t>(util::from_view(current_app->id)), current_app->uuid, current_app->name, false} : remote_session::app_t {},
        };
        const auto remote_gate = remote_role_gate_snapshot_for_client(identity.uuid);
        auto projection = remote_session::project(
          caller,
          game,
          remote_gate.owner,
          configured_apps,
          remote_gate.active
        );

        // An existing input owner retains its reconnect tile; disconnect and
        // resume controls remain independent of launch tile visibility.
        const bool input_removed = system_remote_app_removed(remote_session::control_e::input);
        const bool monitor_removed = system_remote_app_removed(remote_session::control_e::monitor);
        std::erase_if(projection.catalogue, [&](const auto &entry) {
          const auto control = remote_session::identify(entry.id, entry.uuid);
          if (control == remote_session::control_e::input) return input_removed && remote_gate.owner.role != remote_session::role_e::input;
          if (control == remote_session::control_e::monitor) return monitor_removed;
          return false;
        });

        const bool enable_legacy_ordering = config::sunshine.legacy_ordering && verified_client->enable_legacy_ordering;
        size_t bits = 0;
        if (enable_legacy_ordering && !projection.catalogue.empty()) {
          bits = zwpad::pad_width_for_count(projection.catalogue.size());
        }

        const auto advertised_video = video::advertised_encoder_capabilities(true);
        const bool is_hdr_supported = advertised_video.hevc_mode == 3 || advertised_video.av1_mode == 3;

        for (size_t i = 0; i < projection.catalogue.size(); ++i) {
          const auto &entry = projection.catalogue[i];
          const auto configured = std::find_if(visible_apps.begin(), visible_apps.end(), [&entry](const auto *candidate) {
            return candidate->uuid == entry.uuid;
          });

          std::string app_name = entry.title;
          if (enable_legacy_ordering && bits > 0) {
            app_name = zwpad::pad_for_ordering(app_name, bits, i);
          }

          pt::ptree app_node;

          app_node.put("IsHdrSupported"s, is_hdr_supported ? 1 : 0);
          app_node.put("AppTitle"s, app_name);
          app_node.put("UUID", entry.uuid);
          app_node.put("IDX", entry.synthetic ? std::to_string(entry.id) : (configured == visible_apps.end() ? "" : (*configured)->idx));
          app_node.put("ID", entry.id);
          if (entry.synthetic && remote_session::identify(entry.id, entry.uuid) == remote_session::control_e::running_game && current_app) {
            cached_running_game_tiles.remember(identity.uuid, entry.id, game.app);
          }
          app_node.put(
            "ArtVersion",
            remote_session::identify(entry.id, entry.uuid) == remote_session::control_e::running_game && current_app ? current_app->art_version :
            entry.synthetic ? (configured == visible_apps.end() ? "remote-session-v6" : (*configured)->art_version) :
                              (configured == visible_apps.end() ? "" : (*configured)->art_version)
          );

          apps.push_back(std::make_pair("App", std::move(app_node)));
        }
      } else {
        log_permission_denied("ListApp"sv, "List applications"sv, verified_client);

        pt::ptree app_node;

        app_node.put("IsHdrSupported"s, 0);
        app_node.put("AppTitle"s, "Permission denied - enable \"List applications\" for this device in the host's Web UI");
        app_node.put("UUID", "");
        app_node.put("IDX", "0");
        app_node.put("ID", "114514");

        apps.push_back(std::make_pair("App", std::move(app_node)));

        return;
      }
    }

    /**
     * @brief Gives a stream the direct USB video channel its launch or resume names, for VoidLink's wired streaming.
     * @param request The launch or resume request.
     * @param session The stream's launch session, whose direct_usb_video gets the channel; stays null when the request names none.
     * @param tree The response, which gets an error status when the named channel can't be used.
     * @return Whether the request can go on: false when it names a channel that isn't open.
     */
    bool bind_direct_usb_video(const req_https_t &request, rtsp_stream::launch_session_t &session, pt::ptree &tree) {
      if (!config::nvhttp.usb_wired_streaming_enabled) {
        return true;
      }
      const auto [first, last] = request->header.equal_range(std::string {usb_stream_tunnel::video_launch_header});
      if (first == last) {
        return true;
      }
      if (std::next(first) == last) {
        session.direct_usb_video = usb_stream_tunnel::claim_video(first->second);
      }
      if (!session.direct_usb_video) {
        BOOST_LOG(warning) << "Rejecting a stream start whose direct USB video token is invalid or expired"sv;
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Direct USB video token is invalid or expired");
        return false;
      }
      return true;
    }

    void resume(bool &host_audio, resp_https_t response, req_https_t request, int current_appid, bool normal_app_transition = true, bool launched_from_applist = false, std::uint64_t trace_id = 0);
    void cancel(resp_https_t response, req_https_t request);

    void launch(bool &host_audio, resp_https_t response, req_https_t request, int current_appid, std::uint64_t trace_id = 0) {
      // Trace-enabled launch/resume routes correlate with a private trace ID;
      // do not emit raw request headers or query values into verbose logs.
      if (dispatch::include_request_identity_log_fields(trace_id)) {
        print_req<SunshineHTTPS>(request);
      }

      bool request_input_only = true;
      audio::display_change_hold_t request_audio_hold {[&] { return audio::capture_before_display_change(request_input_only); }};
      pt::ptree tree;
      bool revert_display_configuration = false;
      auto g = util::fail_guard([&]() {
        std::ostringstream data;

        if (tree.empty()) {
          BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
        }

        pt::write_xml(data, tree);
        response->write(data.str());
        response->close_connection_after_response = true;

        if (revert_display_configuration) {
          display_helper_integration::revert();
        }
      });

      auto args = request->parse_query_string();

      if (
        args.find("rikey"s) == std::end(args) ||
        args.find("rikeyid"s) == std::end(args) ||
        args.find("localAudioPlayMode"s) == std::end(args) ||
        (args.find("appid"s) == std::end(args) && args.find("appuuid"s) == std::end(args))
      ) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Missing a required launch parameter");
        return;
      }

      const auto verified_client = get_verified_cert(request);
      const auto request_client_identity = resolve_client_identity(request, verified_client);
      if (!verified_client || request_client_identity.uuid.empty()) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 403);
        tree.put("root.<xmlattr>.status_message", "A paired TLS client identity is required");
        return;
      }

      auto appid_str = get_arg(args, "appid", "0");
      auto appuuid_str = get_arg(args, "appuuid", "");
      const auto configured_apps = remote_configured_catalogue(proc::proc.get_apps());
      const auto cached_game = cached_running_game_tiles.resolve(
        request_client_identity.uuid, util::from_view(appid_str), appuuid_str, configured_apps
      );
      if (cached_game.status == remote_session::cached_game_status_e::unavailable) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 404);
        tree.put("root.<xmlattr>.status_message", "The application for this cached tile is no longer available");
        return;
      }
      const bool cached_running_game = cached_game.app && current_appid > 0 && cached_game.app->id == current_appid;
      if (cached_game.app && !cached_running_game) {
        // The temporary row may outlive the stream it represented. Route the
        // request through normal app admission, including replacement checks and
        // the app's settings in make_launch_session().
        appid_str = std::to_string(cached_game.app->id);
        appuuid_str = cached_game.app->uuid;
        args.erase("appid");
        args.emplace("appid", appid_str);
        args.erase("appuuid");
        if (!appuuid_str.empty()) args.emplace("appuuid", appuuid_str);
      }
      // Synthetic controls are host actions, never configured applications.
      // Identify them before resolve_app() so they cannot collide with an
      // apps.json id and accidentally launch a real process.
      auto synthetic_control = remote_session::identify(util::from_view(appid_str), appuuid_str, current_appid, remote_configured_catalogue(proc::proc.get_apps()));
      // Configured profiles are host Monitor actions, never normal process
      // launches. Resolve only an explicit marker on the selected UUID/ID.
      const auto selected_app = synthetic_control == remote_session::control_e::none ?
        proc::proc.resolve_app(appid_str, appuuid_str) : std::nullopt;
      const bool selected_monitor_profile = selected_app && selected_app->remote_monitor_profile;
      if (selected_monitor_profile) synthetic_control = remote_session::control_e::monitor;
      if (cached_running_game) synthetic_control = remote_session::control_e::running_game;
      const bool removed_builtin = !selected_monitor_profile && system_remote_app_removed(synthetic_control);
      // A secondary client sees the active game in its projected catalogue
      // while serverinfo is deliberately presented as free. Selecting it is a
      // Resume request, not a second process launch.
      if (synthetic_control == remote_session::control_e::none && current_appid > 0) {
        if (const auto active_app = proc::proc.resolve_app(current_appid)) {
          const bool requests_active_app =
            !appuuid_str.empty() ? appuuid_str == active_app->uuid :
                                   util::from_view(appid_str) == util::from_view(active_app->id);
          if (requests_active_app) {
            remote_session::clear_app_replacement_confirmation(request_client_identity.uuid);
            g.disable();
            resume(host_audio, std::move(response), std::move(request), current_appid, true, true, trace_id);
            return;
          }
        }
      }
      if (synthetic_control != remote_session::control_e::none) {
        std::unique_lock remote_transition_lock {remote_http_control_transition_mutex};
        const auto active_session = proc::proc.active_session_guard();
        const auto active_app = proc::proc.resolve_app(current_appid);
        const remote_session::game_t game {
          .running = current_appid > 0,
          .owner_uuid = active_session.client_uuid,
          .generation = active_session_generation(active_session),
          .app = active_app ? remote_session::app_t {static_cast<std::int32_t>(util::from_view(active_app->id)), active_app->uuid, active_app->name, false} : remote_session::app_t {},
        };
        const remote_session::caller_t caller {
          .uuid = request_client_identity.uuid,
          .paired = true,
          .may_view = has_client_perm(verified_client, PERM::view),
          .may_launch = has_client_perm(verified_client, PERM::launch),
          .may_terminate = has_client_perm(verified_client, PERM::launch),
        };
        const auto owner = remote_role_gate_snapshot_for_client(request_client_identity.uuid).owner;
        if (removed_builtin && !((synthetic_control == remote_session::control_e::input && owner.role == remote_session::role_e::input) ||
                                 (synthetic_control == remote_session::control_e::monitor && owner.role == remote_session::role_e::monitor))) {
          tree.put("root.resume", 0);
          tree.put("root.gamesession", 0);
          tree.put("root.<xmlattr>.status_code", 404);
          tree.put("root.<xmlattr>.status_message", "This system application has been removed");
          return;
        }
        const auto decision = remote_session::dispatch(caller, game, owner, synthetic_control);
        if (!decision.allowed) {
          tree.put("root.resume", 0);
          // Authentication and paired-client capabilities were already checked
          // above. A denial here is a state/role conflict, not an authorization
          // failure, so do not show Moonlight a false permission error.
          tree.put("root.<xmlattr>.status_code", 409);
          tree.put("root.<xmlattr>.status_message", "Remote session action conflicts with this client's current session state");
          return;
        }
        remote_session::clear_app_replacement_confirmation(request_client_identity.uuid);
        if (decision.resume && decision.resume_role == remote_session::role_e::game && current_appid > 0) {
          g.disable();
          resume(host_audio, std::move(response), std::move(request), current_appid, true, true, trace_id);
          return;
        }
        if (decision.terminate) {
          const bool caller_owns_active_game = !game.owner_uuid.empty() && request_client_identity.uuid == game.owner_uuid;
          if (remote_session::requires_termination_confirmation(
                config::video.remote_monitor_terminate_on_first_request,
                caller_owns_active_game
              )) {
            const auto confirmation = remote_session::arm_or_confirm_termination(request_client_identity.uuid, game.generation, game.app.id);
            if (confirmation == remote_session::terminate_confirmation_e::prompt) {
              if (dispatch::include_request_identity_log_fields(trace_id)) {
                BOOST_LOG(info) << "Terminate confirmation armed for client " << request_client_identity.uuid
                                << " (app=" << game.app.id << ", generation=" << game.generation << ").";
              } else {
                BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " termination confirmation armed.";
              }
              tree.put("root.resume", 0);
              tree.put("root.gamesession", 0);
              tree.put("root.<xmlattr>.status_code", 410);
              tree.put("root.<xmlattr>.status_message", std::string {remote_session::termination_confirmation_message()});
              return;
            }
            if (dispatch::include_request_identity_log_fields(trace_id)) {
              BOOST_LOG(info) << "Terminate confirmation accepted for client " << request_client_identity.uuid
                              << " (app=" << game.app.id << ", generation=" << game.generation << ").";
            } else {
              BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " termination confirmation accepted.";
            }
          } else {
            // Do not let a previous guarded request survive a configuration
            // change or an owner request and confirm a later extra-client launch.
            remote_session::clear_termination_confirmation(request_client_identity.uuid);
            if (dispatch::include_request_identity_log_fields(trace_id)) {
              BOOST_LOG(info) << "Terminate accepted on the first request for client " << request_client_identity.uuid
                              << (caller_owns_active_game ? " (active-game owner)." : " (configured first-request mode).");
            } else {
              BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " first-request termination accepted.";
            }
          }
          const bool disconnected = rtsp_stream::disconnect_game_sessions(false);
          stream::session::release_terminated_game_displays();
          proc::proc.terminate(false, true);
          tree.put("root.resume", 0);
          tree.put("root.gamesession", 0);
          if (!disconnected) {
            BOOST_LOG(info) << "Terminate found no active game transport; closed the paused configured application lifecycle.";
          }
          const auto completion = *remote_session::successful_control_completion(synthetic_control);
          tree.put("root.<xmlattr>.status_code", completion.status_code);
          tree.put("root.<xmlattr>.status_message", std::string {completion.status_message});
          return;
        }

        if (synthetic_control == remote_session::control_e::disconnect_input ||
            synthetic_control == remote_session::control_e::disconnect_monitor) {
          if (decision.already_complete) {
            const auto completion = *remote_session::successful_control_completion(synthetic_control);
            tree.put("root.resume", 0);
            tree.put("root.gamesession", 0);
            tree.put("root.<xmlattr>.status_code", completion.status_code);
            tree.put("root.<xmlattr>.status_message", std::string {completion.status_message});
            return;
          }
          const auto role = synthetic_control == remote_session::control_e::disconnect_input ? remote_session::role_e::input : remote_session::role_e::monitor;
          if (role == remote_session::role_e::monitor) {
            const auto monitors = remote_monitor_owners(request_client_identity.uuid);
            // The teardown route enters without the lifecycle gate. RTSP
            // owns the gate for removal and drops it before joining capture.
            for (const auto &monitor : monitors) {
              (void) rtsp_stream::disconnect_remote_role_session(request_client_identity.uuid, role, monitor.generation, false);
            }
            std::unique_lock lifecycle_lock {stream_lifecycle_mutex()};
            bool released = true;
            for (const auto &monitor : monitors) {
              released = request_remote_monitor_release(request_client_identity.uuid, monitor.generation, "Disconnect Monitor") && released;
            }
            if (!released) {
              tree.put("root.resume", 0);
              tree.put("root.gamesession", 0);
              tree.put("root.<xmlattr>.status_code", 503);
              tree.put("root.<xmlattr>.status_message", "Remote Monitor display release is retained for retry");
              return;
            }
          } else {
            const auto generation = remote_owner_generation(request_client_identity.uuid, role);
            if (!generation) {
              tree.put("root.resume", 0);
              tree.put("root.<xmlattr>.status_code", 409);
              tree.put("root.<xmlattr>.status_message", "Remote session generation is no longer owned by this caller");
              return;
            }
            (void) rtsp_stream::disconnect_remote_role_session(request_client_identity.uuid, role, *generation, false);
            forget_remote_owner(request_client_identity.uuid, role, *generation);
          }
          const auto completion = *remote_session::successful_control_completion(synthetic_control);
          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", completion.status_code);
          tree.put("root.<xmlattr>.status_message", std::string {completion.status_message});
          tree.put("root.gamesession", 0);
          return;
        }
        if (synthetic_control == remote_session::control_e::resume ||
            synthetic_control == remote_session::control_e::running_game) {
          if (decision.resume_role == remote_session::role_e::game && current_appid > 0) {
            g.disable();
            resume(host_audio, std::move(response), std::move(request), current_appid, true, true, trace_id);
            return;
          }
          if (decision.resume_role != remote_session::role_e::monitor) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 404);
            tree.put("root.<xmlattr>.status_message", "No running game or retained Remote Monitor belongs to this caller");
            return;
          }
        }

        if (synthetic_control != remote_session::control_e::input &&
            synthetic_control != remote_session::control_e::monitor &&
            synthetic_control != remote_session::control_e::resume &&
            synthetic_control != remote_session::control_e::running_game) {
          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", 400);
          tree.put("root.<xmlattr>.status_message", "Unsupported remote session control");
          return;
        }

        std::unique_lock normal_transition_lock {normal_http_app_transition_mutex};
        if (synthetic_control == remote_session::control_e::input) {
          // A cached tile or a retry can arrive before the old input transport
          // finishes closing. Retire only this client's previous generation,
          // including pending RTSP startup, before publishing its replacement.
          // /launch already owns the lifecycle gate; transfer it to teardown.
          std::optional<std::uint64_t> generation;
          {
            // Drain even an expiry callback that already removed the owner. It
            // must finish clearing old overrides before replacement preparation.
            std::lock_guard cleanup_lock {remote_input_cleanup_mutex};
            generation = remote_owner_generation(request_client_identity.uuid, remote_session::role_e::input);
            if (generation) {
              forget_remote_owner(request_client_identity.uuid, remote_session::role_e::input, *generation);
            }
          }
          if (generation) {
            (void) rtsp_stream::disconnect_remote_role_session(request_client_identity.uuid, remote_session::role_e::input, *generation, true);
          }
        }
        const bool no_active_sessions = !has_stream_session_activity() && proc::proc.current_app_id() <= 0;
        const bool monitor_request = synthetic_control != remote_session::control_e::input;
        const auto monitors = monitor_request ? remote_monitor_owners(request_client_identity.uuid) : std::vector<remote_role_owner_t> {};
        const auto retained_profile = monitors.empty() ? std::nullopt : monitors.front().monitor_profile;
        const auto builtin_uuid = remote_session::synthetic(
          monitor_request ? remote_session::control_e::monitor : remote_session::control_e::input
        ).uuid;
        // Generic Resume resolves the retained profile, including after its app
        // entry has been deleted. A cached different tile cannot replace it.
        const auto requested_profile_uuid = selected_monitor_profile ? selected_app->uuid :
          ((synthetic_control == remote_session::control_e::resume ||
            synthetic_control == remote_session::control_e::running_game) && retained_profile ? retained_profile->uuid : builtin_uuid);
        const auto runtime_app = proc::proc.resolve_app("0", requested_profile_uuid);
        std::optional<remote_session::monitor_profile_t> monitor_profile;
        if (monitor_request) {
          monitor_profile = remote_session::select_monitor_profile(
            {requested_profile_uuid, runtime_app ? runtime_app->config_overrides : std::unordered_map<std::string, std::string> {}, runtime_app ? runtime_app->monitor_target : std::nullopt},
            retained_profile
          );
          if (!monitor_profile) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 409);
            tree.put("root.<xmlattr>.status_message", "Disconnect Monitor before selecting a different Remote Monitor profile");
            return;
          }
        }
        if (monitor_profile && monitor_profile->target) {
          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", 409);
          tree.put("root.<xmlattr>.status_message", "Exact target borrowing is disabled in this build.");
          return;
        }
        auto client_settings = verified_client;
        if (!client_settings && !request_client_identity.uuid.empty()) {
          client_settings = get_client_snapshot_by_uuid(request_client_identity.uuid);
        }
        const auto succeed = [&](std::string_view rtsp_scheme) {
          tree.put("root.<xmlattr>.status_code", 200);
          tree.put("root.sessionUrl0", std::format("{}{}:{}", rtsp_scheme, net::addr_to_url_escaped_string(request->local_endpoint().address()), static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))));
          tree.put("root.gamesession", 1);
        };
        std::size_t monitor_slot = 0;
        bool new_monitor_display = false;
        std::optional<crypto::sha256_t> launch_fingerprint;
        std::string display_uuid;
        if (monitor_profile) {
          using state = remote_session::monitor_slot_state_e;
          launch_fingerprint = crypto::hash(get_arg(args, "rikey", ""));
          remote_session::monitor_slots_t slots {};
          for (const auto &monitor : monitors) {
            if (monitor.launch_fingerprint == launch_fingerprint) {
              if (!paired_client_uuid_enabled(request_client_identity.uuid, verified_client->perm)) {
                tree.put("root.<xmlattr>.status_code", 403);
                tree.put("root.<xmlattr>.status_message", "Paired client authorization was revoked before stream admission");
              } else if (monitor.monitor_state == state::starting &&
                         rtsp_stream::has_pending_monitor_launch(request_client_identity.uuid, monitor.generation)) {
                succeed(monitor.rtsp_scheme);
              } else {
                tree.put("root.<xmlattr>.status_code", 409);
                tree.put("root.<xmlattr>.status_message", "Remote Monitor launch is no longer pending. Start a new connection to resume or add a screen.");
              }
              return;
            }
            slots[monitor.monitor_slot] = monitor.monitor_state;
          }
          const bool can_create = synthetic_control == remote_session::control_e::monitor && !removed_builtin &&
                                  (monitors.empty() || (requested_profile_uuid == builtin_uuid && !monitor_profile->target));
          const auto selected_slot = remote_session::select_monitor_slot(slots, can_create);
          if (!selected_slot) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 409);
            tree.put("root.<xmlattr>.status_message", "No Remote Monitor screen is available to start or resume");
            return;
          }
          if (!can_start_remote_monitor(request_client_identity.uuid, 0, true)) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 409);
            tree.put("root.<xmlattr>.status_message", "The running Remote Monitor client does not support multiple screens.");
            return;
          }
          monitor_slot = *selected_slot;
          new_monitor_display = slots[monitor_slot] == state::empty;
          display_uuid = remote_monitor_display_uuid(request_client_identity.uuid, monitor_slot);
        }
        std::unordered_map<std::string, std::string> requested_runtime_overrides;
        if (monitor_profile) {
          config::merge_config_overrides(requested_runtime_overrides, monitor_profile->app_overrides);
        } else if (runtime_app) {
          config::merge_config_overrides(requested_runtime_overrides, runtime_app->config_overrides);
        }
        if (client_settings) {
          config::merge_config_overrides(requested_runtime_overrides, client_settings->config_overrides);
        }
        if (!no_active_sessions &&
            !config::adapter_config_overrides_compatible_with_active(requested_runtime_overrides)) {
          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", 400);
          tree.put("root.<xmlattr>.status_message", "Another stream is active with a different capture adapter selection");
          return;
        }

        auto previous_runtime_overrides = config::runtime_config_overrides_snapshot();
        bool runtime_overrides_applied = false;
        bool keep_runtime_overrides = false;
        auto runtime_overrides_guard = util::fail_guard([&]() {
          if (!runtime_overrides_applied || keep_runtime_overrides) {
            return;
          }
          config::set_runtime_config_overrides(std::move(previous_runtime_overrides));
          if (!has_stream_session_activity()) {
            config::apply_config_now();
          } else {
            config::mark_deferred_reload();
          }
        });

        if (no_active_sessions) {
          try {
            auto overrides = requested_runtime_overrides;
            config::set_runtime_config_overrides(std::move(overrides));
            runtime_overrides_applied = true;
            config::apply_config_now();
          } catch (...) {
            config::set_runtime_config_overrides(previous_runtime_overrides);
            config::apply_config_now();
            runtime_overrides_applied = false;
            throw;
          }
        }

        auto _hot_apply_gate = config::acquire_apply_read_gate();
        if (no_active_sessions) {
          config::record_active_adapter_config();
        }

        const bool is_remote_input = synthetic_control == remote_session::control_e::input;
        auto launch_session = make_launch_session_from_snapshot(
          false,
          is_remote_input,
          args,
          verified_client,
          &request_client_identity,
          request,
          false,
          dispatch::include_request_identity_log_fields(trace_id)
        );
        if (!bind_direct_usb_video(request, *launch_session, tree)) {
          tree.put("root.gamesession", 0);
          return;
        }
        if (launch_session->requested_resolution_only) {
          tree.put("root.<xmlattr>.status_code", 409);
          tree.put("root.<xmlattr>.status_message", "Requested-resolution catalog is supported only for a private Windows game session.");
          return;
        }
        launch_session->role_generation = launch_session->id;
        launch_session->role = is_remote_input ?
                                 remote_session::role_e::input :
                                 remote_session::role_e::monitor;
        launch_session->new_monitor_display = new_monitor_display;
        if (monitor_profile) launch_session->monitor_profile_uuid = monitor_profile->uuid;
        launch_session->host_audio = remote_session::uses_host_audio(launch_session->role);
        launch_session->continuous_audio = false;
        if (launch_session->role == remote_session::role_e::monitor) {
          const auto monitor_fps_hz = launch_session->fps >= 1000 ?
                                        static_cast<int>(std::lround(launch_session->fps / 1000.0)) :
                                        launch_session->fps;
          const auto mode = std::format(
            "{}x{}@{}",
            launch_session->width,
            launch_session->height,
            monitor_fps_hz
          );
          const bool monitor_hdr_requested = rtsp_stream::effective_hdr_requested(*launch_session);
          auto monitor = monitor_profile && monitor_profile->target ? remote_session::borrow_monitor_target(
            display_uuid, launch_session->role_generation, *monitor_profile->target,
            {launch_session->width, launch_session->height, launch_session->client_display_refresh_millihz ?
              launch_session->client_display_refresh_millihz : launch_session->exact_requested_refresh_millihz,
              monitor_hdr_requested}, launch_session->output_name_override) : remote_session::activate_or_resume_monitor(
            display_uuid,
            monitor_slot == 0 ? request_client_identity.name : std::format("{} ({})", request_client_identity.name, monitor_slot + 1),
            mode,
            monitor_hdr_requested,
            launch_session->role_generation
          );
          if (monitor.accepted) {
            // Publish retryable ownership as well as ready ownership. This makes
            // the reduced Resume/Disconnect Monitor catalogue reachable after a
            // failed apply, and the next Resume retries with a new generation.
            const bool starting = monitor.ready && !monitor.output.empty();
            remember_remote_monitor({
              .role = launch_session->role,
              .generation = launch_session->role_generation,
              .client_uuid = request_client_identity.uuid,
              .monitor_profile = monitor_profile,
              .display_uuid = display_uuid,
              .monitor_slot = monitor_slot,
              .monitor_state = starting ? remote_session::monitor_slot_state_e::starting : remote_session::monitor_slot_state_e::retained,
              .launch_fingerprint = starting ? launch_fingerprint : std::nullopt,
              .rtsp_scheme = launch_session->rtsp_url_scheme,
            });
          }
          if (!monitor.ready || monitor.output.empty()) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", monitor.conflict ? 409 : monitor.retryable ? 503 : 500);
            tree.put(
              "root.<xmlattr>.status_message",
              monitor.error.empty() ? "Remote Monitor exact capture target is not ready" : monitor.error
            );
            return;
          }
          launch_session->virtual_display_hdr_enabled = monitor.hdr_enabled;
          if (rtsp_stream::hdr_capture_required(*launch_session, config::video) && !monitor.hdr_enabled) {
            launch_session->force_sdr = true;
          }
          launch_session->remote_capture_output = monitor.output;
        launch_session->exact_monitor_target = monitor.exact_target;
        launch_session->exact_target_hold = std::move(monitor.target_hold);
          if (dispatch::include_request_identity_log_fields(trace_id)) {
            BOOST_LOG(info) << "Remote Monitor exact capture target for client '"
                            << request_client_identity.uuid << "' is '" << monitor.output << "'.";
          } else {
            BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " Remote Monitor capture target selected.";
          }
        }
        stream::session::arm_shared_runtime_cleanup(launch_session->virtual_display_guid_bytes);
        if (!paired_client_uuid_enabled(launch_session->client_uuid, verified_client->perm)) {
          if (launch_session->role == remote_session::role_e::monitor) {
            end_remote_monitor_transport(request_client_identity.uuid, launch_session->role_generation, "Paired client authorization revoked");
            launch_session->exact_target_hold.reset();
          }
          tree.put("root.resume", 0);
          tree.put("root.gamesession", 0);
          tree.put("root.<xmlattr>.status_code", 403);
          tree.put("root.<xmlattr>.status_message", "Paired client authorization was revoked before stream admission");
          return;
        }
        if (!rtsp_stream::launch_session_raise(launch_session)) {
          if (launch_session->role == remote_session::role_e::monitor) {
            end_remote_monitor_transport(request_client_identity.uuid, launch_session->role_generation, "RTSP admission rejected");
            launch_session->exact_target_hold.reset();
          }
          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", 409);
          tree.put("root.<xmlattr>.status_message", "RTSP pending session admission was rejected");
          return;
        }
        keep_runtime_overrides = true;
        if (launch_session->role != remote_session::role_e::monitor) {
          remember_remote_owner(
            request_client_identity.uuid,
            launch_session->role,
            launch_session->role_generation
          );
        }
        succeed(launch_session->rtsp_url_scheme);
        return;
      }
      std::unique_lock normal_transition_lock {normal_http_app_transition_mutex};
      auto requested_app = proc::proc.resolve_app(appid_str, appuuid_str);
      auto appid = requested_app ? util::from_view(requested_app->id) : util::from_view(appid_str);
      auto current_app_uuid = proc::proc.get_running_app_uuid();
      bool is_input_only = config::input.enable_input_only_mode && (appid == proc::input_only_app_id || (appuuid_str == REMOTE_INPUT_UUID));

      auto required_perm = PERM::launch;

      if (dispatch::include_request_identity_log_fields(trace_id)) {
        BOOST_LOG(verbose) << "Launching app [" << appid_str << "] with UUID [" << appuuid_str << "]";
      } else {
        BOOST_LOG(verbose) << "NVHTTP launch trace #" << trace_id << " launch request received.";
      }
      // BOOST_LOG(verbose) << "QS: " << request->query_string;

      // If we have already launched an app, we should allow clients with view permission to join the input only or current app's session.
      if (
        current_appid > 0 && (appuuid_str != TERMINATE_APP_UUID || appid != proc::terminate_app_id) && (is_input_only || appid == current_appid || (!appuuid_str.empty() && appuuid_str == current_app_uuid))
      ) {
        required_perm = PERM::_allow_view;
      }

      if (!has_client_perm(verified_client, required_perm)) {
        const auto perm_label = required_perm == PERM::launch ? "Launch applications"sv : "View stream"sv;
        log_permission_denied("LaunchApp"sv, perm_label, verified_client, false, dispatch::include_request_identity_log_fields(trace_id));

        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 403);
        tree.put("root.<xmlattr>.status_message", permission_denied_status_message(verified_client, perm_label));

        return;
      }
      if (!is_input_only) {
        // Special handling for the "terminate" app
        if (
          (appid == proc::terminate_app_id && proc::terminate_app_id > 0) || appuuid_str == TERMINATE_APP_UUID
        ) {
          proc::proc.terminate(false, true, false, true);

          tree.put("root.resume", 0);
          tree.put("root.<xmlattr>.status_code", 410);
          tree.put("root.<xmlattr>.status_message", "App terminated.");


          return;
        }

        if (
          current_appid > 0 && current_appid != proc::input_only_app_id && ((appid > 0 && appid != current_appid) || (!appuuid_str.empty() && appuuid_str != current_app_uuid))
        ) {
          if (remote_role_gate_snapshot_for_client(request_client_identity.uuid).active) {
            remote_session::clear_app_replacement_confirmation(request_client_identity.uuid);
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 409);
            tree.put("root.<xmlattr>.status_message", "Remote Input or Remote Monitor is active; launch Terminate before starting a different app");
            return;
          }
          if (!requested_app || appid <= 0) {
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 404);
            tree.put("root.<xmlattr>.status_message", "The requested replacement app was not found");
            return;
          }
          if (config::video.remote_monitor_confirm_app_replacement) {
            const auto active_session = proc::proc.active_session_guard();
            const auto confirmation = remote_session::arm_or_confirm_app_replacement(
              request_client_identity.uuid,
              active_session_generation(active_session),
              static_cast<std::int32_t>(appid)
            );
            if (confirmation == remote_session::app_replacement_confirmation_e::prompt) {
              if (dispatch::include_request_identity_log_fields(trace_id)) {
                BOOST_LOG(info) << "App replacement confirmation armed for client " << request_client_identity.uuid
                                << " (running_app=" << current_appid << ", requested_app=" << appid << ").";
              } else {
                BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " app replacement confirmation armed.";
              }
              tree.put("root.resume", 0);
              tree.put("root.gamesession", 0);
              tree.put("root.<xmlattr>.status_code", 410);
              tree.put("root.<xmlattr>.status_message", std::string {remote_session::app_replacement_confirmation_message()});
              return;
            }
            if (dispatch::include_request_identity_log_fields(trace_id)) {
              BOOST_LOG(info) << "App replacement confirmation accepted for client " << request_client_identity.uuid
                              << " (running_app=" << current_appid << ", requested_app=" << appid << ").";
            } else {
              BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " app replacement confirmation accepted.";
            }
          } else {
            remote_session::clear_app_replacement_confirmation(request_client_identity.uuid);
          }
          if (dispatch::include_request_identity_log_fields(trace_id)) {
            BOOST_LOG(info) << "Replacing running app " << current_appid << " with app " << appid
                            << " at the request of paired client " << request_client_identity.uuid << ".";
          } else {
            BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " app replacement requested.";
          }
          (void) rtsp_stream::disconnect_game_sessions(true);
          proc::proc.terminate(false, true, false, true);
        }
      }

      request_input_only = is_input_only;
      host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));

      bool no_active_sessions =
        !has_stream_session_activity() && proc::proc.current_app_id() <= 0;
      // Runtime overrides are global process state. Do not reapply them while
      // another RTSP/WebRTC session is active, otherwise a second client can mutate
      // active stream limits (e.g. fps/encoding-related settings) mid-session.
      const bool update_runtime_overrides = no_active_sessions;

      // Build the requested layer even when another stream owns the process-wide
      // runtime config. A shared capture may only be joined when its adapter pair
      // is compatible with the one that is already active.
      std::unordered_map<std::string, std::string> requested_runtime_overrides;
      if (requested_app) {
        config::merge_config_overrides(requested_runtime_overrides, requested_app->config_overrides);
      }

      auto client_settings = verified_client;
      std::string client_uuid = request_client_identity.uuid;
      const auto launch_client_uuid = resolve_known_client_uuid_from_launch_id(get_arg(args, "uniqueid", ""));
      if (!launch_client_uuid.empty() && launch_client_uuid != client_uuid) {
        BOOST_LOG(warning) << "Ignoring launch uniqueid for runtime overrides; TLS caller identity is authoritative.";
      }
      if (!client_settings && !client_uuid.empty()) {
        client_settings = get_client_snapshot_by_uuid(client_uuid);
      }
      if (client_settings) {
        config::merge_config_overrides(requested_runtime_overrides, client_settings->config_overrides);
      }

      if (!update_runtime_overrides &&
          !config::adapter_config_overrides_compatible_with_active(requested_runtime_overrides)) {
        BOOST_LOG(warning) << "Rejecting shared launch with a capture adapter selection that differs from the active stream.";
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put(
          "root.<xmlattr>.status_message",
          "Another stream is active with a different capture adapter selection"
        );
        return;
      }

      // Apply per-application runtime config overrides before we build session metadata or
      // prepare display/capture so the effective config is used everywhere.
      bool runtime_overrides_applied = false;
      bool keep_runtime_overrides = false;
      auto runtime_overrides_guard = util::fail_guard([&]() {
        if (!runtime_overrides_applied || keep_runtime_overrides) {
          return;
        }

        config::clear_runtime_config_overrides();

        // Restore global config immediately when safe; otherwise defer.
        if (!has_stream_session_activity()) {
          config::apply_config_now(std::ref(request_audio_hold));
        } else {
          config::mark_deferred_reload();
        }
      });

      if (update_runtime_overrides) {
        try {
          auto overrides = requested_runtime_overrides;

          config::set_runtime_config_overrides(std::move(overrides));
          runtime_overrides_applied = true;

          // Re-apply config so overrides take effect in config::video/config::input/etc.
          config::apply_config_now(std::ref(request_audio_hold));
        } catch (...) {
          // If something goes wrong, fall back to global config only.
          config::clear_runtime_config_overrides();
          config::apply_config_now(std::ref(request_audio_hold));
          runtime_overrides_applied = true;
        }
      } else {
        BOOST_LOG(debug) << "Launch while an RTSP/WebRTC session is already active; preserving current runtime overrides.";
      }

      // Prevent interleaving with hot-apply while we prep/start a session.
      auto _hot_apply_gate = config::acquire_apply_read_gate();
      if (no_active_sessions) {
        config::record_active_adapter_config();
      }
      [[maybe_unused]] const bool allow_display_changes = true;
      auto launch_session = make_launch_session_from_snapshot(host_audio, is_input_only, args, verified_client, &request_client_identity, request, true, dispatch::include_request_identity_log_fields(trace_id));
      if (!bind_direct_usb_video(request, *launch_session, tree)) {
        tree.put("root.gamesession", 0);
        return;
      }
    if (launch_session->requested_resolution_only) {
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "Requested-resolution catalog requires the Windows bundled virtual display producer control 3.8 or later.");
      return;
    }
    request_audio_hold.attach(launch_session->audio_context_guard);
      std::string virtual_display_fallback_message;
      std::optional<std::string> pending_output_override;
      auto output_override_guard = util::fail_guard([&]() {
        if (pending_output_override) {
          config::set_runtime_output_name_override(std::nullopt);
        }
      });
      no_active_sessions = !has_stream_session_activity();
      if (no_active_sessions) {
        config::set_runtime_output_name_override(std::nullopt);
      }
      // A launch that fails before its stream starts removes the display it brought up.
      auto launch_display_guard = util::fail_guard([]() {
        platf::macos_virtual_display::end_launch_hold();
      });

      // The display should be restored in case something fails as there are no other sessions.
      if (no_active_sessions && !launch_session->input_only) {
        revert_display_configuration = true;


      display_helper_integration::DisplayApplyBuilder noop_builder;
      noop_builder.set_session(*launch_session);
      if (!display_helper_integration::apply(noop_builder.build())) {
        if (launch_session->virtual_display) {
          const std::string status_message = "Failed to activate the Linux private streaming display.";
          BOOST_LOG(error) << status_message;
          tree.put("root.<xmlattr>.status_code", 503);
          tree.put("root.<xmlattr>.status_message", status_message);
          tree.put("root.gamesession", 0);
          return;
        }
        BOOST_LOG(warning) << "Display helper: failed to apply display configuration; continuing with existing display.";
      }
      // Bring the client's virtual display up before the encoder probe.
      if (launch_session->role != remote_session::role_e::input) {
        resolve_macos_layout(*launch_session);
        platf::macos_virtual_display::hold_for_launch(
          requested_display_config(*launch_session),
          *launch_session->virtual_display_layout_override,
          launch_session->client_uuid
        );
      }

        // Probe encoders again before streaming to ensure our chosen
        // encoder matches the active GPU (which could have changed
        // due to hotplugging, driver crash, primary monitor change,
        // or any number of other factors).

      bool encoder_probe_failed = video::probe_encoders();

      if (encoder_probe_failed && !is_input_only) {
        const std::string status_message = "Failed to initialize a video encoder on the selected adapter.";
        BOOST_LOG(error) << status_message;
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", status_message);
        tree.put("root.gamesession", 0);

        return;
      }
    }

      no_active_sessions = !has_stream_session_activity();

      if (is_input_only) {
        BOOST_LOG(info) << "Launching input only session..."sv;

        launch_session->client_do_cmds.clear();
        launch_session->client_undo_cmds.clear();

        // Still probe encoders once, if input only session is launched first
        // But we're ignoring if it's successful or not
        if (no_active_sessions && !proc::proc.virtual_display) {

        video::probe_encoders();
          // proc_t::terminate() leaves the app id at -1, so an idle host reports a
          // non-positive id rather than 0 once anything has ever run. Testing for 0
          // alone stopped input-only sessions from launching after the first app exit.
          if (current_appid <= 0) {
            proc::proc.launch_input_only();
          }
        }
      } else if (appid > 0 || !appuuid_str.empty()) {
        if (appid == current_appid || (!appuuid_str.empty() && appuuid_str == current_app_uuid)) {
          // We're basically resuming the same app

          if (dispatch::include_request_identity_log_fields(trace_id)) {
            BOOST_LOG(debug) << "Resuming app [" << proc::proc.get_last_run_app_name() << "] from launch app path...";
          } else {
            BOOST_LOG(debug) << "NVHTTP launch trace #" << trace_id << " is resuming the existing app from the launch route.";
          }

          if (!proc::proc.allow_client_commands || !verified_client->allow_client_commands) {
            launch_session->client_do_cmds.clear();
            launch_session->client_undo_cmds.clear();
          }

          if (current_appid == proc::input_only_app_id) {
            launch_session->input_only = true;
          }

        } else {
          // Resolve once at the request boundary, then carry that canonical app
          // through launch. An old artwork-versioned ID is an alias, so looking
          // it up again by the raw request value would reject valid legacy clients.
          if (!requested_app) {
            if (dispatch::include_request_identity_log_fields(trace_id)) {
              BOOST_LOG(error) << "Couldn't find app with ID ["sv << appid_str << "] or UUID ["sv << appuuid_str << ']';
            } else {
              BOOST_LOG(error) << "NVHTTP launch trace #" << trace_id << " requested app was not found.";
            }
            tree.put("root.<xmlattr>.status_code", 404);
            tree.put("root.<xmlattr>.status_message", "Cannot find requested application");
            tree.put("root.gamesession", 0);
            return;
          }

          if (!requested_app->allow_client_commands || !verified_client->allow_client_commands) {
            launch_session->client_do_cmds.clear();
            launch_session->client_undo_cmds.clear();
          }

          auto err = proc::proc.execute(*requested_app, launch_session, true);
          if (err) {
            tree.put("root.<xmlattr>.status_code", err);
            tree.put(
              "root.<xmlattr>.status_message",
              err == 503 ? "Failed to initialize video capture/encoding. Is a display connected and turned on?" : "Failed to start the specified application"
            );
            tree.put("root.gamesession", 0);

            return;
          }
        }
      } else {
        tree.put("root.<xmlattr>.status_code", 403);
        tree.put("root.<xmlattr>.status_message", "How did you get here?");
        tree.put("root.gamesession", 0);
      }

      tree.put("root.<xmlattr>.status_code", 200);
      tree.put(
        "root.sessionUrl0",
        std::format(
          "{}{}:{}",
          launch_session->rtsp_url_scheme,
          net::addr_to_url_escaped_string(request->local_endpoint().address()),
          static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
        )
      );
      keep_runtime_overrides = true;
      tree.put("root.gamesession", 1);
      tree.put("root.VirtualDisplayDriverReady", false);

      stream::session::arm_shared_runtime_cleanup(
        launch_session->virtual_display_guid_bytes
      );
      if (!paired_client_uuid_enabled(launch_session->client_uuid, verified_client->perm)) {
        if (appid > 0) proc::proc.terminate(false, true, false, true, true);
        tree.put("root.resume", 0);
        tree.put("root.gamesession", 0);
        tree.put("root.<xmlattr>.status_code", 403);
        tree.put("root.<xmlattr>.status_message", "Paired client authorization was revoked before stream admission");
        return;
      }
      if (!rtsp_stream::launch_session_raise(launch_session)) {
        if (appid > 0) proc::proc.terminate(false, true, false, true, true);
        tree.put("root.<xmlattr>.status_code", 409);
        tree.put("root.<xmlattr>.status_message", "RTSP pending session admission was rejected");
        tree.put("root.gamesession", 0);
        return;
      }
      launch_display_guard.disable();
      revert_display_configuration = false;
      output_override_guard.disable();
      runtime_overrides_guard.disable();
      add_client_display_warning(tree, *launch_session, !no_active_sessions || is_input_only);
      if (!virtual_display_fallback_message.empty()) {
        add_client_warning(tree, proc::display_policy::virtual_display_unavailable_warning, virtual_display_fallback_message);
      }
    }

  void resume(bool &host_audio, resp_https_t response, req_https_t request, int current_appid, const bool normal_app_transition, const bool launched_from_applist, const std::uint64_t trace_id) {
    // Trace-enabled launch/resume routes correlate with a private trace ID;
    // do not emit raw request headers or query values into verbose logs.
    if (dispatch::include_request_identity_log_fields(trace_id)) {
      print_req<SunshineHTTPS>(request);
    }

    audio::display_change_hold_t request_audio_hold {[current_appid] {
      return audio::capture_before_display_change(config::input.enable_input_only_mode && current_appid == proc::input_only_app_id);
    }};
    pt::ptree tree;
    bool revert_display_configuration {false};
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      if (tree.empty()) {
        BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
      }

      pt::write_xml(data, tree);
      const auto response_body = data.str();
      const auto status_code = tree.get("root.<xmlattr>.status_code", 200);
      if (trace_id != 0) {
        BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id
                        << " handler XML status_code=" << status_code
                        << "; server response write call starting.";
      }
      response->write(response_body);
      response->close_connection_after_response = true;
      if (trace_id != 0) {
        BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id
                        << " server response write call returned; client receipt is not implied.";
      }

      if (revert_display_configuration) {
        display_helper_integration::revert();
      }
    });

    auto verified_client = get_verified_cert(request);
    const auto request_client_identity = resolve_client_identity(request, verified_client);
    if (!verified_client || request_client_identity.uuid.empty()) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "A paired TLS client identity is required");
      return;
    }
    if (!has_client_perm(verified_client, PERM::_allow_view)) {
      log_permission_denied("ViewApp"sv, "View stream"sv, verified_client, false, dispatch::include_request_identity_log_fields(trace_id));

      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", permission_denied_status_message(verified_client, "View stream"sv));

      return;
    }

    // proc_t::terminate() leaves the app id at -1 and nothing resets it to 0, so any
    // non-positive id means nothing is running. Comparing against 0 alone would let a
    // stale /resume run the whole resume path for an app that no longer exists.
    if (current_appid <= 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "No running app to resume");

      return;
    }

    auto args = request->parse_query_string();
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required resume parameter");

      return;
    }

    // Keep the resume gate explicit at this point as well: runtime overrides
    // below must remain bound to the paired TLS identity established above.
    if (!verified_client || request_client_identity.uuid.empty()) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "A paired TLS client identity is required");
      return;
    }

    std::unique_lock normal_transition_lock {normal_http_app_transition_mutex, std::defer_lock};
    if (normal_app_transition) {
      normal_transition_lock.lock();
    }

    // Newer Moonlight clients send localAudioPlayMode on /resume too,
    // so we should use it if it's present in the args and there are
    // no active sessions we could be interfering with.

    // A pending launch must not reject this request: /resume is how a second viewer joins
    // an app another client already started, and that client's launch stays pending for
    // seconds (display apply, verification, encoder probe). has_stream_session_activity()
    // already counts pending launches, so every mutating decision below degrades to a
    // plain join on its own.
    const bool no_active_sessions = !has_stream_session_activity();
    const auto active_game = proc::proc.active_session_guard();
    const bool secondary_game_client = remote_session::is_secondary_game_client(
      active_game.client_uuid, request_client_identity.uuid
    );
    std::optional<std::string> retained_game_output;
    bool retained_game_output_ready = false;
    if (no_active_sessions) {
      if (const auto retained_output = config::runtime_output_name_override(); retained_output && !retained_output->empty()) {
        const auto capture_outputs = platf::display_names();
        auto retained_capture_name = *retained_output;
        retained_game_output_ready =
          std::find(capture_outputs.begin(), capture_outputs.end(), retained_capture_name) != capture_outputs.end();
        if (retained_game_output_ready) {
          retained_game_output = *retained_output;
          if (dispatch::include_request_identity_log_fields(trace_id)) {
            BOOST_LOG(info) << "Resume will join the capture-ready retained game output '"
                            << *retained_output << "'.";
          } else {
            BOOST_LOG(info) << "Resume will join the capture-ready retained game output.";
          }
        }
      }
    }
    bool exclusive_retained_catalog_owner = false;
    const bool joining_existing_game_output =
      secondary_game_client || remote_session::joins_existing_game_output(
        remote_session::role_e::game,
        !no_active_sessions,
        retained_game_output_ready,
        exclusive_retained_catalog_owner
      );

    std::unordered_map<std::string, std::string> requested_runtime_overrides;
    if (auto running_app = proc::proc.resolve_app(current_appid)) {
      config::merge_config_overrides(requested_runtime_overrides, running_app->config_overrides);
    }

    auto client_settings = verified_client;
    std::string client_uuid = request_client_identity.uuid;
    const auto resume_client_uuid = resolve_known_client_uuid_from_launch_id(get_arg(args, "uniqueid", ""));
    if (!resume_client_uuid.empty() && resume_client_uuid != client_uuid) {
      BOOST_LOG(warning) << "Ignoring resume uniqueid for runtime overrides; TLS caller identity is authoritative.";
    }
    if (!client_settings && !client_uuid.empty()) {
      client_settings = get_client_snapshot_by_uuid(client_uuid);
    }
    if (client_settings) {
      config::merge_config_overrides(requested_runtime_overrides, client_settings->config_overrides);
    }

    if (!no_active_sessions &&
        !config::adapter_config_overrides_compatible_with_active(requested_runtime_overrides)) {
      BOOST_LOG(warning) << "Rejecting shared resume with a capture adapter selection that differs from the active stream.";
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put(
        "root.<xmlattr>.status_message",
        "Another stream is active with a different capture adapter selection"
      );
      return;
    }

    bool runtime_overrides_reapplied = false;
    auto previous_runtime_overrides = config::runtime_config_overrides_snapshot();
    auto runtime_overrides_guard = util::fail_guard([&]() {
      if (!runtime_overrides_reapplied) {
        return;
      }
      config::set_runtime_config_overrides(std::move(previous_runtime_overrides));
      if (!has_stream_session_activity()) {
        config::apply_config_now(std::ref(request_audio_hold));
      } else {
        config::mark_deferred_reload();
      }
    });

    if (no_active_sessions && !secondary_game_client) {
      config::set_runtime_config_overrides(std::move(requested_runtime_overrides));
      config::apply_config_now(std::ref(request_audio_hold));
      runtime_overrides_reapplied = true;
    }

    const bool is_input_only = config::input.enable_input_only_mode && current_appid == proc::input_only_app_id;
    const bool allow_display_changes = config::video.dd.config_revert_on_disconnect && !is_input_only;
    const bool allow_session_display_changes = allow_display_changes && !joining_existing_game_output;
    if (no_active_sessions && allow_session_display_changes && !exclusive_retained_catalog_owner) {
      config::set_runtime_output_name_override(std::nullopt);
    }
    if (no_active_sessions && args.find("localAudioPlayMode"s) != std::end(args)) {
      host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    }
    // Prevent interleaving with hot-apply while we prep/resume a session
    auto _hot_apply_gate = config::acquire_apply_read_gate();
    if (no_active_sessions) {
      config::record_active_adapter_config();
    }

    auto launch_session = make_launch_session_from_snapshot(host_audio, is_input_only, args, verified_client, &request_client_identity, request, true, dispatch::include_request_identity_log_fields(trace_id));
    if (!bind_direct_usb_video(request, *launch_session, tree)) {
      tree.put("root.resume", 0);
      return;
    }
    if (launch_session->requested_resolution_only) {
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "Requested-resolution catalog requires the Windows bundled virtual display producer control 3.8 or later.");
      return;
    }
    request_audio_hold.attach(launch_session->audio_context_guard);
    if (!proc::proc.allow_client_commands || !verified_client->allow_client_commands) {
      launch_session->client_do_cmds.clear();
      launch_session->client_undo_cmds.clear();
    }

    // A resume request carries no appid or appuuid, so make_launch_session() cannot resolve the
    // app and leaves every per-app setting at its default. Seed them from the app that is still
    // running, before the display is prepared below. Without this the session silently falls
    // back to the global output setting on reconnect and ignores the app's display policy.
    if (launch_session->appid <= 0 && current_appid > 0) {
      try {
        if (auto app_ctx = proc::proc.resolve_app(current_appid)) {
          launch_session->appid = (int) util::from_view(app_ctx->id);
          launch_session->client_display_warning_requested = client_display_warning_requested(args, verified_client, app_ctx);
          launch_session->gen1_framegen_fix = app_ctx->gen1_framegen_fix;
          launch_session->gen2_framegen_fix = app_ctx->gen2_framegen_fix;
          launch_session->frame_generation_enabled = app_ctx->frame_generation_enabled;
          launch_session->lossless_scaling_framegen = app_ctx->lossless_scaling_framegen;
          launch_session->lossless_scaling_target_fps = app_ctx->lossless_scaling_target_fps;
          launch_session->lossless_scaling_rtss_limit = app_ctx->lossless_scaling_rtss_limit;
          launch_session->frame_generation_provider = app_ctx->frame_generation_provider;
          rtsp_stream::launch_session_t::app_metadata_t metadata;
          metadata.id = app_ctx->id;
          metadata.name = app_ctx->name;
          metadata.virtual_screen = app_ctx->virtual_screen || app_ctx->virtual_display;
          metadata.has_command = !app_ctx->cmd.empty();
          metadata.has_playnite = !app_ctx->playnite_id.empty();
          metadata.playnite_fullscreen = app_ctx->playnite_fullscreen;
          // launch_session->virtual_display is deliberately left alone: the launch path assigns
          // it from the app and then immediately overwrites it with the request's virtualDisplay
          // argument and the per-client setting, both of which are already resolved here.
          if (!launch_session->virtual_display_mode_override && app_ctx->virtual_display_mode_override) {
            launch_session->virtual_display_mode_override = app_ctx->virtual_display_mode_override;
          }
          if (!launch_session->virtual_display_layout_override && app_ctx->virtual_display_layout_override) {
            launch_session->virtual_display_layout_override = app_ctx->virtual_display_layout_override;
          }
          if (!launch_session->dd_config_option_override) {
            launch_session->dd_config_option_override = app_ctx->dd_config_option_override;
            if (!launch_session->dd_config_option_override) {
              launch_session->dd_config_option_override = proc::display_policy::preparation_override(app_ctx->config_overrides);
            }
          }
          if (!launch_session->output_name_override && app_ctx->output_name_override) {
            launch_session->output_name_override = *app_ctx->output_name_override;
          }
          launch_session->app_metadata = std::move(metadata);
          proc::display_policy::apply_builtin_virtual_display(*launch_session, app_ctx->uuid, config::video);
          if (dispatch::include_request_identity_log_fields(trace_id)) {
            BOOST_LOG(debug) << "Resume request carried no app id; applying settings from running app ["sv
                             << app_ctx->name << "] (id " << app_ctx->id << ")."sv;
          } else {
            BOOST_LOG(debug) << "NVHTTP Resume trace #" << trace_id << " applied settings from the running app.";
          }
        }
      } catch (...) {
      }
    }
    // A synthetic Resume tile carries its own id, so the seeding above is
    // skipped. The built-in Virtual Display must still request its own screen,
    // or the fallback warning below reports a screen it never asked for.
    if (current_appid > 0) {
      if (const auto running_app = proc::proc.resolve_app(current_appid)) {
        proc::display_policy::apply_builtin_virtual_display(*launch_session, running_app->uuid, config::video);
      }
    }

    // Resume may have populated the app policy after initial session construction.
    finalize_display_preparation(*launch_session, verified_client);

    if (joining_existing_game_output) {
      // A secondary game transport attaches to the display already owned by
      // the running app. Its per-client virtual-display preferences must not
      // create, reclaim, or retarget a display while another transport owns
      // the active capture source.
      launch_session->virtual_display = false;
      launch_session->client_requests_virtual_display = false;
      launch_session->client_virtual_display_override.reset();
      launch_session->virtual_display_mode_override = config::video_t::virtual_display_mode_e::disabled;
      launch_session->virtual_display_layout_override.reset();
      launch_session->dd_config_option_override.reset();
      launch_session->virtual_display_preparation_override = false;
      launch_session->display_preparation_client_virtual_override.reset();
      launch_session->output_name_override.reset();
      launch_session->virtual_display_guid_bytes.fill(0);
      launch_session->virtual_display_device_id.clear();
      BOOST_LOG(info) << "Joining the running game's active capture output without preparing a per-client display.";
    }

    launch_session->secondary_game_client = secondary_game_client;
    std::string virtual_display_fallback_message;
    std::optional<std::string> pending_output_override;
    auto output_override_guard = util::fail_guard([&]() {
      if (pending_output_override) {
        config::set_runtime_output_name_override(std::nullopt);
      }
    });
    // A resume that fails before its stream starts removes the display it brought up.
    auto launch_display_guard = util::fail_guard([]() {
      platf::macos_virtual_display::end_launch_hold();
    });

    if (no_active_sessions) {
      // We want to prepare display only if there are no active sessions at
      // the moment. This should be done before probing encoders as it could
      // change the active displays.
      const bool should_apply_display_request =
        allow_session_display_changes ||
        launch_session->virtual_display_recreated_on_demand ||
        launch_session->virtual_display_needs_resume_apply;
      if (should_apply_display_request) {
        if (dispatch::include_request_identity_log_fields(trace_id)) {
          BOOST_LOG(debug) << "Display helper: applying session display request on "
                           << (allow_session_display_changes ? "normal start/resume" :
                                                         (launch_session->virtual_display_recreated_on_demand ?
                                                            "resume virtual-display recreation" :
                                                            "resume virtual-display refresh"))
                           << " for client '" << launch_session->client_name << "'.";
        } else {
          BOOST_LOG(debug) << "NVHTTP Resume trace #" << trace_id << " applying session display request.";
        }
        revert_display_configuration = allow_session_display_changes || launch_session->virtual_display_failed;

      display_helper_integration::DisplayApplyBuilder noop_builder;
      noop_builder.set_session(*launch_session);
      if (!display_helper_integration::apply(noop_builder.build())) {
        BOOST_LOG(warning) << "Display helper: failed to apply display configuration; continuing with existing display.";
      }
      }

      else {
        display_helper_integration::DisplayApplyBuilder noop_builder;
        noop_builder.set_session(*launch_session);
        if (!display_helper_integration::apply(noop_builder.build())) {
          if (launch_session->virtual_display) {
            const std::string status_message = "Failed to activate the Linux private streaming display.";
            BOOST_LOG(error) << status_message;
            tree.put("root.resume", 0);
            tree.put("root.<xmlattr>.status_code", 503);
            tree.put("root.<xmlattr>.status_message", status_message);
            return;
          }
          BOOST_LOG(warning) << "Display helper: failed to apply display configuration; continuing with existing display.";
        }
      }
      // Bring the client's virtual display up before the encoder probe.
      if (launch_session->role != remote_session::role_e::input) {
        resolve_macos_layout(*launch_session);
        platf::macos_virtual_display::hold_for_launch(
          requested_display_config(*launch_session),
          *launch_session->virtual_display_layout_override,
          launch_session->client_uuid
        );
      }

      // Probe encoders again before streaming to ensure our chosen
      // encoder matches the active GPU (which could have changed
      // due to hotplugging, driver crash, primary monitor change,
      // or any number of other factors).
      bool encoder_probe_failed = video::probe_encoders();

      if (encoder_probe_failed && !launch_session->input_only) {
        const std::string status_message = "Failed to initialize a video encoder on the selected adapter.";
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", status_message);

        return;
      }
    }

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put(std::string {"root."} + std::string {remote_session::stream_start_response_key(launched_from_applist)}, 1);
    tree.put("root.VirtualDisplayDriverReady", false);

    stream::session::arm_shared_runtime_cleanup(
      launch_session->virtual_display_guid_bytes
    );
    if (!paired_client_uuid_enabled(launch_session->client_uuid, verified_client->perm)) {
      tree.put("root.resume", 0);
      tree.put("root.gamesession", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Paired client authorization was revoked before stream admission");
      return;
    }
    const bool session_admitted = rtsp_stream::launch_session_raise(launch_session);
    if (!session_admitted) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 409);
      tree.put("root.<xmlattr>.status_message", "RTSP pending session admission was rejected");
      return;
    }
    launch_display_guard.disable();
    output_override_guard.disable();
    runtime_overrides_guard.disable();
    revert_display_configuration = false;
    add_client_display_warning(tree, *launch_session, joining_existing_game_output || is_input_only);
    if (!virtual_display_fallback_message.empty()) {
      add_client_warning(tree, proc::display_policy::virtual_display_unavailable_warning, virtual_display_fallback_message);
    }

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    system_tray::update_tray_client_connected(verified_client->name);
#endif
  }

  void cancel(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto verified_client = get_verified_cert(request);
    const auto request_client_identity = resolve_client_identity(request, verified_client);
    if (!verified_client || request_client_identity.uuid.empty()) {
      tree.put("root.cancel", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "A paired TLS client identity is required");
      return;
    }
    if (!has_client_perm(verified_client, PERM::launch)) {
      log_permission_denied("CancelApp"sv, "Launch applications"sv, verified_client);

      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", permission_denied_status_message(verified_client, "Launch applications"sv));

      return;
    }

    host_stream_control::activity_guard_t activity;
    if (!activity) {
      tree.put("root.cancel", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "Host end-stream cleanup is in progress. Retry after it completes.");
      return;
    }

    const bool has_running_app = proc::proc.running() > 0;
    if (!has_running_app) {
      // Natural app exit clears its owner before the client sends the final
      // cancel request. Acknowledge the completed operation without touching
      // another client's transports or a concurrently admitted application.
      tree.put("root.cancel", 1);
      tree.put("root.<xmlattr>.status_code", 200);
      return;
    }
    const auto active_session = proc::proc.active_session_guard();
    const remote_session::caller_t caller {.uuid = request_client_identity.uuid, .paired = true, .may_terminate = true};
    const remote_session::game_t game {
      .running = has_running_app,
      .owner_uuid = active_session.client_uuid,
      .generation = active_session_generation(active_session),
    };
    const bool remote_sessions_active = remote_role_gate_snapshot_for_client(request_client_identity.uuid).active;
    if (!remote_session::allows_normal_game_cancel(caller, game, remote_sessions_active)) {
      tree.put("root.cancel", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put(
        "root.<xmlattr>.status_message",
        remote_sessions_active ?
          "Only the configured running-game owner may cancel this game while Remote Input or Remote Monitor is active" :
          "No running app is available to cancel"
      );
      return;
    }
    remote_session::clear_app_replacement_confirmation(request_client_identity.uuid);

    tree.put("root.cancel", 1);
    tree.put("root.<xmlattr>.status_code", 200);

    constexpr bool preserve_deferred_launch = false;
    if (remote_sessions_active && !preserve_deferred_launch) {
      // Quitting the game leaves Remote Monitor and Remote Input sessions attached, as the
      // Terminate control does.
      (void) rtsp_stream::disconnect_game_sessions(false);
      stream::session::release_terminated_game_displays();
      if (has_running_app) {
        proc::proc.terminate();
      }
    } else {
      rtsp_stream::terminate_sessions(preserve_deferred_launch);

      if (has_running_app && !preserve_deferred_launch) {
        proc::proc.terminate();
      }
    }
    // The config needs to be reverted regardless of whether "proc::proc.terminate()" was called or not.

  }

  void appasset(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto fg = util::fail_guard([&]() {
      response->write(SimpleWeb::StatusCode::server_error_internal_server_error);
      response->close_connection_after_response = true;
    });

    auto verified_client = get_verified_cert(request);

    if (!has_client_perm(verified_client, PERM::_all_actions)) {
      log_permission_denied("Get AppAsset"sv, "List applications"sv, verified_client);

      fg.disable();
      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    const auto appid = get_arg(args, "appid", "0");
    const auto appuuid = get_arg(args, "appuuid", "");
    const auto current_appid = proc::proc.running();
    const auto synthetic_control = remote_session::identify(util::from_view(appid), appuuid, current_appid, remote_configured_catalogue(proc::proc.get_apps()));
    auto app_ctx = synthetic_control == remote_session::control_e::none ?
      proc::proc.resolve_app(appid, appuuid) : std::nullopt;
    std::string app_image;
    if (app_ctx) {
      app_image = proc::validate_app_image_path(app_ctx->image_path);
    } else if (synthetic_control == remote_session::control_e::running_game) {
      if (const auto running_app = proc::proc.resolve_app(current_appid)) {
        app_image = proc::validate_app_image_path(running_app->image_path);
      }
    } else if (const auto artwork = remote_session::synthetic_artwork_filename(synthetic_control)) {
      app_image = (fs::path {SUNSHINE_ASSETS_DIR} / "remote-session" / std::string {*artwork}).string();
    } else {
      app_image = proc::proc.get_app_image((int) util::from_view(appid));
    }

    fg.disable();

    auto image = proc::read_validated_app_image(app_image);
    if (!image) image = proc::read_validated_app_image(DEFAULT_APP_IMAGE_PATH);
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/png");
    response->write(SimpleWeb::StatusCode::success_ok, image.value_or(std::string {}), headers);
    response->close_connection_after_response = true;
  }

  void getClipboard(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto verified_client = get_verified_cert(request);

    if (
      !has_client_perm(verified_client, PERM::_allow_view) || !has_client_perm(verified_client, PERM::clipboard_read)
    ) {
      log_permission_denied("Read Clipboard"sv, "Read clipboard"sv, verified_client);

      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    auto clipboard_type = get_arg(args, "type");
    if (clipboard_type != "text"sv) {
      BOOST_LOG(debug) << "Clipboard type [" << clipboard_type << "] is not supported!";

      response->write(SimpleWeb::StatusCode::client_error_bad_request);
      response->close_connection_after_response = true;
      return;
    }

    std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

    bool found = !connected_uuids.empty();

    if (found) {
      found = (std::find(connected_uuids.begin(), connected_uuids.end(), verified_client->uuid) != connected_uuids.end());
    }

    if (!found) {
      BOOST_LOG(debug) << "Client [" << verified_client->name << "] trying to get clipboard is not connected to a stream";

      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      response->close_connection_after_response = true;
      return;
    }

    std::string content = platf::get_clipboard();
    response->write(content);
    return;
  }

  void setClipboard(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto verified_client = get_verified_cert(request);

    if (
      !has_client_perm(verified_client, PERM::_allow_view) || !has_client_perm(verified_client, PERM::clipboard_set)
    ) {
      log_permission_denied("Write Clipboard"sv, "Set clipboard"sv, verified_client);

      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    auto args = request->parse_query_string();
    auto clipboard_type = get_arg(args, "type");
    if (clipboard_type != "text"sv) {
      BOOST_LOG(debug) << "Clipboard type [" << clipboard_type << "] is not supported!";

      response->write(SimpleWeb::StatusCode::client_error_bad_request);
      response->close_connection_after_response = true;
      return;
    }

    std::list<std::string> connected_uuids = rtsp_stream::get_all_session_uuids();

    bool found = !connected_uuids.empty();

    if (found) {
      found = (std::find(connected_uuids.begin(), connected_uuids.end(), verified_client->uuid) != connected_uuids.end());
    }

    if (!found) {
      BOOST_LOG(debug) << "Client [" << verified_client->name << "] trying to set clipboard is not connected to a stream";

      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      response->close_connection_after_response = true;
      return;
    }

    std::string content = request->content.string();

    bool success = platf::set_clipboard(content);

    if (!success) {
      BOOST_LOG(debug) << "Setting clipboard failed!";

      response->write(SimpleWeb::StatusCode::server_error_internal_server_error);
      response->close_connection_after_response = true;
    }

    response->write();
    return;
  }

  void setBitrate(resp_https_t response, req_https_t request, const verified_client_t &verified_client) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;
      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    if (!bitrate_policy::authorize(verified_client, tree, [](const std::string &message) {
          BOOST_LOG(warning) << message;
        })) {
      return;
    }

    auto args = request->parse_query_string();
    const auto bitrate = get_arg(args, "bitrate", "0");
    int requested = 0;
    const auto end = bitrate.data() + bitrate.size();
    const auto [parsed_end, parse_error] = std::from_chars(bitrate.data(), end, requested);
    if (parse_error != std::errc {} || parsed_end != end || requested <= 0) {
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing or invalid bitrate parameter");
      return;
    }

    const int host_max_kbps = config::video.max_bitrate;
    const int requested_kbps = host_max_kbps > 0 ? std::min(requested, host_max_kbps) : requested;
    const auto [updated, applied] = stream::set_bitrate_for_sessions(verified_client->uuid, requested_kbps);
    if (updated < 0) {
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Requested bitrate cannot fit the configured video pacing ceiling with FEC and packet headers");
      return;
    }
    if (updated <= 0) {
      BOOST_LOG(warning) << "Bitrate change requested by ["sv << verified_client->name << "] but no matching active session was found"sv;
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 404);
      tree.put("root.<xmlattr>.status_message", "No active session for this client");
      return;
    }

    if (applied != requested) {
      BOOST_LOG(info) << "Clamped requested bitrate "sv << requested << " kbps to "sv << applied << " kbps"sv;
    }
    BOOST_LOG(info) << "Client ["sv << verified_client->name << "] set runtime bitrate to "sv << applied << " kbps ("sv << updated << " session(s))"sv;
    tree.put("root.bitrate", applied);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void getAbrCapabilities(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto verified_client = get_verified_cert(request);
    if (!has_client_perm(verified_client, PERM::_allow_view)) {
      log_permission_denied("AbrCapabilities"sv, "View stream"sv, verified_client, true);
      response->write(SimpleWeb::StatusCode::client_error_unauthorized);
      response->close_connection_after_response = true;
      return;
    }

    // Server-side adaptive bitrate decisioning is not implemented. Reporting it unsupported makes
    // Foundation-compatible clients (e.g. Moonlight V+) drive their own local ABR controller, which
    // applies decisions through the runtime /bitrate endpoint above.
    const std::string body = R"({"supported":false,"version":1,"features":["runtime_bitrate"]})";
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    response->write(SimpleWeb::StatusCode::success_ok, body, headers);
    response->close_connection_after_response = true;
  }

  struct pyrowave_probe_state_t {
    resp_https_t response;
    std::size_t remaining;
  };

  void sendPyroWaveProbeChunk(const std::shared_ptr<pyrowave_probe_state_t> &state) {
    static const std::string chunk(1024U * 1024U, '\x5a');
    const auto bytes = std::min(state->remaining, chunk.size());
    state->response->write(chunk.data(), static_cast<std::streamsize>(bytes));
    state->remaining -= bytes;
    if (state->remaining > 0) {
      state->response->send([state](const auto &error) {
        if (!error) sendPyroWaveProbeChunk(state);
      });
    }
    // The response destructor sends the final buffered chunk.
  }

  void getPyroWaveBandwidthProbe(resp_https_t response, req_https_t request) {
    // Fixed-size download over the normal pinned, mutually authenticated HTTPS
    // connection. The client measures actual host-to-client transfer time.
    const auto verified_client = get_verified_cert(request);
    const auto identity = resolve_client_identity(request, verified_client);
    if (!verified_client || identity.uuid.empty()) {
      response->write(SimpleWeb::StatusCode::client_error_forbidden, "Paired client required");
      response->close_connection_after_response = true;
      return;
    }
    static std::mutex quota_mutex;
    static std::unordered_map<std::string, std::pair<std::chrono::steady_clock::time_point, unsigned>> quotas;
    {
      std::lock_guard lock {quota_mutex};
      auto &quota = quotas[identity.uuid];
      const auto now = std::chrono::steady_clock::now();
      if (quota.first == std::chrono::steady_clock::time_point {} || now - quota.first >= 1min) {
        quota = {now, 0};
      }
      if (quota.second >= 8) {
        response->write(SimpleWeb::StatusCode::client_error_too_many_requests, "Probe rate limit reached");
        response->close_connection_after_response = true;
        return;
      }
      ++quota.second;
    }
    constexpr std::size_t probe_bytes = 32U * 1024U * 1024U;
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/octet-stream");
    headers.emplace("Cache-Control", "no-store");
    headers.emplace("Content-Length", std::to_string(probe_bytes));
    response->write(SimpleWeb::StatusCode::success_ok, headers);
    response->close_connection_after_response = true;
    sendPyroWaveProbeChunk(std::make_shared<pyrowave_probe_state_t>(pyrowave_probe_state_t {response, probe_bytes}));
  }

  void getPyroWaveUdpProbe(resp_https_t response, req_https_t request) {
    const auto verified_client = get_verified_cert(request);
    const auto identity = resolve_client_identity(request, verified_client);
    if (!verified_client || identity.uuid.empty()) {
      response->write(SimpleWeb::StatusCode::client_error_forbidden, "Paired client required");
      response->close_connection_after_response = true;
      return;
    }
    auto lifecycle_lock = acquire_stream_start_lifecycle_lock();
    // One bounded probe at a time; never contend with a running stream.
    static std::mutex probe_mutex;
    std::unique_lock lock(probe_mutex, std::try_to_lock);
    if (!lock.owns_lock() || has_stream_session_activity()) {
      response->write(SimpleWeb::StatusCode::client_error_bad_request, "Stop streaming before testing bandwidth");
      return;
    }
    const auto args = request->parse_query_string();
    const auto parse = [&](const char *key) {
      const auto value = get_arg(args, key, "");
      if (value.empty() || value.size() > 7 || value.find_first_not_of("0123456789") != std::string::npos) return 0;
      return std::stoi(value);
    };
    const int kbps = parse("kbps"), port = parse("port"), packetsize = parse("packetsize");
    const auto token = get_arg(args, "token", "");
    const auto handshake = get_arg(args, "handshake", "0");
    // Optional frame-shaped schedule (PyroWaveUdpProbeBurstVersion 1). Both or
    // neither; the pace can never be below the average rate it must carry.
    const bool burst = !get_arg(args, "fps", "").empty() || !get_arg(args, "pacekbps", "").empty();
    const int fps = burst ? parse("fps") : 0, pace_kbps = burst ? parse("pacekbps") : 0;
    if (kbps < 5000 || kbps > 3000000 || port < 1024 || port > 65535 ||
        packetsize < 256 || packetsize > 1392 || token.size() != 32 ||
        token.find_first_not_of("0123456789abcdef") != std::string::npos ||
        (handshake != "0" && handshake != "1") ||
        (burst && (fps < 10 || fps > 500 || pace_kbps < kbps || pace_kbps > 9999999))) {
      response->write(SimpleWeb::StatusCode::client_error_bad_request, "Invalid UDP probe parameters");
      return;
    }
    bool announced = false;
    try {
      auto timer = platf::create_high_precision_timer();
      if (!timer || !*timer) throw std::runtime_error("Could not create the UDP pacing timer");
      const auto result = pyrowave::probe::send(request->local_endpoint().address(),
        {request->remote_endpoint().address(), static_cast<unsigned short>(port)}, kbps, packetsize, token,
        [&](auto due) {
          const auto now = std::chrono::steady_clock::now();
          if (due > now) timer->sleep_for(std::chrono::duration_cast<std::chrono::nanoseconds>(due - now));
        }, handshake == "1" ? std::function<void(unsigned short)>([&](unsigned short udp_port) {
            // Flush the paired HTTPS headers before awaiting the UDP token.
            // Connection-close framing leaves the XML body unfinished until
            // the handshake and the measured transfer have both completed.
            response->close_connection_after_response = true;
            SimpleWeb::CaseInsensitiveMultimap headers;
            headers.emplace("Content-Type", "application/xml");
            headers.emplace("Cache-Control", "no-store");
            headers.emplace("Connection", "close");
            headers.emplace("X-PyroWave-Udp-Port", std::to_string(udp_port));
            response->write(SimpleWeb::StatusCode::success_ok, headers);
            response->send();
            announced = true;
          }) : std::function<void(unsigned short)> {},
        pyrowave::probe::burst_t {fps, std::uint64_t(pace_kbps) * 1000});
      pt::ptree tree;
      tree.put("root.<xmlattr>.status_code", 200);
      tree.put("root.expected", result.expected);
      tree.put("root.sent", result.sent);
      tree.put("root.elapsedMs", result.elapsed_ms);
      tree.put("root.sendRetries", result.send_retries);
      tree.put("root.lastSendError", result.last_send_error);
      BOOST_LOG(info) << "PyroWave UDP probe: "sv << kbps << " kbps"sv
                      << (fps ? " as " + std::to_string(fps) + " FPS frames paced at " + std::to_string(pace_kbps) + " kbps" : std::string())
                      << ", sent "sv << result.sent << '/' << result.expected << " in "sv << result.elapsed_ms << " ms"sv
                      << ", "sv << result.send_retries << " packets retried after a full send buffer"sv
                      << (result.last_send_error ? ", last send error " + std::to_string(result.last_send_error) : std::string());
      std::ostringstream body;
      pt::write_xml(body, tree);
      if (announced) *response << body.str();
      else response->write(body.str());
    }
    catch (const std::exception &error) {
      BOOST_LOG(warning) << "PyroWave UDP probe failed: " << error.what();
      if (announced) {
        pt::ptree tree;
        tree.put("root.<xmlattr>.status_code", 500);
        tree.put("root.<xmlattr>.status_message", error.what());
        std::ostringstream body;
        pt::write_xml(body, tree);
        *response << body.str();
      }
      else response->write(SimpleWeb::StatusCode::server_error_internal_server_error, "UDP probe failed");
    }
  }

  void setup(const std::string &pkey, const std::string &cert) {
    conf_intern.pkey = pkey;
    conf_intern.servercert = cert;
  }

  void start() {
    platf::set_thread_name("nvhttp");
    // The listeners below can accept /launch as soon as they are started.
    // Install the concrete coordinator callbacks before exposing that route.
    register_remote_monitor_runtime();
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);

    auto port_http = net::map_port(PORT_HTTP);
    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);

    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];

    if (!clean_slate) {
      // Do not expose a newly generated uniqueid when durable pairing state is
      // unavailable, but do not exit either: that put the host in a service
      // restart loop and took the Web UI down with it. Keep the rest of the
      // host up and retry until the filesystem or profile issue is repaired.
      std::chrono::seconds retry_delay = 15s;
      while (!load_state()) {
        BOOST_LOG(error) << "Pairing and streaming are unavailable because durable pairing state could not be loaded; retrying in "sv
                         << retry_delay.count() << " seconds."sv;
        if (shutdown_event->view(retry_delay)) {
          return;
        }
        retry_delay = std::min<std::chrono::seconds>(retry_delay * 2, 5min);
      }
    } else {
      // FRESH_STATE is an explicit, non-persistent test/reset mode. It is the
      // only path allowed to operate without a durable state snapshot.
      authorization_state_ready.store(true, std::memory_order_release);
    }

    auto pkey = file_handler::read_file(config::nvhttp.pkey.c_str());
    auto cert = file_handler::read_file(config::nvhttp.cert.c_str());
    setup(pkey, cert);

    // resume doesn't always get the parameter "localAudioPlayMode"
    // launch will store it in host_audio
    bool host_audio {};

    https_server_t https_server {config::nvhttp.cert, config::nvhttp.pkey};
    http_server_t http_server;
    thread_pool_util::ThreadPool blocking_route_pool;
    blocking_route_pool.start(1);
    // Discovery routes are observation-only, so they must not queue behind the mutating
    // routes. A launch/resume/cancel handler can hold the lifecycle gate across unbounded
    // work, and on a single FIFO worker that made the host undiscoverable until restart.
    thread_pool_util::ThreadPool discovery_route_pool;
    discovery_route_pool.start(1);
    hardware_metrics::service_t metrics_service {[] {
      return platf::create_host_stats_provider();
    }};
    thread_pool_util::ThreadPool metrics_route_pool;
    metrics_route_pool.start(1);
    auto metrics_busy = std::make_shared<std::atomic_bool>(false);

    // Verify certificates after establishing connection
    https_server.verify = [](req_https_t req, SSL *ssl, pending_peer_factory_t pending_peer) {
      forget_tls_client_identity(req);

      crypto::x509_t x509_verify {
#if OPENSSL_VERSION_MAJOR >= 3
        SSL_get1_peer_certificate(ssl)
#else
      SSL_get_peer_certificate(ssl)
#endif
      };

      if (!x509_verify) {
        BOOST_LOG(info) << "unknown -- denied"sv;
        return false;
      }

      bool verified = false;
      auto fg = util::fail_guard([&]() {
        BOOST_LOG(verbose) << "TLS client certificate -- "sv << (verified ? "verified"sv : "denied"sv);
      });

      const char *err_str = nullptr;
      {
        std::lock_guard<std::mutex> lock(client_mutex);

        if (pending_cert_queue) {
          while (pending_cert_queue->peek()) {
            auto cert = pending_cert_queue->pop();
            if (!cert) {
              continue;
            }

            BOOST_LOG(verbose) << "Added pending client certificate."sv;

            const auto pem = crypto::pem(cert);
            auto named_it = std::find_if(
              client_root.named_devices.begin(),
              client_root.named_devices.end(),
              [&pem](const p_named_cert_t &named_cert) {
                return named_cert && named_cert->cert == pem;
              }
            );

            if (named_it != client_root.named_devices.end()) {
              cert_chain.add(*named_it);
            } else {
              BOOST_LOG(warning) << "Pending certificate not found in client registry."sv;
            }
          }
        }

        const auto result = tls_client_identities.authenticate_certificate(
          req, x509_verify, cert_chain, client_root.named_devices, std::move(pending_peer));
        err_str = result.error;

      }
      if (err_str) {
        BOOST_LOG(warning) << "SSL Verification error :: "sv << err_str;
        return verified;
      }

      verified = true;

      return true;
    };

    https_server.on_verify_failed = [](resp_https_t resp, req_https_t req) {
      pt::ptree tree;
      auto g = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        resp->write(data.str());
        resp->close_connection_after_response = true;
      });

      tree.put("root.<xmlattr>.status_code"s, 401);
      tree.put("root.<xmlattr>.query"s, req->path);
      tree.put("root.<xmlattr>.status_message"s, "The client is not authorized. Certificate verification failed."s);
    };

    auto run_on_blocking_pool = [](thread_pool_util::ThreadPool &pool, auto task) {
      pool.push([task = std::move(task)]() mutable {
        try {
          task();
        } catch (const std::exception &e) {
          BOOST_LOG(error) << "Blocking NVHTTP handler failed: " << e.what();
        } catch (...) {
          BOOST_LOG(error) << "Blocking NVHTTP handler failed with an unknown exception";
        }
      });
    };

    // Reserve before enqueueing, not on the FIFO worker: a GPU ioctl can
    // remain stuck in the kernel even after SIGKILL. Later requests must get
    // a response and must never execute stale mutations after a client timeout.
    auto mutation_admission = std::make_shared<single_flight::admission_t>();
    auto run_blocking_nvhttp = [&blocking_route_pool, run_on_blocking_pool, mutation_admission
    ](auto response, const char *operation, auto task, std::function<void(const dispatch::trace_event_t &)> trace_observer = {}) {
      auto submit = [&blocking_route_pool, run_on_blocking_pool](auto admitted) {
        run_on_blocking_pool(blocking_route_pool, std::move(admitted));
      };
      if (trace_observer) {
        dispatch::run_blocking(*mutation_admission, submit, std::move(response), operation, std::move(task), std::move(trace_observer));
      } else {
        dispatch::run_blocking(*mutation_admission, submit, std::move(response), operation, std::move(task));
      }
    };

    auto run_discovery_nvhttp = [&discovery_route_pool, run_on_blocking_pool](auto task) {
      run_on_blocking_pool(discovery_route_pool, std::move(task));
    };

    https_server.default_resource["GET"] = not_found<SunshineHTTPS>;
    https_server.default_resource["POST"] = not_found<SunshineHTTPS>;
    https_server.resource["^/serverinfo$"]["GET"] = [run_discovery_nvhttp](auto resp, auto req) {
      run_discovery_nvhttp([resp = std::move(resp), req = std::move(req)]() mutable {
        serverinfo<SunshineHTTPS>(std::move(resp), std::move(req));
      });
    };
    https_server.resource["^/api/hardware-metrics$"]["GET"] =
      [&metrics_service, &metrics_route_pool, metrics_busy, run_on_blocking_pool](auto resp, auto req) {
        const auto access = hardware_metrics_access(req);
        if (!access.enabled || !access.authenticated_viewer) {
          write_hardware_metrics(std::move(resp), {403, {{"error", access.enabled ? "An authenticated viewer is required" : "Hardware metrics are disabled"}}});
          return;
        }
        if (!hardware_metrics_has_running_video(req)) {
          write_hardware_metrics(std::move(resp), {409, {{"error", "An active video stream is required"}}});
          return;
        }
        if (metrics_busy->exchange(true)) {
          write_hardware_metrics(std::move(resp), {503, {{"error", "Hardware metrics are busy"}}});
          return;
        }
        run_on_blocking_pool(metrics_route_pool, [&metrics_service, metrics_busy, resp = std::move(resp), req = std::move(req)]() mutable {
          auto release = util::fail_guard([metrics_busy] {
            metrics_busy->store(false);
          });
          hardware_metrics_query(metrics_service, std::move(resp), std::move(req));
        });
      };
    https_server.resource["^/power-actions/v1$"]["GET"] = [run_discovery_nvhttp](auto response, auto request) {
      run_discovery_nvhttp([response, request] { get_power_action_capabilities(response, request); });
    };
    https_server.resource["^/power-actions/v1/sleep$"]["POST"] = [run_blocking_nvhttp](auto response, auto request) {
      run_blocking_nvhttp(response, "SleepAccepted", [response, request] { post_sleep(response, request); });
    };
    https_server.resource["^/pair/?$"]["GET"] = pair<SunshineHTTPS>;
    https_server.resource["^/pair/?$"]["POST"] = pair<SunshineHTTPS>;
    https_server.resource["^/unpair/?$"]["GET"] = unpair<SunshineHTTPS>;
    https_server.resource["^/unpair/?$"]["POST"] = unpair<SunshineHTTPS>;
    https_server.resource["^/applist$"]["GET"] = [run_discovery_nvhttp](auto resp, auto req) {
      run_discovery_nvhttp([resp = std::move(resp), req = std::move(req)]() mutable {
        applist(std::move(resp), std::move(req));
      });
    };
    https_server.resource["^/appasset$"]["GET"] = appasset;
    https_server.resource["^/launch$"]["GET"] = [&host_audio, run_blocking_nvhttp
    ](auto resp, auto req) {
      const auto trace_id = dispatch::next_trace_id();
      BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << " entered GET /launch route.";
      const auto trace_observer = [trace_id](const dispatch::trace_event_t &event) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(event.elapsed).count();
        BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id << ' '
                        << dispatch::trace_stage_name(event.stage)
                        << " elapsed_ms=" << elapsed;
      };
      auto task = [&host_audio, resp, req = std::move(req), trace_id]() mutable {
        const auto request_lock_started = std::chrono::steady_clock::now();
        // Preserve target request ordering before inspecting controls or taking the lifecycle gate.
        std::lock_guard launch_lock {launch_request_mutex};
        const auto request_lock_wait = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - request_lock_started
        )
                                         .count();
        BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id
                        << " acquired launch request mutex after " << request_lock_wait << " ms.";
        (void) proc::proc.running();
        const auto args = req->parse_query_string();
        const auto control = remote_session::identify(
          util::from_view(get_arg(args, "appid", "0")),
          get_arg(args, "appuuid", "")
        );
        const bool teardown_control =
          control == remote_session::control_e::disconnect_monitor ||
          control == remote_session::control_e::disconnect_input ||
          control == remote_session::control_e::terminate;
        if (teardown_control) {
          // Role/game teardown joins stream workers, which acquire this same
          // gate during their final cleanup. Let the teardown path acquire
          // lifecycle ownership itself rather than recursively locking it.
          BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id
                          << " using teardown-aware launch path; teardown owns lifecycle-gate acquisition.";
          const int current_appid = proc::proc.current_app_id();
          launch(host_audio, std::move(resp), std::move(req), current_appid, trace_id);
          return;
        }

        const auto lifecycle_wait_started = std::chrono::steady_clock::now();
        auto lifecycle_lock = acquire_stream_start_lifecycle_lock();
        const auto lifecycle_wait = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - lifecycle_wait_started
        )
                                      .count();
        BOOST_LOG(info) << "NVHTTP launch trace #" << trace_id
                        << " acquired stream lifecycle gate after " << lifecycle_wait << " ms.";
        const int current_appid = proc::proc.current_app_id();
        launch(host_audio, std::move(resp), std::move(req), current_appid, trace_id);
      };
      run_blocking_nvhttp(resp, "launch", std::move(task), trace_observer);
    };
    https_server.resource["^/resume$"]["GET"] = [&host_audio, run_blocking_nvhttp
    ](auto resp, auto req) {
      const auto trace_id = dispatch::next_trace_id();
      BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id << " entered GET /resume route.";
      const auto trace_observer = [trace_id](const dispatch::trace_event_t &event) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(event.elapsed).count();
        BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id << ' '
                        << dispatch::trace_stage_name(event.stage)
                        << " elapsed_ms=" << elapsed;
      };
      auto task = [&host_audio, resp, req = std::move(req), trace_id]() mutable {
        const auto request_lock_started = std::chrono::steady_clock::now();
        // Keep resume ordered with teardown and normal app transitions.
        std::lock_guard launch_lock {launch_request_mutex};
        const auto request_lock_wait = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - request_lock_started
        )
                                         .count();
        BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id
                        << " acquired launch request mutex after " << request_lock_wait << " ms.";
        (void) proc::proc.running();
        const auto lifecycle_wait_started = std::chrono::steady_clock::now();
        auto lifecycle_lock = acquire_stream_start_lifecycle_lock();
        const auto lifecycle_wait = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - lifecycle_wait_started
        )
                                      .count();
        BOOST_LOG(info) << "NVHTTP Resume trace #" << trace_id
                        << " acquired stream lifecycle gate after " << lifecycle_wait << " ms.";
        const int current_appid = proc::proc.current_app_id();
        resume(host_audio, std::move(resp), std::move(req), current_appid, true, false, trace_id);
      };
      run_blocking_nvhttp(resp, "resume", std::move(task), trace_observer);
    };
    https_server.resource["^/cancel$"]["GET"] = [run_blocking_nvhttp](auto resp, auto req) {
      run_blocking_nvhttp(resp, "cancel", [resp, req = std::move(req)]() mutable {
        std::lock_guard lock {launch_request_mutex};
        cancel(std::move(resp), std::move(req));
      });
    };
    https_server.resource["^/actions/clipboard$"]["GET"] = getClipboard;
    https_server.resource["^/actions/clipboard$"]["POST"] = setClipboard;
    https_server.resource["^/bitrate$"]["GET"] = [run_blocking_nvhttp](auto response, auto request) {
      bitrate_policy::run(
        response, request,
        [](const auto &req) { return get_verified_cert(req); },
        run_blocking_nvhttp,
        [](auto resp, auto req, const verified_client_t &client) {
          setBitrate(std::move(resp), std::move(req), client);
        },
        [request](const std::string &message) {
          print_req<SunshineHTTPS>(request);
          BOOST_LOG(warning) << message;
        }
      );
    };
    https_server.resource["^/api/abr/capabilities$"]["GET"] = getAbrCapabilities;
    https_server.resource["^/pyrowave-bandwidth-probe$"]["GET"] = getPyroWaveBandwidthProbe;
    https_server.resource["^/pyrowave-udp-probe$"]["GET"] = [run_blocking_nvhttp](auto resp, auto req) {
      run_blocking_nvhttp(resp, "pyrowaveprobe", [resp, req = std::move(req)]() mutable {
        getPyroWaveUdpProbe(std::move(resp), std::move(req));
      });
    };

    https_server.config.reuse_address = true;
    https_server.config.address = net::get_bind_address(address_family);
    https_server.config.port = port_https;

    http_server.default_resource["GET"] = not_found<SimpleWeb::HTTP>;
    http_server.default_resource["POST"] = not_found<SimpleWeb::HTTP>;
    http_server.resource["^/serverinfo$"]["GET"] = [run_discovery_nvhttp](auto resp, auto req) {
      run_discovery_nvhttp([resp = std::move(resp), req = std::move(req)]() mutable {
        serverinfo<SimpleWeb::HTTP>(std::move(resp), std::move(req));
      });
    };
    http_server.resource["^/pair/?$"]["GET"] = pair<SimpleWeb::HTTP>;
    http_server.resource["^/pair/?$"]["POST"] = pair<SimpleWeb::HTTP>;
    http_server.resource["^/unpair/?$"]["GET"] = unpair<SimpleWeb::HTTP>;
    http_server.resource["^/unpair/?$"]["POST"] = unpair<SimpleWeb::HTTP>;

    http_server.config.reuse_address = true;
    http_server.config.address = net::get_bind_address(address_family);
    http_server.config.port = port_http;

    auto accept_and_run = [&](auto *http_server) {
      try {
        std::string name = "nvhttp::" + std::to_string(http_server->config.port);
        platf::set_thread_name(name);
        http_server->start();
      } catch (boost::system::system_error &err) {
        // It's possible the exception gets thrown after calling http_server->stop() from a different thread
        if (shutdown_event->peek()) {
          return;
        }

        BOOST_LOG(fatal) << "Couldn't start http server on ports ["sv << port_https << ", "sv << port_https << "]: "sv << err.what();
        shutdown_event->raise(true);
        return;
      }
    };
    std::thread ssl {accept_and_run, &https_server};
    std::thread tcp {accept_and_run, &http_server};

    util::jthread pairing_expiry_worker([](util::stop_token stop_token) {
      platf::set_thread_name("pair_expiry");
      while (!stop_token.stop_requested()) {
        for (int interval = 0; interval < 10 && !stop_token.stop_requested(); ++interval) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (stop_token.stop_requested()) {
          break;
        }
        std::lock_guard pairing_lock {pairing_sessions_mutex};
        expire_pairing_sessions_locked(std::chrono::steady_clock::now());
      }
    });

    // VoidLink on an iPad connected by USB reaches the GameStream services through this tunnel.
    util::jthread usb_tunnel;
    if (config::nvhttp.usb_wired_streaming_enabled) {
      usb_stream_tunnel::options_t usb_options;
      usb_options.host_id = http::unique_id;
      usb_options.host_name = config::nvhttp.sunshine_name;
      usb_options.local_address = usb_stream_tunnel::loopback_target(config::sunshine.bind_address);
      usb_options.ports = {
        port_http,
        port_https,
        net::map_port(rtsp_stream::RTSP_SETUP_PORT),
        net::map_port(stream::VIDEO_STREAM_PORT),
        net::map_port(stream::CONTROL_PORT),
        net::map_port(stream::AUDIO_STREAM_PORT),
        // The microphone, when the host plays it into the virtual microphone (stream_mic).
        net::map_port(stream::MIC_STREAM_PORT),
      };
      usb_options.make_id = [] {
        return uuid_util::uuid_t::generate().string();
      };
      usb_tunnel = util::jthread {usb_stream_tunnel::run, std::move(usb_options)};
    }

    // Wait for any event
    shutdown_event->view();

    pairing_expiry_worker.request_stop();
    pairing_expiry_worker.join();
    if (usb_tunnel.joinable()) {
      usb_tunnel.request_stop();
      usb_tunnel.join();
    }

    {
      std::lock_guard pairing_lock {pairing_sessions_mutex};
      map_id_sess.clear();
    }
    https_server.stop();
    http_server.stop();

    ssl.join();
    tcp.join();
    blocking_route_pool.stop();
    blocking_route_pool.join();
    discovery_route_pool.stop();
    discovery_route_pool.join();
    metrics_route_pool.stop();
    metrics_route_pool.join();
    webrtc_stream::shutdown_all_sessions();
    rtsp_stream::terminate_sessions(false);
    remote_session::notify_monitor_shutdown();
    forget_all_remote_clients();
    remote_session::register_monitor_runtime_hooks({});
  }

  void revoke_paired_client_access(const std::string_view uuid) {
    // Revocation takes effect even if terminal already owns runtime teardown.
    forget_tls_client_identities_for_uuid(uuid);
    host_stream_control::activity_guard_t activity;
    if (!activity) return;
    // The caller has already disabled or removed the live pairing record.
    // Cross the launch/resume gate before scanning sessions so any handler
    // that copied the old identity either fails its final live recheck or has
    // published a pending session that the scan below will remove. Never hold
    // this gate across the potentially blocking stream joins.
    {
      auto admission_barrier = acquire_stream_start_lifecycle_lock();
    }
    (void) rtsp_stream::disconnect_client_sessions(std::string {uuid});
    unpair_remote_monitors(uuid);
  }


  std::string request_otp(const std::string &passphrase, const std::string &deviceName) {
    if (passphrase.size() < 4) {
      return "";
    }

    one_time_pin = crypto::rand_alphabet(4, "0123456789"sv);
    otp_passphrase = passphrase;
    otp_device_name = deviceName;
    otp_creation_time = std::chrono::steady_clock::now();

    return one_time_pin;
  }

  bool erase_all_clients() {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    if (!config::sunshine.flags[config::flag::FRESH_STATE] && !authorization_state_ready.load(std::memory_order_acquire)) return false;
    std::vector<p_named_cert_t> clients;
    {
      std::lock_guard layout_lock(display_layout_mutex);
      {
        std::lock_guard<std::mutex> lock(client_mutex);
        clients = std::move(client_root.named_devices);
        client_root = client_t {};
        cert_chain.clear();
      }
      remote_display_topology::instance().set_layout(nlohmann::json {});
    }
    clear_tls_client_identities();
    {
      auto admission_barrier = acquire_stream_start_lifecycle_lock();
    }
    for (const auto &client : clients) {
      if (!client) continue;
      (void) rtsp_stream::disconnect_client_sessions(client->uuid);
      unpair_remote_monitors(client->uuid);
    }
    return save_state();
  }

  void stop_session(stream::session_t &session, bool graceful) {
    if (graceful) {
      stream::session::graceful_stop(session);
    } else {
      stream::session::stop(session);
    }
  }

  bool find_and_stop_session(const std::string &uuid, bool graceful) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    auto session = rtsp_stream::find_session(uuid);
    if (session) {
      stop_session(*session, graceful);
      return true;
    }
    return false;
  }

  bool disconnect_client(const std::string &uuid) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    const bool release_monitors = config::video.remote_monitor_disconnect_on_client_disconnect;
    std::vector<std::uint64_t> monitor_generations;
    const auto disconnect = rtsp_stream::disconnect_client_sessions_with_result(uuid, true, [&] {
      // Capture retained and live ownership under the same lifecycle gate as
      // RTSP removal. Later launches must survive this disconnect.
      if (release_monitors) {
        for (const auto &monitor : remote_monitor_owners(uuid)) {
          monitor_generations.push_back(monitor.generation);
        }
      }
    });
    // The result is the pending-map removal linearization point. Never look
    // up the current Input owner here: a newer generation may have been
    // admitted after the RTSP critical section and must survive.
    std::vector<rtsp_stream::pending_policy::pending_owner_t> removed;
    for (std::size_t i = 0; i < disconnect.pending_roles.size(); ++i) {
      removed.push_back({
        .role = disconnect.pending_roles[i],
        .client_uuid = uuid,
        .generation = disconnect.pending_generations[i],
      });
    }
    for (const auto &owner : rtsp_stream::pending_policy::disconnect_input_owners_to_forget(removed)) {
      forget_remote_owner(owner.client_uuid, owner.role, owner.generation);
    }

    bool monitor_disconnected = false;
    if (!monitor_generations.empty()) {
      std::unique_lock lifecycle_lock {stream_lifecycle_mutex()};
      // Release retained owners and reservations canceled by this disconnect.
      // The captured generations exclude launches admitted after removal.
      for (const auto generation : monitor_generations) {
        monitor_disconnected = request_remote_monitor_release(uuid, generation, "Paired client disconnected") || monitor_disconnected;
      }
    }
    return disconnect.disconnected || monitor_disconnected;
  }

  bool has_client_uuid(std::string_view uuid) {
    std::lock_guard<std::mutex> lock(client_mutex);
    for (const auto &named_cert : client_root.named_devices) {
      if (named_cert->uuid == uuid) {
        return true;
      }
    }
    return false;
  }

  void apply_client_display_routing(rtsp_stream::launch_session_t &session, const std::string &uuid) {
    std::lock_guard<std::mutex> lock(client_mutex);
    for (const auto &named_cert : client_root.named_devices) {
      if (named_cert->uuid != uuid) {
        continue;
      }
      session.client_requests_virtual_display = named_cert->always_use_virtual_display;
      if (!named_cert->output_name_override.empty()) {
        session.output_name_override = named_cert->output_name_override;
      }
      session.virtual_display_mode_override = parse_virtual_display_mode_override(named_cert->virtual_display_mode_override);
      session.virtual_display_layout_override = parse_virtual_display_layout_override(named_cert->virtual_display_layout_override);
      return;
    }
  }

  std::unordered_map<std::string, std::string> get_client_config_overrides(const std::string &uuid) {
    std::lock_guard<std::mutex> lock(client_mutex);
    for (const auto &named_cert : client_root.named_devices) {
      if (named_cert->uuid == uuid) {
        auto overrides = named_cert->config_overrides;
        return overrides;
      }
    }
    return {};
  }

  void update_session_info(stream::session_t &session, const std::string &name, const crypto::PERM newPerm) {
    stream::session::update_device_info(session, name, newPerm);
  }

  bool find_and_udpate_session_info(const std::string &uuid, const std::string &name, const crypto::PERM newPerm) {
    bool updated = false;
    for (const auto &session : rtsp_stream::get_sessions_snapshot()) {
      if (stream::session::uuid(*session) == uuid) {
        update_session_info(*session, name, newPerm);
        updated = true;
      }
    }
    return updated;
  }

  bool update_device_info(
    const std::string &uuid,
    const std::string &name,
    const std::string &display_mode,
    const std::string &output_name_override,
    const bool always_use_virtual_display,
    const std::string &virtual_display_mode,
    const std::string &virtual_display_layout,
    std::optional<std::unordered_map<std::string, std::string>> config_overrides,
    const bool prefer_10bit_sdr,
    const std::optional<std::string> hdr_profile,
    const std::optional<bool> requested_resolution_only
  ) {
    if (uuid.empty()) {
      return false;
    }

    const auto trimmed_name = boost::algorithm::trim_copy(name);
    if (trimmed_name.size() > pairing_policy::max_paired_client_name_length) return false;
    if (is_placeholder_client_name(trimmed_name)) {
      BOOST_LOG(warning) << "Refusing to update paired client '" << uuid << "' to reserved name '" << trimmed_name << "'.";
      return false;
    }
    const auto trimmed_display_mode = boost::algorithm::trim_copy(display_mode);
    const auto trimmed_output_override = boost::algorithm::trim_copy(output_name_override);
    const auto trimmed_vd_mode = boost::algorithm::trim_copy(virtual_display_mode);
    const auto trimmed_vd_layout = boost::algorithm::trim_copy(virtual_display_layout);
    if (config_overrides) {
      std::unordered_map<std::string, std::string> normalized_overrides;
      config::merge_config_overrides(normalized_overrides, *config_overrides);
      config_overrides = std::move(normalized_overrides);
    }

    bool updated = false;
    {
      std::lock_guard<std::mutex> lock(client_mutex);
      for (auto &named_cert : client_root.named_devices) {

        if (named_cert->uuid != uuid) {
          continue;
        }

        named_cert->name = trimmed_name;
        named_cert->display_mode = trimmed_display_mode;
        named_cert->always_use_virtual_display = always_use_virtual_display;
        named_cert->output_name_override = always_use_virtual_display ? "" : trimmed_output_override;
        named_cert->virtual_display_mode_override = trimmed_vd_mode;
        named_cert->virtual_display_layout_override = trimmed_vd_layout;
        named_cert->prefer_10bit_sdr = prefer_10bit_sdr;
        if (requested_resolution_only) named_cert->requested_resolution_only = *requested_resolution_only;
        if (config_overrides) {
          named_cert->config_overrides = std::move(*config_overrides);
        }
        if (hdr_profile.has_value()) {
          named_cert->hdr_profile = boost::algorithm::trim_copy(*hdr_profile);

        }
        updated = true;
        break;
      }
    }

    if (updated) {
      save_state();
    }
    return updated;
  }

  bool set_client_enabled(std::string_view uuid, bool enabled) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    bool updated = false;
    bool previously_enabled = false;
    bool persisted = false;
    const bool fresh_state = config::sunshine.flags[config::flag::FRESH_STATE];
    if (!fresh_state && !authorization_state_ready.load(std::memory_order_acquire)) {
      BOOST_LOG(error) << "Refusing to change pairing authorization because durable state is unavailable."sv;
      return false;
    }
    if (!fresh_state) {
      statefile::migrate_recent_state_keys();
    }
    {
      std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
      std::lock_guard<std::mutex> client_lock(client_mutex);
      for (auto &named_cert : client_root.named_devices) {
        if (named_cert->uuid == uuid) {
          previously_enabled = named_cert->enabled;
          named_cert->enabled = enabled;
          updated = true;
          break;
        }
      }
      if (!updated) {
        return false;
      }

      persisted = fresh_state || save_state_snapshot_locked(client_root);
      if (!persisted && enabled && !previously_enabled) {
        for (auto &named_cert : client_root.named_devices) {
          if (named_cert->uuid == uuid) {
            named_cert->enabled = false;
            break;
          }
        }
      }
    }
    if (!enabled || (!persisted && !previously_enabled)) {
      revoke_paired_client_access(uuid);
    }
    return persisted;
  }

  bool set_client_sleep_allowed(std::string_view uuid, bool allowed) {
    const bool fresh_state = config::sunshine.flags[config::flag::FRESH_STATE];
    if (!fresh_state && !authorization_state_ready.load(std::memory_order_acquire)) return false;
    if (!fresh_state) statefile::migrate_recent_state_keys();
    std::lock_guard state_lock(statefile::state_mutex());
    std::lock_guard client_lock(client_mutex);
    for (auto &client : client_root.named_devices) {
      if (client->uuid != uuid) continue;
      const bool previous = client->allow_sleep;
      client->allow_sleep = allowed;
      const bool saved = fresh_state || save_state_snapshot_locked(client_root);
      // A failed grant cannot expand authority. A failed revocation remains
      // denied in this process and is reported as an unsuccessful save.
      if (!saved && allowed) client->allow_sleep = previous;
      return saved;
    }
    return false;
  }

  bool set_client_hdr_profile(const std::string &uuid, const std::string &hdr_profile) {
    if (uuid.empty()) {
      return false;
    }

    const auto trimmed_hdr_profile = boost::algorithm::trim_copy(hdr_profile);

    bool updated = false;
    {
      std::lock_guard<std::mutex> lock(client_mutex);
      for (auto &named_cert : client_root.named_devices) {

        if (named_cert->uuid != uuid) {
          continue;
        }

        named_cert->hdr_profile = trimmed_hdr_profile;
        updated = true;
        break;
      }
    }

    if (updated) {
      save_state();
    }
    return updated;

  }

  bool update_device_info(
    const std::string &uuid,
    const std::string &name,
    const std::string &display_mode,
    const std::string &output_name_override,
    const cmd_list_t &do_cmds,
    const cmd_list_t &undo_cmds,
    const crypto::PERM newPerm,
    const bool enable_legacy_ordering,
    const bool allow_client_commands,
    const bool always_use_virtual_display,
    const std::string &virtual_display_mode,
    const std::string &virtual_display_layout,
    const bool prefer_10bit_sdr
  ) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    if (name.size() > pairing_policy::max_paired_client_name_length) return false;
    const bool transient = config::sunshine.flags[config::flag::FRESH_STATE];
    if (!transient) statefile::migrate_recent_state_keys();
    bool persisted = false;
    std::optional<crypto::named_cert_t> previous;


    bool updated = false;
    {
      std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
      std::lock_guard<std::mutex> lock(client_mutex);
      for (auto &named_cert_p : client_root.named_devices) {
        if (named_cert_p->uuid == uuid) {
          previous = *named_cert_p;
          named_cert_p->name = name;
          named_cert_p->display_mode = display_mode;
          named_cert_p->output_name_override = output_name_override;
          named_cert_p->perm = newPerm;
          named_cert_p->do_cmds = do_cmds;
          named_cert_p->undo_cmds = undo_cmds;
          named_cert_p->enable_legacy_ordering = enable_legacy_ordering;
          named_cert_p->allow_client_commands = allow_client_commands;
          named_cert_p->always_use_virtual_display = always_use_virtual_display;
          named_cert_p->virtual_display_mode_override = virtual_display_mode;
          named_cert_p->virtual_display_layout_override = virtual_display_layout;
          named_cert_p->prefer_10bit_sdr = prefer_10bit_sdr;
          updated = true;
          persisted = transient || save_state_snapshot_locked(client_root);
          if (!persisted) {
            // Never expand authority after a failed save, but retain revocations.
            const auto restricted = previous->perm & newPerm;
            *named_cert_p = *previous;
            named_cert_p->perm = restricted;
          }
          break;
        }

      }
    }

    if (updated) {
      const auto effective = persisted ? newPerm : previous->perm & newPerm;
      find_and_udpate_session_info(uuid, persisted ? name : previous->name, effective);
      // Cross admission and remove pending as well as established streams on
      // any authority reduction, including reductions that leave other bits.
      if (!effective || (previous->perm & effective) != previous->perm) revoke_paired_client_access(uuid);
    }
    return updated && persisted;
  }

  // (Windows-only) display_helper_integration is included above

  bool unpair_client(const std::string_view uuid) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    if (!config::sunshine.flags[config::flag::FRESH_STATE] &&
        !authorization_state_ready.load(std::memory_order_acquire)) {
      BOOST_LOG(error) << "Refusing to remove pairing state because durable state is unavailable."sv;
      return false;
    }

    bool removed = false;

    bool empty = false;
    {
      std::lock_guard layout_lock(display_layout_mutex);
      std::unique_lock<std::mutex> lock(client_mutex);
      for (auto it = client_root.named_devices.begin(); it != client_root.named_devices.end();) {
        if ((*it)->uuid == uuid) {

          it = client_root.named_devices.erase(it);
          removed = true;
        } else {
          ++it;
        }
      }
      empty = client_root.named_devices.empty();
      if (removed) {
        nlohmann::json layout;
        try {
          layout = nlohmann::json::parse(client_root.remote_display_layout_json);
        } catch (...) {
          layout = nlohmann::json {};
        }
        layout = remote_display_topology::remove_client_from_layout(layout, std::string {uuid});
        client_root.remote_display_layout_json = layout.dump();
        cert_chain.clear();
        for (auto &client : client_root.named_devices) cert_chain.add(client);
        lock.unlock();
        remote_display_topology::instance().set_layout(std::move(layout));
      }
    }

    if (removed) {
      revoke_paired_client_access(uuid);

      if (empty) {
        proc::proc.terminate();
      }
    }

    return removed && save_state();
  }
}  // namespace nvhttp
