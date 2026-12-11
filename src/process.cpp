/**
 * @file src/process.cpp
 * @brief Definitions for the startup and shutdown of the apps started by a streaming Session.
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include "host_stream_control.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// lib includes
#include <boost/algorithm/string.hpp>
#include <boost/crc.hpp>
#include <boost/filesystem.hpp>
#include <boost/program_options/parsers.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/sha.h>

// local includes
#include "app_audio_termination.h"
#include "app_catalog_policy.h"
#include "app_framegen_config.h"
#include "audio.h"
#include "config.h"
#include "config_steam.h"
#include "config_virtual_display_layout.h"
#include "confighttp.h"
#include "crypto.h"
#include "deferred_action.h"
#include "display_device.h"
#include "file_clock.h"
#include "file_handler.h"
#include "globals.h"
#include "logging.h"
#include "platform/common.h"
#include "paused_app_monitor.h"
#include "builtin_virtual_display.h"
#include "session_display_policy.h"
#include "httpcommon.h"
#include "nvhttp.h"
#include "prep_command_lifetime.h"
#include "process.h"
#include "platform/macos/virtual_display.h"
// Header-only policy used by shared launch code; safe on every platform.
#include "tools/playnite_launcher/lossless_scaling_policy.h"
#include "remote_monitor_profile_policy.h"
#include "rtsp.h"
#include "shutdown_signal.h"
#include "state_storage.h"
#include "steam_integration.h"
#include "stream.h"
#include "system_tray.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"
#include "webrtc_stream.h"

namespace proc {
  using namespace std::literals;
  namespace pt = boost::property_tree;

  std::optional<ctx_t> resolve_app_from_snapshot(const std::vector<ctx_t> &apps, const std::string &appid, const std::string &appuuid);

  namespace {
    constexpr const char *LOSSLESS_PROFILE_RECOMMENDED = "recommended";
    constexpr const char *LOSSLESS_PROFILE_CUSTOM = "custom";
    constexpr int LOSSLESS_DEFAULT_FLOW_SCALE = 50;
    constexpr int LOSSLESS_DEFAULT_RESOLUTION_SCALE = 100;
    constexpr int LOSSLESS_MIN_FLOW_SCALE = 0;
    constexpr int LOSSLESS_MAX_FLOW_SCALE = 100;
    constexpr int LOSSLESS_MIN_RESOLUTION_SCALE = 10;
    constexpr int LOSSLESS_MAX_RESOLUTION_SCALE = 100;
    constexpr int LOSSLESS_SHARPNESS_MIN = 1;
    constexpr int LOSSLESS_SHARPNESS_MAX = 10;

    constexpr const char *ENV_LOSSLESS_PROFILE = "SUNSHINE_LOSSLESS_SCALING_ACTIVE_PROFILE";
    constexpr const char *ENV_LOSSLESS_ENABLED = "SUNSHINE_LOSSLESS_SCALING_ENABLED";
    constexpr const char *ENV_LOSSLESS_CAPTURE_API = "SUNSHINE_LOSSLESS_SCALING_CAPTURE_API";
    constexpr const char *ENV_LOSSLESS_QUEUE_TARGET = "SUNSHINE_LOSSLESS_SCALING_QUEUE_TARGET";
    constexpr const char *ENV_LOSSLESS_HDR = "SUNSHINE_LOSSLESS_SCALING_HDR";
    constexpr const char *ENV_LOSSLESS_FLOW_SCALE = "SUNSHINE_LOSSLESS_SCALING_FLOW_SCALE";
    constexpr const char *ENV_LOSSLESS_PERFORMANCE_MODE = "SUNSHINE_LOSSLESS_SCALING_PERFORMANCE_MODE";
    constexpr const char *ENV_LOSSLESS_RESOLUTION = "SUNSHINE_LOSSLESS_SCALING_RESOLUTION_SCALE";
    constexpr const char *ENV_LOSSLESS_FRAMEGEN_MODE = "SUNSHINE_LOSSLESS_SCALING_FRAMEGEN_MODE";
    constexpr const char *ENV_LOSSLESS_LSFG3_MODE = "SUNSHINE_LOSSLESS_SCALING_LSFG3_MODE";
    constexpr const char *ENV_LOSSLESS_SCALING_TYPE = "SUNSHINE_LOSSLESS_SCALING_SCALING_TYPE";
    constexpr const char *ENV_LOSSLESS_SHARPNESS = "SUNSHINE_LOSSLESS_SCALING_SHARPNESS";
    constexpr const char *ENV_LOSSLESS_LS1_SHARPNESS = "SUNSHINE_LOSSLESS_SCALING_LS1_SHARPNESS";
    constexpr const char *ENV_LOSSLESS_ANIME4K_TYPE = "SUNSHINE_LOSSLESS_SCALING_ANIME4K_TYPE";
    constexpr const char *ENV_LOSSLESS_ANIME4K_VRS = "SUNSHINE_LOSSLESS_SCALING_ANIME4K_VRS";
    constexpr const char *ENV_LOSSLESS_LAUNCH_DELAY = "SUNSHINE_LOSSLESS_SCALING_LAUNCH_DELAY";
    constexpr const char *ENV_LOSSLESS_LEGACY_AUTO_DETECT = "SUNSHINE_LOSSLESS_SCALING_LEGACY_AUTO_DETECT";

    std::string normalize_frame_generation_provider(const std::string &value) {
      std::string normalized;
      normalized.reserve(value.size());
      for (char ch : value) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
          normalized.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
      }
      if (normalized == "nvidia" || normalized == "smoothmotion" || normalized == "nvidiasmoothmotion") {
        return "nvidia-smooth-motion";
      }
      if (normalized == "game" || normalized == "gameprovided" || normalized == "gameprovider") {
        return "game-provided";
      }
      if (normalized == "lossless" || normalized == "losslessscaling") {
        return "lossless-scaling";
      }
      return "lossless-scaling";
    }

    struct lossless_profile_defaults_t {
      bool performance_mode;
      int flow_scale;
      int resolution_scale;
      std::string scaling_mode;
      int sharpening;
      std::string anime4k_size;
      bool anime4k_vrs;
    };

    const lossless_profile_defaults_t LOSSLESS_DEFAULTS_RECOMMENDED {
      true,
      LOSSLESS_DEFAULT_FLOW_SCALE,
      LOSSLESS_DEFAULT_RESOLUTION_SCALE,
      "off",
      5,
      "S",
      false,
    };

    const lossless_profile_defaults_t LOSSLESS_DEFAULTS_CUSTOM {
      false,
      LOSSLESS_DEFAULT_FLOW_SCALE,
      LOSSLESS_DEFAULT_RESOLUTION_SCALE,
      "off",
      5,
      "S",
      false,
    };

    const std::array<std::string, 11> &lossless_scaling_modes() {
      static const std::array<std::string, 11> modes {
        "off",
        "ls1",
        "fsr",
        "nis",
        "sgsr",
        "bcas",
        "anime4k",
        "xbr",
        "sharp-bilinear",
        "integer",
        "nearest"
      };
      return modes;
    }

    std::optional<std::string> normalize_scaling_mode(const std::string &value) {
      std::string lower = boost::algorithm::to_lower_copy(value);
      const auto &modes = lossless_scaling_modes();
      if (std::find(modes.begin(), modes.end(), lower) != modes.end()) {
        return lower;
      }
      return std::nullopt;
    }

    bool is_valid_env_key(const std::string &name) {
      if (name.empty()) {
        return false;
      }
      return name.find('=') == std::string::npos;
    }

    bool scaling_mode_requires_sharpening(const std::string &mode) {
      static const std::array<std::string, 4> sharpening_modes {"ls1", "fsr", "nis", "sgsr"};
      return std::find(sharpening_modes.begin(), sharpening_modes.end(), mode) != sharpening_modes.end();
    }

    bool scaling_mode_is_anime(const std::string &mode) {
      return mode == "anime4k";
    }

    std::optional<std::string> scaling_mode_to_lossless_value(const std::string &mode) {
      if (mode == "off") {
        return std::string("Off");
      }
      if (mode == "ls1") {
        return std::string("LS1");
      }
      if (mode == "fsr") {
        return std::string("FSR");
      }
      if (mode == "nis") {
        return std::string("NIS");
      }
      if (mode == "sgsr") {
        return std::string("SGSR");
      }
      if (mode == "bcas") {
        return std::string("BicubicCAS");
      }
      if (mode == "anime4k") {
        return std::string("Anime4k");
      }
      if (mode == "xbr") {
        return std::string("XBR");
      }
      if (mode == "sharp-bilinear") {
        return std::string("SharpBilinear");
      }
      if (mode == "integer") {
        return std::string("Integer");
      }
      if (mode == "nearest") {
        return std::string("Nearest");
      }
      return std::nullopt;
    }

    int clamp_sharpness(int value) {
      return std::clamp(value, LOSSLESS_SHARPNESS_MIN, LOSSLESS_SHARPNESS_MAX);
    }

    struct lossless_runtime_values_t {
      std::string profile;
      std::optional<bool> performance_mode;
      std::optional<int> flow_scale;
      std::optional<double> resolution_scale_factor;
      std::optional<std::string> capture_api;
      std::optional<int> queue_target;
      std::optional<bool> hdr_enabled;
      std::optional<std::string> frame_generation;
      std::optional<std::string> lsfg3_mode;
      std::optional<std::string> scaling_type;
      std::optional<int> sharpness;
      std::optional<int> ls1_sharpness;
      std::optional<std::string> anime4k_type;
      std::optional<bool> anime4k_vrs;
    };

    std::optional<bool> pt_get_optional_bool(const pt::ptree &node, const std::string &key) {
      auto child = node.get_child_optional(key);
      if (!child) {
        return std::nullopt;
      }
      try {
        return child->get_value<bool>();
      } catch (...) {
      }
      try {
        auto text = child->get_value<std::string>();
        if (text.empty()) {
          return std::nullopt;
        }
        if (boost::iequals(text, "true") || text == "1") {
          return true;
        }
        if (boost::iequals(text, "false") || text == "0") {
          return false;
        }
      } catch (...) {
      }
      return std::nullopt;
    }

    std::optional<int> pt_get_optional_int(const pt::ptree &node, const std::string &key) {
      auto child = node.get_child_optional(key);
      if (!child) {
        return std::nullopt;
      }
      try {
        return child->get_value<int>();
      } catch (...) {
      }
      try {
        auto text = child->get_value<std::string>();
        if (text.empty()) {
          return std::nullopt;
        }
        return std::stoi(text);
      } catch (...) {
      }
      return std::nullopt;
    }

  [[maybe_unused]] void populate_lossless_overrides(const pt::ptree &node, lossless_scaling_profile_overrides_t &target) {
    if (auto perf = pt_get_optional_bool(node, "performance-mode")) {
      target.performance_mode = *perf;
    }
    if (auto flow = pt_get_optional_int(node, "flow-scale")) {
      target.flow_scale = *flow;
    }
    if (auto res = pt_get_optional_int(node, "resolution-scale")) {
      target.resolution_scale = *res;
    }
    if (auto scaling = node.get_optional<std::string>("scaling-type")) {
      if (auto normalized = normalize_scaling_mode(*scaling)) {
        target.scaling_type = *normalized;
      }
    }
    if (auto sharp = pt_get_optional_int(node, "sharpening")) {
      target.sharpening = clamp_sharpness(*sharp);
    }
    if (auto anime = node.get_optional<std::string>("anime4k-size")) {
      std::string value = boost::algorithm::to_upper_copy(*anime);
      target.anime4k_size = std::move(value);
    }
    if (auto vrs = pt_get_optional_bool(node, "anime4k-vrs")) {
      target.anime4k_vrs = *vrs;
    }
  }

  void populate_lossless_overrides(const nlohmann::json &node, lossless_scaling_profile_overrides_t &target) {
    if (!node.is_object()) {
      return;
    }

    if (node.contains("performance-mode")) {
      target.performance_mode = util::get_non_string_json_value<bool>(node, "performance-mode", false);
    }
    if (node.contains("flow-scale")) {
      target.flow_scale = util::get_non_string_json_value<int>(node, "flow-scale", 0);
    }
    if (node.contains("resolution-scale")) {
      target.resolution_scale = util::get_non_string_json_value<int>(node, "resolution-scale", 0);
    }
    if (auto it = node.find("scaling-type"); it != node.end() && it->is_string()) {
      target.scaling_type = it->get<std::string>();
    }
    if (node.contains("sharpening")) {
      target.sharpening = util::get_non_string_json_value<int>(node, "sharpening", 0);
    }
    if (auto it = node.find("anime4k-size"); it != node.end() && it->is_string()) {
      target.anime4k_size = it->get<std::string>();
    }
    if (node.contains("anime4k-vrs")) {
      target.anime4k_vrs = util::get_non_string_json_value<bool>(node, "anime4k-vrs", false);
    }
  }

    lossless_runtime_values_t compute_lossless_runtime(const ctx_t &ctx, bool frame_gen_enabled) {
      lossless_runtime_values_t result;
      const lossless_profile_defaults_t &defaults = boost::iequals(ctx.lossless_scaling_profile, LOSSLESS_PROFILE_RECOMMENDED) ?
                                                      LOSSLESS_DEFAULTS_RECOMMENDED :
                                                      LOSSLESS_DEFAULTS_CUSTOM;

      const lossless_scaling_profile_overrides_t &overrides = boost::iequals(ctx.lossless_scaling_profile, LOSSLESS_PROFILE_RECOMMENDED) ?
                                                                ctx.lossless_scaling_recommended :
                                                                ctx.lossless_scaling_custom;

      if (boost::iequals(ctx.lossless_scaling_profile, LOSSLESS_PROFILE_RECOMMENDED)) {
        result.profile = LOSSLESS_PROFILE_RECOMMENDED;
        result.capture_api = "WGC";
        result.queue_target = 0;
        result.hdr_enabled = true;
        if (frame_gen_enabled) {
          result.frame_generation = "LSFG3";
          result.lsfg3_mode = "ADAPTIVE";
        }
      } else {
        result.profile = LOSSLESS_PROFILE_CUSTOM;
        if (frame_gen_enabled) {
          result.frame_generation = "LSFG3";
        }
      }

      bool performance_mode = overrides.performance_mode.value_or(defaults.performance_mode);
      result.performance_mode = performance_mode;

      int flow_scale = overrides.flow_scale.value_or(defaults.flow_scale);
      flow_scale = std::clamp(flow_scale, LOSSLESS_MIN_FLOW_SCALE, LOSSLESS_MAX_FLOW_SCALE);
      result.flow_scale = flow_scale;

      std::string scaling_mode = overrides.scaling_type.has_value() ? *overrides.scaling_type : defaults.scaling_mode;
      auto normalized_mode = normalize_scaling_mode(scaling_mode);
      if (!normalized_mode) {
        normalized_mode = defaults.scaling_mode;
      }

      // Only apply resolution scaling if scaling type is not 'off'
      if (*normalized_mode != "off") {
        int resolution_scale = overrides.resolution_scale.value_or(defaults.resolution_scale);
        resolution_scale = std::clamp(resolution_scale, LOSSLESS_MIN_RESOLUTION_SCALE, LOSSLESS_MAX_RESOLUTION_SCALE);
        double factor = 100.0 / static_cast<double>(resolution_scale);
        factor = std::clamp(factor, 1.0, 10.0);
        factor = std::round(factor * 100.0) / 100.0;
        result.resolution_scale_factor = factor;
      } else {
        // When scaling is off, use unity scale factor to disable custom scaling
        result.resolution_scale_factor = 1.0;
      }

      if (auto mapped = scaling_mode_to_lossless_value(*normalized_mode)) {
        result.scaling_type = *mapped;
      }

      if (scaling_mode_requires_sharpening(*normalized_mode)) {
        int sharpness = overrides.sharpening.value_or(defaults.sharpening);
        sharpness = clamp_sharpness(sharpness);
        result.sharpness = sharpness;
        if (*normalized_mode == "ls1") {
          result.ls1_sharpness = sharpness;
        }
      }

      if (scaling_mode_is_anime(*normalized_mode)) {
        std::string anime_type = overrides.anime4k_size.has_value() ? *overrides.anime4k_size : defaults.anime4k_size;
        boost::algorithm::to_upper(anime_type);
        result.anime4k_type = anime_type;
        bool vrs = overrides.anime4k_vrs.value_or(defaults.anime4k_vrs);
        result.anime4k_vrs = vrs;
      }

      return result;
    }

  }  // namespace

  proc_t proc;

  int input_only_app_id = -1;
  std::string input_only_app_id_str;
  int terminate_app_id = -1;
  std::string terminate_app_id_str;

  // Custom move operations to allow global proc replacement if ever needed
  proc_t::proc_t(proc_t &&other) noexcept:
      _app_id(other._app_id.load(std::memory_order_acquire)),
      _env(std::move(other._env)),
      _pending_catalog_environment(std::move(other._pending_catalog_environment)),
      _stream_owned_environment_keys(std::move(other._stream_owned_environment_keys)),
      _apps(std::move(other._apps)),
      _app(std::move(other._app)),
      _app_launch_time(other._app_launch_time),
      _active_client_uuid(std::move(other._active_client_uuid)),
      _active_client_vdd_identity_token(other._active_client_vdd_identity_token),
      placebo(other.placebo),
      _app_focus(std::move(other._app_focus)),
      _steam_big_picture(std::move(other._steam_big_picture)),
      _steam_tracker(std::move(other._steam_tracker)),
      _steam_process_controller(std::move(other._steam_process_controller)),
      _steam_tracking_active(other._steam_tracking_active),
      _steam_tracking_associated(other._steam_tracking_associated),
      _steam_tracking_deadline(other._steam_tracking_deadline),
      _steam_last_tracking_poll(other._steam_last_tracking_poll),
      _process(std::move(other._process)),
      _process_group(std::move(other._process_group)),
      _pipe(std::move(other._pipe)),
      _app_prep_it(other._app_prep_it),
      _app_prep_begin(other._app_prep_begin)
  {
  }

  proc_t &proc_t::operator=(proc_t &&other) noexcept {
    if (this != &other) {
      std::scoped_lock lk(_apps_mutex, other._apps_mutex);
      catalog::move_state(catalog_state(), other.catalog_state());
      _app_launch_time = other._app_launch_time;
      _active_client_uuid = std::move(other._active_client_uuid);
      _active_client_vdd_identity_token = other._active_client_vdd_identity_token;
      placebo = other.placebo;
      _app_focus = std::move(other._app_focus);
      _steam_big_picture = std::move(other._steam_big_picture);
      _steam_tracker = std::move(other._steam_tracker);
      _steam_process_controller = std::move(other._steam_process_controller);
      _steam_tracking_active = other._steam_tracking_active;
      _steam_tracking_associated = other._steam_tracking_associated;
      _steam_tracking_deadline = other._steam_tracking_deadline;
      _steam_last_tracking_poll = other._steam_last_tracking_poll;
      _process = std::move(other._process);
      _process_group = std::move(other._process_group);
      _pipe = std::move(other._pipe);
      _app_prep_it = other._app_prep_it;
      _app_prep_begin = other._app_prep_begin;
    }
    return *this;
  }

  class deinit_t: public platf::deinit_t {
  public:
    deinit_t() {
    }

    ~deinit_t() {
      paused_app_monitor_.stop();
      proc.terminate();
    }

  private:
    paused_app_monitor_t paused_app_monitor_ {
      [] {
        try {
          proc.poll_paused_app();
        } catch (const std::exception &e) {
          BOOST_LOG(error) << "Paused app monitor: liveness check failed: " << e.what();
        } catch (...) {
          BOOST_LOG(error) << "Paused app monitor: liveness check failed.";
        }
      },
      3s,
    };
  };

  std::unique_ptr<platf::deinit_t> init() {
    return std::make_unique<deinit_t>();
  }

  void terminate_process_group(bp::child &proc, bp::group &group, std::chrono::seconds exit_timeout) {
    if (group.valid() && platf::process_group_running((std::uintptr_t) group.native_handle())) {
      if (exit_timeout.count() > 0) {
        // Request processes in the group to exit gracefully
        if (platf::request_process_group_exit((std::uintptr_t) group.native_handle())) {
          // If the request was successful, wait for a little while for them to exit.
          BOOST_LOG(info) << "Successfully requested the app to exit. Waiting up to "sv << exit_timeout.count() << " seconds for it to close."sv;

          // group::wait_for() and similar functions are broken and deprecated, so we use a simple polling loop
          while (platf::process_group_running((std::uintptr_t) group.native_handle()) && (--exit_timeout).count() >= 0) {
            std::this_thread::sleep_for(1s);
          }

          if (exit_timeout.count() < 0) {
            BOOST_LOG(warning) << "App did not fully exit within the timeout. Terminating the app's remaining processes."sv;
          } else {
            BOOST_LOG(info) << "All app processes have successfully exited."sv;
          }
        } else {
          BOOST_LOG(info) << "App did not respond to a graceful termination request. Forcefully terminating the app's processes."sv;
        }
      } else {
        BOOST_LOG(info) << "No graceful exit timeout was specified for this app. Forcefully terminating the app's processes."sv;
      }

      // We always call terminate() even if we waited successfully for all processes above.
      // This ensures the process group state is consistent with the OS in boost.
      std::error_code ec;
      group.terminate(ec);
      group.detach();
    }

    if (proc.valid()) {
      // avoid zombie process
      proc.detach();
    }
  }

  boost::filesystem::path find_working_directory(const std::string &cmd, const bp::environment &env [[maybe_unused]]) {
    // Parse the raw command string into parts to get the actual command portion
    auto parts = boost::program_options::split_unix(cmd);
    if (parts.empty()) {
      BOOST_LOG(error) << "Unable to parse command: "sv << cmd;
      return boost::filesystem::path();
    }

    BOOST_LOG(debug) << "Parsed target ["sv << parts.at(0) << "] from command ["sv << cmd << ']';

    // If the target is a URL, don't parse any further here
    if (parts.at(0).find("://") != std::string::npos) {
      return boost::filesystem::path();
    }

    // If the cmd path is not an absolute path, resolve it using our PATH variable
    boost::filesystem::path cmd_path(parts.at(0));
    if (!cmd_path.is_absolute()) {
      auto resolved = bp::search_path(parts.at(0));
      cmd_path = boost::filesystem::path(resolved.string());
      if (cmd_path.empty()) {
        BOOST_LOG(error) << "Unable to find executable ["sv << parts.at(0) << "]. Is it in your PATH?"sv;
        return boost::filesystem::path();
      }
    }

    BOOST_LOG(debug) << "Resolved target ["sv << parts.at(0) << "] to path ["sv << cmd_path << ']';

    // Now that we have a complete path, we can just use parent_path()
    return cmd_path.parent_path();
  }

  void proc_t::launch_input_only() {
    _app_id = input_only_app_id;
    _app_name = "Remote Input";
    _app.uuid = REMOTE_INPUT_UUID;
    _app.terminate_on_pause = true;
    allow_client_commands = false;
    placebo = true;

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    system_tray::update_tray_playing(_app_name);
#endif
  }
  int proc_t::execute(const ctx_t &app, std::shared_ptr<rtsp_stream::launch_session_t> launch_session, bool config_read_gate_held) {
    // Callers serialize app changes with lifecycle. Admission never waits, so
    // a lifecycle-held caller can reject terminal cleanup without lock inversion.
    // New startup is refused even from terminal-owned nested cleanup; an execute
    // admitted before closure keeps its owner through startup and cleanup tails.
    host_stream_control::start_guard_t admission {host_stream_control::request_ticket()};
    if (!admission) return 503;
    // Reject before process/display state changes; Monitor profiles are
    // admitted only by the authenticated paired-client role path.
    if (app.remote_monitor_profile) {
      BOOST_LOG(error) << "Remote Monitor profiles require the paired-client Monitor launch path.";
      return 400;
    }
    catalog::prepare_launch(catalog_state(), [&]() {
      if (_app_id == input_only_app_id) {
        terminate(false, false, false, true, config_read_gate_held);
        std::this_thread::sleep_for(1s);
      } else {
        // Ensure starting from a clean slate
        const bool skip_display_revert = launch_session &&
                                        (launch_session->display_config_preapplied || launch_session->display_config_preapply_attempted);
        terminate(false, false, skip_display_revert, true, config_read_gate_held);
      }
    });

    _app = app;
    _app_id = util::from_view(app.id);
    audio::app_started();
    _app_name = app.name;
    _launch_session = launch_session;
    _active_client_uuid = launch_session ? launch_session->client_uuid : std::string();
    _active_client_vdd_identity_token = launch_session ? launch_session->normal_vdd_identity_token : 0;
    allow_client_commands = app.allow_client_commands;
    launch_session->gen1_framegen_fix = _app.gen1_framegen_fix;
    launch_session->gen2_framegen_fix = _app.gen2_framegen_fix;
    launch_session->frame_generation_enabled = _app.frame_generation_enabled;
    launch_session->lossless_scaling_framegen = _app.lossless_scaling_framegen;
    launch_session->lossless_scaling_target_fps = _app.lossless_scaling_target_fps;
    launch_session->lossless_scaling_rtss_limit = _app.lossless_scaling_rtss_limit;
    launch_session->frame_generation_provider = _app.frame_generation_provider;
    // Web UI launches do not resolve the app through make_launch_session().
    // Carry app display policy into the session here so every launch path makes
    // the same physical-versus-virtual decision before creating a display.
    if (_app.output_name_override && !launch_session->capture_display_recovery) {
      launch_session->output_name_override = _app.output_name_override;
    }
    if (!launch_session->virtual_display_mode_override && _app.virtual_display_mode_override) {
      launch_session->virtual_display_mode_override = _app.virtual_display_mode_override;
    }
    if (!launch_session->dd_config_option_override && _app.dd_config_option_override) {
      launch_session->dd_config_option_override = _app.dd_config_option_override;
    }
    std::optional<double> effective_lossless_target = launch_session->lossless_scaling_target_fps;
    if (
      (!effective_lossless_target || *effective_lossless_target <= 0) &&
      launch_session->fps > 0
    ) {
      effective_lossless_target = (double) launch_session->fps / 1000.0;
    }
    launch_session->lossless_scaling_target_fps = effective_lossless_target;

    std::optional<int> effective_lossless_rtss = launch_session->lossless_scaling_rtss_limit;
    if (
      (!effective_lossless_rtss || *effective_lossless_rtss <= 0) &&
      effective_lossless_target && *effective_lossless_target > 0
    ) {
      int computed_limit = (int) std::lround(*effective_lossless_target * 0.5);
      if (computed_limit > 0) {
        effective_lossless_rtss = computed_limit;
      } else {
        effective_lossless_rtss.reset();
      }
    }
    launch_session->lossless_scaling_rtss_limit = effective_lossless_rtss;

    _app_prep_begin = std::begin(_app.prep_cmds);
    _app_prep_it = _app_prep_begin;

    const bool has_resolution_override = launch_session->resolution_override.has_value();
    uint32_t client_width = has_resolution_override ?
                              static_cast<uint32_t>(launch_session->resolution_override->width) :
                              (launch_session->width ? launch_session->width : 1920);
    uint32_t client_height = has_resolution_override ?
                               static_cast<uint32_t>(launch_session->resolution_override->height) :
                               (launch_session->height ? launch_session->height : 1080);

    uint32_t render_width = client_width;
    uint32_t render_height = client_height;

    int scale_factor = launch_session->scale_factor;
    if (_app.scale_factor != 100) {
      scale_factor = _app.scale_factor;
    }

    if (scale_factor <= 0) {
      scale_factor = 100;
    }

    if (!has_resolution_override && scale_factor != 100) {
      render_width *= ((float) scale_factor / 100);
      render_height *= ((float) scale_factor / 100);

      // Chop the last bit to ensure the scaled resolution is even numbered
      // Most odd resolutions won't work well
      render_width &= ~1;
      render_height &= ~1;
    }

    launch_session->width = render_width;
    launch_session->height = render_height;

    this->initial_display = config::video.output_name;

    if (!app.gamepad.empty()) {
      _saved_input_config = std::make_shared<config::input_t>(config::input);
      if (app.gamepad == "disabled") {
        config::input.controller = false;
      } else {
        config::input.controller = true;
        config::input.gamepad = app.gamepad;
      }
    }

    std::string fps_str;
    char fps_buf[8];
    snprintf(fps_buf, sizeof(fps_buf), "%.3f", (float) launch_session->fps / 1000.0f);
    fps_str = fps_buf;
    const std::string fps_scaled_str = std::to_string(launch_session->fps);

    // Add Stream-specific environment variables
    // Sunshine Compatibility
    _env["SUNSHINE_APP_ID"] = _app.id;
    _env["SUNSHINE_APP_NAME"] = _app.name;
    _env["SUNSHINE_CLIENT_NAME"] = launch_session->client_name;
    _env["SUNSHINE_CLIENT_WIDTH"] = std::to_string(render_width);
    _env["SUNSHINE_CLIENT_HEIGHT"] = std::to_string(render_height);
    _env["SUNSHINE_CLIENT_FPS"] = config::sunshine.envvar_compatibility_mode ? std::to_string(std::round((float) launch_session->fps / 1000.0f)) : fps_str;
    const bool stream_hdr = rtsp_stream::effective_hdr_requested(*launch_session);
    _env["SUNSHINE_CLIENT_HDR"] = stream_hdr ? "true" : "false";
    _env["SUNSHINE_CLIENT_GCMAP"] = std::to_string(launch_session->gcmap);
    _env["SUNSHINE_CLIENT_HOST_AUDIO"] = launch_session->host_audio ? "true" : "false";
    _env["SUNSHINE_CLIENT_ENABLE_SOPS"] = launch_session->enable_sops ? "true" : "false";

    _env["APOLLO_APP_ID"] = _app.id;
    _env["APOLLO_APP_NAME"] = _app.name;
    _env["APOLLO_APP_UUID"] = _app.uuid;
    _env["APOLLO_APP_STATUS"] = "STARTING";
    _env["APOLLO_CLIENT_UUID"] = !launch_session->client_uuid.empty() ? launch_session->client_uuid : launch_session->unique_id;
    _env["APOLLO_CLIENT_NAME"] = launch_session->device_name;
    _env["APOLLO_CLIENT_WIDTH"] = std::to_string(render_width);
    _env["APOLLO_CLIENT_HEIGHT"] = std::to_string(render_height);
    _env["APOLLO_CLIENT_RENDER_WIDTH"] = std::to_string(launch_session->width);
    _env["APOLLO_CLIENT_RENDER_HEIGHT"] = std::to_string(launch_session->height);
    _env["APOLLO_CLIENT_SCALE_FACTOR"] = std::to_string(scale_factor);
    _env["APOLLO_CLIENT_FPS"] = fps_scaled_str;
    _env["APOLLO_CLIENT_HDR"] = rtsp_stream::effective_hdr_requested(*launch_session) ? "true" : "false";
    _env["APOLLO_CLIENT_GCMAP"] = std::to_string(launch_session->gcmap);
    _env["APOLLO_CLIENT_HOST_AUDIO"] = launch_session->host_audio ? "true" : "false";
    _env["APOLLO_CLIENT_ENABLE_SOPS"] = launch_session->enable_sops ? "true" : "false";

    int channelCount = launch_session->surround_info & 65535;
    switch (channelCount) {
      case 2:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "2.0";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "2.0";
        break;
      case 6:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "5.1";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "5.1";
        break;
      case 8:
        _env["SUNSHINE_CLIENT_AUDIO_CONFIGURATION"] = "7.1";
        _env["APOLLO_CLIENT_AUDIO_CONFIGURATION"] = "7.1";
        break;
    }
    _env["SUNSHINE_CLIENT_AUDIO_SURROUND_PARAMS"] = launch_session->surround_params;
    _env["APOLLO_CLIENT_AUDIO_SURROUND_PARAMS"] = launch_session->surround_params;

    try {
      _env["SUNSHINE_LOSSLESS_SCALING_EXE"] = config::lossless_scaling.exe_path;
    } catch (...) {
      _env["SUNSHINE_LOSSLESS_SCALING_EXE"] = "";
    }

    auto clear_lossless_runtime_env = [&]() {
      _env[ENV_LOSSLESS_ENABLED] = "";
      _env[ENV_LOSSLESS_PROFILE] = "";
      _env[ENV_LOSSLESS_CAPTURE_API] = "";
      _env[ENV_LOSSLESS_QUEUE_TARGET] = "";
      _env[ENV_LOSSLESS_HDR] = "";
      _env[ENV_LOSSLESS_FLOW_SCALE] = "";
      _env[ENV_LOSSLESS_PERFORMANCE_MODE] = "";
      _env[ENV_LOSSLESS_RESOLUTION] = "";
      _env[ENV_LOSSLESS_FRAMEGEN_MODE] = "";
      _env[ENV_LOSSLESS_LSFG3_MODE] = "";
      _env[ENV_LOSSLESS_SCALING_TYPE] = "";
      _env[ENV_LOSSLESS_SHARPNESS] = "";
      _env[ENV_LOSSLESS_LS1_SHARPNESS] = "";
      _env[ENV_LOSSLESS_ANIME4K_TYPE] = "";
      _env[ENV_LOSSLESS_ANIME4K_VRS] = "";
      _env[ENV_LOSSLESS_LAUNCH_DELAY] = "";
      _env[ENV_LOSSLESS_LEGACY_AUTO_DETECT] = "";
    };

    const bool lossless_scaling_enabled = _app.lossless_scaling_enabled || _app.lossless_scaling_framegen;
    _env["SUNSHINE_FRAME_GENERATION_PROVIDER"] =
      _app.frame_generation_enabled ? _app.frame_generation_provider : "";

    const bool using_lossless_provider = _app.lossless_scaling_framegen &&
                                         boost::iequals(_app.frame_generation_provider, "lossless-scaling");
    if (lossless_scaling_enabled) {
      _env[ENV_LOSSLESS_ENABLED] = "1";
      _env["SUNSHINE_LOSSLESS_SCALING_FRAMEGEN"] = _app.lossless_scaling_framegen ? "1" : "";
      if (using_lossless_provider && effective_lossless_target) {
        _env["SUNSHINE_LOSSLESS_SCALING_TARGET_FPS"] = std::to_string(*effective_lossless_target);
      } else {
        _env["SUNSHINE_LOSSLESS_SCALING_TARGET_FPS"] = "";
      }
      if (using_lossless_provider && effective_lossless_rtss) {
        _env["SUNSHINE_LOSSLESS_SCALING_RTSS_LIMIT"] = std::to_string(*effective_lossless_rtss);
      } else {
        _env["SUNSHINE_LOSSLESS_SCALING_RTSS_LIMIT"] = "";
      }

      const bool wants_lossless_framegen = using_lossless_provider;
      auto runtime = compute_lossless_runtime(_app, wants_lossless_framegen);
      if (rtsp_stream::rtx_hdr_conversion_requested(*launch_session, config::video)) {
        runtime.hdr_enabled = false;
        BOOST_LOG(info) << "Lossless Scaling: disabling HDR support because RTX HDR conversion is active.";
      }

      auto set_string = [&](const char *key, const std::optional<std::string> &value) {
        if (value && !value->empty()) {
          _env[key] = *value;
        } else {
          _env[key] = "";
        }
      };
      auto set_int = [&](const char *key, const std::optional<int> &value) {
        if (value.has_value()) {
          _env[key] = std::to_string(*value);
        } else {
          _env[key] = "";
        }
      };
      auto set_double = [&](const char *key, const std::optional<double> &value) {
        if (value.has_value()) {
          std::ostringstream stream;
          stream.setf(std::ios::fixed);
          stream << std::setprecision(2) << *value;
          _env[key] = stream.str();
        } else {
          _env[key] = "";
        }
      };
      auto set_bool = [&](const char *key, const std::optional<bool> &value) {
        if (value.has_value()) {
          _env[key] = *value ? "1" : "0";
        } else {
          _env[key] = "";
        }
      };

      _env[ENV_LOSSLESS_PROFILE] = runtime.profile;
      set_string(ENV_LOSSLESS_CAPTURE_API, runtime.capture_api);
      set_int(ENV_LOSSLESS_QUEUE_TARGET, runtime.queue_target);
      set_bool(ENV_LOSSLESS_HDR, runtime.hdr_enabled);
      set_int(ENV_LOSSLESS_FLOW_SCALE, runtime.flow_scale);
      set_bool(ENV_LOSSLESS_PERFORMANCE_MODE, runtime.performance_mode);
      set_double(ENV_LOSSLESS_RESOLUTION, runtime.resolution_scale_factor);
      set_string(ENV_LOSSLESS_FRAMEGEN_MODE, runtime.frame_generation);
      set_string(ENV_LOSSLESS_LSFG3_MODE, runtime.lsfg3_mode);
      set_string(ENV_LOSSLESS_SCALING_TYPE, runtime.scaling_type);
      set_int(ENV_LOSSLESS_SHARPNESS, runtime.sharpness);
      set_int(ENV_LOSSLESS_LS1_SHARPNESS, runtime.ls1_sharpness);
      set_string(ENV_LOSSLESS_ANIME4K_TYPE, runtime.anime4k_type);
      set_bool(ENV_LOSSLESS_ANIME4K_VRS, runtime.anime4k_vrs);
      set_int(ENV_LOSSLESS_LAUNCH_DELAY, std::optional<int>(_app.lossless_scaling_launch_delay_seconds));
      set_bool(ENV_LOSSLESS_LEGACY_AUTO_DETECT, std::optional<bool>(_app.lossless_scaling_legacy_auto_detect));
    } else {
      _env[ENV_LOSSLESS_ENABLED] = "";
      _env["SUNSHINE_LOSSLESS_SCALING_FRAMEGEN"] = "";
      _env["SUNSHINE_LOSSLESS_SCALING_TARGET_FPS"] = "";
      _env["SUNSHINE_LOSSLESS_SCALING_RTSS_LIMIT"] = "";
      clear_lossless_runtime_env();
    }

    if (!_app.output.empty() && _app.output != "null"sv) {
      _pipe.reset(fopen(_app.output.c_str(), "a"));
    }

    return launch_app_commands(true, config_read_gate_held);
  }

  namespace {
    using big_picture_action = platf::steam::stream_ui::action;

  }  // namespace

  int proc_t::launch_app_commands(bool stream_lifecycle_lock_held, bool config_read_gate_held) {
    std::error_code ec;
    _app_prep_begin = std::begin(_app.prep_cmds);
    _app_prep_it = _app_prep_begin;

    // Executed when returning from function on failure
    auto fg = util::fail_guard([&]() {
      terminate(false, true, false, stream_lifecycle_lock_held, config_read_gate_held);
    });

    if (!command_lifetime::prepare(_app_prep_it, _app.prep_cmds.cend(), [&](const auto &cmd) {
          boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                                  find_working_directory(cmd.do_cmd, _env) :
                                                  boost::filesystem::path(_app.working_dir);
          BOOST_LOG(info) << "Executing Do Cmd: ["sv << cmd.do_cmd << "] elevated: " << cmd.elevated;
          auto child = platf::run_command(cmd.elevated, true, cmd.do_cmd, working_dir, _env, _pipe.get(), ec, nullptr);

          if (ec) {
            BOOST_LOG(error) << "Couldn't run ["sv << cmd.do_cmd << "]: System: "sv << ec.message();
            // We don't want any prep commands failing launch of the desktop.
            // This is to prevent the issue where users reboot their PC and need to log in with Sunshine.
            // permission_denied is typically returned when the user impersonation fails, which can happen when user is not signed in yet.
            if (!(_app.cmd.empty() && ec == std::errc::permission_denied)) {
              return false;
            }
          }

          child.wait(ec);
          if (ec) {
            BOOST_LOG(error) << '[' << cmd.do_cmd << "] wait failed with error code ["sv << ec << ']';
            return false;
          }
          auto ret = child.exit_code();
          if (ret != 0) {
            BOOST_LOG(error) << '[' << cmd.do_cmd << "] exited with code ["sv << ret << ']';
            return false;
          }
          return true;
        })) {
      return -1;
    }

    _env["APOLLO_APP_STATUS"] = "RUNNING";

    for (auto &cmd : _app.detached) {
      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      BOOST_LOG(info) << "Spawning ["sv << cmd << "] in ["sv << working_dir << ']';
      auto child = platf::run_command(_app.elevated, true, cmd, working_dir, _env, _pipe.get(), ec, nullptr);
      if (ec) {
        BOOST_LOG(warning) << "Couldn't spawn ["sv << cmd << "]: System: "sv << ec.message();
      } else {
        child.detach();
      }
    }

    // Playnite-backed apps: invoke via Playnite and treat as placebo (lifetime managed via Playnite status)
      if (_app.cmd.empty()) {
      BOOST_LOG(info) << "Executing [Desktop]"sv;
      BOOST_LOG(info) << "Playnite launch path complete; treating app as placebo (status-driven).";
      placebo = true;
    } else {
      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(_app.cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      // Steam's xdg-open/cmd URI launcher is intentionally short-lived. Take
      // the process baseline immediately before handing the URI to Steam so
      // the game can be owned independently of that launcher process.
      const auto provider_id = !_app.steam_id.empty() ? _app.steam_id : _app.lutris_id;
      const auto provider_name = !_app.steam_id.empty() ? "Steam" : "Lutris";
      const auto provider_directory = !_app.steam_install_dir.empty() ? _app.steam_install_dir : _app.lutris_directory;
      if (!provider_id.empty() && !provider_directory.empty()) {
        _steam_tracker.clear();
        _steam_tracking_active = _steam_tracker.begin(provider_directory);
        _steam_tracking_associated = false;
        _steam_tracking_deadline = std::chrono::steady_clock::now() + 15s;
        _steam_last_tracking_poll = {};
        if (!_steam_tracking_active) {
          BOOST_LOG(warning) << provider_name << " app " << provider_id
                             << " could not capture a process baseline; continuing with untrackable detached behavior.";
        } else {
          BOOST_LOG(debug) << provider_name << " app " << provider_id
                           << " process baseline captured for install directory ["
                           << provider_directory << "]";
        }
      }
      BOOST_LOG(info) << "Executing: ["sv << _app.cmd << "] in ["sv << working_dir << ']';
      std::string launch_command = _app.cmd;
      _process = platf::run_command(_app.elevated, true, launch_command, working_dir, _env, _pipe.get(), ec, &_process_group);
      if (ec) {
        BOOST_LOG(warning) << "Couldn't run ["sv << _app.cmd << "]: System: "sv << ec.message();
        return -1;
      }
    }

    if (_app.playnite_id.empty() && (!_app.steam_id.empty() || !_app.lutris_id.empty())) {
      const bool steam = !_app.steam_id.empty();
      _app_focus = managed_app_focus::start({steam ? "steam" : "lutris",
        steam ? _app.steam_id : _app.lutris_id,
        steam ? _app.steam_install_dir : _app.lutris_directory}, managed_app_focus::settings);
    }

    _app_launch_time = std::chrono::steady_clock::now();

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    system_tray::update_tray_playing(_app.name);
#endif

    fg.disable();
    return 0;
  }

  int proc_t::running() {
    return observe_app(false);
  }

  void proc_t::poll_paused_app() {
    (void) observe_app(true);
  }

  int proc_t::observe_app(bool paused_only) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return current_app_id();
    return observe_app_liveness(
      nvhttp::stream_lifecycle_mutex(),
      [this] { return current_app_id(); },
      [this, paused_only] {
        if (!paused_only) return true;
        // Never start a login/controller-deferred app without a client. Check
        // under the same gate as execute(), not before acquiring that gate.
        if (current_app_id() <= 0) return false;
        return paused_app_poll_allowed(current_app_id(), is_launch_deferred(),
                                       stream::session::has_capture_runtime_owner());
      },
      [this] { return running_locked(); }
    );
  }

  int proc_t::running_locked() {
    // Detached launchers still need collecting, but other children retain
    // their own wait status (Boost, provider scans and GLib helpers).
    auto reaper = util::fail_guard([]() {
      bp::child::reap_detached();
    });

    if (_steam_tracking_active) {
      const auto now = std::chrono::steady_clock::now();
      constexpr auto tracking_poll_interval = 100ms;
      if (_steam_last_tracking_poll.time_since_epoch().count() == 0 || now - _steam_last_tracking_poll >= tracking_poll_interval) {
        _steam_last_tracking_poll = now;
        const auto tracking = _steam_tracker.finish();
        if (tracking.associated()) {
          if (!_steam_tracking_associated) {
            const auto provider_name = !_app.steam_id.empty() ? "Steam" : "Lutris";
            const auto provider_id = !_app.steam_id.empty() ? _app.steam_id : _app.lutris_id;
            BOOST_LOG(info) << provider_name << " app " << provider_id
                            << " associated with " << tracking.tree.processes.size()
                            << " tracked process(es).";
          }
          _steam_tracking_associated = true;
          placebo = false;
        } else if (_steam_tracking_associated && tracking.reason.find("unavailable") == std::string::npos) {
          // A complete snapshot with no retained PID means the tracked game
          // tree has exited. Let the normal cleanup path run below.
          _steam_tracking_associated = false;
          _steam_tracking_active = false;
        }
      }

      if (_steam_tracking_associated) {
        return _app_id;
      }
      if (now < _steam_tracking_deadline) {
        // Keep the stream alive while Steam is still starting the game. This
        // preserves the existing detached/placebo behavior if association
        // eventually fails, without turning polling into a blocking wait.
        return _app_id;
      }

      BOOST_LOG(warning) << "Steam app " << _app.steam_id
                         << " process tree remained untrackable after the 15 second launch window;"
                            " retaining detached streaming behavior.";
      _steam_tracking_active = false;
      placebo = true;
      return _app_id;
    }

    if (placebo) {
      return _app_id;
    } else if (_process.running()) {
      // Checking the owned child is cheap and collects its exact exit status.
      // Only inspect the rest of the group after this child has exited.
      return _app_id;
    } else if (_app.wait_all && _process_group && platf::process_group_running((std::uintptr_t) _process_group.native_handle())) {
      // A launcher may exit before the game processes in its group.
      return _app_id;
    } else if (_app.auto_detach && std::chrono::steady_clock::now() - _app_launch_time < 5s) {
      BOOST_LOG(info) << "App exited with code ["sv << _process.native_exit_code() << "] within 5 seconds of launch. Treating the app as a detached command."sv;
      BOOST_LOG(info) << "Adjust this behavior in the Applications tab or apps.json if this is not what you want."sv;
      BOOST_LOG(info) << "Playnite launch path complete; treating app as placebo (status-driven).";
      placebo = true;

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
      if (_process.native_exit_code() != 0) {
        system_tray::update_tray_launch_error(proc::proc.get_last_run_app_name(), _process.native_exit_code());
      }
#endif

      return _app_id;
    }

    // Perform cleanup actions now if needed
    if (_process) {
      BOOST_LOG(info) << "[running] _process.running() is false; calling terminate(). App exited with code ["sv << _process.native_exit_code() << "] for app '" << _app.name << "' (id=" << _app_id << ")";
      // running() owns the lifecycle gate above; prevent terminate() from
      // acquiring the non-recursive mutex a second time.
      terminate(false, true, false, true);
    }

    return 0;
  }

  int proc_t::current_app_id() const {
    return _app_id.load(std::memory_order_acquire);
  }

  void proc_t::resume() {
    BOOST_LOG(info) << "Session resuming for app [" << _app_name << "].";

    if (!_app.state_cmds.empty()) {
      auto exec_thread = std::thread([cmd_list = _app.state_cmds, app_working_dir = _app.working_dir, _env = _env]() mutable {
        _env["APOLLO_APP_STATUS"] = "RESUMING";

        std::error_code ec;
        auto _state_resume_it = std::begin(cmd_list);

        for (; _state_resume_it != std::end(cmd_list); ++_state_resume_it) {
          auto &cmd = *_state_resume_it;

          // Skip empty commands
          if (cmd.do_cmd.empty()) {
            continue;
          }

          boost::filesystem::path working_dir = app_working_dir.empty() ?
                                                  find_working_directory(cmd.do_cmd, _env) :
                                                  boost::filesystem::path(app_working_dir);
          BOOST_LOG(info) << "Executing Resume Cmd: ["sv << cmd.do_cmd << "] elevated: " << cmd.elevated;
          auto child = platf::run_command(cmd.elevated, true, cmd.do_cmd, working_dir, _env, nullptr, ec, nullptr);

          if (ec) {
            BOOST_LOG(error) << "Couldn't run ["sv << cmd.do_cmd << "]: System: "sv << ec.message();
            break;
          }

          child.wait();

          auto ret = child.exit_code();
          if (ret != 0 && ec != std::errc::permission_denied) {
            BOOST_LOG(error) << '[' << cmd.do_cmd << "] failed with code ["sv << ret << ']';
            break;
          }
        }
      });

      exec_thread.detach();
    }
  }

  void proc_t::pause(bool stream_lifecycle_lock_held) {
    const int app_id =
      stream_lifecycle_lock_held ? current_app_id() : running();
    if (app_id <= 0) {
      BOOST_LOG(info) << "Session already stopped, do not run pause commands.";
      return;
    }

    if (_app.terminate_on_pause) {
      BOOST_LOG(info) << "Terminating app [" << _app_name << "] when all clients are disconnected. Pause commands are skipped.";
      terminate(false, true, false, stream_lifecycle_lock_held);
      return;
    }

    BOOST_LOG(info) << "Session pausing for app [" << _app_name << "].";

    std::function<void()> finish_screen_saver_restore = [] {};
    // Release the registered worker if copying commands or starting its thread
    // fails. After successful launch the worker owns this completion instead.
    auto restore_on_launch_failure = util::fail_guard(finish_screen_saver_restore);

    if (!_app.state_cmds.empty()) {
      auto exec_thread = std::thread([cmd_list = _app.state_cmds, app_working_dir = _app.working_dir, _env = _env, finish_screen_saver_restore]() mutable {
        auto restore_guard = util::fail_guard(finish_screen_saver_restore);
        _env["APOLLO_APP_STATUS"] = "PAUSING";

        std::error_code ec;
        auto _state_pause_it = std::begin(cmd_list);

        for (; _state_pause_it != std::end(cmd_list); ++_state_pause_it) {
          auto &cmd = *_state_pause_it;

          // Skip empty commands
          if (cmd.undo_cmd.empty()) {
            continue;
          }

          boost::filesystem::path working_dir = app_working_dir.empty() ?
                                                  find_working_directory(cmd.undo_cmd, _env) :
                                                  boost::filesystem::path(app_working_dir);
          BOOST_LOG(info) << "Executing Pause Cmd: ["sv << cmd.undo_cmd << "] elevated: " << cmd.elevated;
          auto child = platf::run_command(cmd.elevated, true, cmd.undo_cmd, working_dir, _env, nullptr, ec, nullptr);

          if (ec) {
            BOOST_LOG(error) << "Couldn't run ["sv << cmd.undo_cmd << "]: System: "sv << ec.message();
            break;
          }

          child.wait(ec);
          if (ec) {
            BOOST_LOG(error) << '[' << cmd.undo_cmd << "] wait failed with error code ["sv << ec << ']';
            break;
          }

          auto ret = child.exit_code();
          if (ret != 0 && ec != std::errc::permission_denied) {
            BOOST_LOG(error) << '[' << cmd.undo_cmd << "] failed with code ["sv << ret << ']';
            break;
          }
        }
      });

      exec_thread.detach();
      restore_on_launch_failure.disable();
    }

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    system_tray::update_tray_pausing(proc::proc.get_last_run_app_name());
#endif
  }

  bool proc_t::foreground_window_matches_running_app() {
    return false;
  }

  bool proc_t::has_trackable_running_app() const {
    return _app_id > 0 && !placebo && (_steam_tracking_associated || static_cast<bool>(_process));
  }

  void proc_t::terminate(
    bool immediate,
    bool needs_refresh,
    bool skip_display_revert,
    bool stream_lifecycle_lock_held,
    bool config_read_gate_held
  ) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return;
    std::unique_lock<std::mutex> stream_lifecycle_lock;
    if (!stream_lifecycle_lock_held) {
      stream_lifecycle_lock =
        std::unique_lock<std::mutex> {nvhttp::stream_lifecycle_mutex()};
    }

    // Stop launch-time focus work before tearing down the application.
    _app_focus.reset();

    // Mark termination before process teardown so a concurrent final audio
    // owner restores directly instead of retaining state for the ended app.
    audio::begin_app_audio_termination(_launch_session, [] {
      audio::app_termination_requested();
    });

    // App termination can remove a display directly and can continue through
    // process, undo-command, helper, watchdog, and deferred-config cleanup.
    // Keep HTTP encoder probing out of that entire tail.
    stream::session::cleanup_reservation_t cleanup_reservation;

    std::error_code ec;
    const bool had_active_app = _app_id > 0;
    placebo = false;
    std::chrono::seconds remaining_timeout = _app.exit_timeout;
    // For Playnite-managed apps, request a graceful stop via Playnite first
    // Provider URI launchers are not the game process and their process group
    // does not own the Proton/Wine tree. Stop only identities retained by the
    // tracker; Steam/Lutris client and runtime PIDs are never inserted.
    if (!_steam_tracker.tree().empty()) {
      if (!_steam_process_controller) {
        _steam_process_controller = platf::steam::lifecycle::native_process_controller();
      }
      platf::steam::lifecycle::stop_options steam_stop_options;
      steam_stop_options.grace_period = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::max(remaining_timeout, 0s)
      );
      const auto stopped = platf::steam::lifecycle::stop_tree(
        _steam_tracker.tree(),
        *_steam_process_controller,
        steam_stop_options
      );
      const auto provider_name = !_app.steam_id.empty() ? "Steam" : "Lutris";
      BOOST_LOG(info) << provider_name << " tracked tree termination requested: TERM=" << stopped.terminate_sent
                      << ", KILL=" << stopped.kill_sent << ", skipped=" << stopped.skipped
                      << ", complete=" << (stopped.complete ? "yes" : "no");
      // The app timeout has been consumed by the Steam-owned tree. The URI
      // launcher/group cleanup below remains best effort and must not extend
      // the configured Steam app timeout a second time.
      remaining_timeout = 0s;
    }
    _steam_tracker.clear();
    _steam_tracking_active = false;
    _steam_tracking_associated = false;
    _steam_tracking_deadline = {};
    _steam_last_tracking_poll = {};

    // Regardless, ensure process group is terminated (graceful then forceful with remaining timeout)
    terminate_process_group(_process, _process_group, remaining_timeout);
    _process = bp::child();
    _process_group = bp::group();

    _env["APOLLO_APP_STATUS"] = "TERMINATING";

    const bool has_run = had_active_app;
    const bool should_dispatch_revert = has_run && !proc::proc.get_last_run_app_name().empty();
    const auto undo_timeout = std::max(_app.exit_timeout, std::chrono::seconds(15));
    const auto shutdown_event = mail::man ? mail::man->event<bool>(mail::shutdown) : nullptr;
    // SIGINT runs eager app cleanup before publishing mail. Observe the same
    // cancellation flag as its watchdog without waking main's cleanup early.
    const auto shutdown_requested = [&shutdown_event]() {
      return lifetime::shutdown_signal_requested.load(std::memory_order_relaxed) ||
             (shutdown_event && shutdown_event->peek());
    };

    command_lifetime::undo(_app_prep_it, _app_prep_begin, [&](const auto &cmd) {
      boost::filesystem::path working_dir = _app.working_dir.empty() ?
                                              find_working_directory(cmd.undo_cmd, _env) :
                                              boost::filesystem::path(_app.working_dir);
      BOOST_LOG(info) << "Executing Undo Cmd: ["sv << cmd.undo_cmd << ']';
      auto child = platf::run_command(cmd.elevated, true, cmd.undo_cmd, working_dir, _env, _pipe.get(), ec, nullptr);

      if (ec) {
        BOOST_LOG(warning) << "System: "sv << ec.message();
        ec.clear();
        return;
      }

      const auto deadline = std::chrono::steady_clock::now() + undo_timeout;
      // Undo commands still run during shutdown, but their normal app-stop
      // timeout can outlast the process shutdown watchdog. Leave a running
      // command independent so display/audio teardown can finish in time.
      while (child.running() && !shutdown_requested() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(100ms);
      }

      if (child.running()) {
        if (shutdown_requested()) {
          BOOST_LOG(info) << "Process shutdown requested; continuing teardown without waiting for undo command completion.";
        } else {
          BOOST_LOG(warning) << "Undo command timed out after " << undo_timeout.count()
                             << " seconds; continuing teardown without waiting for completion.";
        }
        try {
          child.detach();
        } catch (...) {
        }
        return;
      }

      child.wait(ec);
      if (ec) {
        BOOST_LOG(warning) << '[' << cmd.undo_cmd << "] wait failed with error code ["sv << ec << ']';
        ec.clear();
        return;
      }
      auto ret = child.exit_code();

      if (ret != 0) {
        BOOST_LOG(warning) << "Return code ["sv << ret << ']';
      }
    });

    _pipe.reset();

    // A draining normal capture or retained Remote Monitor keeps cleanup and
    // REVERT pending until the final capture reference has been released.
    const bool other_streaming_session_active =
      stream::session::has_shared_runtime_owner();

    // As on Windows: a paused game's display goes with the game, unless another stream still owns
    // the runtime, in which case the final stream's cleanup releases it.
    if (!other_streaming_session_active) {
      platf::macos_virtual_display::end_pause_hold();
    } else {
      BOOST_LOG(info) << "Deferring virtual display removal after app termination because shared stream runtime is still owned.";
    }

    // Only show the Stopped notification if we actually have an app to stop
    // Since terminate() is always run when a new app has started
    if (should_dispatch_revert) {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
      system_tray::update_tray_stopped(proc::proc.get_last_run_app_name());
#endif
    }

    // Load the configured output_name first
    // to prevent the value being write to empty when the initial terminate happens
    if (!has_run && initial_display.empty()) {
      initial_display = config::video.output_name;
    } else {
      // Restore output name to its original value
      config::video.output_name = initial_display;
    }

    if (should_dispatch_revert && skip_display_revert) {
    } else if (should_dispatch_revert && !other_streaming_session_active) {
    } else if (should_dispatch_revert && other_streaming_session_active) {
      BOOST_LOG(info) << "Deferring display revert after app termination because another streaming session is still active.";
    }

    _active_client_uuid.clear();
    _active_client_vdd_identity_token = 0;
    _app_launch_time = {};
    _app_id = -1;
    _app_name.clear();
    _app = {};
    display_name.clear();
    initial_display.clear();
    _launch_session.reset();
    virtual_display = false;
    allow_client_commands = false;

    if (_saved_input_config) {
      config::input = *_saved_input_config;
      _saved_input_config.reset();
    }

    if (needs_refresh) {
      // Termination still owns lifecycle admission (and its caller may own the
      // config read gate). Never try to reacquire those nonrecursive gates on
      // this stack. A delayed worker retries normally if teardown is not done.
      catalog::defer_refresh(config::stream.file_apps,
        [](const std::string &path) { refresh(path, false); },
        [](std::function<void()> retry, std::chrono::milliseconds delay) {
          task_pool.pushDelayed(std::move(retry), delay);
        });
    }

    // Clear any per-app runtime config overrides now that the app is terminating.
    // If we can safely hot-apply immediately, restore global config now; otherwise defer.
    if (has_run) {
      config::clear_runtime_config_overrides();
      // A failed launch can reach this tail while its caller still holds the
      // configuration read gate. Applying here would deadlock on the write
      // gate and retain the lifecycle mutex, blocking every subsequent launch.
      // The caller restores config after releasing its read gate on failure;
      // otherwise the deferred reload waits for the next idle transition.
      if (!other_streaming_session_active && !config_read_gate_held) {
        config::apply_config_now();
      } else {
        config::mark_deferred_reload();
      }
    }
  }

  active_session_guard_t proc_t::active_session_guard() const {
    std::scoped_lock lk(_apps_mutex);
    active_session_guard_t guard;
    guard.has_active_app = _app_id > 0;
    guard.playnite_id = guard.has_active_app ? _app.playnite_id : std::string();
    guard.uses_playnite = guard.has_active_app && !_app.playnite_id.empty();
    guard.client_uuid = guard.has_active_app ? _active_client_uuid : std::string();
    guard.normal_vdd_identity_token = guard.has_active_app ? _active_client_vdd_identity_token : 0;
    guard.launch_started_at = _app_launch_time;
    return guard;
  }

  std::vector<ctx_t> proc_t::get_apps() const {
    std::scoped_lock lk(_apps_mutex);
    return _apps;
  }

  // Gets application image from application list.
  // Returns image from assets directory if found there.
  // Returns default image if image configuration is not set.
  // Returns http content-type header compatible image type.
  std::string proc_t::get_app_image(int app_id) {
    std::scoped_lock lk(_apps_mutex);
    auto resolved_app = resolve_app_from_snapshot(_apps, std::to_string(app_id), "");
    auto app_image_path = resolved_app ? resolved_app->image_path : std::string();

    return validate_app_image_path(app_image_path);
  }

  std::optional<ctx_t> proc_t::resolve_app(const std::string &appid, const std::string &appuuid) const {
    std::scoped_lock lk(_apps_mutex);
    return resolve_app_from_snapshot(_apps, appid, appuuid);
  }

  std::optional<ctx_t> proc_t::resolve_app(int app_id) const {
    if (app_id <= 0) {
      return std::nullopt;
    }
    return resolve_app(std::to_string(app_id), "");
  }

  std::optional<ctx_t> proc_t::active_app_snapshot() const {
    // Encode teardown can join a foreground observer while holding the stream
    // lifecycle gate. An observer must never wait for either producer lock.
    std::unique_lock stream_lock(nvhttp::stream_lifecycle_mutex(), std::try_to_lock);
    if (!stream_lock.owns_lock()) return std::nullopt;
    std::unique_lock app_lock(_apps_mutex, std::try_to_lock);
    if (!app_lock.owns_lock()) return std::nullopt;
    if (_app_id <= 0) return std::nullopt;
    // The editable catalog can change during streaming. Foreground ownership
    // belongs to the application actually launched, until it is replaced.
    return _app;
  }

  std::string proc_t::get_last_run_app_name() {
    return _app_name;
  }

  std::string proc_t::get_running_app_uuid() {
    return _app.uuid;
  }

  bp::environment proc_t::get_env() {
    return _env;
  }

  bool proc_t::last_run_app_frame_gen_limiter_fix() const {
    return _app.frame_gen_limiter_fix;
  }

  bool proc_t::is_launch_deferred() const {
    return false;
  }

  proc_t::~proc_t() {
    // It's not safe to call terminate() here because our proc_t is a static variable
    // that may be destroyed after the Boost loggers have been destroyed. Instead,
    // we return a deinit_t to main() to handle termination when we're exiting.
    // Once we reach this point here, termination must have already happened.
    assert(!placebo);
    assert(!_process.running());
  }

  std::string_view::iterator find_match(std::string_view::iterator begin, std::string_view::iterator end) {
    int stack = 0;

    --begin;
    do {
      ++begin;
      switch (*begin) {
        case '(':
          ++stack;
          break;
        case ')':
          --stack;
      }
    } while (begin != end && stack != 0);

    if (begin == end) {
      throw std::out_of_range("Missing closing bracket \')\'");
    }
    return begin;
  }

  std::string parse_env_val(bp::native_environment &env, const std::string_view &val_raw) {
    auto pos = std::begin(val_raw);
    auto dollar = std::find(pos, std::end(val_raw), '$');

    std::stringstream ss;

    while (dollar != std::end(val_raw)) {
      auto next = dollar + 1;
      if (next != std::end(val_raw)) {
        switch (*next) {
          case '(':
            {
              ss.write(pos, (dollar - pos));
              auto var_begin = next + 1;
              auto var_end = find_match(next, std::end(val_raw));
              auto var_name = std::string {var_begin, var_end};

              ss << env[var_name].to_string();

              pos = var_end + 1;
              next = var_end;

              break;
            }
          case '$':
            ss.write(pos, (next - pos));
            pos = next + 1;
            ++next;
            break;
        }

        dollar = std::find(next, std::end(val_raw), '$');
      } else {
        BOOST_LOG(warning) << "Trailing '$' at end of environment variable value will be passed through literally";
        dollar = next;
      }
    }

    ss.write(pos, (dollar - pos));

    return ss.str();
  }


  std::vector<std::string> configured_app_uuids(const nlohmann::json &file_tree) {
    std::vector<std::string> result;
    if (file_tree.contains("apps") && file_tree["apps"].is_array()) {
      for (const auto &app : file_tree["apps"]) {
        // This parser accepts literal JSON string UUIDs, without expansion.
        if (app.is_object() && app.contains("uuid") && app["uuid"].is_string()) result.push_back(app["uuid"].get<std::string>());
      }
    }
    return result;
  }

  std::string_view configured_monitor_profile_error_from_file(const nlohmann::json &app, const nlohmann::json &file_tree, const std::string_view content) {
    (void) content;
    if (!remote_session::marked_monitor_profile(app)) return {};
    const auto identities = configured_app_uuids(file_tree);
    std::vector<std::string_view> views;
    for (const auto &uuid : identities) views.push_back(uuid);
    return remote_session::monitor_profile_json_error(app, views);
  }

  std::string_view configured_monitor_profile_error(const nlohmann::json &app, const nlohmann::json &file_tree) {
    if (!remote_session::marked_monitor_profile(app)) return {};
    return configured_monitor_profile_error_from_file(app, file_tree, file_tree.dump());
  }

  std::string_view monitor_profile_changes_error(const nlohmann::json &before, const nlohmann::json &after, const std::string_view before_file) {
    if (!after.contains("apps") || !after["apps"].is_array()) return {};
    if (std::none_of(after["apps"].begin(), after["apps"].end(), remote_session::marked_monitor_profile)) return {};
    const auto before_ids = configured_app_uuids(before);
    std::vector<std::string_view> before_views;
    for (const auto &uuid : before_ids) before_views.push_back(uuid);
    for (const auto &app : after["apps"]) {
      const auto error = configured_monitor_profile_error(app, after);
      if (error.empty()) continue;
      // Existing invalid marked rows stay available for explicit repair.
      // An unrelated ordinary edit may preserve them, but cannot invalidate
      // a previously valid profile by changing an effective ordinary UUID.
      bool unchanged_invalid = false;
      if (before.contains("apps") && before["apps"].is_array()) {
        for (const auto &old : before["apps"]) {
          if (old == app && remote_session::monitor_profile_json_error(old, before_views) == error) {
            unchanged_invalid = true;
            break;
          }
        }
      }
      if (!unchanged_invalid) return error;
    }
    return {};
  }

  /**
   * @brief Validates a path whether it is a valid PNG.
   * @param path The path to the PNG file.
   * @return true if the file has a valid PNG signature, false otherwise.
   */
  bool check_valid_png(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      return false;
    }
    std::array<std::uint8_t, 8> header {};
    file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
    return file.gcount() == static_cast<std::streamsize>(header.size()) && catalog::has_png_signature(header);
  }

  namespace {
    constexpr std::size_t maximum_machine_cover_bytes = catalog::maximum_image_bytes;

    [[maybe_unused]] bool machine_host_runtime() {
      const char *value = std::getenv("SUNSHINE_ENHANCED_MACHINE_HOST");
      return value && std::string_view {value} == "1";
    }

    std::optional<catalog::byte_buffer_t> read_image_for_validation(const std::string &path) {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
        return std::nullopt;
      }
      catalog::byte_buffer_t header(8);
      file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
      if (file.gcount() != static_cast<std::streamsize>(header.size())) {
        return std::nullopt;
      }
      return header;
    }
  }  // namespace

  std::string validate_app_image_path(std::string app_image_path) {
    return catalog::validate_image_path(
      std::move(app_image_path),
      SUNSHINE_ASSETS_DIR,
      DEFAULT_APP_IMAGE_PATH,
      read_image_for_validation
    );
  }

  std::optional<std::string> read_validated_app_image(const std::string &validated_path) {
    std::ifstream file(validated_path, std::ios::binary | std::ios::ate);
    if (!file) {
      return std::nullopt;
    }
    const auto size = file.tellg();
    if (size < 8 || size > static_cast<std::streamoff>(maximum_machine_cover_bytes)) {
      return std::nullopt;
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    const auto stream_size = static_cast<std::streamsize>(size);
    file.read(bytes.data(), stream_size);
    if (file.gcount() != stream_size || !catalog::has_png_signature(std::span<const std::uint8_t> {reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()})) {
      return std::nullopt;
    }
    return bytes;
  }

  std::optional<std::string> read_configured_app_image(const std::string &image_path) {
    return catalog::read_configured_image(
      image_path, SUNSHINE_ASSETS_DIR, read_image_for_validation, read_validated_app_image);
  }

  std::string configured_app_image_version(const ctx_t &app) {
    return catalog::configured_image_version(
      app.image_path, SUNSHINE_ASSETS_DIR, app.art_version, read_image_for_validation,
      [](const std::string &path) -> std::optional<std::string> {
        std::error_code ec;
        const auto modified = std::filesystem::last_write_time(path, ec);
        if (ec) return std::nullopt;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec) return std::nullopt;
        return file_clock::count_string(modified.time_since_epoch().count()) + "-" + std::to_string(size);
      });
  }

  std::optional<std::string> calculate_sha256(const std::string &filename) {
    crypto::md_ctx_t ctx {EVP_MD_CTX_create()};
    if (!ctx) {
      return std::nullopt;
    }

    if (!EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr)) {
      return std::nullopt;
    }

    // Read file and update calculated SHA
    char buf[1024 * 16];
    std::ifstream file(filename, std::ifstream::binary);
    while (file.good()) {
      file.read(buf, sizeof(buf));
      if (!EVP_DigestUpdate(ctx.get(), buf, file.gcount())) {
        return std::nullopt;
      }
    }
    file.close();

    unsigned char result[SHA256_DIGEST_LENGTH];
    if (!EVP_DigestFinal_ex(ctx.get(), result, nullptr)) {
      return std::nullopt;
    }

    // Transform byte-array to string
    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    for (const auto &byte : result) {
      ss << std::setw(2) << (int) byte;
    }
    return ss.str();
  }

  uint32_t calculate_crc32(const std::string &input) {
    boost::crc_32_type result;
    result.process_bytes(input.data(), input.length());
    return result.checksum();
  }

  using app_id_alias_state_t = catalog::alias_state_t;

  std::string calculate_numeric_id_from_parts(const std::vector<std::string> &parts, int index) {
    std::stringstream ss;
    for (const auto &part : parts) {
      ss << part;
    }
    ss << index;
    return std::to_string(abs((int32_t) calculate_crc32(ss.str())));
  }

  std::string calculate_numeric_id_from_parts(const std::vector<std::string> &parts) {
    std::stringstream ss;
    for (const auto &part : parts) {
      ss << part;
    }
    return std::to_string(abs((int32_t) calculate_crc32(ss.str())));
  }

  std::tuple<std::string, std::string> calculate_cover_versioned_app_id(const std::string &app_uuid, const std::string &cover_fingerprint, int index) {
    return catalog::calculate_versioned_ids(app_uuid, cover_fingerprint, index);
  }

  std::string calculate_app_cover_fingerprint(std::string app_image_path) {
    const auto file_path = validate_app_image_path(std::move(app_image_path));
    if (file_path == DEFAULT_APP_IMAGE_PATH) {
      return "default";
    }

    auto file_hash = calculate_sha256(file_path);
    if (file_hash) {
      return "sha256:" + file_hash.value();
    }

    BOOST_LOG(warning) << "Failed to compute SHA256 for image ["sv << file_path << "], falling back to path for app art version";
    return "path:" + file_path;
  }

  std::map<std::string, app_id_alias_state_t> load_app_id_alias_state() {
    std::map<std::string, app_id_alias_state_t> result;

    statefile::migrate_recent_state_keys();
    const auto &path = statefile::vibeshine_state_path();
    if (path.empty()) {
      return result;
    }

    std::lock_guard<std::mutex> lock(statefile::state_mutex());
    pt::ptree tree;
    if (!statefile::load_json_for_update(path, tree)) {
      BOOST_LOG(warning) << "Unable to load state file for app ID aliases; using in-memory app IDs for this refresh.";
      return result;
    }

    const auto aliases_root = tree.get_child_optional("root.app_id_aliases");
    if (!aliases_root) {
      return result;
    }

    for (const auto &app_node : *aliases_root) {
      const auto &app_uuid = app_node.first;
      if (app_uuid.empty()) {
        continue;
      }

      app_id_alias_state_t state;
      state.current_id = app_node.second.get<std::string>("current_id", "");
      state.cover_fingerprint = app_node.second.get<std::string>("cover_fingerprint", "");
      if (const auto aliases = app_node.second.get_child_optional("aliases")) {
        for (const auto &alias_node : *aliases) {
          auto alias = alias_node.second.get_value<std::string>("");
          boost::algorithm::trim(alias);
          if (!alias.empty()) {
            state.aliases.insert(std::move(alias));
          }
        }
      }

      if (!state.current_id.empty()) {
        result.emplace(app_uuid, std::move(state));
      }
    }

    return result;
  }

  bool save_app_id_alias_state(const std::map<std::string, app_id_alias_state_t> &state) {
    statefile::migrate_recent_state_keys();
    const auto &path = statefile::vibeshine_state_path();
    if (path.empty()) {
      return false;
    }

    std::lock_guard<std::mutex> lock(statefile::state_mutex());
    pt::ptree tree;
    if (!statefile::load_json_for_update(path, tree)) {
      BOOST_LOG(warning) << "Unable to update state file with app ID aliases.";
      return false;
    }

    pt::ptree aliases_root;
    for (const auto &[app_uuid, entry] : state) {
      if (app_uuid.empty() || entry.current_id.empty()) {
        continue;
      }

      pt::ptree app_node;
      app_node.put("current_id", entry.current_id);
      app_node.put("cover_fingerprint", entry.cover_fingerprint);

      pt::ptree aliases_node;
      for (const auto &alias : entry.aliases) {
        if (alias.empty() || alias == entry.current_id) {
          continue;
        }
        pt::ptree alias_node;
        alias_node.put_value(alias);
        aliases_node.push_back(std::make_pair("", std::move(alias_node)));
      }
      app_node.put_child("aliases", aliases_node);
      aliases_root.push_back(std::make_pair(app_uuid, std::move(app_node)));
    }

    pt::ptree empty_root;
    pt::ptree root = tree.get_child("root", empty_root);
    root.put_child("app_id_aliases", std::move(aliases_root));
    tree.put_child("root", std::move(root));

    try {
      statefile::write_json_atomic(path, tree);
      return true;
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "Failed to persist app ID aliases: " << e.what();
      return false;
    }
  }

  void remember_alias(app_id_alias_state_t &state, const std::string &alias) {
    if (!alias.empty() && alias != state.current_id) {
      state.aliases.insert(alias);
    }
  }

  void assign_compatible_app_id(
    ctx_t &ctx,
    const std::string &app_name,
    int index,
    std::set<std::string> &ids,
    std::map<std::string, app_id_alias_state_t> &alias_state,
    std::set<std::string> &active_uuids,
    bool &alias_state_changed
  ) {
    catalog::app_identity_t identity;
    identity.name = app_name;
    identity.uuid = ctx.uuid;
    if (ctx.uuid.empty()) {
      const auto validated = validate_app_image_path(ctx.image_path);
      if (validated != DEFAULT_APP_IMAGE_PATH) {
        identity.legacy_image_identity = calculate_sha256(validated).value_or(validated);
      }
    } else {
      identity.art_version = calculate_app_cover_fingerprint(ctx.image_path);
    }
    catalog::assign_compatible_id(identity, index, ids, alias_state, active_uuids, alias_state_changed);
    ctx.id = std::move(identity.id);
    ctx.art_version = std::move(identity.art_version);
    ctx.id_aliases = std::move(identity.aliases);
  }

  void prune_and_filter_app_id_alias_state(
    std::vector<ctx_t> &apps,
    std::map<std::string, app_id_alias_state_t> &alias_state,
    const std::set<std::string> &active_uuids,
    bool &alias_state_changed
  ) {
    std::vector<catalog::app_identity_t> identities;
    identities.reserve(apps.size());
    for (const auto &app : apps) {
      identities.push_back({app.name, app.uuid, {}, app.art_version, app.id, app.id_aliases});
    }
    catalog::prune_and_filter_aliases(identities, alias_state, active_uuids, alias_state_changed);
    for (std::size_t i = 0; i < apps.size(); ++i) {
      apps[i].id_aliases = std::move(identities[i].aliases);
    }
  }

  std::optional<ctx_t> resolve_app_from_snapshot(const std::vector<ctx_t> &apps, const std::string &appid, const std::string &appuuid) {
    std::vector<catalog::app_identity_t> identities;
    identities.reserve(apps.size());
    for (const auto &app : apps) {
      identities.push_back({app.name, app.uuid, {}, app.art_version, app.id, app.id_aliases});
    }
    const auto resolved = catalog::resolve_app(identities, appid, appuuid);
    return resolved ? std::optional<ctx_t> {apps[*resolved]} : std::nullopt;
  }

  std::tuple<std::string, std::string> calculate_app_id(
    const std::string &app_name,
    const std::string &app_uuid,
    std::string app_image_path,
    int index
  ) {
    // Prefer the persistent app UUID for stable client-facing IDs. Artwork can be
    // refreshed by Playnite sync, so image bytes must not affect launch identity.
    std::vector<std::string> to_hash;
    if (!app_uuid.empty()) {
      to_hash.push_back(app_uuid);
    } else {
      // Legacy fallback for app entries that predate UUID normalization.
      to_hash.push_back(app_name);
      auto file_path = validate_app_image_path(app_image_path);
      if (file_path != DEFAULT_APP_IMAGE_PATH) {
        auto file_hash = calculate_sha256(file_path);
        if (file_hash) {
          to_hash.push_back(file_hash.value());
        } else {
          BOOST_LOG(warning) << "Failed to compute SHA256 for image ["sv << file_path << "], falling back to path for app ID hash";
          // Fallback to just hashing image path.
          to_hash.push_back(file_path);
        }
      }
    }

    const std::string legacy_image_identity = to_hash.size() > 1 ? to_hash[1] : std::string {};
    return catalog::calculate_ids(app_name, app_uuid, legacy_image_identity, index);
  }

  void assign_unique_generated_app_id(ctx_t &ctx, int index, std::set<std::string> &ids, const std::vector<ctx_t> &apps) {
    const auto [primary, indexed] = calculate_app_id(ctx.name, ctx.uuid, ctx.image_path, index);
    const auto available = [&ids, &apps](const std::string &id) {
      std::int32_t value {};
      const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), value);
      return error == std::errc {} && end == id.data() + id.size() && value > 0 &&
             remote_session::identify(value) == remote_session::control_e::none && !ids.contains(id) &&
             !resolve_app_from_snapshot(apps, id, "");
    };
    ctx.id = available(primary) ? primary : indexed;
    // Retain configured aliases that still resolve, including after partial
    // parsing skips pruning. Preserve nonconflicting primary/indexed IDs;
    // do not retain an unavailable candidate as a native-row alias.
    std::uint32_t candidate {};
    std::from_chars(ctx.id.data(), ctx.id.data() + ctx.id.size(), candidate);
    while (!available(ctx.id)) {
      candidate = candidate >= std::numeric_limits<std::int32_t>::max() ? 1 : candidate + 1;
      ctx.id = std::to_string(candidate);
    }
    ids.insert(ctx.id);
  }

  /**
   * @brief Migrate the applications stored in the file tree by merging in a new app.
   *
   * This function updates the application entries in *fileTree_p* using the data in *inputTree_p*.
   * If an app in the file tree does not have a UUID, one is generated and inserted.
   * If an app with the same UUID as the new app is found, it is replaced.
   * Additionally, empty keys (such as "prep-cmd" or "detached") and keys no longer needed ("launching", "index")
   * are removed from the input.
   *
   * Legacy versions of Sunshine/Apollo stored boolean and integer values as strings.
   * The following keys are converted:
   *   - Boolean keys: "exclude-global-prep-cmd", "elevated", "auto-detach", "wait-all",
   *                     "use-app-identity", "per-client-app-identity", "virtual-display"
   *   - Integer keys: "exit-timeout"
   *
   * A migration version is stored in the file tree (under "version") so that future changes can be applied.
   *
  * @param fileTree_p Pointer to the JSON object representing the file tree.
  * @param inputTree_p Pointer to the JSON object representing the new app.
  */
  void migrate_apps(nlohmann::json *fileTree_p, nlohmann::json *inputTree_p) {
    std::string new_app_uuid;

    if (inputTree_p) {
      if (const auto error = remote_session::monitor_profile_json_error(*inputTree_p, (*fileTree_p)["apps"]); !error.empty()) {
        throw std::invalid_argument(std::string {error});
      }
      // If the input contains a non-empty "uuid", use it; otherwise generate one.
      if (inputTree_p->contains("uuid") && !(*inputTree_p)["uuid"].get<std::string>().empty()) {
        new_app_uuid = (*inputTree_p)["uuid"].get<std::string>();
      } else {
        new_app_uuid = uuid_util::uuid_t::generate().string();
        (*inputTree_p)["uuid"] = new_app_uuid;
      }

      // Remove "prep-cmd" if empty.
      if (inputTree_p->contains("prep-cmd") && (*inputTree_p)["prep-cmd"].empty()) {
        inputTree_p->erase("prep-cmd");
      }

      // Remove "detached" if empty.
      if (inputTree_p->contains("detached") && (*inputTree_p)["detached"].empty()) {
        inputTree_p->erase("detached");
      }

      // Remove keys that are no longer needed.
      inputTree_p->erase("launching");
      inputTree_p->erase("index");
    }

    // Get the current apps array; if it doesn't exist, create one.
    nlohmann::json newApps = nlohmann::json::array();
    if (fileTree_p->contains("apps") && (*fileTree_p)["apps"].is_array()) {
      for (auto &app : (*fileTree_p)["apps"]) {
        // Preserve invalid marked entries for explicit repair. Migration must
        // neither generate their identity nor reinterpret them as normal apps.
        if (!remote_session::monitor_profile_json_error(app, (*fileTree_p)["apps"]).empty()) {
          newApps.push_back(app);
          continue;
        }
        // For apps without a UUID, generate one and remove "launching".
        if (!app.contains("uuid") || app["uuid"].get<std::string>().empty()) {
          app["uuid"] = uuid_util::uuid_t::generate().string();
          app.erase("launching");
          newApps.push_back(std::move(app));
        } else {
          // If an app with the same UUID as the new app is found, replace it.
          if (!new_app_uuid.empty() && app["uuid"].get<std::string>() == new_app_uuid) {
            newApps.push_back(*inputTree_p);
            new_app_uuid.clear();
          } else {
            newApps.push_back(std::move(app));
          }
        }
      }
    }
    // If the new app's UUID has not been merged yet, add it.
    if (!new_app_uuid.empty() && inputTree_p) {
      newApps.push_back(*inputTree_p);
    }
    (*fileTree_p)["apps"] = newApps;
  }

  void migration_v2(nlohmann::json &fileTree) {
    static const int this_version = 2;
    // Determine the current migration version (default to 1 if not present).
    int file_version = 1;
    if (fileTree.contains("version")) {
      try {
        file_version = fileTree["version"].get<int>();
      } catch (const std::exception &e) {
        BOOST_LOG(info) << "Cannot parse apps.json version, treating as v1: " << e.what();
      }
    }

    // If the version is less than this_version, perform legacy conversion.
    if (file_version < this_version) {
      BOOST_LOG(info) << "Migrating app list from v1 to v2...";
      migrate_apps(&fileTree, nullptr);

      // List of keys to convert to booleans.
      std::vector<std::string> boolean_keys = {
        "allow-client-commands",
        "exclude-global-prep-cmd",
        "elevated",
        "auto-detach",
        "wait-all",
        "prefer-10bit-sdr",
        "use-app-identity",
        "per-client-app-identity",
        "virtual-display"
      };

      // List of keys to convert to integers.
      std::vector<std::string> integer_keys = {
        "exit-timeout",
        "scale-factor"
      };

      // Walk through each app and convert legacy string values.
      for (auto &app : fileTree["apps"]) {
        if (!configured_monitor_profile_error(app, fileTree).empty()) continue;
        for (const auto &key : boolean_keys) {
          if (app.contains(key)) {
            auto &_key = app[key];
            if (_key.is_string()) {
              std::string s = _key.get<std::string>();
              std::transform(s.begin(), s.end(), s.begin(), ::tolower);  // Normalize to lowercase for comparison
              _key = (s == "true" || s == "on" || s == "yes");
            } else if (_key.is_array()) {
              // Check if the array contains at least one item and interpret the first element
              if (!_key.empty() && _key[0].is_string()) {
                std::string first = _key[0].get<std::string>();
                std::transform(first.begin(), first.end(), first.begin(), ::tolower);  // Normalize
                if (first == "on" || first == "true" || first == "yes") {
                  _key = true;
                } else if (first == "off" || first == "false" || first == "no") {
                  _key = false;
              } else {
                _key = false;  // Default for unknown values
                }
              } else {
                _key = false;  // Treat empty arrays or non-string first elements as false
              }
            } else {
              // Fallback: Treat truthy/falsey cases
              if (_key.is_boolean()) {
                // Leave booleans as they are
              } else if (_key.is_number()) {
                _key = (_key.get<double>() != 0);  // Non-zero numbers are truthy
              } else if (_key.is_null()) {
                _key = false;  // Null is false
              } else {
                _key = !_key.empty();  // Non-empty objects/arrays are truthy, empty ones are falsey
              }
            }
          }
        }

        for (const auto &key : integer_keys) {
          if (app.contains(key) && app[key].is_string()) {
            std::string s = app[key].get<std::string>();
            app[key] = std::stoi(s);
          }
        }

        // For each entry in the "prep-cmd" array, convert "elevated" if necessary.
        if (app.contains("prep-cmd") && app["prep-cmd"].is_array()) {
          for (auto &prep : app["prep-cmd"]) {
            if (prep.contains("elevated") && prep["elevated"].is_string()) {
              std::string s = prep["elevated"].get<std::string>();
              prep["elevated"] = (s == "true");
            }
          }
        }
      }

      // Update migration version to this_version.
      fileTree["version"] = this_version;

      BOOST_LOG(info) << "Migrated app list from v1 to v2.";
    }
  }

  void migrate(nlohmann::json &fileTree, const std::string &fileName) {
    int last_version = 2;

    int file_version = 0;
    if (fileTree.contains("version")) {
      file_version = fileTree["version"].get<int>();
    }

    if (file_version < last_version) {
      const auto previous_file = file_handler::read_file(fileName.c_str());
      const auto previous = nlohmann::json::parse(previous_file);
      migration_v2(fileTree);
      if (const auto error = monitor_profile_changes_error(previous, fileTree, previous_file); !error.empty()) {
        throw std::invalid_argument(std::string {error});
      }
      file_handler::write_file(fileName.c_str(), fileTree.dump(4));
    }
  }

  std::optional<proc::proc_t> parse(const std::string &file_name) {
    // Prepare environment variables.
    auto this_env = bp::this_process::env();


    std::set<std::string> ids;
    std::vector<proc::ctx_t> apps;
    auto app_id_alias_state = load_app_id_alias_state();
    std::set<std::string> active_app_uuids;
    bool app_id_alias_state_changed = false;
    int i = 0;

    bool apps_parsed_ok = false;
    size_t fail_count = 0;
    do {
      // Read the JSON file into a tree.
      nlohmann::json tree;
      try {
        std::string content = file_handler::read_file(file_name.c_str());
        tree = nlohmann::json::parse(content);
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Couldn't read apps.json properly! Apps will not be loaded."sv;
        break;
      }

      try {
        migrate(tree, file_name);

        if (tree.contains("env") && tree["env"].is_object()) {
          for (auto &item : tree["env"].items()) {
            if (!is_valid_env_key(item.key())) {
              BOOST_LOG(warning) << "Skipping invalid environment variable name ["sv << item.key() << ']';
              continue;
            }
            this_env[item.key()] = parse_env_val(this_env, item.value().get<std::string>());
          }
        }

        // Ensure the "apps" array exists.
        if (!tree.contains("apps") || !tree["apps"].is_array()) {
          BOOST_LOG(warning) << "No apps were defined in apps.json!!!"sv;
          break;
        }

        // Iterate over each application in the "apps" array.
        for (auto &app_node : tree["apps"]) {
          const int json_index = i++;
          if (const auto error = configured_monitor_profile_error(app_node, tree); !error.empty()) {
            BOOST_LOG(warning) << "Skipping configured Remote Monitor profile at JSON index " << json_index << ": " << error;
            continue;
          }
          proc::ctx_t ctx {};
          ctx.configured_index = static_cast<std::size_t>(json_index);
          ctx.idx = std::to_string(json_index);
          ctx.uuid = app_node.at("uuid");

          // Build the list of preparation commands.
          std::vector<proc::cmd_t> prep_cmds;
          bool exclude_global_prep = app_node.value("exclude-global-prep-cmd", false);
          if (!exclude_global_prep) {
            prep_cmds.reserve(config::sunshine.prep_cmds.size());
            for (auto &prep_cmd : config::sunshine.prep_cmds) {
              auto do_cmd = parse_env_val(this_env, prep_cmd.do_cmd);
              auto undo_cmd = parse_env_val(this_env, prep_cmd.undo_cmd);
              prep_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(prep_cmd.elevated)
              );
            }
          }

          if (app_node.contains("prep-cmd") && app_node["prep-cmd"].is_array()) {
            const auto &prep_nodes = app_node["prep-cmd"];
            prep_cmds.reserve(prep_cmds.size() + prep_nodes.size());
            for (const auto &prep_node : prep_nodes) {
              std::string do_cmd = parse_env_val(this_env, prep_node.value("do", ""));
              std::string undo_cmd = parse_env_val(this_env, prep_node.value("undo", ""));
              bool elevated = prep_node.value("elevated", false);

              prep_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(elevated)
              );
            }
          }

          // Build the list of pause/resume commands.
          std::vector<proc::cmd_t> state_cmds;
          bool exclude_global_state_cmds = app_node.value("exclude-global-state-cmd", false);
          if (!exclude_global_state_cmds) {
            state_cmds.reserve(config::sunshine.state_cmds.size());
            for (auto &state_cmd : config::sunshine.state_cmds) {
              auto do_cmd = parse_env_val(this_env, state_cmd.do_cmd);
              auto undo_cmd = parse_env_val(this_env, state_cmd.undo_cmd);
              state_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(state_cmd.elevated)
              );
            }
          }
          if (app_node.contains("state-cmd") && app_node["state-cmd"].is_array()) {
            for (auto &prep_node : app_node["state-cmd"]) {
              std::string do_cmd = parse_env_val(this_env, prep_node.value("do", ""));
              std::string undo_cmd = parse_env_val(this_env, prep_node.value("undo", ""));
              bool elevated = prep_node.value("elevated", false);
              state_cmds.emplace_back(
                std::move(do_cmd),
                std::move(undo_cmd),
                std::move(elevated)
              );
            }
          }

          // Build the list of detached commands.
          std::vector<std::string> detached;
          if (app_node.contains("detached") && app_node["detached"].is_array()) {
            for (auto &detached_val : app_node["detached"]) {
              detached.emplace_back(parse_env_val(this_env, detached_val.get<std::string>()));
            }
          }

          // Process other fields.
          if (app_node.contains("output")) {
            ctx.output = parse_env_val(this_env, app_node.value("output", ""));
          }
          if (app_node.contains("display-output")) {
            ctx.output_name_override = parse_env_val(this_env, app_node.value("display-output", ""));
          }
          std::string name = parse_env_val(this_env, app_node.value("name", ""));
          if (app_node.contains("cmd")) {
            ctx.cmd = parse_env_val(this_env, app_node.value("cmd", ""));
          }
          if (app_node.contains("working-dir")) {
            ctx.working_dir = parse_env_val(this_env, app_node.value("working-dir", ""));
          }
          if (app_node.contains("steam-id") && app_node["steam-id"].is_string()) {
            ctx.steam_id = parse_env_val(this_env, app_node["steam-id"].get<std::string>());
          }
          if (app_node.contains("steam-install-dir") && app_node["steam-install-dir"].is_string()) {
            ctx.steam_install_dir = parse_env_val(this_env, app_node["steam-install-dir"].get<std::string>());
          }
          if (app_node.contains("lutris-id") && app_node["lutris-id"].is_string()) {
            ctx.lutris_id = parse_env_val(this_env, app_node["lutris-id"].get<std::string>());
          }
          if (app_node.contains("lutris-directory") && app_node["lutris-directory"].is_string()) {
            ctx.lutris_directory = parse_env_val(this_env, app_node["lutris-directory"].get<std::string>());
          }
          if (app_node.contains("image-path")) {
            ctx.image_path = parse_env_val(this_env, app_node.value("image-path", ""));
          }

          // Parse per-app global config overrides, keeping values in raw config-file format.
          if (app_node.contains("config-overrides") && app_node["config-overrides"].is_object()) {
            for (const auto &item : app_node["config-overrides"].items()) {
              const auto &val = item.value();
              if (val.is_null()) {
                continue;
              }
              std::string encoded;
              if (val.is_string()) {
                encoded = parse_env_val(this_env, val.get<std::string>());
              } else {
                encoded = val.dump();
              }
              if (!encoded.empty()) {
                ctx.config_overrides.emplace(item.key(), std::move(encoded));
              }
            }
          }
          {
            std::unordered_map<std::string, std::string> normalized_overrides;
            config::merge_config_overrides(normalized_overrides, ctx.config_overrides);
            ctx.config_overrides = std::move(normalized_overrides);
          }

        ctx.dualsense_haptics = util::get_non_string_json_value<bool>(app_node, "dualsense-haptics", false);
        ctx.frame_gen_limiter_fix = util::get_non_string_json_value<bool>(app_node, "frame-gen-limiter-fix", util::get_non_string_json_value<bool>(app_node, "dlss-framegen-limiter-fix", false));
        ctx.elevated = util::get_non_string_json_value<bool>(app_node, "elevated", false);
        ctx.virtual_screen = util::get_non_string_json_value<bool>(app_node, "virtual-screen", false);
        ctx.remote_monitor_profile = app_node.contains("remote-monitor-profile") &&
          app_node["remote-monitor-profile"].is_boolean() && app_node["remote-monitor-profile"].get<bool>();
        if (ctx.remote_monitor_profile) ctx.monitor_target = remote_session::monitor_target_from_json(app_node);
        ctx.auto_detach = util::get_non_string_json_value<bool>(app_node, "auto-detach", true);
        ctx.wait_all = util::get_non_string_json_value<bool>(app_node, "wait-all", true);
        ctx.exit_timeout = std::chrono::seconds {util::get_non_string_json_value<int>(app_node, "exit-timeout", 10)};
        ctx.virtual_display = util::get_non_string_json_value<bool>(app_node, "virtual-display", false);
        ctx.virtual_display_primary = util::get_non_string_json_value<bool>(app_node, "virtual-display-primary", false);
        ctx.scale_factor = util::get_non_string_json_value<int>(app_node, "scale-factor", 100);
        ctx.use_app_identity = util::get_non_string_json_value<bool>(app_node, "use-app-identity", false);
        ctx.per_client_app_identity = util::get_non_string_json_value<bool>(app_node, "per-client-app-identity", false);
        ctx.allow_client_commands = util::get_non_string_json_value<bool>(app_node, "allow-client-commands", true);
        ctx.terminate_on_pause = util::get_non_string_json_value<bool>(app_node, "terminate-on-pause", false);
        ctx.gamepad = app_node.value("gamepad", "");
        const bool frame_generation_capture_fix_enabled =
          util::get_non_string_json_value<bool>(app_node, "gen1-framegen-fix", util::get_non_string_json_value<bool>(app_node, "dlss-framegen-capture-fix", false)) ||
          util::get_non_string_json_value<bool>(app_node, "gen2-framegen-fix", false);
        ctx.gen1_framegen_fix = frame_generation_capture_fix_enabled;
        ctx.gen2_framegen_fix = false;
        auto virtual_display_mode = util::get_non_string_json_value<std::string>(app_node, "virtual-display-mode", "");
        auto virtual_display_layout = util::get_non_string_json_value<std::string>(app_node, "virtual-display-layout", "");

        if (ctx.virtual_screen) {
          if (!virtual_display_mode.empty()) {
            auto normalized = boost::algorithm::to_lower_copy(virtual_display_mode);
            if (normalized == "disabled") {
              ctx.virtual_display_mode_override = config::video_t::virtual_display_mode_e::disabled;
            } else if (normalized == "per_client") {
              ctx.virtual_display_mode_override = config::video_t::virtual_display_mode_e::per_client;
            } else if (normalized == "shared") {
              ctx.virtual_display_mode_override = config::video_t::virtual_display_mode_e::shared;
            }
          }
        }

        // macOS gives every stream a virtual display, so any app can pick its layout.
        constexpr bool app_picks_layout = true;
        if (app_picks_layout && !virtual_display_layout.empty()) {
          ctx.virtual_display_layout_override = config::parse_virtual_display_layout(virtual_display_layout);
        }

        std::optional<int> lossless_scaling_launch_delay;
        if (app_node.contains("lossless-scaling-launch-delay")) {
          lossless_scaling_launch_delay = util::get_non_string_json_value<int>(app_node, "lossless-scaling-launch-delay", 0);
        }
        std::optional<bool> legacy_override;
        if (app_node.contains("lossless-scaling-legacy-auto-detect")) {
          legacy_override = util::get_non_string_json_value<bool>(app_node, "lossless-scaling-legacy-auto-detect", false);
        }
        if (app_node.contains("prefer-10bit-sdr") && !app_node["prefer-10bit-sdr"].is_null()) {
          ctx.prefer_10bit_sdr = util::get_non_string_json_value<bool>(app_node, "prefer-10bit-sdr", false);
        }
        std::optional<std::string> dd_config_override;
        if (app_node.contains("dd-configuration-option")) {
          dd_config_override = util::get_non_string_json_value<std::string>(app_node, "dd-configuration-option", "");
        }
        ctx.lossless_scaling_launch_delay_seconds =
          std::max(0, lossless_scaling_launch_delay.value_or(kLosslessScalingDefaultLaunchDelaySeconds));
        ctx.lossless_scaling_legacy_auto_detect = legacy_override.value_or(config::lossless_scaling.legacy_auto_detect);
        if (dd_config_override && !dd_config_override->empty()) {
          const auto trimmed = boost::algorithm::trim_copy(*dd_config_override);
          if (boost::iequals(trimmed, "verify_only")) {
            ctx.dd_config_option_override = config::video_t::dd_t::config_option_e::verify_only;
          } else if (boost::iequals(trimmed, "ensure_active")) {
            ctx.dd_config_option_override = config::video_t::dd_t::config_option_e::ensure_active;
          } else if (boost::iequals(trimmed, "ensure_primary")) {
            ctx.dd_config_option_override = config::video_t::dd_t::config_option_e::ensure_primary;
          } else if (boost::iequals(trimmed, "ensure_only_display")) {
            ctx.dd_config_option_override = config::video_t::dd_t::config_option_e::ensure_only_display;
          } else if (boost::iequals(trimmed, "disabled")) {
            ctx.dd_config_option_override = config::video_t::dd_t::config_option_e::disabled;
          } else {
            ctx.dd_config_option_override.reset();
          }
        }

        ctx.playnite_id.clear();
        if (app_node.contains("playnite-id") && app_node["playnite-id"].is_string()) {
          try {
            ctx.playnite_id = parse_env_val(this_env, app_node["playnite-id"].get<std::string>());
          } catch (...) {
            ctx.playnite_id.clear();
          }
        }
        ctx.playnite_fullscreen = false;
        if (app_node.contains("playnite-fullscreen")) {
          try {
            const auto &flag = app_node["playnite-fullscreen"];
            if (flag.is_boolean()) {
              ctx.playnite_fullscreen = flag.get<bool>();
            } else if (flag.is_number_integer()) {
              ctx.playnite_fullscreen = flag.get<int>() != 0;
            } else if (flag.is_string()) {
              auto text = flag.get<std::string>();
              boost::algorithm::trim(text);
              boost::algorithm::to_lower(text);
              ctx.playnite_fullscreen = (text == "true" || text == "1" || text == "yes");
            }
          } catch (...) {
            ctx.playnite_fullscreen = false;
          }
        }

        const bool has_lossless_scaling_enabled = app_node.contains("lossless-scaling-enabled");
        ctx.lossless_scaling_enabled =
          util::get_non_string_json_value<bool>(app_node, "lossless-scaling-enabled", false);
        ctx.lossless_scaling_framegen = util::get_non_string_json_value<bool>(app_node, "lossless-scaling-framegen", false);
        if (!has_lossless_scaling_enabled) {
          ctx.lossless_scaling_enabled = ctx.lossless_scaling_framegen;
        }
        ctx.frame_generation_provider = "lossless-scaling";
        if (auto it = app_node.find("frame-generation-provider"); it != app_node.end() && it->is_string()) {
          ctx.frame_generation_provider = normalize_frame_generation_provider(it->get<std::string>());
        }
        if (auto it = app_node.find("frame-generation-mode"); it != app_node.end() && it->is_string()) {
          const auto trimmed_mode = boost::algorithm::trim_copy(it->get<std::string>());
          if (boost::iequals(trimmed_mode, "off") || boost::iequals(trimmed_mode, "none") || boost::iequals(trimmed_mode, "disabled")) {
            ctx.frame_generation_enabled = false;
            ctx.lossless_scaling_framegen = false;
            ctx.frame_generation_provider = "lossless-scaling";
            // Frame generation explicitly off: legacy capture-fix flags must not re-enable it.
            ctx.gen1_framegen_fix = false;
          } else {
            ctx.frame_generation_provider = normalize_frame_generation_provider(trimmed_mode);
            ctx.frame_generation_enabled = true;
            ctx.lossless_scaling_framegen = ctx.frame_generation_provider == "lossless-scaling";
          }
        } else {
          ctx.frame_generation_enabled =
            ctx.lossless_scaling_framegen ||
            ctx.frame_generation_provider == "game-provided" ||
            ctx.frame_generation_provider == "nvidia-smooth-motion" ||
            ctx.gen1_framegen_fix ||
            ctx.gen2_framegen_fix;
        }
        ctx.lossless_scaling_target_fps.reset();
        double lossless_target_fps = util::get_non_string_json_value<double>(app_node, "lossless-scaling-target-fps", 0.0);
        if (lossless_target_fps > 0) {
          ctx.lossless_scaling_target_fps = lossless_target_fps;
        }
        ctx.lossless_scaling_rtss_limit.reset();
        int lossless_rtss_limit = util::get_non_string_json_value<int>(app_node, "lossless-scaling-rtss-limit", 0);
        if (lossless_rtss_limit > 0) {
          ctx.lossless_scaling_rtss_limit = lossless_rtss_limit;
        }
        ctx.lossless_scaling_profile = LOSSLESS_PROFILE_CUSTOM;
        if (auto it = app_node.find("lossless-scaling-profile"); it != app_node.end() && it->is_string()) {
          if (boost::iequals(it->get<std::string>(), LOSSLESS_PROFILE_RECOMMENDED)) {
            ctx.lossless_scaling_profile = LOSSLESS_PROFILE_RECOMMENDED;
          }
        }
        if (auto it = app_node.find("lossless-scaling-recommended"); it != app_node.end()) {
          populate_lossless_overrides(*it, ctx.lossless_scaling_recommended);
        }
        if (auto it = app_node.find("lossless-scaling-custom"); it != app_node.end()) {
          populate_lossless_overrides(*it, ctx.lossless_scaling_custom);
        }
        if (!ctx.lossless_scaling_framegen) {
          ctx.lossless_scaling_target_fps.reset();
          ctx.lossless_scaling_rtss_limit.reset();
        }

        // Calculate a unique application id.
        assign_compatible_app_id(ctx, name, json_index, ids, app_id_alias_state, active_app_uuids, app_id_alias_state_changed);

        ctx.name = std::move(name);
        ctx.prep_cmds = std::move(prep_cmds);
        ctx.state_cmds = std::move(state_cmds);
        ctx.detached = std::move(detached);

        apps.emplace_back(std::move(ctx));
        }

        fail_count = 0;
        apps_parsed_ok = true;
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Error happened during app loading: "sv << e.what();

        fail_count += 1;

        if (fail_count >= 3) {
          // No hope for recovering
          BOOST_LOG(warning) << "Couldn't parse/migrate apps.json properly! Apps will not be loaded."sv;
          break;
        }

        BOOST_LOG(warning) << "App format is still invalid! Trying to re-migrate the app list..."sv;

        // Always try migrating from scratch when error happened
        tree["version"] = 0;

        try {
          migrate(tree, file_name);
        } catch (std::exception &e) {
          BOOST_LOG(error) << "Error happened during migration: "sv << e.what();
          break;
        }

        this_env = bp::this_process::env();
        ids.clear();
        apps.clear();
        i = 0;

        continue;
      }

      break;
    } while (fail_count < 3);

    if (fail_count > 0) {
      BOOST_LOG(warning) << "No applications configured, adding fallback Desktop entry.";
      proc::ctx_t ctx {};
      ctx.idx = std::to_string(i);
      ctx.uuid = FALLBACK_DESKTOP_UUID;  // Placeholder UUID
      ctx.name = "Desktop (fallback)";
      ctx.image_path = parse_env_val(this_env, "desktop-alt.png");
      ctx.virtual_display = false;
      ctx.scale_factor = 100;
      ctx.use_app_identity = false;
      ctx.per_client_app_identity = false;
      ctx.allow_client_commands = false;
      ctx.terminate_on_pause = false;

      ctx.elevated = false;
      ctx.auto_detach = true;
      ctx.wait_all = false;  // Desktop doesn't have a specific command to wait for
      ctx.exit_timeout = 5s;

      // Calculate unique ID
      assign_unique_generated_app_id(ctx, i++, ids, apps);

      apps.emplace_back(std::move(ctx));
    }

    // Virtual Display entry

    if (config::input.enable_input_only_mode) {
      // Input Only entry
      {
        proc::ctx_t ctx {};
        ctx.idx = std::to_string(i);
        ctx.uuid = REMOTE_INPUT_UUID;
        ctx.name = "Remote Input";
        ctx.image_path = parse_env_val(this_env, "input_only.png");
        ctx.virtual_display = false;
        ctx.scale_factor = 100;
        ctx.use_app_identity = false;
        ctx.per_client_app_identity = false;
        ctx.allow_client_commands = false;
        ctx.terminate_on_pause = true;  // There's no need to keep an active input only session ongoing

        ctx.elevated = false;
        ctx.auto_detach = true;
        ctx.wait_all = true;
        ctx.exit_timeout = 5s;

        assign_unique_generated_app_id(ctx, i++, ids, apps);

        input_only_app_id_str = ctx.id;
        input_only_app_id = util::from_view(ctx.id);

        apps.emplace_back(std::move(ctx));
      }
    }

    // Terminate entry
    {
      proc::ctx_t ctx {};
      ctx.idx = std::to_string(i);
      ctx.uuid = TERMINATE_APP_UUID;
      ctx.name = "Terminate";
      ctx.image_path = parse_env_val(this_env, "terminate.png");
      ctx.virtual_display = false;
      ctx.scale_factor = 100;
      ctx.use_app_identity = false;
      ctx.per_client_app_identity = false;
      ctx.allow_client_commands = false;
      ctx.terminate_on_pause = false;

      ctx.elevated = false;
      ctx.auto_detach = true;
      ctx.wait_all = true;
      ctx.exit_timeout = 5s;

      assign_unique_generated_app_id(ctx, i++, ids, apps);

      terminate_app_id_str = ctx.id;
      terminate_app_id = util::from_view(ctx.id);

      apps.emplace_back(std::move(ctx));
    }

    // Only reconcile the persisted alias map when apps.json actually parsed. A failed or partial
    // parse leaves active_app_uuids empty or incomplete, so pruning here would erase the aliases of
    // apps that still exist and permanently break their cover-versioned IDs on the next good parse.
    if (apps_parsed_ok) {
      prune_and_filter_app_id_alias_state(apps, app_id_alias_state, active_app_uuids, app_id_alias_state_changed);
      if (app_id_alias_state_changed) {
        save_app_id_alias_state(app_id_alias_state);
      }
    }

    return proc::proc_t {
      std::move(this_env),
      std::move(apps)
    };
  }

  void refresh(const std::string &file_name, bool needs_terminate) {
    // Preserve the target's explicit one-time startup termination policy. A
    // delayed catalog retry must not terminate a subsequently launched app.
    if (needs_terminate) {
      proc.terminate(false, false);
    }
    catalog::refresh(file_name,
      {nvhttp::stream_lifecycle_mutex(), config::apply_gate_mutex(), confighttp::apps_file_mutex()}, proc.catalog_state(),
      [](const std::string &path) -> std::optional<catalog::snapshot_t> {
        auto parsed = proc::parse(path);
        if (!parsed) {
          return std::nullopt;
        }
        return catalog::snapshot_t {parsed->release_env(), parsed->release_apps()};
      },
      [](catalog::snapshot_t &&parsed) {
        proc = proc_t {std::move(parsed.environment), std::move(parsed.apps)};
      },
      [](std::function<void()> retry, std::chrono::milliseconds delay) {
        task_pool.pushDelayed(std::move(retry), delay);
      });
  }

  catalog::state_view_t proc_t::catalog_state() {
    return {_app_id, _env, _pending_catalog_environment, _stream_owned_environment_keys, _apps, _app, _apps_mutex};
  }

  void proc_t::update_apps(std::vector<ctx_t> &&apps, bp::environment &&env) {
    catalog::update_apps(catalog_state(), std::move(apps), std::move(env));
  }

  std::vector<ctx_t> proc_t::release_apps() {
    return std::move(_apps);
  }

  bp::environment proc_t::release_env() {
    return std::move(_env);
  }
}  // namespace proc
