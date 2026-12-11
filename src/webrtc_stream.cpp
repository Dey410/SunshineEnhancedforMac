/**
 * @file src/webrtc_stream.cpp
 * @brief Definitions for WebRTC session tracking and frame handoff.
 */

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cctype>
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stop_token>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// lib includes
#include <boost/algorithm/string.hpp>
#include <moonlight-common-c/src/Input.h>
#include <moonlight-common-c/src/Limelight.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/x509.h>

// local includes
#include "audio.h"
#include "config.h"
#include "crypto.h"
#include "file_handler.h"
#include "globals.h"
#include "host_stats.h"
#include "hdr_request_policy.h"
#include "httpcommon.h"
#include "input.h"
#include "logging.h"
#include "nvhttp.h"
#include "host_stream_control.h"
#include "process.h"
#include "rtsp.h"
#include "session_display_policy.h"
#include "session_history.h"
#include "stream.h"
#include "utility.h"
#include "uuid.h"
#include "webrtc_capture_owner.h"
#include "video.h"
#include "video_colorspace.h"
#include "webrtc_stream.h"

#include "src/platform/macos/av_img_t.h"

#include <CoreVideo/CoreVideo.h>

namespace webrtc_stream {
  namespace {
    std::string current_server_version() {
      std::string version = PROJECT_VERSION;
#ifdef PROJECT_VERSION_PRERELEASE
      if (std::string_view(PROJECT_VERSION_PRERELEASE).size() > 0) {
        version += ' ';
        version += PROJECT_VERSION_PRERELEASE;
      }
#endif
      return version;
    }

  }  // namespace

  bool add_local_candidate(std::string_view id, std::string mid, int mline_index, std::string candidate);
  bool set_local_answer(std::string_view id, const std::string &sdp, const std::string &type);

  namespace {
    constexpr std::size_t kMaxVideoFrames = 4;
    constexpr std::size_t kMaxAudioFrames = 4;
    constexpr short kAbsCoordinateMax = 32767;
    constexpr int kDefaultWidth = 1920;
    constexpr int kDefaultHeight = 1080;
    constexpr int kDefaultFps = 60;
    constexpr int kDefaultAudioChannels = 2;
    constexpr int kDefaultAudioPacketMs = 10;
    constexpr auto kKeyframeRequestInterval = std::chrono::milliseconds {100};
    constexpr auto kVideoPacingSlackLatency = std::chrono::milliseconds {0};
    constexpr auto kVideoPacingSlackBalanced = std::chrono::milliseconds {2};
    constexpr auto kVideoPacingSlackSmooth = std::chrono::milliseconds {3};
    constexpr auto kVideoPacingSlackMin = std::chrono::milliseconds {0};
    constexpr auto kVideoPacingSlackMax = std::chrono::milliseconds {10};
    constexpr auto kVideoMaxFrameAgeMin = std::chrono::milliseconds {5};
    constexpr auto kVideoMaxFrameAgeMax = std::chrono::milliseconds {100};

    struct SharedEncodedPayloadReleaseContext {
      std::shared_ptr<std::vector<std::uint8_t>> payload;
      std::shared_ptr<std::atomic_uint32_t> inflight;
    };

    [[maybe_unused]] void release_shared_encoded_payload(void *user) noexcept {
      auto *context = static_cast<SharedEncodedPayloadReleaseContext *>(user);
      if (!context) {
        return;
      }
      if (context->inflight) {
        context->inflight->fetch_sub(1, std::memory_order_relaxed);
      }
      delete context;
    }

    struct WebRtcCaptureConfigKey {
      std::string app_uuid;
      int legacy_app_id = 0;
      int width = 0;
      int height = 0;
      int framerate = 0;
      int bitrate = 0;
      int video_format = 0;
      int dynamic_range = 0;
      int chroma_sampling_type = 0;
      bool prefer_sdr_10bit = false;
      bool force_sdr = false;
      bool rtx_hdr_active = false;
      int rtx_hdr_peak_nits = 1000;
      int audio_channels = 0;
      bool host_audio = false;

      bool operator==(const WebRtcCaptureConfigKey &) const = default;
    };

    struct EncodedVideoFrame {
      std::shared_ptr<std::vector<std::uint8_t>> data;
      std::int64_t frame_index = 0;
      bool idr = false;
      bool after_ref_frame_invalidation = false;
      std::optional<std::chrono::steady_clock::time_point> timestamp;
    };

    struct EncodedAudioFrame {
      std::shared_ptr<std::vector<std::uint8_t>> data;
      std::optional<std::chrono::steady_clock::time_point> timestamp;
    };

    struct RawVideoFrame {
      std::shared_ptr<platf::img_t> image;
      std::optional<std::chrono::steady_clock::time_point> timestamp;
    };

    struct RawAudioFrame {
      std::shared_ptr<std::vector<int16_t>> samples;
      int sample_rate = 0;
      int channels = 0;
      int frames = 0;
      std::chrono::steady_clock::time_point timestamp;
    };

    enum class video_pacing_mode_e {
      latency,
      balanced,
      smoothness
    };

    int max_age_frames_for_mode(video_pacing_mode_e mode) {
      switch (mode) {
        case video_pacing_mode_e::latency:
          return 2;
        case video_pacing_mode_e::balanced:
          return 2;
        case video_pacing_mode_e::smoothness:
          return 3;
        default:
          return 2;
      }
    }

    int max_age_ms_from_frames(int fps, int frames) {
      if (fps <= 0) {
        fps = kDefaultFps;
      }
      const double interval_ms = 1000.0 / static_cast<double>(fps);
      return static_cast<int>(std::lround(interval_ms * static_cast<double>(frames)));
    }

    struct VideoPacingConfig {
      video_pacing_mode_e mode = video_pacing_mode_e::balanced;
      std::chrono::nanoseconds slack =
        std::chrono::duration_cast<std::chrono::nanoseconds>(kVideoPacingSlackBalanced);
      std::chrono::nanoseconds max_frame_age = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::milliseconds {max_age_ms_from_frames(kDefaultFps, 2)}
      );
      int max_age_frames = 2;
      bool max_frame_age_override = false;
      bool pace = true;
      bool drop_old_frames = true;
      bool prefer_latest = false;
    };

    video_pacing_mode_e video_pacing_mode_from_string(const std::optional<std::string> &mode) {
      if (!mode) {
        return video_pacing_mode_e::balanced;
      }
      if (boost::iequals(*mode, "latency")) {
        return video_pacing_mode_e::latency;
      }
      if (boost::iequals(*mode, "smooth") || boost::iequals(*mode, "smoothness")) {
        return video_pacing_mode_e::smoothness;
      }
      return video_pacing_mode_e::balanced;
    }

    const char *video_pacing_mode_to_string(video_pacing_mode_e mode) {
      switch (mode) {
        case video_pacing_mode_e::latency:
          return "latency";
        case video_pacing_mode_e::smoothness:
          return "smoothness";
        case video_pacing_mode_e::balanced:
        default:
          return "balanced";
      }
    }

    [[maybe_unused]] bool starts_with_annexb(const std::vector<std::uint8_t> &data) {
      if (data.size() < 3) {
        return false;
      }
      if (data[0] == 0 && data[1] == 0 && data[2] == 1) {
        return true;
      }
      return data.size() >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1;
    }

    [[maybe_unused]] std::string hex_prefix(const std::vector<std::uint8_t> &data, std::size_t max_bytes = 8) {
      std::ostringstream oss;
      const std::size_t count = std::min(data.size(), max_bytes);
      for (std::size_t i = 0; i < count; ++i) {
        if (i) {
          oss << ' ';
        }
        oss << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<int>(data[i]);
      }
      return oss.str();
    }

    struct WebRtcStreamStartParams {
      int fps = 0;
      bool gen1_framegen_fix = false;
      bool gen2_framegen_fix = false;
      bool frame_generation_enabled = false;
      bool lossless_scaling_framegen = false;
      std::optional<int> lossless_rtss_limit;
      std::string frame_generation_provider = "lossless-scaling";
      bool uses_virtual_display = false;
      bool smooth_motion = false;
      bool hdr = false;
      bool prefer_sdr_10bit = false;
    };

    struct WebRtcCaptureState: CaptureThreadOwner {
      std::mutex mutex;
      std::condition_variable teardown_cv;
      std::atomic_bool active {false};
      std::atomic_size_t pending_session_creations {0};
      std::atomic_bool teardown_in_progress {false};
      std::optional<config::runtime_output_override_lease_t> output_override_lease;
      std::shared_ptr<safe::mail_raw_t> mail;
      std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
      std::shared_ptr<void> normal_display_capture;
      std::thread feedback_thread;
      safe::mail_raw_t::queue_t<platf::gamepad_feedback_msg_t> feedback_queue;
      std::atomic_bool feedback_shutdown {false};
      std::optional<int> app_id;
      std::optional<WebRtcCaptureConfigKey> config_key;
      std::optional<WebRtcStreamStartParams> stream_start_params;
      std::optional<int> published_bitrate_kbps;
    };

    template<class T>
    class ring_buffer_t {
    public:
      explicit ring_buffer_t(std::size_t max_items):
          _max_items {max_items} {
      }

      bool push(T item, bool keep_keyframes = false) {
        bool dropped = false;
        if (_queue.size() >= _max_items) {
          if (keep_keyframes) {
            if constexpr (requires(const T &value) { value.idr; }) {
              auto it = std::find_if(_queue.begin(), _queue.end(), [](const T &frame) {
                return !frame.idr;
              });
              if (it != _queue.end()) {
                _queue.erase(it);
              } else {
                _queue.pop_front();
              }
            } else {
              _queue.pop_front();
            }
          } else {
            _queue.pop_front();
          }
          dropped = true;
        }
        _queue.emplace_back(std::move(item));
        return dropped;
      }

      bool pop(T &item) {
        if (_queue.empty()) {
          return false;
        }
        item = std::move(_queue.front());
        _queue.pop_front();
        return true;
      }

      bool pop_latest(T &item) {
        if (_queue.empty()) {
          return false;
        }
        item = std::move(_queue.back());
        _queue.clear();
        return true;
      }

      bool drop_oldest(bool keep_keyframes = false) {
        if (_queue.empty()) {
          return false;
        }
        if (keep_keyframes) {
          if constexpr (requires(const T &value) { value.idr; }) {
            auto it = std::find_if(_queue.begin(), _queue.end(), [](const T &frame) {
              return !frame.idr;
            });
            if (it != _queue.end()) {
              _queue.erase(it);
              return true;
            }
          }
        }
        _queue.pop_front();
        return true;
      }

      bool empty() const {
        return _queue.empty();
      }

      std::size_t size() const {
        return _queue.size();
      }

      const T *front() const {
        if (_queue.empty()) {
          return nullptr;
        }
        return &_queue.front();
      }

    private:
      std::size_t _max_items;
      std::deque<T> _queue;
    };

    class AudioSamplePool {
    public:
      std::shared_ptr<std::vector<int16_t>> acquire(std::size_t samples) {
        std::vector<int16_t> *buffer = nullptr;
        {
          std::lock_guard lg {mutex_};
          if (!pool_.empty()) {
            buffer = pool_.back();
            pool_.pop_back();
          }
        }
        if (!buffer) {
          buffer = new std::vector<int16_t>();
        }
        buffer->resize(samples);
        return std::shared_ptr<std::vector<int16_t>>(buffer, [this](std::vector<int16_t> *ptr) {
          if (!ptr) {
            return;
          }
          ptr->clear();
          std::lock_guard lg {mutex_};
          if (pool_.size() >= max_pool_size_) {
            delete ptr;
            return;
          }
          pool_.push_back(ptr);
        });
      }

    private:
      std::mutex mutex_;
      std::vector<std::vector<int16_t> *> pool_;
      std::size_t max_pool_size_ = 64;
    };

    AudioSamplePool &audio_sample_pool() {
      static auto *pool = new AudioSamplePool();
      return *pool;
    }

    struct BrowserInput {
      std::shared_ptr<safe::mail_raw_t> mail;
      std::shared_ptr<input::input_t> context;
      std::mutex gamepad_mutex;
      std::bitset<16> gamepads;
    };
    struct BrowserInputRegistration {
      input::guide_button_config_t guide_button;
      std::shared_ptr<BrowserInput> state;
    };
    std::mutex input_mutex;
    // Entries are registered with sessions; a late callback cannot recreate a
    // disconnected session's input context.
    std::unordered_map<std::string, BrowserInputRegistration> browser_inputs;
    std::unordered_set<std::string> suspended_browser_inputs;

    std::shared_ptr<safe::mail_raw_t> current_capture_mail();

    void register_session_input(const std::string &session_id, input::guide_button_config_t guide_button) {
      std::lock_guard lg {input_mutex};
      browser_inputs.emplace(session_id, BrowserInputRegistration {guide_button, {}});
    }

    input::guide_button_config_t guide_button_config_for_client(const SessionOptions &options) {
      const int requested_app_id = options.app_id.value_or(0);
      const int app_id = requested_app_id > 0 ? requested_app_id : proc::proc.current_app_id();
      const auto app = proc::proc.resolve_app(app_id);
      return config::guide_button_config_for_session(
        app ? app->config_overrides : std::unordered_map<std::string, std::string> {},
        options.client_uuid ? nvhttp::get_client_config_overrides(*options.client_uuid) : std::unordered_map<std::string, std::string> {}
      );
    }

    std::shared_ptr<BrowserInput> current_input_context(std::string_view session_id) {
      auto capture_mail = current_capture_mail();
      std::lock_guard lg {input_mutex};
      auto it = browser_inputs.find(std::string {session_id});
      if (it == browser_inputs.end() || suspended_browser_inputs.contains(it->first)) {
        return {};
      }
      auto &state = it->second.state;
      if (state && capture_mail && state->mail != capture_mail) {
        input::reset(state->context);
        state.reset();
      }
      if (!state) {
        state = std::make_shared<BrowserInput>();
        state->mail = capture_mail ? capture_mail : std::make_shared<safe::mail_raw_t>();
        state->context = input::alloc(state->mail, it->second.guide_button);
        // Set up a default touch port for WebRTC input when capture mail isn't available.
        if (!capture_mail) {
          auto touch_port_event = state->mail->event<input::touch_port_t>(mail::touch_port);
          // For non-Windows platforms, use a default resolution
          // This will be updated when actual capture dimensions are known
          int screen_width = 1920;
          int screen_height = 1080;
          if (screen_width <= 0) {
            screen_width = 1920;
          }
          if (screen_height <= 0) {
            screen_height = 1080;
          }

          input::touch_port_t port {};
          port.offset_x = 0;
          port.offset_y = 0;
          port.width = screen_width;
          port.height = screen_height;
          port.env_width = screen_width;
          port.env_height = screen_height;
          port.client_offsetX = 0.0f;
          port.client_offsetY = 0.0f;
          port.scalar_inv = 1.0f;
          touch_port_event->raise(port);
        }
      }
      return state;
    }

    void reset_session_input(std::string_view session_id) {
      std::lock_guard lg {input_mutex};
      auto it = browser_inputs.find(std::string {session_id});
      if (it != browser_inputs.end()) {
        if (it->second.state) {
          input::reset(it->second.state->context);
        }
        suspended_browser_inputs.erase(it->first);
        browser_inputs.erase(it);
      }
    }

    [[maybe_unused]] void suspend_session_input(std::string_view session_id) {
      std::lock_guard lg {input_mutex};
      auto it = browser_inputs.find(std::string {session_id});
      if (it == browser_inputs.end()) {
        return;
      }
      suspended_browser_inputs.insert(it->first);
      if (it->second.state) {
        input::reset(it->second.state->context);
        it->second.state.reset();
      }
    }

    [[maybe_unused]] void resume_session_input(std::string_view session_id) {
      std::lock_guard lg {input_mutex};
      suspended_browser_inputs.erase(std::string {session_id});
    }

    [[maybe_unused]] void reset_input_context() {
      std::lock_guard lg {input_mutex};
      for (auto &[id, registration] : browser_inputs) {
        if (registration.state) {
          input::reset(registration.state->context);
          registration.state.reset();
        }
      }
    }

    uint8_t modifiers_from_json(const nlohmann::json &input) {
      uint8_t modifiers = 0;
      if (input.value("shift", false)) {
        modifiers |= MODIFIER_SHIFT;
      }
      if (input.value("ctrl", false)) {
        modifiers |= MODIFIER_CTRL;
      }
      if (input.value("alt", false)) {
        modifiers |= MODIFIER_ALT;
      }
      if (input.value("meta", false)) {
        modifiers |= MODIFIER_META;
      }
      return modifiers;
    }

    std::optional<short> map_dom_code_to_vk(std::string_view code, std::string_view key) {
      if (code.size() == 4 && code.rfind("Key", 0) == 0) {
        char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(code[3])));
        return static_cast<short>(letter);
      }
      if (code.size() == 6 && code.rfind("Digit", 0) == 0) {
        char digit = code[5];
        if (digit >= '0' && digit <= '9') {
          return static_cast<short>(digit);
        }
      }
      if (code == "Space") {
        return 0x20;
      }
      if (code == "Enter") {
        return 0x0D;
      }
      if (code == "Tab") {
        return 0x09;
      }
      if (code == "Escape") {
        return 0x1B;
      }
      if (code == "Backspace") {
        return 0x08;
      }
      if (code == "Delete") {
        return 0x2E;
      }
      if (code == "Insert") {
        return 0x2D;
      }
      if (code == "Home") {
        return 0x24;
      }
      if (code == "End") {
        return 0x23;
      }
      if (code == "PageUp") {
        return 0x21;
      }
      if (code == "PageDown") {
        return 0x22;
      }
      if (code == "ArrowLeft") {
        return 0x25;
      }
      if (code == "ArrowUp") {
        return 0x26;
      }
      if (code == "ArrowRight") {
        return 0x27;
      }
      if (code == "ArrowDown") {
        return 0x28;
      }
      if (code == "CapsLock") {
        return 0x14;
      }
      if (code == "ShiftLeft") {
        return 0xA0;
      }
      if (code == "ShiftRight") {
        return 0xA1;
      }
      if (code == "ControlLeft") {
        return 0xA2;
      }
      if (code == "ControlRight") {
        return 0xA3;
      }
      if (code == "AltLeft") {
        return 0xA4;
      }
      if (code == "AltRight") {
        return 0xA5;
      }
      if (code == "MetaLeft") {
        return 0x5B;
      }
      if (code == "MetaRight") {
        return 0x5C;
      }
      if (code == "ContextMenu") {
        return 0x5D;
      }
      if (code == "PrintScreen") {
        return 0x2C;
      }
      if (code == "ScrollLock") {
        return 0x91;
      }
      if (code == "Pause") {
        return 0x13;
      }
      if (code == "NumLock") {
        return 0x90;
      }
      if (code.rfind("F", 0) == 0 && code.size() >= 2 && code.size() <= 3) {
        int fn = std::atoi(std::string(code.substr(1)).c_str());
        if (fn >= 1 && fn <= 24) {
          return static_cast<short>(0x70 + (fn - 1));
        }
      }
      if (code.rfind("Numpad", 0) == 0) {
        if (code.size() == 7) {
          char digit = code[6];
          if (digit >= '0' && digit <= '9') {
            return static_cast<short>(0x60 + (digit - '0'));
          }
        }
        if (code == "NumpadAdd") {
          return 0x6B;
        }
        if (code == "NumpadSubtract") {
          return 0x6D;
        }
        if (code == "NumpadMultiply") {
          return 0x6A;
        }
        if (code == "NumpadDivide") {
          return 0x6F;
        }
        if (code == "NumpadDecimal") {
          return 0x6E;
        }
        if (code == "NumpadEnter") {
          return 0x0D;
        }
      }
      if (code == "Minus") {
        return 0xBD;
      }
      if (code == "Equal") {
        return 0xBB;
      }
      if (code == "BracketLeft") {
        return 0xDB;
      }
      if (code == "BracketRight") {
        return 0xDD;
      }
      if (code == "Backslash") {
        return 0xDC;
      }
      if (code == "Semicolon") {
        return 0xBA;
      }
      if (code == "Quote") {
        return 0xDE;
      }
      if (code == "Backquote") {
        return 0xC0;
      }
      if (code == "Comma") {
        return 0xBC;
      }
      if (code == "Period") {
        return 0xBE;
      }
      if (code == "Slash") {
        return 0xBF;
      }

      if (key.size() == 1) {
        unsigned char ch = static_cast<unsigned char>(key[0]);
        if (std::isalnum(ch)) {
          return static_cast<short>(std::toupper(ch));
        }
      }
      return std::nullopt;
    }

    int map_mouse_button(int button) {
      switch (button) {
        case 0:
          return BUTTON_LEFT;
        case 1:
          return BUTTON_MIDDLE;
        case 2:
          return BUTTON_RIGHT;
        case 3:
          return BUTTON_X1;
        case 4:
          return BUTTON_X2;
        default:
          return -1;
      }
    }

    std::vector<uint8_t> make_abs_mouse_move_packet(double x_norm, double y_norm) {
      NV_ABS_MOUSE_MOVE_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(MOUSE_MOVE_ABS_MAGIC);

      auto clamped_x = std::clamp(x_norm, 0.0, 1.0);
      auto clamped_y = std::clamp(y_norm, 0.0, 1.0);
      int x = static_cast<int>(std::lround(clamped_x * kAbsCoordinateMax));
      int y = static_cast<int>(std::lround(clamped_y * kAbsCoordinateMax));
      packet.x = util::endian::big(static_cast<int16_t>(std::clamp(x, 0, (int) kAbsCoordinateMax)));
      packet.y = util::endian::big(static_cast<int16_t>(std::clamp(y, 0, (int) kAbsCoordinateMax)));
      packet.unused = 0;
      packet.width = util::endian::big(static_cast<int16_t>(kAbsCoordinateMax));
      packet.height = util::endian::big(static_cast<int16_t>(kAbsCoordinateMax));

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_mouse_button_packet(int button, bool release) {
      NV_MOUSE_BUTTON_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(
        release ? MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5 : MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5
      );
      packet.button = static_cast<std::uint8_t>(button);

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_scroll_packet(int amount) {
      NV_SCROLL_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(SCROLL_MAGIC_GEN5);
      packet.scrollAmt1 = util::endian::big(static_cast<int16_t>(std::clamp(amount, -32768, 32767)));
      packet.scrollAmt2 = 0;
      packet.zero3 = 0;

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_hscroll_packet(int amount) {
      SS_HSCROLL_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(SS_HSCROLL_MAGIC);
      packet.scrollAmount = util::endian::big(static_cast<int16_t>(std::clamp(amount, -32768, 32767)));

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_keyboard_packet(short key_code, bool release, uint8_t modifiers) {
      NV_KEYBOARD_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(release ? KEY_UP_EVENT_MAGIC : KEY_DOWN_EVENT_MAGIC);
      packet.flags = 0;
      packet.keyCode = key_code;
      packet.modifiers = static_cast<char>(modifiers);
      packet.zero2 = 0;

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    void write_netfloat(netfloat &out, float value) {
      auto le_value = util::endian::little(value);
      std::memcpy(out, &le_value, sizeof(le_value));
    }

    std::vector<uint8_t> make_gamepad_arrival_packet(
      int controller_number,
      uint8_t controller_type,
      uint16_t capabilities,
      uint32_t supported_buttons
    ) {
      SS_CONTROLLER_ARRIVAL_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(SS_CONTROLLER_ARRIVAL_MAGIC);
      packet.controllerNumber = static_cast<uint8_t>(controller_number);
      packet.type = controller_type;
      packet.capabilities = util::endian::little(static_cast<uint16_t>(capabilities));
      packet.supportedButtonFlags = util::endian::little(static_cast<uint32_t>(supported_buttons));

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_gamepad_state_packet(
      int controller_number,
      uint16_t active_mask,
      uint32_t buttons,
      uint8_t left_trigger,
      uint8_t right_trigger,
      int16_t ls_x,
      int16_t ls_y,
      int16_t rs_x,
      int16_t rs_y
    ) {
      NV_MULTI_CONTROLLER_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(MULTI_CONTROLLER_MAGIC_GEN5);
      packet.headerB = MC_HEADER_B;
      packet.controllerNumber = static_cast<int16_t>(controller_number);
      packet.activeGamepadMask = static_cast<int16_t>(active_mask);
      packet.midB = MC_MID_B;
      packet.buttonFlags = static_cast<int16_t>(buttons & 0xFFFF);
      packet.leftTrigger = left_trigger;
      packet.rightTrigger = right_trigger;
      packet.leftStickX = ls_x;
      packet.leftStickY = ls_y;
      packet.rightStickX = rs_x;
      packet.rightStickY = rs_y;
      packet.tailA = MC_TAIL_A;
      packet.buttonFlags2 = static_cast<int16_t>((buttons >> 16) & 0xFFFF);
      packet.tailB = MC_TAIL_B;

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    std::vector<uint8_t> make_gamepad_motion_packet(
      int controller_number,
      uint8_t motion_type,
      float x,
      float y,
      float z
    ) {
      SS_CONTROLLER_MOTION_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(SS_CONTROLLER_MOTION_MAGIC);
      packet.controllerNumber = static_cast<uint8_t>(controller_number);
      packet.motionType = motion_type;
      write_netfloat(packet.x, x);
      write_netfloat(packet.y, y);
      write_netfloat(packet.z, z);

      std::vector<uint8_t> data(sizeof(packet));
      std::memcpy(data.data(), &packet, sizeof(packet));
      return data;
    }

    uint8_t parse_gamepad_type(const nlohmann::json &message) {
      if (!message.contains("gamepadType")) {
        return LI_CTYPE_UNKNOWN;
      }
      const auto &value = message["gamepadType"];
      if (value.is_number_integer()) {
        return static_cast<uint8_t>(value.get<int>());
      }
      if (value.is_string()) {
        const auto type_str = value.get<std::string>();
        if (type_str == "xbox") {
          return LI_CTYPE_XBOX;
        }
        if (type_str == "playstation" || type_str == "ps") {
          return LI_CTYPE_PS;
        }
        if (type_str == "nintendo" || type_str == "switch") {
          return LI_CTYPE_NINTENDO;
        }
      }
      return LI_CTYPE_UNKNOWN;
    }

    uint8_t parse_motion_type(const nlohmann::json &message) {
      if (!message.contains("motionType")) {
        return 0;
      }
      const auto &value = message["motionType"];
      if (value.is_number_integer()) {
        return static_cast<uint8_t>(value.get<int>());
      }
      if (value.is_string()) {
        const auto type_str = value.get<std::string>();
        if (type_str == "gyro") {
          return LI_MOTION_TYPE_GYRO;
        }
        if (type_str == "accel") {
          return LI_MOTION_TYPE_ACCEL;
        }
      }
      return 0;
    }

    [[maybe_unused]] void handle_input_message(std::string_view payload, std::string_view session_id = {}) {
      if (payload.empty()) {
        return;
      }

      auto message = nlohmann::json::parse(payload.begin(), payload.end(), nullptr, false);
      if (message.is_discarded()) {
        return;
      }

      const auto type = message.value("type", "");

      auto input_state = current_input_context(session_id);
      if (!input_state) {
        return;
      }
      const auto input_permission = crypto::PERM::_all_inputs;
      auto input_ctx = input_state->context;
      auto &gamepad_mutex = input_state->gamepad_mutex;
      auto &webrtc_gamepads = input_state->gamepads;

      if (type == "mouse_move") {
        const double x = message.value("x", 0.0);
        const double y = message.value("y", 0.0);
        input::passthrough(input_ctx, make_abs_mouse_move_packet(x, y), input_permission);
        return;
      }
      if (type == "mouse_down" || type == "mouse_up") {
        if (message.contains("x") && message.contains("y")) {
          const double x = message.value("x", 0.0);
          const double y = message.value("y", 0.0);
          input::passthrough(input_ctx, make_abs_mouse_move_packet(x, y), input_permission);
        }

        int mapped_button = map_mouse_button(message.value("button", -1));
        if (mapped_button > 0) {
          input::passthrough(input_ctx, make_mouse_button_packet(mapped_button, type == "mouse_up"), input_permission);
        }
        return;
      }
      if (type == "wheel") {
        const double dx = message.value("dx", 0.0);
        const double dy = message.value("dy", 0.0);
        const int vscroll = static_cast<int>(std::lround(-dy * 120.0));
        const int hscroll = static_cast<int>(std::lround(dx * 120.0));
        if (vscroll != 0) {
          input::passthrough(input_ctx, make_scroll_packet(vscroll), input_permission);
        }
        if (hscroll != 0) {
          input::passthrough(input_ctx, make_hscroll_packet(hscroll), input_permission);
        }
        return;
      }
      if (type == "key_down" || type == "key_up") {
        const auto code = message.value("code", "");
        const auto key = message.value("key", "");
        auto key_code = map_dom_code_to_vk(code, key);
        if (!key_code) {
          return;
        }
        uint8_t mods = 0;
        if (message.contains("modifiers") && message["modifiers"].is_object()) {
          mods = modifiers_from_json(message["modifiers"]);
        }
        input::passthrough(input_ctx, make_keyboard_packet(*key_code, type == "key_up", mods), input_permission);
        return;
      }
      if (type == "gamepad_connect") {
        const int controller = message.value("id", -1);
        if (controller < 0 || controller >= 16) {
          return;
        }
        bool should_send = false;
        {
          std::lock_guard lg {gamepad_mutex};
          if (!webrtc_gamepads.test(controller)) {
            webrtc_gamepads.set(controller);
            should_send = true;
          }
        }
        if (!should_send) {
          return;
        }
        const uint8_t controller_type = parse_gamepad_type(message);
        const auto capabilities = static_cast<uint16_t>(message.value("capabilities", 0));
        const auto supported_buttons = static_cast<uint32_t>(message.value("supportedButtons", 0));
        input::passthrough(input_ctx, make_gamepad_arrival_packet(controller, controller_type, capabilities, supported_buttons), input_permission);
        return;
      }
      if (type == "gamepad_state") {
        const int controller = message.value("id", -1);
        if (controller < 0 || controller >= 16) {
          return;
        }
        bool should_send_arrival = false;
        {
          std::lock_guard lg {gamepad_mutex};
          if (!webrtc_gamepads.test(controller)) {
            webrtc_gamepads.set(controller);
            should_send_arrival = true;
          }
        }
        if (should_send_arrival) {
          const uint8_t controller_type = parse_gamepad_type(message);
          const auto capabilities = static_cast<uint16_t>(message.value("capabilities", 0));
          const auto supported_buttons = static_cast<uint32_t>(message.value("supportedButtons", 0));
          input::passthrough(
            input_ctx,
            make_gamepad_arrival_packet(controller, controller_type, capabilities, supported_buttons),
            input_permission
          );
        }
        const auto active_mask = static_cast<uint16_t>(message.value("activeMask", 0));
        const auto buttons = static_cast<uint32_t>(message.value("buttons", 0));
        const auto clamp_u8 = [](int value) -> uint8_t {
          return static_cast<uint8_t>(std::clamp(value, 0, 255));
        };
        const auto clamp_i16 = [](int value) -> int16_t {
          return static_cast<int16_t>(std::clamp(value, -32768, 32767));
        };
        const int lt = static_cast<int>(std::lround(message.value("lt", 0.0)));
        const int rt = static_cast<int>(std::lround(message.value("rt", 0.0)));
        const int ls_x = static_cast<int>(std::lround(message.value("lsX", 0.0)));
        const int ls_y = static_cast<int>(std::lround(message.value("lsY", 0.0)));
        const int rs_x = static_cast<int>(std::lround(message.value("rsX", 0.0)));
        const int rs_y = static_cast<int>(std::lround(message.value("rsY", 0.0)));
        input::passthrough(
          input_ctx,
          make_gamepad_state_packet(
            controller,
            active_mask,
            buttons,
            clamp_u8(lt),
            clamp_u8(rt),
            clamp_i16(ls_x),
            clamp_i16(ls_y),
            clamp_i16(rs_x),
            clamp_i16(rs_y)
          ),
          input_permission
        );
        return;
      }
      if (type == "gamepad_disconnect") {
        const int controller = message.value("id", -1);
        if (controller < 0 || controller >= 16) {
          return;
        }
        {
          std::lock_guard lg {gamepad_mutex};
          webrtc_gamepads.reset(controller);
        }
        const auto active_mask = static_cast<uint16_t>(message.value("activeMask", 0));
        input::passthrough(
          input_ctx,
          make_gamepad_state_packet(controller, active_mask, 0, 0, 0, 0, 0, 0, 0),
          input_permission
        );
        return;
      }
      if (type == "gamepad_motion") {
        const int controller = message.value("id", -1);
        if (controller < 0 || controller >= 16) {
          return;
        }
        const uint8_t motion_type = parse_motion_type(message);
        if (motion_type != LI_MOTION_TYPE_GYRO && motion_type != LI_MOTION_TYPE_ACCEL) {
          return;
        }
        const float x = static_cast<float>(message.value("x", 0.0));
        const float y = static_cast<float>(message.value("y", 0.0));
        const float z = static_cast<float>(message.value("z", 0.0));
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
          return;
        }
        input::passthrough(input_ctx, make_gamepad_motion_packet(controller, motion_type, x, y, z), input_permission);
        return;
      }
    }

    struct Av1FmtpParams {
      std::string profile {"0"};
      std::string level_idx {"5"};
      std::string tier {"0"};
    };

    struct Session {
      SessionState state;
      video::config_t video_config;
      ring_buffer_t<EncodedVideoFrame> video_frames {kMaxVideoFrames};
      ring_buffer_t<EncodedAudioFrame> audio_frames {kMaxAudioFrames};
      ring_buffer_t<RawVideoFrame> raw_video_frames {kMaxVideoFrames};
      ring_buffer_t<RawAudioFrame> raw_audio_frames {kMaxAudioFrames};
      std::shared_ptr<std::atomic_uint32_t> video_inflight = std::make_shared<std::atomic_uint32_t>(0);
      // Serializes the final epoch check + encoder injection against a
      // browser-requested latency resync for this peer.
      std::shared_ptr<std::mutex> video_send_gate = std::make_shared<std::mutex>();
      std::string remote_offer_sdp;
      std::string remote_offer_type;
      std::string local_answer_sdp;
      std::string local_answer_type;
      std::string negotiation_error;

      struct IceCandidate {
        std::string mid;
        int mline_index = -1;
        std::string candidate;
      };

      std::vector<IceCandidate> candidates;

      struct LocalCandidate {
        std::string mid;
        int mline_index = -1;
        std::string candidate;
        std::size_t index = 0;
      };

      std::vector<LocalCandidate> local_candidates;
      std::size_t local_candidate_counter = 0;

      std::shared_ptr<platf::img_t> last_video_frame;
      std::optional<std::chrono::steady_clock::time_point> last_video_push;
      bool needs_keyframe = false;
      std::optional<std::chrono::steady_clock::time_point> startup_keyframe_until;
      std::optional<std::chrono::steady_clock::time_point> startup_keyframe_deadline;
      std::optional<std::chrono::steady_clock::time_point> last_keyframe_request;
      std::optional<std::chrono::steady_clock::time_point> last_keyframe_sent;
      std::optional<std::chrono::steady_clock::time_point> last_latency_resync;
      std::uint64_t video_delivery_epoch = 0;
      std::size_t encoded_prefix_logs = 0;

      struct VideoPacingState {
        std::optional<std::chrono::steady_clock::time_point> anchor_capture;
        std::optional<std::chrono::steady_clock::time_point> anchor_send;
        std::optional<std::chrono::steady_clock::time_point> last_drift_reset;
        std::optional<std::chrono::steady_clock::time_point> recovery_prefer_latest_until;
      };

      VideoPacingState video_pacing_state;
      VideoPacingConfig video_pacing;
    };

    std::mutex session_mutex;
    std::unordered_map<std::string, Session> sessions;
    std::condition_variable local_answer_cv;
    std::atomic_uint active_sessions {0};
    std::atomic_uint teardown_sessions {0};
    std::atomic_bool rtsp_sessions_active {false};

    struct RtspCaptureConfig {
      video::config_t video;
      audio::config_t audio;
    };

    std::mutex rtsp_config_mutex;
    std::optional<RtspCaptureConfig> rtsp_capture_config;
    std::atomic_uint32_t webrtc_launch_session_id {0};
    WebRtcCaptureState webrtc_capture;

    std::shared_ptr<safe::mail_raw_t> current_capture_mail() {
      std::lock_guard<std::mutex> lock(webrtc_capture.mutex);
      return webrtc_capture.mail;
    }

    [[maybe_unused]] std::optional<std::string> build_gamepad_feedback_payload(const platf::gamepad_feedback_msg_t &msg) {
      nlohmann::json payload;
      payload["type"] = "gamepad_feedback";
      payload["id"] = msg.id;
      switch (msg.type) {
        case platf::gamepad_feedback_e::rumble:
          payload["event"] = "rumble";
          payload["lowfreq"] = msg.data.rumble.lowfreq;
          payload["highfreq"] = msg.data.rumble.highfreq;
          break;
        case platf::gamepad_feedback_e::rumble_triggers:
          payload["event"] = "rumble_triggers";
          payload["left"] = msg.data.rumble_triggers.left_trigger;
          payload["right"] = msg.data.rumble_triggers.right_trigger;
          break;
        case platf::gamepad_feedback_e::set_motion_event_state:
          payload["event"] = "motion_event_state";
          payload["motionType"] = msg.data.motion_event_state.motion_type;
          payload["reportRate"] = msg.data.motion_event_state.report_rate;
          break;
        default:
          return std::nullopt;
      }
      return payload.dump();
    }

    void request_keyframe(std::string_view reason) {
      auto mail = current_capture_mail();
      if (!mail) {
        if (rtsp_sessions_active.load(std::memory_order_relaxed)) {
          stream::request_idr_for_all_sessions();
          BOOST_LOG(debug) << "WebRTC: keyframe requested via RTSP (" << reason << ')';
        } else {
          BOOST_LOG(debug) << "WebRTC: keyframe request skipped (" << reason << ") - no capture mail";
        }
        return;
      }

      auto idr_events = mail->event<bool>(mail::idr);
      if (!idr_events) {
        BOOST_LOG(debug) << "WebRTC: keyframe request skipped (" << reason << ") - no idr event";
        return;
      }

      idr_events->raise(true);
      BOOST_LOG(debug) << "WebRTC: keyframe requested (" << reason << ')';
    }

    void reset_video_pacing_after_dependency_gap(
      Session &session,
      std::chrono::steady_clock::time_point now
    ) {
      session.video_pacing_state.anchor_capture.reset();
      session.video_pacing_state.anchor_send.reset();
      session.video_pacing_state.last_drift_reset = now;
      session.video_pacing_state.recovery_prefer_latest_until.reset();
      session.last_video_push.reset();
    }

    void mark_video_dependency_gap(
      Session &session,
      std::chrono::steady_clock::time_point now,
      std::string_view reason
    ) {
      const bool was_waiting_for_keyframe = session.needs_keyframe;
      session.needs_keyframe = true;
      reset_video_pacing_after_dependency_gap(session, now);

      if (!was_waiting_for_keyframe) {
        BOOST_LOG(debug) << "WebRTC: waiting for keyframe after encoded frame gap id="
                         << session.state.id << " reason=" << reason;
      }

      if (!session.last_keyframe_request ||
          now - *session.last_keyframe_request >= kKeyframeRequestInterval) {
        session.last_keyframe_request = now;
        request_keyframe(reason);
      }
    }

    int codec_to_video_format(const std::optional<std::string> &codec) {
      if (!codec) {
        return 0;
      }
      if (*codec == "hevc") {
        return 1;
      }
      if (*codec == "av1") {
        return 2;
      }
      return 0;
    }

    std::optional<std::string> video_format_to_codec(int video_format) {
      switch (video_format) {
        case 1:
          return "hevc";
        case 2:
          return "av1";
        case 0:
        default:
          return "h264";
      }
    }

    std::optional<RtspCaptureConfig> snapshot_rtsp_capture_config() {
      std::lock_guard<std::mutex> lock(rtsp_config_mutex);
      return rtsp_capture_config;
    }

    void clear_rtsp_capture_config() {
      std::lock_guard<std::mutex> lock(rtsp_config_mutex);
      rtsp_capture_config.reset();
    }

    void apply_rtsp_video_overrides(
      video::config_t &config,
      const std::optional<RtspCaptureConfig> &rtsp_config
    ) {
      if (!rtsp_config) {
        return;
      }
      config.framerate = rtsp_config->video.framerate;
    }

    std::string_view trim_ascii(std::string_view value) {
      while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
        value.remove_prefix(1);
      }
      while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
        value.remove_suffix(1);
      }
      return value;
    }

    struct Av1OfferInfo {
      bool offered = false;
      std::optional<Av1FmtpParams> fmtp;
    };

    [[maybe_unused]] Av1OfferInfo parse_av1_offer(std::string_view sdp) {
      std::unordered_map<int, Av1FmtpParams> fmtp_params;
      std::vector<int> av1_payloads;
      bool in_video = false;

      std::size_t line_start = 0;
      while (line_start < sdp.size()) {
        std::size_t line_end = sdp.find('\n', line_start);
        if (line_end == std::string_view::npos) {
          line_end = sdp.size();
        }
        auto line = sdp.substr(line_start, line_end - line_start);
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1);
        }

        if (line.rfind("m=", 0) == 0) {
          in_video = line.rfind("m=video", 0) == 0;
        } else if (in_video && line.rfind("a=rtpmap:", 0) == 0) {
          auto rest = line.substr(9);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            auto codec = trim_ascii(rest.substr(space + 1));
            auto slash = codec.find('/');
            auto codec_name = slash == std::string_view::npos ? codec : codec.substr(0, slash);
            if (boost::iequals(codec_name, "AV1")) {
              int pt = -1;
              auto result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
              if (result.ec == std::errc() && pt >= 0) {
                av1_payloads.push_back(pt);
              }
            }
          }
        } else if (in_video && line.rfind("a=fmtp:", 0) == 0) {
          auto rest = line.substr(7);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            auto params_str = rest.substr(space + 1);
            int pt = -1;
            auto result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
            if (result.ec == std::errc() && pt >= 0) {
              auto &params = fmtp_params[pt];
              std::size_t param_start = 0;
              while (param_start < params_str.size()) {
                std::size_t param_end = params_str.find(';', param_start);
                if (param_end == std::string_view::npos) {
                  param_end = params_str.size();
                }
                auto token = trim_ascii(params_str.substr(param_start, param_end - param_start));
                if (!token.empty()) {
                  auto eq = token.find('=');
                  if (eq != std::string_view::npos) {
                    auto key = trim_ascii(token.substr(0, eq));
                    auto value = trim_ascii(token.substr(eq + 1));
                    std::string key_lower {key};
                    boost::algorithm::to_lower(key_lower);
                    if (key_lower == "profile") {
                      params.profile.assign(value.begin(), value.end());
                    } else if (key_lower == "level-idx") {
                      params.level_idx.assign(value.begin(), value.end());
                    } else if (key_lower == "tier") {
                      params.tier.assign(value.begin(), value.end());
                    }
                  }
                }
                if (param_end >= params_str.size()) {
                  break;
                }
                param_start = param_end + 1;
              }
            }
          }
        }

        if (line_end >= sdp.size()) {
          break;
        }
        line_start = line_end + 1;
      }

      Av1OfferInfo info;
      if (av1_payloads.empty()) {
        return info;
      }
      info.offered = true;
      const int pt = av1_payloads.front();
      auto it = fmtp_params.find(pt);
      if (it != fmtp_params.end()) {
        info.fmtp = it->second;
      }
      return info;
    }

    struct HevcOfferInfo {
      bool offered = false;
      std::vector<std::string> fmtp_candidates;
    };

    [[maybe_unused]] HevcOfferInfo parse_hevc_offer(std::string_view sdp) {
      std::unordered_map<int, std::string> fmtp_params;
      std::vector<int> h265_payloads;

      std::size_t line_start = 0;
      bool in_video = false;
      while (line_start < sdp.size()) {
        std::size_t line_end = sdp.find('\n', line_start);
        if (line_end == std::string_view::npos) {
          line_end = sdp.size();
        }
        auto line = sdp.substr(line_start, line_end - line_start);
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1);
        }

        if (line.rfind("m=", 0) == 0) {
          in_video = line.rfind("m=video", 0) == 0;
        } else if (in_video && line.rfind("a=rtpmap:", 0) == 0) {
          auto rest = line.substr(9);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            auto codec = trim_ascii(rest.substr(space + 1));
            auto slash = codec.find('/');
            auto codec_name = slash == std::string_view::npos ? codec : codec.substr(0, slash);
            if (boost::iequals(codec_name, "H265") || boost::iequals(codec_name, "HEVC")) {
              int pt = -1;
              auto result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
              if (result.ec == std::errc() && pt >= 0) {
                h265_payloads.push_back(pt);
              }
            }
          }
        } else if (in_video && line.rfind("a=fmtp:", 0) == 0) {
          auto rest = line.substr(7);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            auto params_str = trim_ascii(rest.substr(space + 1));
            int pt = -1;
            auto result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
            if (result.ec == std::errc() && pt >= 0) {
              fmtp_params[pt] = std::string {params_str};
            }
          }
        }

        line_start = line_end + 1;
      }

      HevcOfferInfo info;
      if (h265_payloads.empty()) {
        return info;
      }
      info.offered = true;
      for (const int pt : h265_payloads) {
        auto it = fmtp_params.find(pt);
        if (it != fmtp_params.end()) {
          info.fmtp_candidates.push_back(it->second);
        }
      }
      return info;
    }

    [[maybe_unused]] bool hevc_offer_supports_main10(std::string_view fmtp) {
      std::optional<unsigned int> profile_id;
      std::optional<unsigned int> profile_space;
      std::size_t start = 0;
      while (start < fmtp.size()) {
        const std::size_t end = fmtp.find(';', start);
        const auto token = trim_ascii(
          fmtp.substr(start, end == std::string::npos ? std::string::npos : end - start)
        );
        const auto equals = token.find('=');
        if (equals != std::string_view::npos) {
          std::string key {trim_ascii(token.substr(0, equals))};
          boost::algorithm::to_lower(key);
          if (key == "profile-id" || key == "profile-space") {
            const auto value = trim_ascii(token.substr(equals + 1));
            unsigned int parsed = 0;
            const auto result = std::from_chars(
              value.data(),
              value.data() + value.size(),
              parsed
            );
            if (result.ec != std::errc() || result.ptr != value.data() + value.size()) {
              return false;
            }
            if (key == "profile-id") {
              profile_id = parsed;
            } else {
              profile_space = parsed;
            }
          }
        }
        if (end == std::string::npos) {
          break;
        }
        start = end + 1;
      }
      // A missing profile-id is Main (1). Browser-stream HDR uses Main 10
      // only, whose RFC 7798 profile-space/id pair is 0/2.
      return profile_space.value_or(0) == 0 && profile_id.value_or(1) == 2;
    }

    /**
     * @brief Modifies SDP to configure Opus encoder for high quality audio.
     *
     * Adds parameters to match Sunshine's native Opus encoder settings:
     * - maxaveragebitrate: High bitrate for quality (512kbps for stereo)
     * - stereo/sprop-stereo: Enable stereo
     * - cbr: Constant bitrate (matches Sunshine's VBR=0)
     * - usedtx: Disable discontinuous transmission
     *
     * @param sdp The SDP string to modify
     * @param channels Number of audio channels (2 for stereo, 6 for 5.1, 8 for 7.1)
     * @return Modified SDP string
     */
    [[maybe_unused]] std::string apply_opus_audio_params(std::string_view sdp, int channels) {
      // Determine bitrate based on channel count (matching audio.cpp stream_configs)
      // Using HIGH_QUALITY bitrates since WebRTC config sets HIGH_QUALITY = true
      int bitrate = 512000;  // stereo high quality
      if (channels == 6) {
        bitrate = 1536000;  // 5.1 high quality
      } else if (channels == 8) {
        bitrate = 2048000;  // 7.1 high quality
      }

      const bool is_stereo = (channels == 2);
      std::string result;
      result.reserve(sdp.size() + 256);

      int opus_payload_type = -1;
      bool in_audio = false;
      bool found_opus_fmtp = false;

      std::size_t line_start = 0;
      while (line_start < sdp.size()) {
        std::size_t line_end = sdp.find('\n', line_start);
        if (line_end == std::string_view::npos) {
          line_end = sdp.size();
        }
        auto line = sdp.substr(line_start, line_end - line_start);
        std::string_view line_content = line;
        bool has_cr = !line_content.empty() && line_content.back() == '\r';
        if (has_cr) {
          line_content.remove_suffix(1);
        }

        // Track audio section
        if (line_content.rfind("m=audio", 0) == 0) {
          in_audio = true;
        } else if (line_content.rfind("m=", 0) == 0) {
          in_audio = false;
        }

        // Find Opus payload type
        if (in_audio && line_content.rfind("a=rtpmap:", 0) == 0) {
          auto rest = line_content.substr(9);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            auto codec = trim_ascii(rest.substr(space + 1));
            if (boost::istarts_with(codec, "opus/")) {
              int pt = -1;
              auto parse_result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
              if (parse_result.ec == std::errc() && pt >= 0) {
                opus_payload_type = pt;
              }
            }
          }
        }

        // Modify existing Opus fmtp line or add parameters
        if (in_audio && opus_payload_type >= 0 && line_content.rfind("a=fmtp:", 0) == 0) {
          auto rest = line_content.substr(7);
          auto space = rest.find_first_of(" \t");
          if (space != std::string_view::npos) {
            auto pt_str = trim_ascii(rest.substr(0, space));
            int pt = -1;
            auto parse_result = std::from_chars(pt_str.data(), pt_str.data() + pt_str.size(), pt);
            if (parse_result.ec == std::errc() && pt == opus_payload_type) {
              found_opus_fmtp = true;
              auto existing_params = rest.substr(space + 1);

              // Build new fmtp line with our parameters
              result += "a=fmtp:";
              result += pt_str;
              result += ' ';

              // Add existing params that we don't override
              std::size_t param_start = 0;
              bool first_param = true;
              while (param_start < existing_params.size()) {
                std::size_t param_end = existing_params.find(';', param_start);
                if (param_end == std::string_view::npos) {
                  param_end = existing_params.size();
                }
                auto token = trim_ascii(existing_params.substr(param_start, param_end - param_start));
                if (!token.empty()) {
                  auto eq = token.find('=');
                  std::string_view key = eq != std::string_view::npos ? token.substr(0, eq) : token;
                  std::string key_lower {key};
                  boost::algorithm::to_lower(key_lower);
                  // Skip parameters we're going to set ourselves
                  if (key_lower != "maxaveragebitrate" && key_lower != "stereo" &&
                      key_lower != "sprop-stereo" && key_lower != "cbr" && key_lower != "usedtx") {
                    if (!first_param) {
                      result += ';';
                    }
                    result += token;
                    first_param = false;
                  }
                }
                if (param_end >= existing_params.size()) {
                  break;
                }
                param_start = param_end + 1;
              }

              // Add our parameters
              if (!first_param) {
                result += ';';
              }
              result += "maxaveragebitrate=";
              result += std::to_string(bitrate);
              if (is_stereo) {
                result += ";stereo=1;sprop-stereo=1";
              }
              result += ";cbr=1;usedtx=0";

              if (has_cr) {
                result += '\r';
              }
              result += '\n';

              if (line_end < sdp.size()) {
                line_start = line_end + 1;
              } else {
                break;
              }
              continue;
            }
          }
        }

        // Copy line as-is
        result += line;
        result += '\n';

        if (line_end >= sdp.size()) {
          break;
        }
        line_start = line_end + 1;
      }

      // If we found Opus but no fmtp line, we need to add one
      // This shouldn't normally happen as browsers include fmtp for Opus
      if (opus_payload_type >= 0 && !found_opus_fmtp) {
        BOOST_LOG(debug) << "WebRTC: No Opus fmtp found, adding one";
        // Insert before the first a= line in audio section
        // For simplicity, just log a warning - browsers should always have fmtp
      }

      return result;
    }

    bool resolve_prefer_10bit_sdr(const SessionOptions &options) {
      const int requested_app_id = options.app_id.value_or(0);
      const int app_id = requested_app_id > 0 ? requested_app_id : proc::proc.current_app_id();
      const auto app = app_id > 0 ? proc::proc.resolve_app(app_id) : std::optional<proc::ctx_t> {};
      return rtsp_stream::hdr_request_policy::resolve_prefer_10bit_sdr(
        options.client_uuid && nvhttp::get_client_prefer_10bit_sdr(*options.client_uuid),
        app ? app->prefer_10bit_sdr : std::nullopt
      );
    }

    video::config_t build_video_config(const SessionOptions &options, std::optional<bool> resolved_prefer_10bit_sdr = std::nullopt) {
      video::config_t config {};
      config.width = options.width.value_or(kDefaultWidth);
      config.height = options.height.value_or(kDefaultHeight);
      config.framerate = options.fps.value_or(kDefaultFps);
      config.framerateX100 = config.framerate * 100;
      int bitrate = options.bitrate_kbps.value_or(0);
      if (bitrate <= 0) {
        bitrate = config::video.max_bitrate > 0 ? config::video.max_bitrate : 20000;
      }
      if (config::video.max_bitrate > 0) {
        bitrate = std::min(bitrate, config::video.max_bitrate);
      }
      config.bitrate = bitrate;
      config.slicesPerFrame = 1;
      config.numRefFrames = 1;
      config.encoderCscMode = 0;
      config.videoFormat = codec_to_video_format(options.codec);
      config.dynamicRange = options.hdr.value_or(false) ? 1 : 0;
      config.prefer_sdr_10bit = false;
      config.force_sdr = false;
      config.chromaSamplingType = 0;
      config.enableIntraRefresh = 0;

      bool prefer_10bit_sdr = resolved_prefer_10bit_sdr.value_or(resolve_prefer_10bit_sdr(options));
      const bool hevc_main10 = config.videoFormat == 1 && video::active_hevc_mode >= 3;
      const bool av1_main10 = config.videoFormat == 2 && video::active_av1_mode >= 3;
      const bool supports_main10 = hevc_main10 || av1_main10;
      const bool effective_10bit_sdr = rtsp_stream::effective_10bit_sdr_requested(
        prefer_10bit_sdr,
        options.hdr.value_or(false),
        config.force_sdr
      );
      if (effective_10bit_sdr) {
        if (supports_main10) {
          BOOST_LOG(info) << "WebRTC client requested HDR, but 10-bit SDR is enabled for it; encoding Main10 without HDR";
          config.dynamicRange = 1;
          config.prefer_sdr_10bit = true;
        } else {
          config.dynamicRange = 0;
          BOOST_LOG(info) << "10-bit SDR is enabled for this WebRTC client, but Main10 is unavailable; using 8-bit SDR encode";
        }
      }

      return config;
    }

    std::optional<std::string> validate_requested_video_capabilities(const SessionOptions &options) {
      if (!video::has_successful_encoder_probe()) {
        return std::string {"The selected capture adapter has not completed encoder validation."};
      }

      const auto capabilities = video::advertised_encoder_capabilities(false);
      const std::string_view codec = options.codec ? std::string_view {*options.codec} : "h264"sv;
      const int codec_mode = codec == "hevc"sv ? capabilities.hevc_mode :
                             codec == "av1"sv  ? capabilities.av1_mode :
                                                 0;
      bool hdr_requested = options.hdr.value_or(false);

      if (codec != "h264"sv && codec_mode < 2) {
        return std::string {codec == "hevc"sv ?
                               "HEVC is not available on the selected capture adapter." :
                               "AV1 is not available on the selected capture adapter."};
      }

      if (!hdr_requested) {
        return std::nullopt;
      }

      if (codec_mode < 3) {
        if (codec == "hevc"sv) {
          return std::string {"HEVC Main10 HDR is not available on the selected capture adapter."};
        }
        if (codec == "av1"sv) {
          return std::string {"AV1 Main10 HDR is not available on the selected capture adapter."};
        }
        return std::string {"HDR requires HEVC or AV1 Main10 video encoding."};
      }

      return std::nullopt;
    }

    void apply_rtx_hdr_stream_policy(video::config_t &config) {
      // Keep the stream in a TrueHDR-capable HDR pipeline for the whole session. The
      // per-frame RTX HDR runtime still bypasses conversion while the foreground is
      // desktop or any non-matching app, so we can turn RTX HDR off without changing
      // WGC capture format or reinitializing the encoder.
      config.rtx_hdr_active = config::runtime_config_override_enabled("rtx_hdr") &&
                              config::video.rtx_hdr.enabled &&
                              config.dynamicRange > 0 &&
                              !config.prefer_sdr_10bit &&
                              !config.force_sdr;
      config.rtx_hdr_peak_nits = std::clamp(config::video.rtx_hdr.peak_brightness, 400, 2000);
    }

    audio::config_t build_audio_config(const SessionOptions &options) {
      audio::config_t config {};
      config.packetDuration = kDefaultAudioPacketMs;
      config.channels = options.audio_channels.value_or(kDefaultAudioChannels);
      config.mask = 0;
      config.bypass_opus = true;
      config.flags[audio::config_t::HIGH_QUALITY] = true;
      config.flags[audio::config_t::HOST_AUDIO] = options.host_audio;
      config.flags[audio::config_t::CUSTOM_SURROUND_PARAMS] = false;
      return config;
    }

    WebRtcStreamStartParams compute_stream_start_params(const SessionOptions &options, int effective_app_id) {
      WebRtcStreamStartParams params;
      params.fps = options.fps.value_or(kDefaultFps);

      bool lossless_scaling_framegen = false;
      bool frame_generation_enabled = false;
      std::optional<int> lossless_scaling_target_fps;
      std::optional<int> lossless_scaling_rtss_limit;
      std::string frame_generation_provider = "lossless-scaling";

      if (effective_app_id > 0) {
        try {
          if (auto app_ctx = proc::proc.resolve_app(effective_app_id)) {
            params.gen1_framegen_fix = app_ctx->gen1_framegen_fix;
            params.gen2_framegen_fix = app_ctx->gen2_framegen_fix;
            frame_generation_enabled = app_ctx->frame_generation_enabled;
            lossless_scaling_framegen = app_ctx->lossless_scaling_framegen;
            lossless_scaling_target_fps = app_ctx->lossless_scaling_target_fps;
            lossless_scaling_rtss_limit = app_ctx->lossless_scaling_rtss_limit;
            frame_generation_provider = app_ctx->frame_generation_provider;
          }
        } catch (...) {
        }
      }

      const bool using_lossless_provider = lossless_scaling_framegen &&
                                           boost::iequals(frame_generation_provider, "lossless-scaling");
      params.frame_generation_enabled = frame_generation_enabled;
      params.lossless_scaling_framegen = lossless_scaling_framegen;
      params.frame_generation_provider = frame_generation_provider;
      params.smooth_motion = boost::iequals(frame_generation_provider, "nvidia-smooth-motion");

      if (using_lossless_provider) {
        if (lossless_scaling_rtss_limit && *lossless_scaling_rtss_limit > 0) {
          params.lossless_rtss_limit = lossless_scaling_rtss_limit;
        } else if (lossless_scaling_target_fps && *lossless_scaling_target_fps > 0) {
          int computed = (int) std::lround(*lossless_scaling_target_fps * 0.5);
          if (computed > 0) {
            params.lossless_rtss_limit = computed;
          }
        }
      }

      return params;
    }

    VideoPacingConfig build_video_pacing_config(const SessionOptions &options) {
      VideoPacingConfig config;
      config.mode = video_pacing_mode_from_string(options.video_pacing_mode);
      config.max_age_frames = max_age_frames_for_mode(config.mode);
      config.max_frame_age_override = false;
      const int fps = options.fps.value_or(kDefaultFps);
      const int safe_fps = fps > 0 ? fps : kDefaultFps;
      const auto frame_interval =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::seconds(1)) / safe_fps;
      config.max_frame_age = frame_interval * std::max(1, config.max_age_frames);
      switch (config.mode) {
        case video_pacing_mode_e::latency:
          config.pace = false;
          config.drop_old_frames = true;
          config.prefer_latest = true;
          config.slack = std::chrono::duration_cast<std::chrono::nanoseconds>(kVideoPacingSlackLatency);
          break;
        case video_pacing_mode_e::smoothness:
          config.pace = true;
          config.drop_old_frames = false;
          config.prefer_latest = false;
          config.slack = std::chrono::duration_cast<std::chrono::nanoseconds>(kVideoPacingSlackSmooth);
          break;
        case video_pacing_mode_e::balanced:
        default:
          config.pace = true;
          config.drop_old_frames = true;
          config.prefer_latest = false;
          config.slack = std::chrono::duration_cast<std::chrono::nanoseconds>(kVideoPacingSlackBalanced);
          break;
      }

      if (options.video_pacing_slack_ms) {
        const int ms = std::clamp(
          *options.video_pacing_slack_ms,
          static_cast<int>(kVideoPacingSlackMin.count()),
          static_cast<int>(kVideoPacingSlackMax.count())
        );
        config.slack =
          std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::milliseconds {ms});
      }
      if (options.video_max_frame_age_ms) {
        const int ms = std::clamp(
          *options.video_max_frame_age_ms,
          static_cast<int>(kVideoMaxFrameAgeMin.count()),
          static_cast<int>(kVideoMaxFrameAgeMax.count())
        );
        config.max_frame_age =
          std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::milliseconds {ms});
        config.max_frame_age_override = true;
        const auto interval_ns = frame_interval.count();
        if (interval_ns > 0) {
          const auto max_age_ns = config.max_frame_age.count();
          const auto frames = static_cast<int>((max_age_ns + interval_ns / 2) / interval_ns);
          config.max_age_frames = std::max(1, frames);
        }
      }
      return config;
    }

    std::shared_ptr<rtsp_stream::launch_session_t> build_launch_session(
      const SessionOptions &options,
      int app_id,
      int audio_channels,
      std::optional<bool> resolved_prefer_10bit_sdr = std::nullopt
    ) {
      auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();
      launch_session->id = ++webrtc_launch_session_id;
      launch_session->device_name = "WebRTC";
      const auto requested_name = options.client_name.value_or(std::string {});
      const auto requested_uuid = options.client_uuid.value_or(std::string {});
      if (!requested_uuid.empty()) {
        launch_session->unique_id = requested_uuid;
        launch_session->client_uuid = requested_uuid;
      } else {
        launch_session->unique_id = uuid_util::uuid_t::generate().string();
        launch_session->client_uuid = launch_session->unique_id;
      }
      launch_session->client_name = requested_name.empty() ? launch_session->device_name : requested_name;
      if (!requested_uuid.empty()) {
        nvhttp::apply_client_display_routing(*launch_session, requested_uuid);
        launch_session->display_preparation_client_virtual_override = proc::display_policy::virtual_display_override(*launch_session);
      }
      launch_session->width = options.width.value_or(kDefaultWidth);
      launch_session->height = options.height.value_or(kDefaultHeight);
      launch_session->fps = options.fps.value_or(kDefaultFps);
      launch_session->appid = app_id;
      launch_session->host_audio = options.host_audio;
      launch_session->surround_info = audio_channels;
      launch_session->surround_params.clear();
      launch_session->gcmap = 0;
      launch_session->enable_sops = false;
      launch_session->enable_hdr = options.hdr.value_or(false);
      launch_session->prefer_sdr_10bit = resolved_prefer_10bit_sdr.value_or(resolve_prefer_10bit_sdr(options));

      launch_session->virtual_display = false;
      launch_session->virtual_display_failed = false;
      launch_session->virtual_display_guid_bytes.fill(0);
      launch_session->virtual_display_device_id.clear();
      launch_session->virtual_display_ready_since.reset();
      launch_session->virtual_display_hdr_enabled.reset();
      launch_session->virtual_display_recreated_on_demand = false;
      launch_session->framegen_refresh_rate.reset();
      launch_session->framegen_refresh_millihz.reset();
      launch_session->framegen_refresh_multiplier = 1;
      launch_session->framegen_fixed_refresh = false;
      launch_session->frame_generation_enabled = false;
      launch_session->lossless_scaling_framegen = false;
      launch_session->lossless_scaling_target_fps.reset();
      launch_session->lossless_scaling_rtss_limit.reset();
      launch_session->frame_generation_provider = "lossless-scaling";

      if (launch_session->appid > 0) {
        try {
          if (auto app_ctx = proc::proc.resolve_app(launch_session->appid)) {
            launch_session->appid = util::from_view(app_ctx->id);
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
            metadata.virtual_screen = app_ctx->virtual_screen;
            metadata.has_command = !app_ctx->cmd.empty();
            metadata.has_playnite = !app_ctx->playnite_id.empty();
            metadata.playnite_fullscreen = app_ctx->playnite_fullscreen;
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
            if (!launch_session->output_name_override &&
                !launch_session->display_preparation_client_virtual_override.value_or(false) && app_ctx->output_name_override) {
              launch_session->output_name_override = *app_ctx->output_name_override;
            }
            if (app_ctx->uuid == VIRTUAL_DISPLAY_UUID) {
              launch_session->display_preparation_client_virtual_override = true;
            }
            launch_session->app_metadata = std::move(metadata);
            proc::display_policy::apply_builtin_virtual_display(*launch_session, app_ctx->uuid, config::video);
          }
        } catch (...) {
        }
      }

      // Resolve display preparation after client and application fields.
      const auto client_virtual = launch_session->display_preparation_client_virtual_override;
      const auto display_preparation = proc::display_policy::resolve_preparation(
        config::video.dd.configuration_option,
        launch_session->dd_config_option_override,
        options.client_uuid ? proc::display_policy::preparation_override(nvhttp::get_client_config_overrides(*options.client_uuid)) : std::nullopt,
        client_virtual.value_or(false),
        client_virtual.value_or(proc::display_policy::virtual_display_override(*launch_session).value_or(false))
      );
      launch_session->dd_config_option_override = display_preparation.option;
      launch_session->virtual_display_preparation_override = display_preparation.virtual_override;

      auto key = crypto::rand(16);
      launch_session->gcm_key.assign(key.begin(), key.end());
      launch_session->iv.resize(16);
      auto iv = crypto::rand(16);
      std::copy(iv.begin(), iv.end(), launch_session->iv.begin());

      std::array<std::uint8_t, 8> ping_payload {};
      RAND_bytes(ping_payload.data(), static_cast<int>(ping_payload.size()));
      launch_session->av_ping_payload = util::hex_vec(ping_payload);
      RAND_bytes(
        reinterpret_cast<unsigned char *>(&launch_session->control_connect_data),
        sizeof(launch_session->control_connect_data)
      );

      return launch_session;
    }

    WebRtcCaptureConfigKey build_capture_config_key(
      int app_id,
      const video::config_t &video_config,
      const SessionOptions &options
    ) {
      WebRtcCaptureConfigKey key;
      if (app_id > 0) {
        const auto app_ctx = proc::proc.resolve_app(app_id);
        if (app_ctx && !app_ctx->uuid.empty()) {
          key.app_uuid = app_ctx->uuid;
        } else {
          key.legacy_app_id = app_id;
        }
      }
      key.width = video_config.width;
      key.height = video_config.height;
      key.framerate = video_config.framerate;
      key.bitrate = video_config.bitrate;
      key.video_format = video_config.videoFormat;
      key.dynamic_range = video_config.dynamicRange;
      key.chroma_sampling_type = video_config.chromaSamplingType;
      key.prefer_sdr_10bit = video_config.prefer_sdr_10bit;
      key.force_sdr = video_config.force_sdr;
      key.rtx_hdr_active = video_config.rtx_hdr_active;
      key.rtx_hdr_peak_nits = video_config.rtx_hdr_peak_nits;
      key.audio_channels = options.audio_channels.value_or(kDefaultAudioChannels);
      key.host_audio = options.host_audio;
      return key;
    }

    std::optional<std::string> start_webrtc_capture(const SessionOptions &options) {
      // RTSP launch requests hold the same gate from their first session-state
      // observation until launch_session_raise() publishes the pending owner.
      // Take it before the WebRTC mutex to keep one lock order and prevent two
      // first sessions from applying different process-wide runtime layers.
      (void) proc::proc.running();
      std::unique_lock<std::mutex> lifecycle_lock;
      for (;;) {
        lifecycle_lock =
          std::unique_lock<std::mutex> {nvhttp::stream_lifecycle_mutex()};
        std::unique_lock<std::mutex> teardown_lock(webrtc_capture.mutex);
        if (!webrtc_capture.teardown_in_progress.load(std::memory_order_acquire)) {
          teardown_lock.unlock();
          break;
        }

        // The teardown owner must reacquire lifecycle after its blocking joins.
        // Never wait for it while retaining that gate.
        lifecycle_lock.unlock();
        webrtc_capture.teardown_cv.wait(teardown_lock, []() {
          return !webrtc_capture.teardown_in_progress.load(std::memory_order_acquire);
        });
      }
      const int current_app_id = proc::proc.current_app_id();
      if (rtsp_stream::has_pending_launch_or_startup()) {
        return std::string {"RTSP session launch is pending"};
      }

      std::unique_lock<std::mutex> lock(webrtc_capture.mutex);
      const bool rtsp_active = rtsp_sessions_active.load(std::memory_order_relaxed);
      const auto rtsp_config = rtsp_active ? snapshot_rtsp_capture_config() : std::nullopt;

      const int raw_requested_app_id = options.app_id.value_or(0);
      const auto requested_app_ctx = raw_requested_app_id > 0 ? proc::proc.resolve_app(raw_requested_app_id) : std::optional<proc::ctx_t> {};
      if (requested_app_ctx && requested_app_ctx->remote_monitor_profile) {
        return std::string {"Remote Monitor profiles require a paired Moonlight client."};
      }
      const int requested_app_id = requested_app_ctx ? (int) util::from_view(requested_app_ctx->id) : raw_requested_app_id;
      const bool resume_only = options.resume.value_or(false);

      if (resume_only) {
        // proc_t::terminate() leaves the app id at -1 and nothing resets it to 0, so any
        // non-positive id means nothing is running.
        if (current_app_id <= 0) {
          return std::string {"No running app to resume"};
        }
        if (requested_app_id > 0 && requested_app_id != current_app_id) {
          return std::string {"Requested app is not running"};
        }
      }

      // If no app requested and nothing running, we'll stream the desktop (effective_app_id = 0)

      if (rtsp_active && requested_app_id > 0 && requested_app_id != current_app_id) {
        return std::string {"RTSP session already active"};
      }

      // A terminated app leaves current_app_id at -1, which is not an app id: clamp it to
      // the desktop (0) so the launch session and capture key stay well-formed.
      const int effective_app_id = requested_app_id > 0 ? requested_app_id : std::max(current_app_id, 0);
      const bool capture_already_active = webrtc_capture.active.load(std::memory_order_acquire);

      std::unordered_map<std::string, std::string> requested_runtime_overrides;
      if (effective_app_id > 0) {
        if (auto app_ctx = proc::proc.resolve_app(effective_app_id)) {
          config::merge_config_overrides(requested_runtime_overrides, app_ctx->config_overrides);
        }
      }
      if (options.client_uuid && !options.client_uuid->empty()) {
        const auto client_overrides = nvhttp::get_client_config_overrides(*options.client_uuid);
        config::merge_config_overrides(requested_runtime_overrides, client_overrides);
      }

      if ((rtsp_active || capture_already_active) &&
          !config::adapter_config_overrides_compatible_with_active(requested_runtime_overrides)) {
        BOOST_LOG(warning) << "WebRTC: rejected shared capture with a different adapter selection";
        return std::string {
          "Another stream is active with a different capture adapter selection. "
          "Disconnect it before switching capture adapters."
        };
      }

      // Match the normal launch path's configuration precedence before deriving any
      // capture or limiter policy: global config, then application, then client.
      // An existing capture owns the process-wide runtime config, so additional
      // WebRTC sessions must reuse it rather than mutating the active stream.
      // Outlive runtime rollback and pending metadata on every failed start.
      audio::display_change_hold_t request_audio_hold {[] { return audio::capture_before_display_change(); }};
      bool runtime_overrides_applied = false;
      bool keep_runtime_overrides = false;
      auto runtime_overrides_guard = util::fail_guard([&]() {
        if (!runtime_overrides_applied || keep_runtime_overrides) {
          return;
        }
        config::clear_runtime_config_overrides();
        if (!rtsp_sessions_active.load(std::memory_order_relaxed) &&
            !webrtc_capture.active.load(std::memory_order_acquire)) {
          config::apply_config_now(std::ref(request_audio_hold));
        } else {
          config::mark_deferred_reload();
        }
      });

      if (!rtsp_active && !capture_already_active) {
        config::set_runtime_config_overrides(std::move(requested_runtime_overrides));
        runtime_overrides_applied = true;
        config::apply_config_now(std::ref(request_audio_hold));
      }

      auto stream_start_params = compute_stream_start_params(options, effective_app_id);
      const int audio_channels = options.audio_channels.value_or(kDefaultAudioChannels);
      const bool prefer_10bit_sdr = resolve_prefer_10bit_sdr(options);
      auto video_config = build_video_config(options, prefer_10bit_sdr);
      auto audio_config = build_audio_config(options);
      apply_rtsp_video_overrides(video_config, rtsp_config);
      apply_rtx_hdr_stream_policy(video_config);
      stream_start_params.hdr = video_config.dynamicRange != 0 &&
                                !video_config.prefer_sdr_10bit &&
                                !video_config.force_sdr;
      stream_start_params.prefer_sdr_10bit = video_config.dynamicRange != 0 &&
                                             video_config.prefer_sdr_10bit &&
                                             !video_config.force_sdr;
      auto desired_key = build_capture_config_key(effective_app_id, video_config, options);

      if (
        webrtc_capture.active.load(std::memory_order_acquire) &&
        webrtc_capture.config_key &&
        *webrtc_capture.config_key == desired_key
      ) {
        webrtc_capture.pending_session_creations.fetch_add(1, std::memory_order_release);
        return std::nullopt;
      }

      if (webrtc_capture.active.load(std::memory_order_acquire)) {
        BOOST_LOG(warning) << "WebRTC: rejected session with capture settings that differ from an active capture";
        return std::string {
          "Another WebRTC capture is active with different video or audio settings. "
          "Disconnect it before switching codec, resolution, frame rate, bitrate, HDR, or audio mode."
        };
      }

      webrtc_capture.stream_start_params = std::move(stream_start_params);
      auto launch_session = build_launch_session(options, effective_app_id, audio_channels, prefer_10bit_sdr);

      std::optional<config::runtime_output_override_lease_t> pending_output_override_lease;
      auto output_override_guard = util::fail_guard([&]() {
        if (pending_output_override_lease) {
          (void) config::clear_runtime_output_name_override_if_lease(*pending_output_override_lease);
        }
      });

      const bool allow_display_changes = !rtsp_active && !resume_only;
      if (allow_display_changes && launch_session->output_name_override) {
        pending_output_override_lease =
          config::set_runtime_output_name_override_with_lease(*launch_session->output_name_override);
      }

      desired_key = build_capture_config_key(effective_app_id, video_config, options);

      if (!rtsp_active) {
        // Ensure the latest config is applied before starting capture.
        config::maybe_apply_deferred();
        auto _hot_apply_gate = config::acquire_apply_read_gate();
        if (!capture_already_active) {
          config::record_active_adapter_config();
        }

        if (video::probe_encoders()) {
          return std::string {"Failed to initialize video capture/encoding. Is a display connected and turned on?"};
        }
      }

      if (const auto capability_error = validate_requested_video_capabilities(options)) {
        return capability_error;
      }

      // Capability probing can change the active HEVC/AV1 modes. Rebuild the
      // request afterward so the capture, session state, and cache key all
      // reflect the verified adapter rather than the pre-probe configuration.
      video_config = build_video_config(options, prefer_10bit_sdr);
      apply_rtsp_video_overrides(video_config, rtsp_config);
      apply_rtx_hdr_stream_policy(video_config);
      desired_key = build_capture_config_key(effective_app_id, video_config, options);
      launch_session->enable_hdr = video_config.dynamicRange != 0 &&
                                   !video_config.prefer_sdr_10bit &&
                                   !video_config.force_sdr;
      launch_session->prefer_sdr_10bit = video_config.prefer_sdr_10bit;
      launch_session->force_sdr = video_config.force_sdr;
      if (webrtc_capture.stream_start_params) {
        webrtc_capture.stream_start_params->hdr = launch_session->enable_hdr;
        webrtc_capture.stream_start_params->prefer_sdr_10bit =
          video_config.dynamicRange != 0 && video_config.prefer_sdr_10bit &&
          !video_config.force_sdr;
      }

      // Do not launch an application until the selected adapter has proven it
      // can satisfy the requested codec and dynamic range. Otherwise a bad
      // browser request can start the app and then fail before any stream exists.
      if (!rtsp_active && requested_app_id > 0 && requested_app_id != current_app_id) {
        const auto &apps = proc::proc.get_apps();
        const auto requested_id_str = std::to_string(requested_app_id);
        auto app_iter = std::find_if(apps.begin(), apps.end(), [&](const auto &app) {
          return app.id == requested_id_str;
        });
        if (app_iter == apps.end()) {
          return std::string {"Cannot find requested application"};
        }
        auto result = proc::proc.execute(*app_iter, launch_session);
        if (result != 0) {
          return std::string {"Failed to launch application (code "} + std::to_string(result) + ")";
        }
      }

      std::shared_ptr<void> normal_display_capture;
      auto mail = std::make_shared<safe::mail_raw_t>();
      start_capture_with_audio_hold(webrtc_capture, launch_session->audio_context_guard, [&] {
        webrtc_capture.normal_display_capture = std::move(normal_display_capture);
        webrtc_capture.mail = mail;
        webrtc_capture.launch_session = launch_session;
        webrtc_capture.app_id = effective_app_id > 0 ? std::optional<int> {effective_app_id} : std::nullopt;
        webrtc_capture.config_key = desired_key;
        webrtc_capture.published_bitrate_kbps.reset();
        if (pending_output_override_lease) {
          webrtc_capture.output_override_lease = pending_output_override_lease;
        }
        output_override_guard.disable();
        webrtc_capture.feedback_shutdown.store(false, std::memory_order_release);
        webrtc_capture.active.store(true, std::memory_order_release);

        webrtc_capture.video_thread = std::thread([mail, video_config]() mutable {
          video::capture(mail, video_config, nullptr);
        });
        webrtc_capture.audio_thread = std::thread([mail, audio_config]() mutable {
          audio::capture(mail, audio_config, nullptr);
        });
      });
      keep_runtime_overrides = true;
      stream::session::arm_shared_runtime_cleanup(
        launch_session->virtual_display_guid_bytes
      );
      webrtc_capture.pending_session_creations.fetch_add(1, std::memory_order_release);
      return std::nullopt;
    }

    void release_webrtc_teardown_reservation(bool *teardown_reserved) {
      if (!teardown_reserved || !*teardown_reserved) {
        return;
      }
      teardown_sessions.fetch_sub(1, std::memory_order_acq_rel);
      *teardown_reserved = false;
    }

    bool stop_webrtc_capture_if_idle_with_lifecycle_lock(
      std::unique_lock<std::mutex> &lifecycle_lock,
      bool *teardown_reserved = nullptr
    ) {
      // The caller's close reservation remains observable through both phases.
      // A separate capture-teardown reservation bridges the interval where the
      // lifecycle gate is released for blocking thread joins.
      auto reservation_release = util::fail_guard([&]() {
        release_webrtc_teardown_reservation(teardown_reserved);
      });

      // The normal path releases these at their two correct points: the counter
      // before the idle finalizer, the flag after it. This guard only covers a
      // throw in between (lock acquisition, a thread join, or platform cleanup),
      // which would otherwise strand a teardown owner and leave
      // teardown_in_progress set forever - global limiter/display state would
      // never be restored and every later start would block on teardown_cv.
      bool capture_teardown_reserved = false;
      bool teardown_flag_owned = false;
      auto capture_teardown_release = util::fail_guard([&]() {
        if (capture_teardown_reserved) {
          teardown_sessions.fetch_sub(1, std::memory_order_acq_rel);
          capture_teardown_reserved = false;
        }
        if (teardown_flag_owned) {
          {
            std::lock_guard<std::mutex> capture_lock(webrtc_capture.mutex);
            webrtc_capture.teardown_in_progress.store(false, std::memory_order_release);
            teardown_flag_owned = false;
          }
          webrtc_capture.teardown_cv.notify_all();
        }
      });
      WebRtcCaptureTeardown teardown;
      {
        std::unique_lock<std::mutex> capture_lock(webrtc_capture.mutex);
        const bool webrtc_session_owned =
          has_active_sessions() ||
          webrtc_capture.pending_session_creations.load(std::memory_order_acquire) != 0;
        if (webrtc_session_owned ||
            webrtc_capture.teardown_in_progress.load(std::memory_order_acquire)) {
          return false;
        }

        // Publish the successor before dropping capture.active. RTSP teardown,
        // configuration reloads, and HTTP capability probes can then observe
        // this tail while lifecycle is deliberately unlocked for joins.
        teardown_sessions.fetch_add(1, std::memory_order_acq_rel);
        capture_teardown_reserved = true;
        webrtc_capture.teardown_in_progress.store(true, std::memory_order_release);
        teardown_flag_owned = true;
        teardown.capture_was_active =
          webrtc_capture.active.exchange(false, std::memory_order_acq_rel);
        if (webrtc_capture.launch_session) {
          teardown.virtual_display_guid_bytes =
            webrtc_capture.launch_session->virtual_display_guid_bytes;
        }

        if (webrtc_capture.mail) {
          auto shutdown_event = webrtc_capture.mail->event<bool>(mail::shutdown);
          shutdown_event->raise(true);
        }
        webrtc_capture.feedback_shutdown.store(true, std::memory_order_release);
        if (webrtc_capture.feedback_queue) {
          webrtc_capture.feedback_queue->stop();
        }
        teardown.feedback_thread = std::move(webrtc_capture.feedback_thread);
        teardown.video_thread = std::move(webrtc_capture.video_thread);
        teardown.audio_thread = std::move(webrtc_capture.audio_thread);
        teardown.audio_context_guard = std::move(webrtc_capture.audio_context_guard);
      }

      lifecycle_lock.unlock();
      if (teardown.feedback_thread.joinable()) {
        teardown.feedback_thread.join();
      }
      teardown.join_capture();

      lifecycle_lock.lock();
      bool finalized_shared_runtime = false;
      {
        std::unique_lock<std::mutex> capture_lock(webrtc_capture.mutex);
        webrtc_capture.normal_display_capture.reset();
        webrtc_capture.feedback_queue.reset();
        webrtc_capture.mail.reset();
        webrtc_capture.app_id.reset();
        webrtc_capture.config_key.reset();
        webrtc_capture.stream_start_params.reset();
        webrtc_capture.published_bitrate_kbps.reset();

        const bool rtsp_owns_runtime =
          rtsp_sessions_active.load(std::memory_order_acquire) ||
          rtsp_stream::has_pending_launch_or_startup() ||
          rtsp_stream::session_count_no_cleanup() > 0 ||
          stream::session::running_sessions.load(std::memory_order_acquire) != 0 ||
          stream::session::teardown_sessions.load(std::memory_order_acquire) != 0;
        if (teardown.capture_was_active) {
          if (rtsp_owns_runtime) {
            BOOST_LOG(debug) << "WebRTC: stopped idle capture without disturbing an active, pending, or tearing-down RTSP session.";
          } else {
            BOOST_LOG(debug) << "WebRTC: stopped idle capture and is checking for final shared platform teardown.";
          }
        }

        // The dedicated reservation has covered the entire unlocked join
        // interval. Drop it only after lifecycle ownership is restored, then
        // ignore at most the caller's still-held close reservation.
        teardown_sessions.fetch_sub(1, std::memory_order_acq_rel);
        capture_teardown_reserved = false;
        const stream::session::shared_runtime_finalize_context_t finalize_context {
          .ignore_current_webrtc_teardown = teardown_reserved && *teardown_reserved,
          .apply_deferred_config = false,
          .force_display_revert_when_idle = true,
          .virtual_display_guid_bytes = teardown.virtual_display_guid_bytes,
        };
        finalized_shared_runtime = stream::session::finalize_shared_runtime_if_idle(
          "webrtc_capture_stop",
          finalize_context
        );
        webrtc_capture.launch_session.reset();
        if (finalized_shared_runtime) {
          // The centralized finalizer invalidates any output override lease.
          webrtc_capture.output_override_lease.reset();
        }
        webrtc_capture.teardown_in_progress.store(false, std::memory_order_release);
        teardown_flag_owned = false;
      }
      webrtc_capture.teardown_cv.notify_all();

      if (finalized_shared_runtime) {
        // Bridge observability across the protocol-counter release without
        // making config's activity predicate block this proven-idle apply.
        stream::session::cleanup_reservation_t cleanup_reservation;
        // Cleanup is complete. Release the current protocol teardown before
        // consulting config's comprehensive activity predicate, otherwise the
        // final owner would indefinitely defer its own pending reload.
        release_webrtc_teardown_reservation(teardown_reserved);
        config::maybe_apply_deferred();
      }
      return finalized_shared_runtime;
    }

    void stop_webrtc_capture_if_idle(bool *teardown_reserved = nullptr) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return;
      std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
      (void) stop_webrtc_capture_if_idle_with_lifecycle_lock(
        lifecycle_lock,
        teardown_reserved
      );
    }

    void cancel_pending_webrtc_session_creation() {
    host_stream_control::activity_guard_t activity;
    if (!activity) return;
      stream::session::cleanup_reservation_t cleanup_reservation;
      std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
      {
        std::lock_guard<std::mutex> lock(webrtc_capture.mutex);
        if (webrtc_capture.pending_session_creations.load(std::memory_order_acquire) != 0) {
          webrtc_capture.pending_session_creations.fetch_sub(1, std::memory_order_release);
        }
      }
      (void) stop_webrtc_capture_if_idle_with_lifecycle_lock(lifecycle_lock);
    }

    std::vector<std::uint8_t> replace_payload(
      const std::string_view &original,
      const std::string_view &old,
      const std::string_view &_new
    ) {
      std::vector<std::uint8_t> replaced;
      replaced.reserve(original.size() + _new.size() - old.size());

      auto begin = std::begin(original);
      auto end = std::end(original);
      auto next = std::search(begin, end, std::begin(old), std::end(old));

      std::copy(begin, next, std::back_inserter(replaced));
      if (next != end) {
        std::copy(std::begin(_new), std::end(_new), std::back_inserter(replaced));
        std::copy(next + old.size(), end, std::back_inserter(replaced));
      }

      return replaced;
    }

    std::shared_ptr<std::vector<std::uint8_t>> copy_video_payload(video::packet_raw_t &packet) {
      std::vector<std::uint8_t> payload;
      std::string_view payload_view {
        reinterpret_cast<const char *>(packet.data()),
        packet.data_size()
      };

      std::optional<std::vector<std::uint8_t>> replaced_payload;
      if (packet.is_idr() && packet.replacements) {
        for (const auto &replacement : *packet.replacements) {
          auto next_payload = replace_payload(payload_view, replacement.old, replacement._new);
          replaced_payload = std::move(next_payload);
          payload_view = std::string_view {
            reinterpret_cast<const char *>(replaced_payload->data()),
            replaced_payload->size()
          };
        }
      }

      if (replaced_payload) {
        payload = std::move(*replaced_payload);
      } else {
        payload.assign(
          reinterpret_cast<const std::uint8_t *>(payload_view.data()),
          reinterpret_cast<const std::uint8_t *>(payload_view.data()) + payload_view.size()
        );
      }

      return std::make_shared<std::vector<std::uint8_t>>(std::move(payload));
    }

    std::shared_ptr<std::vector<std::uint8_t>> copy_audio_payload(const audio::buffer_t &packet) {
      std::vector<std::uint8_t> payload;
      payload.assign(packet.begin(), packet.end());
      return std::make_shared<std::vector<std::uint8_t>>(std::move(payload));
    }

    SessionState snapshot_session(const Session &session) {
      SessionState snapshot = session.state;
      snapshot.video_queue_frames = session.video_frames.size();
      snapshot.audio_queue_frames = session.raw_audio_frames.size();
      if (session.video_inflight) {
        snapshot.video_inflight_frames = session.video_inflight->load(std::memory_order_relaxed);
      } else {
        snapshot.video_inflight_frames = 0;
      }
      return snapshot;
    }
  }  // namespace

  bool has_active_sessions() {
    return active_sessions.load(std::memory_order_relaxed) > 0;
  }

  bool has_capture_active() {
    return webrtc_capture.active.load(std::memory_order_acquire);
  }

  unsigned int active_session_count() {
    return active_sessions.load(std::memory_order_acquire);
  }

  bool has_active_or_pending_sessions() {
    if (webrtc_capture.pending_session_creations.load(std::memory_order_acquire) > 0) {
      return true;
    }
    return active_sessions.load(std::memory_order_acquire) > 0;
  }

  bool has_teardown_in_progress() {
    return teardown_sessions.load(std::memory_order_acquire) > 0;
  }

  unsigned int teardown_session_count() {
    return teardown_sessions.load(std::memory_order_acquire);
  }

  std::optional<std::string> ensure_capture_started(const SessionOptions &options) {
    return start_webrtc_capture(options);
  }

  std::optional<SessionState> create_session(const SessionOptions &options) {
    BOOST_LOG(debug) << "WebRTC: create_session enter";
    auto reservation_guard = util::fail_guard([]() {
      cancel_pending_webrtc_session_creation();
    });
    // Keep the pending-to-active transfer and first platform-start callback in
    // the same lifecycle critical section. On an early return this lock is
    // destroyed before reservation_guard invokes the cancellation path.
    std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
    const auto rtsp_config = rtsp_sessions_active.load(std::memory_order_relaxed) ? snapshot_rtsp_capture_config() : std::nullopt;
    Session session;
    session.state.id = uuid_util::uuid_t::generate().string();
    session.state.audio = options.audio;
    session.state.video = options.video;
    session.state.encoded = options.encoded;
    session.state.audio_channels = options.audio_channels;
    session.state.audio_codec = options.audio_codec;
    session.state.profile = options.profile;
    session.state.client_name = options.client_name;
    session.state.client_uuid = options.client_uuid;
    session.video_config = build_video_config(options);
    apply_rtsp_video_overrides(session.video_config, rtsp_config);
    apply_rtx_hdr_stream_policy(session.video_config);
    session.state.width = session.video_config.width;
    session.state.height = session.video_config.height;
    session.state.fps = session.video_config.framerate;
    session.state.bitrate_kbps = session.video_config.bitrate;
    session.state.codec = video_format_to_codec(session.video_config.videoFormat);
    session.state.hdr = session.video_config.dynamicRange != 0 &&
                        !session.video_config.prefer_sdr_10bit &&
                        !session.video_config.force_sdr;
    session.state.yuv444 = session.video_config.chromaSamplingType != 0;
    session.video_pacing = build_video_pacing_config(options);
    session.state.video_pacing_mode = video_pacing_mode_to_string(session.video_pacing.mode);
    session.state.video_pacing_slack_ms = static_cast<int>(
      std::chrono::duration_cast<std::chrono::milliseconds>(session.video_pacing.slack).count()
    );
    session.state.video_max_frame_age_ms = static_cast<int>(
      std::chrono::duration_cast<std::chrono::milliseconds>(session.video_pacing.max_frame_age).count()
    );

    const auto guide_button = guide_button_config_for_client(options);
    SessionState snapshot = session.state;
    bool first_session = false;
    {
      std::lock_guard<std::mutex> capture_lock(webrtc_capture.mutex);
      if (webrtc_capture.pending_session_creations.load(std::memory_order_acquire) == 0) {
        BOOST_LOG(error) << "WebRTC: create_session called without a capture reservation";
        return std::nullopt;
      }
      if (!webrtc_capture.active.load(std::memory_order_acquire)) {
        BOOST_LOG(error) << "WebRTC: capture stopped before the reserved session could be created";
        return std::nullopt;
      }
      {
        std::lock_guard lg {session_mutex};
        register_session_input(snapshot.id, guide_button);
        sessions.emplace(snapshot.id, std::move(session));
        first_session = active_sessions.fetch_add(1, std::memory_order_relaxed) == 0;
        host_stats::webrtc_session_started();
      }
      webrtc_capture.pending_session_creations.fetch_sub(1, std::memory_order_release);
      reservation_guard.disable();
    }
    // Record session in persistent history
    {
      session_history::session_metadata_t meta;
      meta.uuid = snapshot.id;
      meta.protocol = "webrtc";
      meta.client_name = snapshot.client_name.value_or("");
      meta.device_name = "";
      meta.app_name = proc::proc.get_last_run_app_name();
      meta.width = snapshot.width.value_or(0);
      meta.height = snapshot.height.value_or(0);
      meta.target_fps = snapshot.fps.value_or(0);
      meta.encoder_bitrate_kbps = snapshot.bitrate_kbps.value_or(0);
      meta.requested_bitrate_kbps = snapshot.bitrate_kbps.value_or(0);
      meta.codec = snapshot.codec.value_or("");
      meta.hdr = snapshot.hdr.value_or(false);
      meta.yuv444 = snapshot.yuv444.value_or(false);
      meta.audio_channels = snapshot.audio_channels.value_or(0);
      meta.server_version = current_server_version();
      meta.stream_gpu_model = snapshot.stream_gpu_model.value_or("");
      session_history::begin_session(meta);
    }

    if (first_session) {
      stream::session::start_shared_platform_if_needed();
    }
    BOOST_LOG(debug) << "WebRTC: create_session exit id=" << snapshot.id;
    return snapshot;
  }

  bool close_session(std::string_view id) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    // Input release must not wait for the lifecycle gate, peer teardown or
    // the last browser viewer to disconnect.
    reset_session_input(id);
    bool teardown_reserved = false;
    auto teardown_reservation = util::fail_guard([&]() {
      if (!teardown_reserved) {
        return;
      }
      std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
      (void) stop_webrtc_capture_if_idle_with_lifecycle_lock(
        lifecycle_lock,
        &teardown_reserved
      );
    });

    bool removed = false;
    [[maybe_unused]] bool last_session = false;
    {
      std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
      {
        std::lock_guard lg {session_mutex};
        auto it = sessions.find(std::string {id});
        if (it == sessions.end()) {
          return false;
        }
        teardown_sessions.fetch_add(1, std::memory_order_acq_rel);
        teardown_reserved = true;
        sessions.erase(it);
        removed = true;
        // Publish the teardown reservation before removing the active owner.
        // An HTTP observer that acquires active_sessions == 0 must also observe
        // the preceding teardown_sessions increment.
        last_session = active_sessions.fetch_sub(1, std::memory_order_acq_rel) == 1;
        host_stats::webrtc_session_ended();
      }
    }
    if (removed) {
      local_answer_cv.notify_all();
    }
    BOOST_LOG(debug) << "WebRTC: close_session exit id=" << id;

    // Record history while the old capture/runtime and teardown reservation
    // remain live. A new session therefore cannot mistake a post-finalization
    // history tail for a shared runtime it can safely join.
    session_history::end_session(std::string {id});

    if (teardown_reserved) {
      std::unique_lock<std::mutex> lifecycle_lock(nvhttp::stream_lifecycle_mutex());
      const bool rtsp_owns_runtime =
        rtsp_sessions_active.load(std::memory_order_acquire) ||
        rtsp_stream::has_pending_launch_or_startup() ||
        rtsp_stream::session_count_no_cleanup() > 0 ||
        stream::session::running_sessions.load(std::memory_order_acquire) != 0 ||
        stream::session::teardown_sessions.load(std::memory_order_acquire) != 0;
      if (last_session &&
          !has_active_or_pending_sessions() &&
          !rtsp_owns_runtime) {
        proc::proc.pause(true);
      }
      // Earlier concurrent closes see the other teardown owner and release
      // their own reservation; the last close naturally performs finalization.
      (void) stop_webrtc_capture_if_idle_with_lifecycle_lock(
        lifecycle_lock,
        &teardown_reserved
      );
    }

    return true;
  }

  std::optional<SessionState> get_session(std::string_view id) {
    std::lock_guard lg {session_mutex};
    auto it = sessions.find(std::string {id});
    if (it == sessions.end()) {
      return std::nullopt;
    }
    return snapshot_session(it->second);
  }

  std::vector<SessionState> list_sessions() {
    std::lock_guard lg {session_mutex};
    std::vector<SessionState> results;
    results.reserve(sessions.size());
    for (const auto &entry : sessions) {
      results.emplace_back(snapshot_session(entry.second));
    }
    return results;
  }

  void shutdown_all_sessions() {
    host_stream_control::activity_guard_t activity;
    if (!activity) return;
    stream::session::cleanup_reservation_t cleanup_reservation;
    std::vector<std::string> ids;
    {
      std::lock_guard lg {session_mutex};
      ids.reserve(sessions.size());
      for (const auto &entry : sessions) {
        ids.push_back(entry.first);
      }
    }

    for (const auto &id : ids) {
      close_session(id);
    }

    stop_webrtc_capture_if_idle();
  }

  void submit_video_packet(video::packet_raw_t &packet) {
    if (!has_active_sessions()) {
      return;
    }

    if (!webrtc_capture.active.load(std::memory_order_acquire) || packet.channel_data != nullptr) {
      return;
    }

    auto payload = copy_video_payload(packet);

    std::lock_guard lg {session_mutex};
    for (auto &[_, session] : sessions) {
      if (!session.state.video) {
        continue;
      }

      EncodedVideoFrame frame;
      frame.data = payload;
      frame.frame_index = packet.frame_index();
      frame.idr = packet.is_idr();
      frame.after_ref_frame_invalidation = packet.after_ref_frame_invalidation;
      frame.timestamp = packet.frame_timestamp;
      const bool frame_is_idr = frame.idr;

      const auto now = std::chrono::steady_clock::now();
      const bool recovery_active =
        session.video_pacing_state.recovery_prefer_latest_until &&
        now < *session.video_pacing_state.recovery_prefer_latest_until;
      bool prefer_latest_enqueue = false;
      if (!session.needs_keyframe) {
        switch (session.video_pacing.mode) {
          case video_pacing_mode_e::latency:
            prefer_latest_enqueue = true;
            break;
          case video_pacing_mode_e::balanced:
          case video_pacing_mode_e::smoothness:
            prefer_latest_enqueue = recovery_active;
            break;
        }
      }
      if (prefer_latest_enqueue) {
        bool dropped_dependency = false;
        while (!session.video_frames.empty()) {
          if (!session.video_frames.drop_oldest()) {
            break;
          }
          session.state.video_dropped++;
          dropped_dependency = true;
        }
        if (dropped_dependency && !frame_is_idr) {
          mark_video_dependency_gap(session, now, "encoded queue drop");
        }
      }

      bool dropped = session.video_frames.push(std::move(frame), session.needs_keyframe);
      session.state.video_packets++;
      session.state.last_video_time = now;
      session.state.last_video_bytes = payload->size();
      session.state.video_bytes_total += payload->size();
      session.state.last_video_idr = packet.is_idr();
      session.state.last_video_frame_index = packet.frame_index();
      if (dropped) {
        session.state.video_dropped++;
        if (!frame_is_idr) {
          mark_video_dependency_gap(session, now, "encoded queue overflow");
        }
      }
    }
  }

  void submit_audio_packet(const audio::buffer_t &packet) {
    if (!has_active_sessions()) {
      return;
    }

    auto payload = copy_audio_payload(packet);

    std::lock_guard lg {session_mutex};
    for (auto &[_, session] : sessions) {
      if (!session.state.audio) {
        continue;
      }

      EncodedAudioFrame frame;
      frame.data = payload;
      frame.timestamp = std::chrono::steady_clock::now();

      bool dropped = session.audio_frames.push(std::move(frame));
      session.state.audio_packets++;
      session.state.last_audio_time = std::chrono::steady_clock::now();
      session.state.last_audio_bytes = payload->size();
      session.state.audio_bytes_total += payload->size();
      if (dropped) {
        session.state.audio_dropped++;
      }
    }
  }

  void submit_video_frame(const std::shared_ptr<platf::img_t> &frame) {
    if (!has_active_sessions() || !frame) {
      return;
    }

    std::lock_guard lg {session_mutex};
    for (auto &[_, session] : sessions) {
      if (!session.state.video) {
        continue;
      }

      RawVideoFrame raw;
      raw.image = frame;
      raw.timestamp = frame->frame_timestamp;
      session.raw_video_frames.push(std::move(raw));
    }
  }

  void submit_audio_frame(const std::vector<float> &samples, int sample_rate, int channels, int frames) {
    if (!has_active_sessions() || samples.empty()) {
      return;
    }

    const bool downmix_to_stereo =
      rtsp_sessions_active.load(std::memory_order_relaxed) && channels > 2;
    const float *input_samples = samples.data();
    int output_channels = channels;
    std::vector<float> downmixed;
    if (downmix_to_stereo) {
      output_channels = 2;
      const std::size_t total_frames = static_cast<std::size_t>(std::max(frames, 0));
      downmixed.resize(total_frames * static_cast<std::size_t>(output_channels));
      for (std::size_t frame = 0; frame < total_frames; ++frame) {
        const std::size_t base = frame * static_cast<std::size_t>(channels);
        downmixed[frame * 2] = samples[base];
        downmixed[frame * 2 + 1] = samples[base + 1];
      }
      input_samples = downmixed.data();
    }

    const auto now = std::chrono::steady_clock::now();
    const std::size_t total_samples =
      static_cast<std::size_t>(std::max(frames, 0)) * static_cast<std::size_t>(output_channels);
    auto shared_samples = audio_sample_pool().acquire(total_samples);
    for (std::size_t i = 0; i < total_samples; ++i) {
      float value = input_samples[i];
      if (!std::isfinite(value)) {
        value = 0.0f;
      }
      value = std::clamp(value, -1.0f, 1.0f);
      (*shared_samples)[i] = static_cast<int16_t>(std::lround(value * 32767.0f));
    }
    const auto byte_count = shared_samples->size() * sizeof(int16_t);
    {
      std::lock_guard lg {session_mutex};
      for (auto &[_, session] : sessions) {
        if (!session.state.audio) {
          continue;
        }

        {
          {
            RawAudioFrame raw;
            raw.samples = shared_samples;
            raw.sample_rate = sample_rate;
            raw.channels = output_channels;
            raw.frames = frames;
            raw.timestamp = now;
            bool dropped = session.raw_audio_frames.push(std::move(raw));
            if (dropped) {
              session.state.audio_dropped++;
            }
          }
        }
        session.state.audio_packets++;
        session.state.last_audio_time = now;
        session.state.last_audio_bytes = byte_count;
        session.state.audio_bytes_total += byte_count;
      }
    }
  }

  void set_rtsp_sessions_active(bool active) {
    rtsp_sessions_active.store(active, std::memory_order_relaxed);
    if (!active) {
      clear_rtsp_capture_config();
    }
  }

  void set_rtsp_capture_config(const video::config_t &video_config, const audio::config_t &audio_config) {
    std::lock_guard<std::mutex> lock(rtsp_config_mutex);
    rtsp_capture_config = RtspCaptureConfig {video_config, audio_config};
  }

  bool set_remote_offer(std::string_view id, const std::string &sdp, const std::string &type) {
    host_stream_control::callback_guard_t operation;
    if (!operation) return false;
    std::string session_id {id};
    {
      std::lock_guard lg {session_mutex};
      auto it = sessions.find(session_id);
      if (it == sessions.end()) return false;
      it->second.remote_offer_sdp = sdp;
      it->second.remote_offer_type = type;
      it->second.state.has_remote_offer = true;
      it->second.negotiation_error.clear();
    }
    BOOST_LOG(error) << "WebRTC: support is disabled at build time";
    return false;
  }

  bool add_ice_candidate(std::string_view id, std::string mid, int mline_index, std::string candidate) {
    host_stream_control::activity_guard_t activity;
    if (!activity) return false;
    {
      std::lock_guard lg {session_mutex};
      auto it = sessions.find(std::string {id});
      if (it == sessions.end()) {
        return false;
      }

      Session::IceCandidate entry;
      entry.mid = std::move(mid);
      entry.mline_index = mline_index;
      entry.candidate = std::move(candidate);
      it->second.candidates.emplace_back(std::move(entry));
      it->second.state.ice_candidates = it->second.candidates.size();
    }
    return true;
  }

  bool set_local_answer(std::string_view id, const std::string &sdp, const std::string &type) {
    {
      std::lock_guard lg {session_mutex};
      auto it = sessions.find(std::string {id});
      if (it == sessions.end()) {
        return false;
      }

      it->second.local_answer_sdp = sdp;
      it->second.local_answer_type = type;
      it->second.state.has_local_answer = true;
    }
    local_answer_cv.notify_all();
    return true;
  }

  bool add_local_candidate(std::string_view id, std::string mid, int mline_index, std::string candidate) {
    std::lock_guard lg {session_mutex};
    auto it = sessions.find(std::string {id});
    if (it == sessions.end()) {
      return false;
    }

    Session::LocalCandidate entry;
    entry.mid = std::move(mid);
    entry.mline_index = mline_index;
    entry.candidate = std::move(candidate);
    entry.index = ++it->second.local_candidate_counter;
    it->second.local_candidates.emplace_back(std::move(entry));
    return true;
  }

  bool get_local_answer(std::string_view id, std::string &sdp_out, std::string &type_out) {
    std::lock_guard lg {session_mutex};
    auto it = sessions.find(std::string {id});
    if (it == sessions.end()) {
      return false;
    }
    if (!it->second.state.has_local_answer) {
      return false;
    }
    sdp_out = it->second.local_answer_sdp;
    type_out = it->second.local_answer_type;
    return true;
  }

  bool wait_for_local_answer(
    std::string_view id,
    std::string &sdp_out,
    std::string &type_out,
    std::chrono::milliseconds timeout
  ) {
    const std::string session_id {id};
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock lock {session_mutex};
    while (true) {
      auto it = sessions.find(session_id);
      if (it == sessions.end()) {
        return false;
      }
      if (it->second.state.has_local_answer) {
        sdp_out = it->second.local_answer_sdp;
        type_out = it->second.local_answer_type;
        return true;
      }
      if (!it->second.negotiation_error.empty()) {
        return false;
      }
      if (timeout <= std::chrono::milliseconds::zero()) {
        return false;
      }
      if (local_answer_cv.wait_until(lock, deadline) == std::cv_status::timeout) {
        return false;
      }
    }
  }

  std::string get_negotiation_error(std::string_view id) {
    std::lock_guard lg {session_mutex};
    auto it = sessions.find(std::string {id});
    if (it == sessions.end()) {
      return {};
    }
    return it->second.negotiation_error;
  }

  std::vector<IceCandidateInfo> get_local_candidates(std::string_view id, std::size_t since) {
    std::lock_guard lg {session_mutex};
    auto it = sessions.find(std::string {id});
    if (it == sessions.end()) {
      return {};
    }

    std::vector<IceCandidateInfo> results;
    for (const auto &candidate : it->second.local_candidates) {
      if (candidate.index <= since) {
        continue;
      }
      IceCandidateInfo info;
      info.mid = candidate.mid;
      info.mline_index = candidate.mline_index;
      info.candidate = candidate.candidate;
      info.index = candidate.index;
      results.emplace_back(std::move(info));
    }
    return results;
  }

  std::string get_server_cert_fingerprint() {
    std::string cert_pem = file_handler::read_file(config::nvhttp.cert.c_str());
    if (cert_pem.empty()) {
      return {};
    }

    auto cert = crypto::x509(cert_pem);
    if (!cert) {
      return {};
    }

    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;
    if (!X509_digest(cert.get(), EVP_sha256(), digest, &digest_len)) {
      return {};
    }

    std::string fingerprint;
    fingerprint.reserve(digest_len * 3);
    for (unsigned int i = 0; i < digest_len; ++i) {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "%02X", digest[i]);
      fingerprint.append(buf);
      if (i + 1 < digest_len) {
        fingerprint.push_back(':');
      }
    }

    return fingerprint;
  }

  std::string get_server_cert_pem() {
    return file_handler::read_file(config::nvhttp.cert.c_str());
  }
}  // namespace webrtc_stream
