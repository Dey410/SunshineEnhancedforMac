/**
 * @file src/config.cpp
 * @brief Definitions for the configuration of Sunshine.
 */
// standard includes
#include "managed_app_focus.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <stop_token>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// lib includes
#include <boost/asio.hpp>
#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "config.h"
#include "config_key.h"
#include "config_steam.h"
#include "config_virtual_display_layout.h"
#include "control_peer_timeout.h"
#include "entry_handler.h"
#include "file_handler.h"
#include "globals.h"
#include "host_stats.h"
#include "httpcommon.h"
#include "logging.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "process_catalog.h"
#include "rtsp.h"
#include "session_history.h"
#include "state_storage.h"
#include "stream.h"
#include "utility.h"
#include "version_compare.h"
#include "video.h"
#include "virtual_display_scale.h"

#include "platform/macos/virtual_display.h"

namespace fs = std::filesystem;
using namespace std::literals;

#define CA_DIR "credentials"
#define PRIVATE_KEY_FILE CA_DIR "/cakey.pem"
#define CERTIFICATE_FILE CA_DIR "/cacert.pem"

#define APPS_JSON_PATH platf::appdata().string() + "/apps.json"

namespace config {
  namespace {
    void update_base_session_input_config_snapshot(const std::unordered_map<std::string, std::string> &vars);
    void update_base_adapter_config_snapshot(
      const std::unordered_map<std::string, std::string> &vars
    );
  }

  namespace vt {

    enum coder_e : int {
      _auto = 0,  ///< Auto
      cabac,  ///< CABAC
      cavlc  ///< CAVLC
    };

    int coder_from_view(const ::std::string_view &coder) {
      if (coder == "auto"sv) {
        return _auto;
      }
      if (coder == "cabac"sv || coder == "ac"sv) {
        return cabac;
      }
      if (coder == "cavlc"sv || coder == "vlc"sv) {
        return cavlc;
      }

      return -1;
    }

    int allow_software_from_view(const ::std::string_view &software) {
      if (software == "allowed"sv || software == "forced") {
        return 1;
      }

      return 0;
    }

    int force_software_from_view(const ::std::string_view &software) {
      if (software == "forced") {
        return 1;
      }

      return 0;
    }

    int rt_from_view(const ::std::string_view &rt) {
      if (rt == "disabled" || rt == "off" || rt == "0") {
        return 0;
      }

      return 1;
    }

  }  // namespace vt

  namespace sw {
    int svtav1_preset_from_view(const ::std::string_view &preset) {
#define _CONVERT_(x, y) \
  if (preset == #x##sv) \
  return y
      _CONVERT_(veryslow, 1);
      _CONVERT_(slower, 2);
      _CONVERT_(slow, 4);
      _CONVERT_(medium, 5);
      _CONVERT_(fast, 7);
      _CONVERT_(faster, 9);
      _CONVERT_(veryfast, 10);
      _CONVERT_(superfast, 11);
      _CONVERT_(ultrafast, 12);
#undef _CONVERT_
      return 11;  // Default to superfast
    }
  }  // namespace sw

  namespace dd {
    video_t::dd_t::config_option_e config_option_from_view(const ::std::string_view value) {
#define _CONVERT_(x) \
  if (value == #x##sv) \
  return video_t::dd_t::config_option_e::x
      _CONVERT_(disabled);
      _CONVERT_(verify_only);
      _CONVERT_(ensure_active);
      _CONVERT_(ensure_primary);
      _CONVERT_(ensure_only_display);
#undef _CONVERT_
      return video_t::dd_t::config_option_e::disabled;  // Default to this if value is invalid
    }

  }  // namespace dd

  video_t::virtual_display_mode_e virtual_display_mode_from_view(const ::std::string_view value) {
#define _CONVERT_(x) \
  if (value == #x##sv) \
  return video_t::virtual_display_mode_e::x
    _CONVERT_(disabled);
    _CONVERT_(per_client);
    _CONVERT_(shared);
#undef _CONVERT_
    return video_t::virtual_display_mode_e::per_client;  // Default to virtual display when unspecified
  }

  video_t::virtual_display_layout_e virtual_display_layout_from_view(const ::std::string_view value) {
    return parse_virtual_display_layout(value).value_or(video_t::virtual_display_layout_e::exclusive);
  }

  video_t video {
    true,  // limit_framerate

    0,  // hevc_mode
    0,  // av1_mode

    2,  // min_threads
    {
      "superfast"s,  // preset
      "zerolatency"s,  // tune
      11,  // superfast
    },  // software

    {
      0,
      0,
      1,
      -1,
    },  // vt

    {},  // encoder
    {},  // adapter_name
    {},  // adapter_pnp_id
    {},  // output_name

    video_t::virtual_display_mode_e::per_client,  // virtual_display_mode
    video_t::virtual_display_layout_e::automatic,  // virtual_display_layout
    true,  // virtual_display_keep_while_paused

    false,  // remote_monitor_mute_audio
    false,  // remote_monitor_disconnect_on_stream_end
    false,  // remote_monitor_disconnect_on_client_disconnect
    false,  // remote_monitor_terminate_on_first_request
    true,  // remote_monitor_confirm_app_replacement

    {
      video_t::dd_t::config_option_e::verify_only,  // configuration_option
      {},  // config_revert_on_disconnect
      7200,  // paused_virtual_display_timeout_secs (2 hours)
      0,  // virtual_display_scale_percent
    },  // display_device

    0,  // max_bitrate
    20,  // minimum_fps_target (FPS; 0 uses the capture/encoder path fallback)
    "1920x1080x60",  // fallback_mode
  };

  audio_t audio {
    {},  // audio_sink
    {},  // virtual_sink
    true,  // stream audio
    true,  // keep_sink_default
    true,  // auto_capture
  };

  stream_t stream {
    10s,  // ping_timeout

    APPS_JSON_PATH,

    20,  // fecPercentage
    64,  // video_max_batch_size_kb
    false,  // pacing_batch_demand_limit (experimental per-call demand-based sizing; default off)
    false,  // pacing_group_demand_limit (experimental per-frame group pacing; default off)
    false,  // host_adaptive_pacing (experimental loss-responsive packet spacing; default off)

    ENCRYPTION_MODE_NEVER,  // lan_encryption_mode
    ENCRYPTION_MODE_OPPORTUNISTIC,  // wan_encryption_mode

    0,  // pacing_max_bitrate_kbps (0 = legacy 1 Gbps Ethernet assumption)
    0,  // packetsize (0 = off)
  };

  nvhttp_t nvhttp {
    "pc",  // local management API origin policy (loopback only by default)

    PRIVATE_KEY_FILE,
    CERTIFICATE_FILE,

    platf::get_host_name(),  // sunshine_name,
    "sunshine_state.json"s,  // file_state
    "vibeshine_state.json"s,  // vibeshine_file_state
    {},  // external_ip
    false,  // usb_wired_streaming_enabled
  };

  input_t input {
    {
      {0x10, 0xA0},
      {0x11, 0xA2},
      {0x12, 0xA4},
    },
    0,  // guide_button_key (disabled)
    0,  // guide_button_controller (first controller of the sending client)
    -1ms,  // back_button_timeout
    500ms,  // key_repeat_delay
    std::chrono::duration<double> {1 / 24.9},  // key_repeat_period

    {
      platf::supported_gamepads(nullptr).front().name.data(),
      platf::supported_gamepads(nullptr).front().name.size(),
    },  // Default gamepad
    1.0,  // dualsense_haptics_gain

    true,  // keyboard enabled
    true,  // mouse enabled
    true,  // controller enabled
    true,  // high resolution scrolling
    true,  // native pen/touch support
    false,  // enable input only mode
  };

  namespace {
    constexpr std::string_view default_config_filename = "sunshine.conf";
    constexpr std::string_view default_log_filename = "sunshine.log";

    int default_min_log_level() {
      if (version_compare::is_prerelease_build(PROJECT_BUILD_CHANNEL, PROJECT_VERSION)) {
        return 1;
      }
      return 2;
    }
  }  // namespace

  sunshine_t sunshine {
    false,  // hide_tray_controls
    true,  // enable_pairing
    true,  // enable_discovery
    false,  // envvar_compatibility_mode
    "en",  // locale
    default_min_log_level(),  // min_log_level
    0,  // flags
    {},  // User file
    {},  // Username
    {},  // Password
    {},  // Password Salt
    (platf::appdata() / default_config_filename).string(),  // config file
    {},  // cmd args
    47989,  // Base port number
    "ipv4",  // Address family
    {},  // Bind address
    (platf::appdata() / default_log_filename).string(),  // log file
    true,  // notify_pre_releases
    false,  // legacy_ordering
    true,  // system_tray
    {},  // prep commands
    {},  // state commands
    {},  // server commands
    std::chrono::hours {2},  // session_token_ttl default 2h
    std::chrono::hours {24 * 7},  // remember_me_refresh_token_ttl default 7d
    86400,  // update_check_interval_seconds default 24h
    true,  // session_history_enabled
    0,  // session_history_ttl_days (disabled by default)
    0  // session_history_db_size_limit_mb (disabled by default)
  };

  namespace {
    // Only completed applies publish this setting; the control thread never
    // reads the mutable/reset-in-progress configuration objects.
    std::atomic<std::uint32_t> g_control_peer_timeout_ms {0};

    hardware_metrics_config_t g_hardware_metrics_config;

    const video_t default_video = video;
    const audio_t default_audio = audio;
    const stream_t default_stream = stream;
    const input_t default_input = input;
    const sunshine_t default_sunshine = sunshine;

    std::unordered_map<std::string, std::string> command_line_overrides;

    void reset_runtime_config_to_defaults() {
      const auto preserved_username = sunshine.username;
      const auto preserved_password = sunshine.password;
      const auto preserved_salt = sunshine.salt;
      const auto preserved_config_file = sunshine.config_file;
      const auto preserved_cmd = sunshine.cmd;

      video = default_video;
      audio = default_audio;
      stream = default_stream;
      input = default_input;

      sunshine = default_sunshine;
      sunshine.username = preserved_username;
      sunshine.password = preserved_password;
      sunshine.salt = preserved_salt;
      sunshine.config_file = preserved_config_file;
      sunshine.cmd = preserved_cmd;
    }
  }  // namespace

  std::chrono::milliseconds get_control_peer_timeout() {
    return std::chrono::milliseconds {g_control_peer_timeout_ms.load(std::memory_order_acquire)};
  }

  hardware_metrics_settings_t get_hardware_metrics_settings() {
    return g_hardware_metrics_config.snapshot();
  }

  bool endline(char ch) {
    return ch == '\r' || ch == '\n';
  }

  bool space_tab(char ch) {
    return ch == ' ' || ch == '\t';
  }

  bool whitespace(char ch) {
    return space_tab(ch) || endline(ch);
  }

  std::string to_string(const char *begin, const char *end) {
    std::string result;

    KITTY_WHILE_LOOP(auto pos = begin, pos != end, {
      auto comment = std::find(pos, end, '#');
      auto endl = std::find_if(comment, end, endline);

      result.append(pos, comment);

      pos = endl;
    })

    return result;
  }

  template<class It>
  It skip_list(It skipper, It end) {
    int stack = 1;
    while (skipper != end && stack) {
      if (*skipper == '[') {
        ++stack;
      }
      if (*skipper == ']') {
        --stack;
      }

      ++skipper;
    }

    return skipper;
  }

  std::pair<
    ::std::string_view::const_iterator,
    ::std::optional<std::pair<std::string, std::string>>>
    parse_option(::std::string_view::const_iterator begin, ::std::string_view::const_iterator end) {
    begin = std::find_if_not(begin, end, whitespace);
    auto endl = std::find_if(begin, end, endline);
    auto endc = std::find(begin, endl, '#');
    endc = std::find_if(std::make_reverse_iterator(endc), std::make_reverse_iterator(begin), std::not_fn(whitespace)).base();

    auto eq = std::find(begin, endc, '=');
    if (eq == endc || eq == begin) {
      return std::make_pair(endl, std::nullopt);
    }

    auto end_name = std::find_if_not(std::make_reverse_iterator(eq), std::make_reverse_iterator(begin), space_tab).base();
    auto begin_val = std::find_if_not(eq + 1, endc, space_tab);

    if (begin_val == endl) {
      return std::make_pair(endl, std::nullopt);
    }

    // Lists might contain newlines
    if (*begin_val == '[') {
      endl = skip_list(begin_val + 1, end);

      // Check if we reached the end of the file without finding a closing bracket
      // We know we have a valid closing bracket if:
      // 1. We didn't reach the end, or
      // 2. We reached the end but the last character was the matching closing bracket
      if (endl == end && end == begin_val + 1) {
        BOOST_LOG(warning) << "config: Missing ']' in config option: " << to_string(begin, end_name);
        return std::make_pair(endl, std::nullopt);
      }
    }

    return std::make_pair(
      endl,
      std::make_pair(to_string(begin, end_name), to_string(begin_val, endl))
    );
  }

  std::unordered_map<std::string, std::string> parse_config(const ::std::string_view &file_content) {
    std::unordered_map<std::string, std::string> vars;

    auto pos = std::begin(file_content);
    auto end = std::end(file_content);

    while (pos < end) {
      // auto newline = std::find_if(pos, end, [](auto ch) { return ch == '\n' || ch == '\r'; });
      TUPLE_2D(endl, var, parse_option(pos, end));

      pos = endl;
      if (pos != end) {
        pos += (*pos == '\r') ? 2 : 1;
      }

      if (!var) {
        continue;
      }

      var->first = normalize_config_key(std::move(var->first));
      if (var->first.empty()) {
        continue;
      }

      vars.emplace(std::move(*var));
    }

    return vars;
  }

  void string_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input) {
    auto it = vars.find(name);
    if (it == std::end(vars)) {
      return;
    }

    input = std::move(it->second);

    vars.erase(it);
  }

  template<typename T, typename F>
  void generic_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, T &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  void string_restricted_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input, const std::vector<::std::string_view> &allowed_vals) {
    std::string temp;
    string_f(vars, name, temp);

    for (auto &allowed_val : allowed_vals) {
      if (temp == allowed_val) {
        input = std::move(temp);
        return;
      }
    }
  }

  void path_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, fs::path &input) {
    // appdata needs to be retrieved once only
    static auto appdata = platf::appdata();

    std::string temp;
    string_f(vars, name, temp);

    if (!temp.empty()) {
      input = temp;
    }

    if (input.is_relative()) {
      input = appdata / input;
    }

    auto dir = input;
    dir.remove_filename();

    // Ensure the directories exists
    if (!fs::exists(dir)) {
      fs::create_directories(dir);
    }
  }

  void path_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::string &input) {
    fs::path temp = input;

    path_f(vars, name, temp);

    input = temp.string();
  }

  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input) {
    auto it = vars.find(name);

    if (it == std::end(vars)) {
      return;
    }

    ::std::string_view val = it->second;

    // If value is something like: "756" instead of 756
    if (val.size() >= 2 && val[0] == '"') {
      val = val.substr(1, val.size() - 2);
    }

    // If that integer is in hexadecimal
    if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
      input = util::from_hex<int>(val.substr(2));
    } else {
      input = (int) util::from_view(val);
    }

    vars.erase(it);
  }

  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, ::std::optional<int> &input) {
    auto it = vars.find(name);

    if (it == std::end(vars)) {
      return;
    }

    ::std::string_view val = it->second;

    // If value is something like: "756" instead of 756
    if (val.size() >= 2 && val[0] == '"') {
      val = val.substr(1, val.size() - 2);
    }

    // If that integer is in hexadecimal
    if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
      input = util::from_hex<int>(val.substr(2));
    } else {
      input = util::from_view(val);
    }

    vars.erase(it);
  }

  template<class F>
  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  template<class F>
  void int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, ::std::optional<int> &input, F &&f) {
    std::string tmp;
    string_f(vars, name, tmp);
    if (!tmp.empty()) {
      input = f(tmp);
    }
  }

  void int_between_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, int &input, const std::pair<int, int> &range) {
    int temp = input;

    int_f(vars, name, temp);

    TUPLE_2D_REF(lower, upper, range);
    if (temp >= lower && temp <= upper) {
      input = temp;
    }
  }

  bool to_bool(std::string &boolean) {
    std::for_each(std::begin(boolean), std::end(boolean), [](char &ch) {
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    });

    return boolean == "true"sv ||
           boolean == "yes"sv ||
           boolean == "enable"sv ||
           boolean == "enabled"sv ||
           boolean == "on"sv ||
           (std::find(std::begin(boolean), std::end(boolean), '1') != std::end(boolean));
  }

  void bool_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, bool &input) {
    std::string tmp;
    string_f(vars, name, tmp);

    if (tmp.empty()) {
      return;
    }

    input = to_bool(tmp);
  }

  void double_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, double &input) {
    std::string tmp;
    string_f(vars, name, tmp);

    if (tmp.empty()) {
      return;
    }

    char *c_str_p;
    auto val = std::strtod(tmp.c_str(), &c_str_p);

    if (c_str_p == tmp.c_str()) {
      return;
    }

    input = val;
  }

  void double_between_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, double &input, const std::pair<double, double> &range) {
    double temp = input;

    double_f(vars, name, temp);

    TUPLE_2D_REF(lower, upper, range);
    if (temp >= lower && temp <= upper) {
      input = temp;
    }
  }

  void frame_limit_millihz_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::uint32_t &input) {
    std::string value;
    string_f(vars, name, value);
    boost::algorithm::trim(value);
    if (value.empty()) {
      return;
    }

    constexpr std::uint32_t kMaxMillihz = 1'000'000;
    const auto parse_unsigned = [](std::string_view text, std::uint32_t maximum, std::uint32_t &result) {
      if (text.empty()) {
        return false;
      }
      std::uint64_t parsed = 0;
      for (const char ch : text) {
        if (ch < '0' || ch > '9') {
          return false;
        }
        const auto digit = static_cast<unsigned int>(ch - '0');
        if (digit > maximum || parsed > (maximum - digit) / 10) {
          return false;
        }
        parsed = parsed * 10 + digit;
      }
      result = static_cast<std::uint32_t>(parsed);
      return true;
    };

    const std::string_view text {value};
    const auto decimal_point = text.find('.');
    std::uint32_t millihz = 0;
    if (decimal_point == std::string_view::npos) {
      std::uint32_t whole_hertz = 0;
      if (!parse_unsigned(text, 1000, whole_hertz)) {
        BOOST_LOG(warning) << "Ignoring invalid frame_limiter_fps_limit '" << value << "'; use 0 to 1000 with up to three decimal places.";
        return;
      }
      millihz = whole_hertz * 1000;
    } else {
      if (text.find('.', decimal_point + 1) != std::string_view::npos) {
        BOOST_LOG(warning) << "Ignoring invalid frame_limiter_fps_limit '" << value << "'; use 0 to 1000 with up to three decimal places.";
        return;
      }
      std::uint32_t whole_hertz = 0;
      std::uint32_t fractional_millihz = 0;
      const auto fractional = text.substr(decimal_point + 1);
      if (fractional.empty() || fractional.size() > 3 ||
          !parse_unsigned(text.substr(0, decimal_point), 1000, whole_hertz) ||
          !parse_unsigned(fractional, 999, fractional_millihz)) {
        BOOST_LOG(warning) << "Ignoring invalid frame_limiter_fps_limit '" << value << "'; use 0 to 1000 with up to three decimal places.";
        return;
      }
      const auto scale = fractional.size() == 1 ? 100u : fractional.size() == 2 ? 10u : 1u;
      millihz = whole_hertz * 1000 + fractional_millihz * scale;
    }

    if (millihz > kMaxMillihz) {
      BOOST_LOG(warning) << "Ignoring out-of-range frame_limiter_fps_limit '" << value << "'.";
      return;
    }
    input = millihz;
  }

  void list_string_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<std::string> &input) {
    std::string string;
    string_f(vars, name, string);

    if (string.empty()) {
      return;
    }

    input.clear();

    auto begin = std::cbegin(string);
    if (*begin == '[') {
      ++begin;
    }

    begin = std::find_if_not(begin, std::cend(string), whitespace);
    if (begin == std::cend(string)) {
      return;
    }

    auto pos = begin;
    while (pos < std::cend(string)) {
      if (*pos == '[') {
        pos = skip_list(pos + 1, std::cend(string)) + 1;
      } else if (*pos == ']') {
        break;
      } else if (*pos == ',') {
        input.emplace_back(begin, pos);
        pos = begin = std::find_if_not(pos + 1, std::cend(string), whitespace);
      } else {
        ++pos;
      }
    }

    if (pos != begin) {
      input.emplace_back(begin, pos);
    }
  }

  void list_prep_cmd_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<prep_cmd_t> &input) {
    std::string string;
    string_f(vars, name, string);

    std::stringstream jsonStream;

    // check if string is empty, i.e. when the value doesn't exist in the config file
    if (string.empty()) {
      return;
    }

    // We need to add a wrapping object to make it valid JSON, otherwise ptree cannot parse it.
    jsonStream << "{\"prep_cmd\":" << string << "}";

    boost::property_tree::ptree jsonTree;
    boost::property_tree::read_json(jsonStream, jsonTree);

    for (auto &[_, prep_cmd] : jsonTree.get_child("prep_cmd"s)) {
      auto do_cmd = prep_cmd.get_optional<std::string>("do"s);
      auto undo_cmd = prep_cmd.get_optional<std::string>("undo"s);
      auto elevated = prep_cmd.get_optional<bool>("elevated"s);

      input.emplace_back(do_cmd.value_or(""), undo_cmd.value_or(""), elevated.value_or(false));
    }
  }

  void list_server_cmd_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<server_cmd_t> &input) {
    std::string string;
    string_f(vars, name, string);

    std::stringstream jsonStream;

    // check if string is empty, i.e. when the value doesn't exist in the config file
    if (string.empty()) {
      return;
    }

    // We need to add a wrapping object to make it valid JSON, otherwise ptree cannot parse it.
    jsonStream << "{\"server_cmd\":" << string << "}";

    boost::property_tree::ptree jsonTree;
    boost::property_tree::read_json(jsonStream, jsonTree);

    for (auto &[_, prep_cmd] : jsonTree.get_child("server_cmd"s)) {
      auto cmd_name = prep_cmd.get_optional<std::string>("name"s);
      auto cmd_val = prep_cmd.get_optional<std::string>("cmd"s);
      auto elevated = prep_cmd.get_optional<bool>("elevated"s);

      input.emplace_back(cmd_name.value_or(""), cmd_val.value_or(""), elevated.value_or(false));
    }
  }

  void list_int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::vector<int> &input) {
    std::vector<std::string> list;
    list_string_f(vars, name, list);

    // check if list is empty, i.e. when the value doesn't exist in the config file
    if (list.empty()) {
      return;
    }

    // The framerate list must be cleared before adding values from the file configuration.
    // If the list is not cleared, then the specified parameters do not affect the behavior of the sunshine server.
    // That is, if you set only 30 fps in the configuration file, it will not work because by default, during initialization the list includes 10, 30, 60, 90 and 120 fps.
    input.clear();
    for (auto &el : list) {
      ::std::string_view val = el;

      // If value is something like: "756" instead of 756
      if (val.size() >= 2 && val[0] == '"') {
        val = val.substr(1, val.size() - 2);
      }

      int tmp;

      // If the integer is a hexadecimal
      if (val.size() >= 2 && val.substr(0, 2) == "0x"sv) {
        tmp = util::from_hex<int>(val.substr(2));
      } else {
        tmp = (int) util::from_view(val);
      }
      input.emplace_back(tmp);
    }
  }

  void map_int_int_f(std::unordered_map<std::string, std::string> &vars, const std::string &name, std::unordered_map<int, int> &input) {
    std::vector<int> list;
    list_int_f(vars, name, list);

    // The list needs to be a multiple of 2
    if (list.size() % 2) {
      BOOST_LOG(warning) << "config: expected "sv << name << " to have a multiple of two elements --> not "sv << list.size();
      return;
    }

    int x = 0;
    while (x < list.size()) {
      auto key = list[x++];
      auto val = list[x++];

      input.emplace(key, val);
    }
  }

  int apply_flags(const char *line) {
    int ret = 0;
    while (*line != '\0') {
      switch (*line) {
        case '0':
          config::sunshine.flags[config::flag::PIN_STDIN].flip();
          break;
        case '1':
          config::sunshine.flags[config::flag::FRESH_STATE].flip();
          break;
        case '2':
          config::sunshine.flags[config::flag::FORCE_VIDEO_HEADER_REPLACE].flip();
          break;
        case 'p':
          config::sunshine.flags[config::flag::UPNP].flip();
          break;
        default:
          BOOST_LOG(warning) << "config: Unrecognized flag: ["sv << *line << ']' << std::endl;
          ret = -1;
      }

      ++line;
    }

    return ret;
  }

  std::vector<::std::string_view> get_supported_gamepad_options() {
    // The platform owns this static list; keep it by reference so the views remain valid.
    const auto &options = platf::supported_gamepads(nullptr);
    std::vector<::std::string_view> opts;
    opts.reserve(options.size());
    for (const auto &opt : options) {
      opts.emplace_back(opt.name);
    }
    return opts;
  }

  void log_config_settings(const std::unordered_map<std::string, std::string> &vars, bool save) {
    for (auto &[name, val] : vars) {
      bool is_redacted = std::ranges::find(config::redacted_config, name) != config::redacted_config.end();
      BOOST_LOG(info) << "config: '"sv << name << "' = "sv << (is_redacted ? "[redacted]" : val);
      if (save) {
        modified_config_settings[name] = val;
      }
    }
  }

  void apply_config(std::unordered_map<std::string, std::string> &&vars) {
    reset_runtime_config_to_defaults();
    std::chrono::milliseconds control_peer_timeout {0};

    log_config_settings(vars, true);

    auto drop_deprecated_option = [&](const char *name) {
      auto it = vars.find(name);
      if (it == vars.end()) {
        return;
      }
      BOOST_LOG(warning) << "config: [" << name << "] is no longer supported and will be ignored.";
      vars.erase(it);
      modified_config_settings.erase(name);
    };

    drop_deprecated_option("headless_mode");
    drop_deprecated_option("isolated_virtual_display_option");
    drop_deprecated_option("legacy_virtual_display_mode");

    bool_f(vars, "limit_framerate", video.limit_framerate);
    int_between_f(vars, "hevc_mode", video.hevc_mode, {0, 3});
    int_between_f(vars, "av1_mode", video.av1_mode, {0, 3});
    int_f(vars, "min_threads", video.min_threads);
    string_f(vars, "sw_preset", video.sw.sw_preset);
    if (!video.sw.sw_preset.empty()) {
      video.sw.svtav1_preset = sw::svtav1_preset_from_view(video.sw.sw_preset);
    }
    string_f(vars, "sw_tune", video.sw.sw_tune);

    int_f(vars, "vt_coder", video.vt.vt_coder, vt::coder_from_view);
    int_f(vars, "vt_software", video.vt.vt_allow_sw, vt::allow_software_from_view);
    int_f(vars, "vt_software", video.vt.vt_require_sw, vt::force_software_from_view);
    int_f(vars, "vt_realtime", video.vt.vt_realtime, vt::rt_from_view);



    string_f(vars, "encoder", video.encoder);
    string_f(vars, "adapter_name", video.adapter_name);
    string_f(vars, "adapter_pnp_id", video.adapter_pnp_id);
    if (!video.adapter_pnp_id.empty() && video.adapter_name.empty()) {
      BOOST_LOG(warning) << "config: adapter_pnp_id requires adapter_name; ignoring the orphaned adapter identity.";
      video.adapter_pnp_id.clear();
    }
    string_f(vars, "output_name", video.output_name);

    const auto virtual_display_mode_it = vars.find("virtual_display_mode");
    [[maybe_unused]] const bool virtual_display_mode_specified =
      virtual_display_mode_it != vars.end() && !virtual_display_mode_it->second.empty();
    generic_f(vars, "virtual_display_mode", video.virtual_display_mode, virtual_display_mode_from_view);
    generic_f(vars, "virtual_display_layout", video.virtual_display_layout, virtual_display_layout_from_view);
    bool_f(vars, "virtual_display_keep_while_paused", video.virtual_display_keep_while_paused);
    bool_f(vars, "remote_monitor_mute_audio", video.remote_monitor_mute_audio);
    bool_f(vars, "remote_monitor_disconnect_on_stream_end", video.remote_monitor_disconnect_on_stream_end);
    bool_f(vars, "remote_monitor_disconnect_on_client_disconnect", video.remote_monitor_disconnect_on_client_disconnect);
    bool_f(vars, "remote_monitor_terminate_on_first_request", video.remote_monitor_terminate_on_first_request);
    bool_f(vars, "remote_monitor_confirm_app_replacement", video.remote_monitor_confirm_app_replacement);

    generic_f(vars, "dd_configuration_option", video.dd.configuration_option, dd::config_option_from_view);
    bool_f(vars, "dd_config_revert_on_disconnect", video.dd.config_revert_on_disconnect);
    {
      int value = 0;
      int_between_f(vars, "dd_paused_virtual_display_timeout_secs", value, {0, std::numeric_limits<int>::max()});
      video.dd.paused_virtual_display_timeout_secs = std::max(0, value);
    }
    {
      int value = video.dd.virtual_display_scale_percent;
      int_f(vars, "dd_virtual_display_scale", value);
      if (virtual_display_scale::supported_config_value(value)) {
        video.dd.virtual_display_scale_percent = value;
      } else {
        BOOST_LOG(warning) << "Ignoring unsupported virtual display scale " << value
                           << "%; use -1 (recommended), 0, 100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, or 500.";
      }
    }
    // Legacy HDR workaround options (no longer supported). Consume keys to avoid unknown-option warnings.
    {
      bool unused_hdr_toggle = false;
      bool_f(vars, "dd_wa_hdr_toggle", unused_hdr_toggle);
      int unused_hdr_toggle_delay_ms = 0;
      int_between_f(vars, "dd_wa_hdr_toggle_delay", unused_hdr_toggle_delay_ms, {0, 3000});
      if (unused_hdr_toggle || unused_hdr_toggle_delay_ms > 0) {
        BOOST_LOG(warning) << "config: HDR toggle workaround options are no longer supported and will be ignored.";
      }
    }

    int_f(vars, "max_bitrate", video.max_bitrate);
    double_between_f(vars, "minimum_fps_target", video.minimum_fps_target, {0.0, 1000.0});

    string_f(vars, "fallback_mode", video.fallback_mode);

    path_f(vars, "pkey", nvhttp.pkey);
    path_f(vars, "cert", nvhttp.cert);
    string_f(vars, "sunshine_name", nvhttp.sunshine_name);
    path_f(vars, "log_path", config::sunshine.log_file);
    path_f(vars, "file_state", nvhttp.file_state);
    path_f(vars, "vibeshine_file_state", nvhttp.vibeshine_file_state);

    // Must be run after "file_state"
    config::sunshine.credentials_file = config::nvhttp.file_state;
    path_f(vars, "credentials_file", config::sunshine.credentials_file);

    string_f(vars, "external_ip", nvhttp.external_ip);
    bool_f(vars, "usb_wired_streaming_enabled", nvhttp.usb_wired_streaming_enabled);
    list_prep_cmd_f(vars, "global_prep_cmd", config::sunshine.prep_cmds);
    list_prep_cmd_f(vars, "global_state_cmd", config::sunshine.state_cmds);
    list_server_cmd_f(vars, "server_cmd", config::sunshine.server_cmds);

    int_f(vars, "update_check_interval", config::sunshine.update_check_interval_seconds);
    bool_f(vars, "session_history_enabled", config::sunshine.session_history_enabled);

    string_f(vars, "audio_sink", audio.sink);
    string_f(vars, "virtual_sink", audio.virtual_sink);
    bool_f(vars, "stream_audio", audio.stream);
    bool_f(vars, "stream_mic", audio.stream_mic);
    string_restricted_f(vars, "audio_format", audio.format, {"opus"sv, "ac3"sv, "eac3"sv});
    bool_f(vars, "high_quality_audio", audio.high_quality_audio);
    bool_f(vars, "keep_sink_default", audio.keep_default);
    bool_f(vars, "auto_capture_sink", audio.auto_capture);

    string_restricted_f(vars, "origin_web_ui_allowed", nvhttp.origin_web_ui_allowed, {"pc"sv, "lan"sv, "wan"sv});
    // reflect origin ACL update immediately in HTTP layer
    if (modified_config_settings.contains("origin_web_ui_allowed")) {
      http::refresh_origin_acl();
    }

    std::vector<std::string> user_csrf_origins;
    list_string_f(vars, "csrf_allowed_origins", user_csrf_origins);

    sunshine.csrf_allowed_origins = {
      "https://localhost",
      "https://127.0.0.1",
      "https://[::1]"
    };

    bool csrf_invalid_config = false;
    for (const auto &origin : user_csrf_origins) {
      if (origin.size() > 8 && origin.starts_with("https://")) {
        sunshine.csrf_allowed_origins.push_back(origin);
      } else if (!origin.empty()) {
        csrf_invalid_config = true;
        BOOST_LOG(warning) << "Invalid 'csrf_allowed_origins' entry rejected: "sv << origin;
      }
    }
    if (csrf_invalid_config) {
      BOOST_LOG(warning) << "csrf_allowed_origins entries must be https:// origins.";
    }

    int to = -1;
    int_between_f(vars, "ping_timeout", to, {-1, std::numeric_limits<int>::max()});
    if (to != -1) {
      stream.ping_timeout = std::chrono::milliseconds(to);
    }

    // Parse locally so reset/parse cannot expose a transient policy to CONNECT.
    // Each completed apply uses default 0 for invalid or missing values.
    generic_f(vars, "control_peer_timeout", control_peer_timeout, [&](std::string_view value) {
      const auto timeout = parse_control_peer_timeout(value);
      if (!timeout) {
        BOOST_LOG(warning) << "Invalid control_peer_timeout: expected decimal milliseconds from 0 to "sv
                           << max_control_peer_timeout.count();
      }
      return timeout.value_or(control_peer_timeout);
    });

    int_between_f(vars, "lan_encryption_mode", stream.lan_encryption_mode, {0, 2});
    int_between_f(vars, "wan_encryption_mode", stream.wan_encryption_mode, {0, 2});

    path_f(vars, "file_apps", stream.file_apps);
    // TODO: Android can possibly support this
    if (!fs::exists(stream.file_apps.c_str())) {
      fs::copy_file(SUNSHINE_ASSETS_DIR "/apps.json", stream.file_apps);
      fs::permissions(
        stream.file_apps,
        fs::perms::owner_read | fs::perms::owner_write,
        fs::perm_options::add
      );
    }

    int_between_f(vars, "fec_percentage", stream.fec_percentage, {0, 255});
    int_between_f(vars, "pacing_max_bitrate_kbps", stream.pacing_max_bitrate_kbps, {0, 10000000});
    int_between_f(vars, "packetsize", stream.packetsize, {0, PACKETSIZE_MAX});
    int_between_f(vars, "video_max_batch_size_kb", stream.video_max_batch_size_kb, {0, 64});
    bool_f(vars, "pacing_batch_demand_limit", stream.pacing_batch_demand_limit);
    bool_f(vars, "pacing_group_demand_limit", stream.pacing_group_demand_limit);
    bool_f(vars, "host_adaptive_pacing", stream.host_adaptive_pacing);
    if (stream.video_max_batch_size_kb == 0) {
      stream.video_max_batch_size_kb = 64;
    } else if (stream.video_max_batch_size_kb != 16 && stream.video_max_batch_size_kb != 32 && stream.video_max_batch_size_kb != 64) {
      BOOST_LOG(warning) << "config: unsupported video_max_batch_size_kb value: " << stream.video_max_batch_size_kb << ", using 64";
      stream.video_max_batch_size_kb = 64;
    }

    map_int_int_f(vars, "keybindings"s, input.keybindings);
    int_between_f(vars, "guide_button_key", input.guide_button_key, {0, 255});
    int_between_f(vars, "guide_button_controller", input.guide_button_controller, {0, 15});

    // This config option will only be used by the UI
    // When editing in the config file itself, use "keybindings"
    bool map_rightalt_to_win = false;
    bool_f(vars, "key_rightalt_to_key_win", map_rightalt_to_win);

    if (map_rightalt_to_win) {
      input.keybindings.emplace(0xA5, 0x5B);
    }

    to = std::numeric_limits<int>::min();
    int_f(vars, "back_button_timeout", to);

    if (to > std::numeric_limits<int>::min()) {
      input.back_button_timeout = std::chrono::milliseconds {to};
    }

    double repeat_frequency {0};
    double_between_f(vars, "key_repeat_frequency", repeat_frequency, {0, std::numeric_limits<double>::max()});

    if (repeat_frequency > 0) {
      config::input.key_repeat_period = std::chrono::duration<double> {1 / repeat_frequency};
    }

    to = -1;
    int_f(vars, "key_repeat_delay", to);
    if (to >= 0) {
      input.key_repeat_delay = std::chrono::milliseconds {to};
    }

    string_restricted_f(vars, "gamepad"s, input.gamepad, get_supported_gamepad_options());
    double_between_f(vars, "dualsense_haptics_gain", input.dualsense_haptics_gain, {0.0, 4.0});

    bool_f(vars, "mouse", input.mouse);
    bool_f(vars, "keyboard", input.keyboard);
    bool_f(vars, "controller", input.controller);

    bool_f(vars, "high_resolution_scrolling", input.high_resolution_scrolling);
    bool_f(vars, "native_pen_touch", input.native_pen_touch);
    bool_f(vars, "enable_input_only_mode", input.enable_input_only_mode);

    bool_f(vars, "system_tray", sunshine.system_tray);
    bool_f(vars, "lid_close_ends_streams", sunshine.lid_close_ends_streams);
    bool_f(vars, "display_off_on_client_disconnect", sunshine.display_off_on_client_disconnect);
    bool_f(vars, "hide_tray_controls", sunshine.hide_tray_controls);
    bool_f(vars, "enable_pairing", sunshine.enable_pairing);
    bool_f(vars, "enable_discovery", sunshine.enable_discovery);
    bool_f(vars, "envvar_compatibility_mode", sunshine.envvar_compatibility_mode);
    bool_f(vars, "notify_pre_releases", sunshine.notify_pre_releases);
    bool_f(vars, "legacy_ordering", sunshine.legacy_ordering);

    int port = sunshine.port;
    int_between_f(vars, "port"s, port, {1024 + nvhttp::PORT_HTTPS, 65535 - rtsp_stream::RTSP_SETUP_PORT});
    sunshine.port = (std::uint16_t) port;

    string_restricted_f(vars, "address_family", sunshine.address_family, {"ipv4"sv, "both"sv});
    string_f(vars, "bind_address", sunshine.bind_address);

    bool upnp = false;
    bool_f(vars, "upnp"s, upnp);

    if (upnp) {
      config::sunshine.flags[config::flag::UPNP].flip();
    }

    string_restricted_f(vars, "locale", config::sunshine.locale, {
                                                                   "bg"sv,  // Bulgarian
                                                                   "cs"sv,  // Czech
                                                                   "de"sv,  // German
                                                                   "en"sv,  // English
                                                                   "en_GB"sv,  // English (UK)
                                                                   "en_US"sv,  // English (US)
                                                                   "es"sv,  // Spanish
                                                                   "fr"sv,  // French
                                                                   "hu"sv,  // Hungarian
                                                                   "it"sv,  // Italian
                                                                   "ja"sv,  // Japanese
                                                                   "ko"sv,  // Korean
                                                                   "pl"sv,  // Polish
                                                                   "pt"sv,  // Portuguese
                                                                   "pt_BR"sv,  // Portuguese (Brazilian)
                                                                   "ru"sv,  // Russian
                                                                   "sv"sv,  // Swedish
                                                                   "tr"sv,  // Turkish
                                                                   "uk"sv,  // Ukrainian
                                                                   "vi"sv,  // Vietnamese
                                                                   "zh"sv,  // Chinese
                                                                   "zh_TW"sv,  // Chinese (Traditional)
                                                                 });

    std::string log_level_string;
    string_f(vars, "min_log_level", log_level_string);

    if (!log_level_string.empty()) {
      if (log_level_string == "verbose"sv) {
        sunshine.min_log_level = 0;
      } else if (log_level_string == "debug"sv) {
        sunshine.min_log_level = 1;
      } else if (log_level_string == "info"sv) {
        sunshine.min_log_level = 2;
      } else if (log_level_string == "warning"sv) {
        sunshine.min_log_level = 3;
      } else if (log_level_string == "error"sv) {
        sunshine.min_log_level = 4;
      } else if (log_level_string == "fatal"sv) {
        sunshine.min_log_level = 5;
      } else if (log_level_string == "none"sv) {
        sunshine.min_log_level = 6;
      } else {
        // accept digit directly
        auto val = log_level_string[0];
        if (val >= '0' && val < '7') {
          sunshine.min_log_level = val - '0';
        }
      }
    }

    managed_app_focus::settings = managed_app_focus::parse_policy(vars);
    config::apply_steam(vars);

    auto it = vars.find("flags"s);
    if (it != std::end(vars)) {
      apply_flags(it->second.c_str());

      vars.erase(it);
    }

    // Parse session token TTL (seconds) if provided
    {
      int ttl_secs = -1;
      int_between_f(vars, "session_token_ttl_seconds", ttl_secs, {1, std::numeric_limits<int>::max()});
      if (ttl_secs > 0) {
        sunshine.session_token_ttl = std::chrono::seconds {ttl_secs};
      }
    }
    // Parse remember-me refresh token TTL (seconds) if provided
    {
      int ttl_secs = -1;
      int_between_f(
        vars,
        "remember_me_refresh_token_ttl_seconds",
        ttl_secs,
        {1, std::numeric_limits<int>::max()}
      );
      if (ttl_secs > 0) {
        sunshine.remember_me_refresh_token_ttl = std::chrono::seconds {ttl_secs};
      }
    }
    {
      int retention_days = config::sunshine.session_history_ttl_days;
      int_between_f(vars, "session_history_ttl_days", retention_days, {0, std::numeric_limits<int>::max()});
      if (retention_days >= 0) {
        sunshine.session_history_ttl_days = retention_days;
      }
    }
    {
      int quota_mb = config::sunshine.session_history_db_size_limit_mb;
      int_between_f(vars, "session_history_db_size_limit_mb", quota_mb, {0, std::numeric_limits<int>::max()});
      if (quota_mb >= 0) {
        sunshine.session_history_db_size_limit_mb = quota_mb;
      }
    }

    bool_f(vars, "hardware_metrics", sunshine.hardware_metrics);
    int_between_f(vars, "hardware_metrics_interval", sunshine.hardware_metrics_interval, {500, 10000});
    bool_f(vars, "realtime_stats_enabled", sunshine.realtime_stats_enabled);
    int_between_f(vars, "realtime_stats_poll_interval_ms", sunshine.realtime_stats_poll_interval_ms, {250, 60000});

    // Web-UI-only realtime stats preferences; consumed here so they are not
    // reported as unrecognized options.
    for (const auto *ui_only_key : {
           "realtime_stats_history_retention_seconds",
           "realtime_stats_max_history_points",
           "realtime_stats_pause_when_hidden",
           "realtime_stats_show_active_sessions",
           "realtime_stats_show_host_stats",
           "realtime_stats_show_host_charts",
           "realtime_stats_show_session_history",
         }) {
      vars.erase(ui_only_key);
    }

    if (sunshine.min_log_level <= 3) {
      for (auto &[var, _] : vars) {
        std::cout << "Warning: Unrecognized configurable option ["sv << var << ']' << std::endl;
      }
    }

    // Publish the completed timeout after configuration parsing and side effects succeed.
    // A pending CONNECT can keep using the last completed policy during apply.
    g_control_peer_timeout_ms.store(static_cast<std::uint32_t>(control_peer_timeout.count()), std::memory_order_release);

    // Publish only after parsing and apply_config side effects succeed. Reset
    // and failed applies leave the preceding completed settings visible.
    g_hardware_metrics_config.publish({sunshine.hardware_metrics, sunshine.hardware_metrics_interval});
  }

  int parse(int argc, char *argv[]) {
    std::unordered_map<std::string, std::string> cmd_vars;

    for (auto x = 1; x < argc; ++x) {
      auto line = argv[x];

      if (line == "--help"sv) {
        logging::print_help(*argv);
        return 1;
      }
      else if (*line == '-') {
        if (*(line + 1) == '-') {
          sunshine.cmd.name = line + 2;
          sunshine.cmd.argc = argc - x - 1;
          sunshine.cmd.argv = argv + x + 1;

          break;
        }
        if (apply_flags(line + 1)) {
          logging::print_help(*argv);
          return -1;
        }
      } else {
        auto line_end = line + strlen(line);

        auto pos = std::find(line, line_end, '=');
        if (pos == line_end) {
          sunshine.config_file = line;
        } else {
          TUPLE_EL(var, 1, parse_option(line, line_end));
          if (!var) {
            logging::print_help(*argv);
            return -1;
          }

          TUPLE_EL_REF(name, 0, *var);

          auto it = cmd_vars.find(name);
          if (it != std::end(cmd_vars)) {
            cmd_vars.erase(it);
          }

          cmd_vars.emplace(std::move(*var));
        }
      }
    }

    bool config_loaded = false;
    try {
      // Create appdata folder if it does not exist
      file_handler::make_directory(platf::appdata().string());

      // Create empty config file if it does not exist
      if (!fs::exists(sunshine.config_file)) {
        auto cfg_file = std::ofstream {sunshine.config_file};
      }

      // Read config file
      auto vars = parse_config(file_handler::read_file(sunshine.config_file.c_str()));

      command_line_overrides = cmd_vars;

      merge_config_overrides(vars, cmd_vars);
      update_base_adapter_config_snapshot(vars);
      update_base_session_input_config_snapshot(vars);

      // Apply the config. Note: This will try to create any paths
      // referenced in the config, so we may receive exceptions if
      // the path is incorrect or inaccessible.
      apply_config(std::move(vars));
      config_loaded = true;
    } catch (const std::filesystem::filesystem_error &err) {
      BOOST_LOG(fatal) << "Failed to apply config: "sv << err.what();
    } catch (const boost::filesystem::filesystem_error &err) {
      BOOST_LOG(fatal) << "Failed to apply config: "sv << err.what();
    }

    if (!config_loaded) {
      return -1;
    }

    return 0;
  }

  // Hot-reload manager
  namespace {
    std::atomic<bool> g_deferred_reload {false};
    std::mutex g_apply_mutex;  // serialize apply_config_now()
    std::shared_mutex g_apply_gate;  // writers=apply; readers=session start/resume
    std::shared_mutex g_output_override_mutex;
    std::optional<std::string> g_runtime_output_name_override;
    std::optional<std::string> g_exclusive_private_capture;
    std::uint64_t g_next_runtime_output_override_lease {0};
    std::uint64_t g_runtime_output_override_lease {0};

    // Runtime config override map applied on top of config file values (not persisted).
    // Used for per-application overrides so we can keep the effective config consistent
    // across hot-apply and deferred reloads while an app is running.
    std::mutex g_runtime_overrides_mutex;
    std::unordered_map<std::string, std::string> g_runtime_config_overrides;

    std::mutex g_session_input_config_mutex;
    std::unordered_map<std::string, std::string> g_base_guide_button_vars;

    void update_base_session_input_config_snapshot(const std::unordered_map<std::string, std::string> &vars) {
      std::lock_guard<std::mutex> lock(g_session_input_config_mutex);
      g_base_guide_button_vars.clear();
      for (const auto key : {"guide_button_key", "guide_button_controller"}) {
        if (const auto it = vars.find(key); it != vars.end()) {
          g_base_guide_button_vars.emplace(*it);
        }
      }
    }

    struct adapter_config_pair_t {
      std::string name;
      std::string pnp_id;
    };

    // Keep the global/base pair and the exact pair captured by the first active
    // stream independent from the mutable runtime override map. Application
    // termination may clear that map while an RTSP session is still draining,
    // but a shared-session compatibility decision must continue to compare
    // against the adapter that owns the active capture.
    std::mutex g_adapter_config_snapshot_mutex;
    adapter_config_pair_t g_base_adapter_config;
    adapter_config_pair_t g_active_adapter_config;
    bool g_base_adapter_config_valid = false;
    bool g_active_adapter_config_valid = false;

    adapter_config_pair_t adapter_config_from_vars(
      const std::unordered_map<std::string, std::string> &vars
    ) {
      adapter_config_pair_t result;
      if (const auto name = vars.find("adapter_name"); name != vars.end()) {
        result.name = name->second;
      }
      if (!result.name.empty()) {
        if (const auto pnp_id = vars.find("adapter_pnp_id"); pnp_id != vars.end()) {
          result.pnp_id = pnp_id->second;
        }
      }
      return result;
    }

    void update_base_adapter_config_snapshot(
      const std::unordered_map<std::string, std::string> &vars
    ) {
      std::lock_guard<std::mutex> lock(g_adapter_config_snapshot_mutex);
      g_base_adapter_config = adapter_config_from_vars(vars);
      g_base_adapter_config_valid = true;
    }

    bool is_valid_override_key(const std::string_view key) {
      if (key.empty() || key.size() > 128) {
        return false;
      }
      for (const char c : key) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!(std::isalnum(uc) || c == '_')) {
          return false;
        }
      }
      return true;
    }

    bool is_allowed_override_key(const std::string_view key) {
      // Per-app and per-client overrides are intentionally limited to stream/session behavior.
      // Global identity, network, filesystem, updater, launcher-sync, and install-path settings
      // are excluded to avoid softlocks and other surprising side effects.
      static const std::unordered_set<std::string_view> kAllowed = {
        // Input behavior
        "controller",
        "gamepad",
        "back_button_timeout",
        "guide_button_key",
        "guide_button_controller",
        "keyboard",
        "key_repeat_delay",
        "key_repeat_frequency",
        "key_rightalt_to_key_win",
        "mouse",
        "high_resolution_scrolling",
        "native_pen_touch",
        "keybindings",
        "dualsense_haptics_gain",

        // Stream audio/video and display automation
        "audio_sink",
        "virtual_sink",
        "stream_audio",
        "stream_mic",
        "adapter_name",
        "adapter_pnp_id",
        "dd_configuration_option",
        "dd_config_revert_on_disconnect",
        "dd_paused_virtual_display_timeout_secs",
        "dd_virtual_display_scale",
        "max_bitrate",
        "minimum_fps_target",

        // Codec / capture negotiation
        "fec_percentage",
        "video_max_batch_size_kb",
        "pacing_batch_demand_limit",
        "pacing_group_demand_limit",
        "host_adaptive_pacing",
        "min_threads",
        "hevc_mode",
        "av1_mode",
        "encoder",

        // Per-app focus behavior for provider-launched games
        "playnite_focus_attempts",
        "playnite_focus_timeout_secs",
        "playnite_focus_exit_on_first",

        // Encoder tuning
        "vt_coder",
        "vt_software",
        "vt_realtime",
        "sw_preset",
        "sw_tune",
      };

      return kAllowed.contains(key);
    }

    std::unordered_map<std::string, std::string> runtime_overrides_snapshot() {
      std::scoped_lock lk(g_runtime_overrides_mutex);
      return g_runtime_config_overrides;
    }

    bool has_active_stream_sessions() {
      // This runs while apply_config_now() owns the configuration write gate,
      // so it must remain side-effect-free and must not take the lifecycle gate
      // (stream startup takes lifecycle before the config read gate).
      return rtsp_stream::has_pending_launch_or_startup() ||
             rtsp_stream::session_count_no_cleanup() > 0 ||
             stream::session::running_sessions.load(std::memory_order_acquire) != 0 ||
             stream::session::teardown_sessions.load(std::memory_order_acquire) != 0;
    }

    std::uint64_t set_runtime_output_name_override_impl(std::optional<std::string> output_name, std::optional<std::string> exclusive_private_capture = std::nullopt, bool replace_private_only = false) {
      std::uint64_t lease = 0;

      std::unique_lock<std::shared_mutex> lock(g_output_override_mutex);
      if (replace_private_only && !g_exclusive_private_capture) return 0;
      // Increment for every publication or clear. A recovery rollback can
      // therefore clear only the exact override it published, even if a
      // newer session selects the same device id.
      lease = ++g_next_runtime_output_override_lease;
      g_exclusive_private_capture = std::move(exclusive_private_capture);
      if (!output_name) {
        g_runtime_output_name_override.reset();
        g_runtime_output_override_lease = 0;
        return lease;
      }

      g_runtime_output_name_override = std::move(output_name);
      g_runtime_output_override_lease = lease;

      return lease;
    }
  }  // namespace

  // Acquire a shared lock while preparing/starting sessions.
  std::shared_lock<std::shared_mutex> acquire_apply_read_gate() {
    return std::shared_lock<std::shared_mutex>(g_apply_gate);
  }

  std::shared_mutex &apply_gate_mutex() {
    return g_apply_gate;
  }

  void record_active_adapter_config() {
    // Session start/resume calls this while holding acquire_apply_read_gate(),
    // so video's two strings are copied from one effective config generation.
    std::lock_guard<std::mutex> lock(g_adapter_config_snapshot_mutex);
    g_active_adapter_config = adapter_config_pair_t {
      .name = video.adapter_name,
      .pnp_id = video.adapter_pnp_id,
    };
    g_active_adapter_config_valid = true;
  }

  void merge_config_overrides(
    std::unordered_map<std::string, std::string> &base,
    const std::unordered_map<std::string, std::string> &overrides
  ) {
    constexpr std::string_view adapter_name_key = "adapter_name";
    constexpr std::string_view adapter_pnp_id_key = "adapter_pnp_id";

    for (const auto &[name, value] : overrides) {
      if (name == adapter_pnp_id_key) {
        continue;
      }
      base.insert_or_assign(name, value);
    }

    const auto adapter_name = overrides.find(std::string(adapter_name_key));
    if (adapter_name == overrides.end()) {
      // A PnP identity has no independent meaning. In particular, it must not
      // replace the identity paired with an inherited adapter name.
      return;
    }

    if (adapter_name->second.empty()) {
      base.erase(std::string(adapter_pnp_id_key));
      return;
    }

    const auto adapter_pnp_id = overrides.find(std::string(adapter_pnp_id_key));
    if (adapter_pnp_id == overrides.end() || adapter_pnp_id->second.empty()) {
      // Supplying a name alone is an explicit request for the historical
      // first-description-match behavior.
      base.erase(std::string(adapter_pnp_id_key));
      return;
    }

    base.insert_or_assign(std::string(adapter_pnp_id_key), adapter_pnp_id->second);
  }

  ::input::guide_button_config_t guide_button_config_for_session(
    const std::unordered_map<std::string, std::string> &app_overrides,
    const std::unordered_map<std::string, std::string> &client_overrides
  ) {
    std::unordered_map<std::string, std::string> vars;
    {
      std::lock_guard<std::mutex> lock(g_session_input_config_mutex);
      vars = g_base_guide_button_vars;
    }
    for (const auto *layer : {&app_overrides, &client_overrides}) {
      for (const auto key : {"guide_button_key", "guide_button_controller"}) {
        if (const auto it = layer->find(key); it != layer->end()) {
          vars.insert_or_assign(it->first, it->second);
        }
      }
    }
    ::input::guide_button_config_t result;
    int_between_f(vars, "guide_button_key", result.key, {0, 255});
    int_between_f(vars, "guide_button_controller", result.controller, {0, 15});
    return result;
  }

  bool adapter_config_overrides_compatible_with_active(
    const std::unordered_map<std::string, std::string> &requested_overrides
  ) {
    std::lock_guard<std::mutex> lock(g_adapter_config_snapshot_mutex);
    if (!g_active_adapter_config_valid || !g_base_adapter_config_valid) {
      return false;
    }

    const auto requested_name = requested_overrides.find("adapter_name");
    adapter_config_pair_t requested_adapter;
    if (requested_name != requested_overrides.end()) {
      requested_adapter.name = requested_name->second;
      if (!requested_adapter.name.empty()) {
        if (const auto requested_pnp_id = requested_overrides.find("adapter_pnp_id");
            requested_pnp_id != requested_overrides.end()) {
          requested_adapter.pnp_id = requested_pnp_id->second;
        }
      }
    } else {
      requested_adapter = g_base_adapter_config;
    }

    return requested_adapter.name == g_active_adapter_config.name &&
           boost::iequals(requested_adapter.pnp_id, g_active_adapter_config.pnp_id);
  }

  void set_runtime_output_name_override(std::optional<std::string> output_name) {
    (void) set_runtime_output_name_override_impl(std::move(output_name));
  }

  runtime_output_override_lease_t set_runtime_output_name_override_with_lease(std::string output_name, std::optional<std::string> exclusive_private_capture) {
    return set_runtime_output_name_override_impl(std::move(output_name), std::move(exclusive_private_capture));
  }

  bool clear_runtime_output_name_override_if_lease(runtime_output_override_lease_t lease) {
    if (lease == 0) {
      return false;
    }

    std::unique_lock<std::shared_mutex> lock(g_output_override_mutex);
    bool cleared = false;
    if (g_runtime_output_override_lease == lease) {
      g_exclusive_private_capture.reset();
      g_runtime_output_name_override.reset();
      g_runtime_output_override_lease = 0;
      cleared = true;
    }
    return cleared;
  }

  runtime_output_override_lease_t replace_retained_private_capture(std::optional<std::string> physical_output) {
    return set_runtime_output_name_override_impl(std::move(physical_output), std::nullopt, true);
  }

  std::optional<std::string> exclusive_private_capture_output() {
    std::shared_lock<std::shared_mutex> lock(g_output_override_mutex);
    return g_exclusive_private_capture;
  }

  std::optional<std::string> runtime_output_name_override() {
    std::shared_lock<std::shared_mutex> lock(g_output_override_mutex);
    return g_runtime_output_name_override;
  }

  std::string get_active_output_name() {
    std::shared_lock<std::shared_mutex> lock(g_output_override_mutex);
    if (g_runtime_output_name_override) {
      return *g_runtime_output_name_override;
    }
    return video.output_name;
  }

  void apply_config_now(const display_transition::before_mutation_f &before_display_mutation) {
    std::optional<int> live_fec_percentage;
    std::optional<bool> live_adaptive_pacing;
    std::optional<int> live_macos_virtual_display_scale;
    std::optional<bool> live_macos_enable_discovery;
    std::optional<std::string> apps_file_to_refresh;
    {
      // Ensure only one apply runs at a time and block session start/resume while applying.
      std::unique_lock<std::shared_mutex> write_gate(g_apply_gate);
      std::unique_lock<std::mutex> apply_once(g_apply_mutex);
      proc::catalog::config_apply_scope apply_scope;
      try {
        // Capture previous DD configuration state to detect any changes
        const auto prev_fec_percentage = stream.fec_percentage;
        const auto prev_host_adaptive_pacing = stream.host_adaptive_pacing;
        const auto prev_enable_discovery = sunshine.enable_discovery;
        const auto prev_prep_cmds = sunshine.prep_cmds;
        const auto prev_state_cmds = sunshine.state_cmds;
        const auto prev_dd_config_opt = video.dd.configuration_option;
      const auto prev_dd_revert_on_disconnect = video.dd.config_revert_on_disconnect;
      const auto prev_dd_paused_virtual_display_timeout_secs = video.dd.paused_virtual_display_timeout_secs;
      const auto prev_dd_virtual_display_scale_percent = video.dd.virtual_display_scale_percent;
      const auto prev_session_history_enabled = sunshine.session_history_enabled;
      const auto prev_realtime_stats_enabled = sunshine.realtime_stats_enabled;
      const auto prev_realtime_stats_poll_interval_ms = sunshine.realtime_stats_poll_interval_ms;

      auto vars = parse_config(file_handler::read_file(sunshine.config_file.c_str()));
      merge_config_overrides(vars, command_line_overrides);
      update_base_adapter_config_snapshot(vars);
      update_base_session_input_config_snapshot(vars);

      // Apply runtime overrides (per-app) on top of file values so hot-apply and deferred reloads
      // keep the effective config consistent while an app is running.
      const auto runtime_overrides = runtime_overrides_snapshot();
      merge_config_overrides(vars, runtime_overrides);
      // Track old logging params to adjust sinks if needed
      const int old_min_level = sunshine.min_log_level;
      const std::string old_log_file = sunshine.log_file;

      auto install_effective_configuration = [&] {
        apply_config(std::move(vars));
        if (sunshine.session_history_enabled != prev_session_history_enabled && has_active_stream_sessions()) {
          BOOST_LOG(info) << "Hot-apply: deferring session history enablement change until active sessions end.";
          sunshine.session_history_enabled = prev_session_history_enabled;
          g_deferred_reload.store(true, std::memory_order_release);
        }
        if (sunshine.realtime_stats_enabled != prev_realtime_stats_enabled || sunshine.realtime_stats_poll_interval_ms != prev_realtime_stats_poll_interval_ms) {
          host_stats::configuration_changed();
        }
        session_history::reload_settings();

        // If only the log level changed, we can reconfigure sinks in place.
        if (sunshine.min_log_level != old_min_level && sunshine.log_file == old_log_file) {
          logging::reconfigure_min_log_level(sunshine.min_log_level);
        }

        if (stream.fec_percentage != prev_fec_percentage) {
          live_fec_percentage = stream.fec_percentage;
        }
        if (stream.host_adaptive_pacing != prev_host_adaptive_pacing) {
          live_adaptive_pacing = stream.host_adaptive_pacing;
        }
        if (video.dd.virtual_display_scale_percent != prev_dd_virtual_display_scale_percent) {
          live_macos_virtual_display_scale = video.dd.virtual_display_scale_percent;
        }
        if (sunshine.enable_discovery != prev_enable_discovery) {
          live_macos_enable_discovery = sunshine.enable_discovery;
        }
        if (sunshine.prep_cmds != prev_prep_cmds || sunshine.state_cmds != prev_state_cmds) {
          apps_file_to_refresh = stream.file_apps;
        }

        // Check if any DD configuration changed and handle hot-apply when no active sessions
        using dd_cfg_e = config::video_t::dd_t::config_option_e;
        const bool dd_disabled_now = (video.dd.configuration_option == dd_cfg_e::disabled);
        const bool dd_was_enabled = (prev_dd_config_opt != dd_cfg_e::disabled);

        // Detect if any DD settings changed
        const bool dd_config_changed = (prev_dd_config_opt != video.dd.configuration_option) ||
                                       (prev_dd_revert_on_disconnect != video.dd.config_revert_on_disconnect) ||
                                       (prev_dd_paused_virtual_display_timeout_secs != video.dd.paused_virtual_display_timeout_secs) ||
                                       (prev_dd_virtual_display_scale_percent != video.dd.virtual_display_scale_percent);
        return display_transition::state_t {dd_config_changed, runtime_overrides.empty(), dd_was_enabled, dd_disabled_now};
      };
      auto revert_after_configuration = [&](const display_transition::state_t &state) {
        stream::session::cleanup_reservation_t cleanup_reservation;
        BOOST_LOG(info) << "Hot-apply: DD configuration changed with no active sessions.";

        if (state.allow_disabled_recovery()) {
          BOOST_LOG(info) << "Hot-apply: DD configuration changed to disabled.";
        } else if (!state.dd_disabled_now) {
          BOOST_LOG(info) << "Hot-apply: DD configuration updated. New settings will take effect on next stream.";
        }
      };
      display_transition::apply(
        install_effective_configuration,
        [] { return has_active_stream_sessions(); },
        before_display_mutation,
        revert_after_configuration
      );
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Hot apply_config_now failed: "sv << e.what();
      }
    }

    // Apply live stream updates after releasing g_apply_gate / g_apply_mutex to preserve lock ordering.
    if (live_fec_percentage) {
      stream::set_fec_percentage_for_sessions(*live_fec_percentage);
    }
    if (live_adaptive_pacing) {
      stream::set_adaptive_pacing_for_sessions(*live_adaptive_pacing);
    }
    if (live_macos_virtual_display_scale) {
      platf::macos_virtual_display::apply_scale_percent(*live_macos_virtual_display_scale);
    }
    if (live_macos_enable_discovery) {
      platf::publish::set_enabled(*live_macos_enable_discovery);
    }
    if (apps_file_to_refresh) {
      // Each app carries its own copy of the global commands, so the list has to be read again.
      // The caller may hold the stream lifecycle lock, so leave that to a worker.
      proc::catalog::defer_refresh(
        std::move(*apps_file_to_refresh),
        [](const std::string &path) {
          proc::refresh(path, false);
        },
        [](std::function<void()> refresh, std::chrono::milliseconds delay) {
          task_pool.pushDelayed(std::move(refresh), delay);
        }
      );
    }
  }

  void set_runtime_config_overrides(std::unordered_map<std::string, std::string> overrides) {
    std::unordered_map<std::string, std::string> filtered;
    filtered.reserve(overrides.size());

    for (auto &[k, v] : overrides) {
      if (!is_valid_override_key(k) || !is_allowed_override_key(k)) {
        continue;
      }
      filtered.emplace(std::move(k), std::move(v));
    }

    const auto adapter_name = filtered.find("adapter_name");
    const auto adapter_pnp_id = filtered.find("adapter_pnp_id");
    if (adapter_pnp_id != filtered.end() && adapter_name == filtered.end()) {
      BOOST_LOG(warning) << "Ignoring runtime adapter_pnp_id override without its adapter_name companion.";
      filtered.erase(adapter_pnp_id);
    } else if (adapter_name != filtered.end() && adapter_name->second.empty()) {
      filtered.erase("adapter_pnp_id");
    }

    {
      std::scoped_lock lk(g_runtime_overrides_mutex);
      g_runtime_config_overrides = std::move(filtered);
    }
  }

  void clear_runtime_config_overrides() {
    {
      std::scoped_lock lk(g_runtime_overrides_mutex);
      g_runtime_config_overrides.clear();
    }
  }

  std::unordered_map<std::string, std::string> runtime_config_overrides_snapshot() {
    std::scoped_lock lk(g_runtime_overrides_mutex);
    return g_runtime_config_overrides;
  }

  bool has_runtime_config_override(std::string_view key) {
    const auto normalized_key = std::string(key);
    if (!is_valid_override_key(normalized_key)) {
      return false;
    }
    std::scoped_lock lk(g_runtime_overrides_mutex);
    return g_runtime_config_overrides.find(normalized_key) != g_runtime_config_overrides.end();
  }

  bool runtime_config_override_enabled(std::string_view key) {
    const auto normalized_key = std::string(key);
    if (!is_valid_override_key(normalized_key)) {
      return false;
    }
    std::scoped_lock lk(g_runtime_overrides_mutex);
    const auto it = g_runtime_config_overrides.find(normalized_key);
    if (it == g_runtime_config_overrides.end()) {
      return false;
    }
    auto value = it->second;
    return to_bool(value);
  }

  bool has_runtime_config_overrides() {
    std::scoped_lock lk(g_runtime_overrides_mutex);
    return !g_runtime_config_overrides.empty();
  }

  void mark_deferred_reload() {
    g_deferred_reload.store(true, std::memory_order_release);
  }

  void maybe_apply_deferred() {
    // Single-shot winner clears the flag and applies atomically.
    if (!has_active_stream_sessions() && g_deferred_reload.exchange(false, std::memory_order_acq_rel)) {
      apply_config_now();
    }
  }
}  // namespace config
