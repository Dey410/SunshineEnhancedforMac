/**
 * @file src/video.cpp
 * @brief Definitions for video.
 */
// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <future>
#include <list>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/algorithm/string/predicate.hpp>
#include <boost/pointer_cast.hpp>

extern "C" {
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

// local includes
#include "cbs.h"
#include "capture_recovery.h"
#include "config.h"
#include "display_device.h"
#include "globals.h"
#include "input.h"
#include "input_geometry_policy.h"
#include "logging.h"
#include "platform/common.h"
#include "process.h"
#include "pyrowave_host.h"
#include "sync.h"
#include "video.h"
#include "video_framerate_policy.h"
#include "video_encoder_probe_policy.h"
#include "video_policy.h"
#include "webrtc_stream.h"

#include "src/platform/macos/misc.h"

using namespace std::literals;

namespace video {

  /**
   * @brief Check if we can allow probing for the encoders.
   * @return True if there should be no issues with the probing, false if we should prevent it.
   */
  bool allow_encoder_probing() {
    return true;
  }

  namespace {

    // Serializes destruction of encode sessions. When two clients share one capture target, a
    // capture reinit makes both video threads tear down their encoder at the same instant while
    // both still reference the same capture surfaces. Funnel all encoder teardown through this
    // mutex so only one device is ever mid-destruction.
    std::mutex encode_session_teardown_mutex;

    // Executes potentially driver-blocking cleanup away from the caller. A timed
    // out worker deliberately retains ownership of its resources until it exits;
    // abandoning that session is safer than wedging the host process.
    template<typename Work, typename Rep, typename Period>
    bool run_with_timeout(Work &&work, std::chrono::duration<Rep, Period> timeout) {
      // std::thread's constructor throws std::system_error when the OS cannot
      // create a thread, and callers run inside a `noexcept` fail-guard
      // destructor, where that would be an unconditional std::terminate. Keep the
      // work in shared state so a failed thread launch can still fall back to the
      // caller's own stack: the callable is moved into std::thread's shared state
      // before it can throw, so it cannot be reused directly.
      struct pending_work_t {
        std::decay_t<Work> work;
        std::promise<void> done;
      };

      auto pending = std::make_shared<pending_work_t>(
        pending_work_t {std::forward<Work>(work), std::promise<void>()}
      );
      auto done_future = pending->done.get_future();

      std::thread worker;
      try {
        worker = std::thread {
          [pending]() mutable {
            try {
              pending->work();
            } catch (...) {
              // Cleanup is best-effort; completion still releases the waiter.
            }
            try {
              pending->done.set_value();
            } catch (...) {
              // The waiter may already have abandoned the shared state.
            }
          }
        };
      } catch (...) {
        // Thread exhaustion is a transient host condition, not a wedged driver.
        // Running the cleanup here can block, but that is what every unbounded
        // teardown path already does, and it does not abort the process.
        try {
          pending->work();
        } catch (...) {
        }
        return true;
      }

      if (done_future.wait_for(timeout) == std::future_status::ready) {
        worker.join();
        return true;
      }

      worker.detach();
      return false;
    }

    void wait_before_display_retry(std::size_t &consecutive_failures) {
      std::this_thread::sleep_for(policy::display_retry_delay(consecutive_failures));
      if (consecutive_failures < std::numeric_limits<std::size_t>::max()) {
        ++consecutive_failures;
      }
    }

    bool ensure_virtual_display_ready(
      std::vector<std::string> &display_names,
      int &display_index,
      const bool allow_process_display_preference = true
    ) {
      if (display_names.empty()) {
        display_index = 0;
        return false;
      }

      display_index = std::clamp(display_index, 0, static_cast<int>(display_names.size()) - 1);
      return true;
    }

    bool is_placeholder_capture_image(const platf::img_t &img) {

      return false;
    }

    struct encode_bootstrap_state_t {
      bool allow_placeholder_before_first_real = false;
      bool placeholder_encoded = false;
      bool real_frame_seen = false;
      bool current_input_placeholder = true;

      bool should_encode_placeholder() const {
        return !real_frame_seen && current_input_placeholder &&
               allow_placeholder_before_first_real && !placeholder_encoded;
      }
    };

    struct probe_cache_key_t {
      std::string encoder_configuration;
      std::string adapter_identity;
      std::string adapter_identity_source;
      bool adapter_identity_resolved = false;

      bool operator==(const probe_cache_key_t &other) const {
        return encoder_configuration == other.encoder_configuration &&
               adapter_identity == other.adapter_identity;
      }
    };

    struct probe_adapter_identity_t {
      std::string identity;
      std::string source;
      bool resolved = false;
    };

    struct probe_target_t {
      std::string display_name;
      std::optional<platf::adapter_id_t> required_adapter;
      probe_adapter_identity_t adapter_identity;
    };

    struct EncoderProbeCacheState {
      std::mutex mutex;
      std::optional<probe_cache_key_t> cache_key;
      std::optional<probe_cache_key_t> attempted_cache_key;
      bool valid = false;
      bool hdr_supported = false;
      bool hevc_passed = false;
      bool hevc_hdr_supported = false;
      bool av1_passed = false;
      bool av1_hdr_supported = false;
      advertised_encoder_capabilities_t advertised_capabilities;

      // Track failed probe attempts per cache key for diagnostics.
      std::optional<probe_cache_key_t> failure_cache_key;
      int failure_count = 0;
    };

    EncoderProbeCacheState &encoder_probe_cache_state() {
      static EncoderProbeCacheState state;
      return state;
    }

    probe_target_t resolve_probe_target(const bool materialize_capture_output = true,
                                        safe::signal_t *shutdown = nullptr) {
      (void) materialize_capture_output;
      (void) shutdown;
      const auto active_output = display_device::map_output_name(config::get_active_output_name());
      return probe_target_t {
        .display_name =
          !active_output.empty() && display_device::output_is_active(active_output) ?
            active_output :
            std::string {},
        .adapter_identity = probe_adapter_identity_t {
          .identity = "platform-default",
          .source = "platform-default",
          .resolved = true,
        },
      };
    }

    probe_cache_key_t build_probe_cache_key(const probe_target_t *probe_target = nullptr,
                                           safe::signal_t *shutdown = nullptr) {
      std::ostringstream oss;
      // Keep encoder configuration separate from the exact selected adapter.
      // Output identifiers and the whole-machine GPU inventory are deliberately
      // excluded: neither changes the selected GPU's codec capability.
      oss << "encoder=" << config::video.encoder
          << "|hevc=" << config::video.hevc_mode
          << "|av1=" << config::video.av1_mode
          << "|pyrowave=" << (config::video.pyrowave ? 1 : 0);
      const auto adapter_identity = probe_target ?
                                      probe_target->adapter_identity :
                                      resolve_probe_target(false, shutdown).adapter_identity;
      return probe_cache_key_t {
        .encoder_configuration = oss.str(),
        .adapter_identity = adapter_identity.identity,
        .adapter_identity_source = adapter_identity.source,
        .adapter_identity_resolved = adapter_identity.resolved,
      };
    }

    bool probe_cache_matches(const probe_cache_key_t &key, bool want_hdr, bool want_hevc, bool want_hevc_hdr, bool want_av1, bool want_av1_hdr) {
      auto &state = encoder_probe_cache_state();
      std::lock_guard<std::mutex> lock(state.mutex);

      const auto policy_key = encoder_probe_policy::cache_key_t {
        .encoder_configuration = key.encoder_configuration,
        .adapter_identity = key.adapter_identity,
        .adapter_identity_resolved = key.adapter_identity_resolved,
      };
      const auto policy_cached_key = state.cache_key ?
                                       std::optional<encoder_probe_policy::cache_key_t> {
                                         encoder_probe_policy::cache_key_t {
                                           .encoder_configuration = state.cache_key->encoder_configuration,
                                           .adapter_identity = state.cache_key->adapter_identity,
                                           .adapter_identity_resolved = state.cache_key->adapter_identity_resolved,
                                         }
                                       } :
                                       std::nullopt;

      // Check if we have a valid cached success
      if (state.valid &&
          encoder_probe_policy::cache_key_matches(policy_key, policy_cached_key) &&
          (!want_hdr || state.hdr_supported)) {
        const bool hevc_supported = state.hevc_passed && (!want_hevc_hdr || state.hevc_hdr_supported);
        const bool av1_supported = state.av1_passed && (!want_av1_hdr || state.av1_hdr_supported);

        if ((want_hevc && !hevc_supported) || (want_av1 && !av1_supported)) {
          // Never trust a cached negative codec result; force a fresh probe.
          return false;
        }

        return true;
      }

      return false;
    }

    void update_probe_cache(
      const probe_cache_key_t &key,
      const bool success,
      const bool hdr_supported,
      const bool hevc_passed,
      const bool hevc_hdr_supported,
      const bool av1_passed,
      const bool av1_hdr_supported,
      const advertised_encoder_capabilities_t &advertised_capabilities = {}
    ) {
      auto &state = encoder_probe_cache_state();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (success) {
        if (!key.adapter_identity_resolved) {
          state.valid = false;
          state.cache_key.reset();
          state.hdr_supported = false;
          state.hevc_passed = false;
          state.hevc_hdr_supported = false;
          state.av1_passed = false;
          state.av1_hdr_supported = false;
          state.advertised_capabilities = {};
          BOOST_LOG(warning)
            << "Encoder probe succeeded but its effective adapter identity is unresolved; "
               "refusing to cache positive capabilities (identity='"
            << key.adapter_identity << "', source="
            << key.adapter_identity_source << ").";
          return;
        }
        state.cache_key = key;
        state.valid = true;
        state.hdr_supported = hdr_supported;
        state.hevc_passed = hevc_passed;
        state.hevc_hdr_supported = hevc_hdr_supported;
        state.av1_passed = av1_passed;
        state.av1_hdr_supported = av1_hdr_supported;
        state.advertised_capabilities = advertised_capabilities;
        // Clear failure tracking on success
        state.failure_cache_key.reset();
        state.failure_count = 0;
      } else {
        state.valid = false;
        state.cache_key.reset();
        state.hdr_supported = false;
        state.hevc_passed = false;
        state.hevc_hdr_supported = false;
        state.av1_passed = false;
        state.av1_hdr_supported = false;
        state.advertised_capabilities = {};

        // Track failures, but never permanently lock out future probes.
        if (state.failure_cache_key && *state.failure_cache_key == key) {
          state.failure_count++;
        } else {
          state.failure_cache_key = key;
          state.failure_count = 1;
        }
        BOOST_LOG(warning) << "Encoder probe failed (attempt " << state.failure_count
                           << " for this configuration), will retry on next attempt";
      }
    }

    void mark_probe_attempted(const probe_cache_key_t &key) {
      auto &state = encoder_probe_cache_state();
      std::lock_guard<std::mutex> lock(state.mutex);
      state.attempted_cache_key = key;
    }

    void log_probe_cache_miss(const probe_cache_key_t &current_key) {
      auto &state = encoder_probe_cache_state();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (!state.valid || !state.cache_key) {
        BOOST_LOG(debug)
          << "Encoder capability cache miss: no successful probe is cached; current_adapter='"
          << current_key.adapter_identity << "' source="
          << current_key.adapter_identity_source << '.';
        return;
      }

      BOOST_LOG(debug)
        << "Encoder capability cache miss: configuration_changed="
        << (state.cache_key->encoder_configuration != current_key.encoder_configuration)
        << ", adapter_changed="
        << (state.cache_key->adapter_identity != current_key.adapter_identity)
        << ", cached_adapter='" << state.cache_key->adapter_identity
        << "', current_adapter='" << current_key.adapter_identity
        << "', current_source=" << current_key.adapter_identity_source << '.';
    }
  }  // namespace

  void free_ctx(AVCodecContext *ctx) {
    avcodec_free_context(&ctx);
  }

  void free_frame(AVFrame *frame) {
    av_frame_free(&frame);
  }

  void free_buffer(AVBufferRef *ref) {
    av_buffer_unref(&ref);
  }

  util::Either<avcodec_buffer_t, int> vt_init_avcodec_hardware_input_buffer(platf::avcodec_encode_device_t *);

  class avcodec_software_encode_device_t: public platf::avcodec_encode_device_t {
  public:
    int convert(platf::img_t &img) override {
      // If we need to add aspect ratio padding, we need to scale into an intermediate output buffer
      bool requires_padding = (sw_frame->width != sws_output_frame->width || sw_frame->height != sws_output_frame->height);

      // Setup the input frame using the caller's img_t
      sws_input_frame->data[0] = img.data;
      sws_input_frame->linesize[0] = img.row_pitch;

      // Perform color conversion and scaling to the final size
      auto status = sws_scale_frame(sws.get(), requires_padding ? sws_output_frame.get() : sw_frame.get(), sws_input_frame.get());
      if (status < 0) {
        char string[AV_ERROR_MAX_STRING_SIZE];
        BOOST_LOG(error) << "Couldn't scale frame: "sv << av_make_error_string(string, AV_ERROR_MAX_STRING_SIZE, status);
        return -1;
      }

      // If we require aspect ratio padding, copy the output frame into the final padded frame
      if (requires_padding) {
        auto fmt_desc = av_pix_fmt_desc_get((AVPixelFormat) sws_output_frame->format);
        auto planes = av_pix_fmt_count_planes((AVPixelFormat) sws_output_frame->format);
        for (int plane = 0; plane < planes; plane++) {
          auto shift_h = plane == 0 ? 0 : fmt_desc->log2_chroma_h;
          auto shift_w = plane == 0 ? 0 : fmt_desc->log2_chroma_w;
          auto offset = ((offsetW >> shift_w) * fmt_desc->comp[plane].step) + (offsetH >> shift_h) * sw_frame->linesize[plane];

          // Copy line-by-line to preserve leading padding for each row
          for (int line = 0; line < sws_output_frame->height >> shift_h; line++) {
            memcpy(sw_frame->data[plane] + offset + (line * sw_frame->linesize[plane]), sws_output_frame->data[plane] + (line * sws_output_frame->linesize[plane]), (size_t) (sws_output_frame->width >> shift_w) * fmt_desc->comp[plane].step);
          }
        }
      }

      // If frame is not a software frame, it means we still need to transfer from main memory
      // to vram memory
      if (frame->hw_frames_ctx) {
        auto status = av_hwframe_transfer_data(frame, sw_frame.get(), 0);
        if (status < 0) {
          char string[AV_ERROR_MAX_STRING_SIZE];
          BOOST_LOG(error) << "Failed to transfer image data to hardware frame: "sv << av_make_error_string(string, AV_ERROR_MAX_STRING_SIZE, status);
          return -1;
        }
      }

      return 0;
    }

    int set_frame(AVFrame *frame, AVBufferRef *hw_frames_ctx) override {
      this->frame = frame;

      // If it's a hwframe, allocate buffers for hardware
      if (hw_frames_ctx) {
        hw_frame.reset(frame);

        if (av_hwframe_get_buffer(hw_frames_ctx, frame, 0)) {
          return -1;
        }
      } else {
        sw_frame.reset(frame);
      }

      return 0;
    }

    void apply_colorspace() override {
      auto avcodec_colorspace = avcodec_colorspace_from_sunshine_colorspace(colorspace);
      sws_setColorspaceDetails(sws.get(), sws_getCoefficients(SWS_CS_DEFAULT), 0, sws_getCoefficients(avcodec_colorspace.software_format), avcodec_colorspace.range - 1, 0, 1 << 16, 1 << 16);
    }

    /**
     * When preserving aspect ratio, ensure that padding is black
     */
    void prefill() {
      auto frame = sw_frame ? sw_frame.get() : this->frame;
      av_frame_get_buffer(frame, 0);
      av_frame_make_writable(frame);
      ptrdiff_t linesize[4] = {frame->linesize[0], frame->linesize[1], frame->linesize[2], frame->linesize[3]};
      av_image_fill_black(frame->data, linesize, (AVPixelFormat) frame->format, frame->color_range, frame->width, frame->height);
    }

    int init(int in_width, int in_height, AVFrame *frame, AVPixelFormat format, bool hardware) {
      // If the device used is hardware, yet the image resides on main memory
      if (hardware) {
        sw_frame.reset(av_frame_alloc());

        sw_frame->width = frame->width;
        sw_frame->height = frame->height;
        sw_frame->format = format;
      } else {
        this->frame = frame;
      }

      // Fill aspect ratio padding in the destination frame
      prefill();

      auto out_width = frame->width;
      auto out_height = frame->height;

      // Ensure aspect ratio is maintained
      auto scalar = std::fminf((float) out_width / in_width, (float) out_height / in_height);
      out_width = in_width * scalar;
      out_height = in_height * scalar;

      sws_input_frame.reset(av_frame_alloc());
      sws_input_frame->width = in_width;
      sws_input_frame->height = in_height;
      sws_input_frame->format = AV_PIX_FMT_BGR0;

      sws_output_frame.reset(av_frame_alloc());
      sws_output_frame->width = out_width;
      sws_output_frame->height = out_height;
      sws_output_frame->format = format;

      // Result is always positive
      offsetW = (frame->width - out_width) / 2;
      offsetH = (frame->height - out_height) / 2;

      sws.reset(sws_alloc_context());
      if (!sws) {
        return -1;
      }

      AVDictionary *options {nullptr};
      av_dict_set_int(&options, "srcw", sws_input_frame->width, 0);
      av_dict_set_int(&options, "srch", sws_input_frame->height, 0);
      av_dict_set_int(&options, "src_format", sws_input_frame->format, 0);
      av_dict_set_int(&options, "dstw", sws_output_frame->width, 0);
      av_dict_set_int(&options, "dsth", sws_output_frame->height, 0);
      av_dict_set_int(&options, "dst_format", sws_output_frame->format, 0);
      av_dict_set_int(&options, "sws_flags", SWS_LANCZOS | SWS_ACCURATE_RND, 0);
      av_dict_set_int(&options, "threads", config::video.min_threads, 0);

      auto status = av_opt_set_dict(sws.get(), &options);
      av_dict_free(&options);
      if (status < 0) {
        char string[AV_ERROR_MAX_STRING_SIZE];
        BOOST_LOG(error) << "Failed to set SWS options: "sv << av_make_error_string(string, AV_ERROR_MAX_STRING_SIZE, status);
        return -1;
      }

      status = sws_init_context(sws.get(), nullptr, nullptr);
      if (status < 0) {
        char string[AV_ERROR_MAX_STRING_SIZE];
        BOOST_LOG(error) << "Failed to initialize SWS: "sv << av_make_error_string(string, AV_ERROR_MAX_STRING_SIZE, status);
        return -1;
      }

      return 0;
    }

    // Store ownership when frame is hw_frame
    avcodec_frame_t hw_frame;

    avcodec_frame_t sw_frame;
    avcodec_frame_t sws_input_frame;
    avcodec_frame_t sws_output_frame;
    sws_t sws;

    // Offset of input image to output frame in pixels
    int offsetW;
    int offsetH;
  };

  enum flag_e : uint32_t {
    DEFAULT = 0,  ///< Default flags
    PARALLEL_ENCODING = 1 << 1,  ///< Capture and encoding can run concurrently on separate threads
    H264_ONLY = 1 << 2,  ///< When HEVC is too heavy
    LIMITED_GOP_SIZE = 1 << 3,  ///< Some encoders don't like it when you have an infinite GOP_SIZE. e.g. VAAPI
    SINGLE_SLICE_ONLY = 1 << 4,  ///< Never use multiple slices. Older intel iGPU's ruin it for everyone else
    CBR_WITH_VBR = 1 << 5,  ///< Use a VBR rate control mode to simulate CBR
    RELAXED_COMPLIANCE = 1 << 6,  ///< Use FF_COMPLIANCE_UNOFFICIAL compliance mode
    NO_RC_BUF_LIMIT = 1 << 7,  ///< Don't set rc_buffer_size
    REF_FRAMES_INVALIDATION = 1 << 8,  ///< Support reference frames invalidation
    ALWAYS_REPROBE = 1 << 9,  ///< This is an encoder of last resort and we want to aggressively probe for a better one
    YUV444_SUPPORT = 1 << 10,  ///< Encoder may support 4:4:4 chroma sampling depending on hardware
    ASYNC_TEARDOWN = 1 << 11,  ///< Encoder supports async teardown on a different thread
    FIXED_GOP_SIZE = 1 << 12,  ///< Use fixed small GOP size (encoder doesn't support on-demand IDR frames)
    OWNER_THREAD_TEARDOWN = 1 << 13,  ///< Conversion resources require their current graphics context during destruction
  };

  class avcodec_encode_session_t: public encode_session_t {
  public:
    avcodec_encode_session_t() = default;

    avcodec_encode_session_t(avcodec_ctx_t &&avcodec_ctx, std::unique_ptr<platf::avcodec_encode_device_t> encode_device, int inject):
        avcodec_ctx {std::move(avcodec_ctx)},
        device {std::move(encode_device)},
        inject {inject} {
    }

    avcodec_encode_session_t(avcodec_encode_session_t &&other) noexcept = default;

    ~avcodec_encode_session_t() {
      // Don't drain the encoder before freeing it. The drained packets are discarded anyway,
      // and a wedged hardware driver can turn a drain into a permanent hang on the session
      // teardown path. avcodec_free_context() is documented to be safe without a drain.

      // Order matters here because the context relies on the hwdevice still being valid
      avcodec_ctx.reset();
      device.reset();
    }

    // Ensure objects are destroyed in the correct order
    avcodec_encode_session_t &operator=(avcodec_encode_session_t &&other) {
      device = std::move(other.device);
      avcodec_ctx = std::move(other.avcodec_ctx);
      replacements = std::move(other.replacements);
      sps = std::move(other.sps);
      vps = std::move(other.vps);

      inject = other.inject;

      return *this;
    }

    int convert(platf::img_t &img) override {
      if (!device) {
        return -1;
      }
      return device->convert(img);
    }

    platf::converted_frame_t converted_frame() const override {
      return device ? device->converted_frame : platf::converted_frame_t {};
    }

    void request_idr_frame() override {
      if (device && device->frame) {
        auto &frame = device->frame;
        frame->pict_type = AV_PICTURE_TYPE_I;
        frame->flags |= AV_FRAME_FLAG_KEY;
      }
    }

    void request_normal_frame() override {
      if (device && device->frame) {
        auto &frame = device->frame;
        frame->pict_type = AV_PICTURE_TYPE_NONE;
        frame->flags &= ~AV_FRAME_FLAG_KEY;
      }
    }

    bool invalidate_ref_frames(int64_t first_frame, int64_t last_frame) override {
      BOOST_LOG(error) << "Encoder doesn't support reference frame invalidation";
      request_idr_frame();
      return false;
    }

    void set_hdr_metadata(const SS_HDR_METADATA &metadata) override {
      if (!device || !device->frame) {
        return;
      }

      auto *frame = device->frame;
      auto *mdm_side_data = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
      auto *mdm = mdm_side_data ?
                    reinterpret_cast<AVMasteringDisplayMetadata *>(mdm_side_data->data) :
                    av_mastering_display_metadata_create_side_data(frame);
      if (mdm) {
        for (int primary = 0; primary < 3; ++primary) {
          mdm->display_primaries[primary][0] = av_make_q(metadata.displayPrimaries[primary].x, 50000);
          mdm->display_primaries[primary][1] = av_make_q(metadata.displayPrimaries[primary].y, 50000);
        }
        mdm->white_point[0] = av_make_q(metadata.whitePoint.x, 50000);
        mdm->white_point[1] = av_make_q(metadata.whitePoint.y, 50000);
        mdm->min_luminance = av_make_q(metadata.minDisplayLuminance, 10000);
        mdm->max_luminance = av_make_q(metadata.maxDisplayLuminance, 1);
        mdm->has_luminance = metadata.maxDisplayLuminance != 0 ? 1 : 0;
        mdm->has_primaries = metadata.displayPrimaries[0].x != 0 ? 1 : 0;
      }

      auto *clm_side_data = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
      auto *clm = clm_side_data ?
                    reinterpret_cast<AVContentLightMetadata *>(clm_side_data->data) :
                    av_content_light_metadata_create_side_data(frame);
      if (clm) {
        clm->MaxCLL = metadata.maxContentLightLevel;
        clm->MaxFALL = metadata.maxFrameAverageLightLevel;
      }
    }

    avcodec_ctx_t avcodec_ctx;
    std::unique_ptr<platf::avcodec_encode_device_t> device;

    std::vector<packet_raw_t::replace_t> replacements;

    cbs::nal_t sps;
    cbs::nal_t vps;

    // inject sps/vps data into idr pictures
    int inject;
  };

  class vt_encode_session_t: public encode_session_t {
  public:
    explicit vt_encode_session_t(std::unique_ptr<platf::vt_encode_device_t> encode_device):
        device {std::move(encode_device)} {
    }

    int convert(platf::img_t &img) override {
      if (!device) {
        return -1;
      }
      return device->convert(img);
    }

    platf::converted_frame_t converted_frame() const override {
      return device ? device->converted_frame : platf::converted_frame_t {};
    }

    void request_idr_frame() override {
      force_idr = true;
    }

    void request_normal_frame() override {
      force_idr = false;
    }

    bool invalidate_ref_frames(int64_t, int64_t) override {
      // Apple VideoToolbox does not expose a per-frame reference invalidation (LTR) API;
      // fall back to requesting an immediate IDR keyframe.
      request_idr_frame();
      return false;
    }

    bool set_bitrate(int bitrate_kbps) override {
      return device && device->set_bitrate(bitrate_kbps);
    }

    void set_hdr_metadata(const SS_HDR_METADATA &metadata) override {
      if (device) {
        device->set_hdr_metadata(metadata);
      }
    }

    platf::vt_encoded_frame_t encode_frame(uint64_t frame_index) {
      if (!device) {
        return {};
      }
      const bool idr = std::exchange(force_idr, false);
      return device->encode_frame(frame_index, idr);
    }

  private:
    std::unique_ptr<platf::vt_encode_device_t> device;
    bool force_idr = false;
  };

  struct rtx_hdr_metadata_refresh_state_t {
    std::uint32_t observed_generation {0};
    int pending_peak_nits {0};
    std::chrono::steady_clock::time_point stable_since {};
  };

  struct sync_session_ctx_t {
    safe::signal_t *join_event;
    safe::mail_raw_t::event_t<bool> shutdown_event;
    safe::mail_raw_t::queue_t<packet_t> packets;
    safe::mail_raw_t::event_t<bool> idr_events;
    safe::mail_raw_t::event_t<hdr_info_t> hdr_events;
    safe::mail_raw_t::event_t<input::touch_port_t> touch_port_events;
    safe::mail_raw_t::event_t<int> bitrate_events;

    config_t config;
    int frame_nr;
    void *channel_data;
    // Last HDR info raised to this session's client, used to suppress duplicates on reinit.
    std::optional<hdr_info_raw_t> last_hdr_info;
    rtx_hdr_metadata_refresh_state_t rtx_hdr_metadata_refresh;
  };

  struct sync_session_t {
    sync_session_ctx_t *ctx;
    std::unique_ptr<encode_session_t> session;
    encode_bootstrap_state_t bootstrap;
  };

  using encode_session_ctx_queue_t = safe::queue_t<sync_session_ctx_t>;
  using encode_e = platf::capture_e;

  struct capture_ctx_t {
    img_event_t images;
    config_t config;
    safe::mail_raw_t::event_t<input::touch_port_t> touch_port_events;
  };

  void raise_touch_port_if_geometry_changed(
    const safe::mail_raw_t::event_t<input::touch_port_t> &event,
    platf::display_t *display,
    const config_t &config
  );

  std::shared_ptr<platf::display_t> make_black_display(const config_t &config) {
    return platf::black_display(config);
  }

  struct capture_thread_async_ctx_t {
    std::shared_ptr<safe::queue_t<capture_ctx_t>> capture_ctx_queue;
    std::thread capture_thread;

    safe::signal_t reinit_event;
    const encoder_t *encoder_p;
    sync_util::sync_t<std::weak_ptr<platf::display_t>> display_wp;
  };

  struct capture_thread_sync_ctx_t {
    encode_session_ctx_queue_t encode_session_ctx_queue {30};
  };

  int start_capture_sync(capture_thread_sync_ctx_t &ctx);
  void end_capture_sync(capture_thread_sync_ctx_t &ctx);
  int start_capture_async(capture_thread_async_ctx_t &ctx);
  void end_capture_async(capture_thread_async_ctx_t &ctx);

  // Keep a reference counter to ensure the capture thread only runs when other threads have a reference to the capture thread
  auto capture_thread_async = safe::make_shared<capture_thread_async_ctx_t>(start_capture_async, end_capture_async);
  auto capture_thread_sync = safe::make_shared<capture_thread_sync_ctx_t>(start_capture_sync, end_capture_sync);

  encoder_t software {
    "software"sv,
    std::make_unique<encoder_platform_formats_avcodec>(
      AV_HWDEVICE_TYPE_NONE,
      AV_HWDEVICE_TYPE_NONE,
      AV_PIX_FMT_NONE,
      AV_PIX_FMT_YUV420P,
      AV_PIX_FMT_YUV420P10,
      AV_PIX_FMT_YUV444P,
      AV_PIX_FMT_YUV444P10,
      nullptr
    ),
    {
      // libsvtav1 takes different presets than libx264/libx265.
      // We set an infinite GOP length, use a low delay prediction structure,
      // force I frames to be key frames, and set max bitrate to default to work
      // around a FFmpeg bug with CBR mode.
      {
        {"svtav1-params"s, "keyint=-1:pred-struct=1:force-key-frames=1:mbr=0"s},
        {"preset"s, &config::video.sw.svtav1_preset},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options

#ifdef ENABLE_BROKEN_AV1_ENCODER
           // Due to bugs preventing on-demand IDR frames from working and very poor
           // real-time encoding performance, we do not enable libsvtav1 by default.
           // It is only suitable for testing AV1 until the IDR frame issue is fixed.
      "libsvtav1"s,
#else
      {},
#endif
    },
    {
      // x265's Info SEI is so long that it causes the IDR picture data to be
      // kicked to the 2nd packet in the frame, breaking Moonlight's parsing logic.
      // It also looks like gop_size isn't passed on to x265, so we have to set
      // 'keyint=-1' in the parameters ourselves.
      {
        {"forced-idr"s, 1},
        {"x265-params"s, "info=0:keyint=-1"s},
        {"preset"s, &config::video.sw.sw_preset},
        {"tune"s, &config::video.sw.sw_tune},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "libx265"s,
    },
    {
      // Common options
      {
        {"preset"s, &config::video.sw.sw_preset},
        {"tune"s, &config::video.sw.sw_tune},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "libx264"s,
    },
    H264_ONLY | PARALLEL_ENCODING | ALWAYS_REPROBE | YUV444_SUPPORT
  };

  encoder_t videotoolbox {
    "videotoolbox"sv,
    std::make_unique<encoder_platform_formats_avcodec>(
      AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
      AV_HWDEVICE_TYPE_NONE,
      AV_PIX_FMT_VIDEOTOOLBOX,
      AV_PIX_FMT_NV12,
      AV_PIX_FMT_P010,
      AV_PIX_FMT_NONE,
      AV_PIX_FMT_NONE,
      vt_init_avcodec_hardware_input_buffer
    ),
    {
      // Common options
      {
        {"allow_sw"s, &config::video.vt.vt_allow_sw},
        {"require_sw"s, &config::video.vt.vt_require_sw},
        {"realtime"s, &config::video.vt.vt_realtime},
        {"prio_speed"s, 1},
        {"max_ref_frames"s, 1},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "av1_videotoolbox"s,
    },
    {
      // Common options
      {
        {"allow_sw"s, &config::video.vt.vt_allow_sw},
        {"require_sw"s, &config::video.vt.vt_require_sw},
        {"realtime"s, &config::video.vt.vt_realtime},
        {"prio_speed"s, 1},
        {"max_ref_frames"s, 1},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "hevc_videotoolbox"s,
    },
    {
      // Common options
      // Note: max_ref_frames is intentionally omitted for H.264 because
      // VideoToolbox on Apple Silicon produces all-IDR output when
      // ReferenceBufferCount=1 is set for H.264, causing massive bandwidth
      // inflation (~3x) and frame drops. HEVC and AV1 are unaffected and
      // retain max_ref_frames=1. See LizardByte/Sunshine#5013.
      {
        {"allow_sw"s, &config::video.vt.vt_allow_sw},
        {"require_sw"s, &config::video.vt.vt_require_sw},
        {"realtime"s, &config::video.vt.vt_realtime},
        {"prio_speed"s, 1},
      },
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {
        // Fallback options
        {"flags"s, "-low_delay"},
      },
      "h264_videotoolbox"s,
    },
    PARALLEL_ENCODING
  };

  encoder_t videotoolbox_native {
    "videotoolbox_native"sv,
    std::make_unique<encoder_platform_formats_vt>(
      platf::mem_type_e::videotoolbox,
      platf::pix_fmt_e::nv12,
      platf::pix_fmt_e::p010,
      platf::pix_fmt_e::unknown,
      platf::pix_fmt_e::unknown
    ),
    {
      {},  // Common options
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "av1_videotoolbox_native"s,
    },
    {
      {},  // Common options
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "hevc_videotoolbox_native"s,
    },
    {
      {},  // Common options
      {},  // SDR-specific options
      {},  // HDR-specific options
      {},  // YUV444 SDR-specific options
      {},  // YUV444 HDR-specific options
      {},  // Fallback options
      "h264_videotoolbox_native"s,
    },
    PARALLEL_ENCODING
  };

  static const std::vector<encoder_t *> encoders {
    &videotoolbox_native,
    &videotoolbox,
    &software
  };

  static encoder_t *chosen_encoder;
  int active_hevc_mode;
  int active_av1_mode;
  std::atomic_int active_pyrowave_mode {0};
  bool last_encoder_probe_supported_ref_frames_invalidation = false;
  std::array<bool, 3> last_encoder_probe_supported_yuv444_for_codec = {};
  std::atomic<std::int64_t> last_negative_hdr_advertisement_probe_ns {0};
  std::mutex encoder_probe_mutex;

  namespace {
    struct encoder_probe_status_t {
      bool attempted = false;
      bool successful = false;
      advertised_encoder_capabilities_t advertised_capabilities;
    };

    encoder_probe_status_t encoder_probe_status_for_key(const probe_cache_key_t &key) {
      auto &state = encoder_probe_cache_state();
      std::lock_guard<std::mutex> lock(state.mutex);
      const bool successful = key.adapter_identity_resolved && state.valid && state.cache_key && *state.cache_key == key;
      return encoder_probe_status_t {
        .attempted = state.attempted_cache_key && *state.attempted_cache_key == key,
        .successful = successful,
        .advertised_capabilities = successful ?
                                     state.advertised_capabilities :
                                     advertised_encoder_capabilities_t {},
      };
    }
  }  // namespace

  bool has_attempted_encoder_probe() {
    const auto current_key = build_probe_cache_key();
    return encoder_probe_status_for_key(current_key).attempted;
  }

  bool has_successful_encoder_probe() {
    const auto current_key = build_probe_cache_key();
    return encoder_probe_status_for_key(current_key).successful;
  }

  bool last_encoder_probe_failed() {
    auto &state = encoder_probe_cache_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.failure_cache_key.has_value() && state.failure_count > 0;
  }

  static std::optional<int> probe_encoders_impl(safe::signal_t *shutdown);

  advertised_encoder_capabilities_t advertised_encoder_capabilities(
    const bool probe_before_negative,
    bool *probe_complete
  ) {
    return advertised_encoder_capabilities(probe_before_negative, probe_complete, nullptr);
  }

  advertised_encoder_capabilities_t advertised_encoder_capabilities(
    const bool probe_before_negative,
    bool *probe_complete,
    std::string *adapter_identity
  ) {
    const auto shutdown = mail::process_shutdown_event();
    auto current_key = build_probe_cache_key(nullptr, shutdown.get());
    auto probe_status = encoder_probe_status_for_key(current_key);

    if (probe_before_negative && !probe_status.successful && !(shutdown && shutdown->peek())) {
      const auto now = std::chrono::steady_clock::now();
      const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
      const auto last_ns = last_negative_hdr_advertisement_probe_ns.load(std::memory_order_acquire);
      const auto retry_interval = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::seconds(10)).count();
      if (!probe_status.attempted || last_ns <= 0 || now_ns - last_ns >= retry_interval) {
        const auto result = probe_encoders_impl(shutdown.get());
        if (result) {
          if (probe_status.attempted) {
            last_negative_hdr_advertisement_probe_ns.store(now_ns, std::memory_order_release);
          }
          if (*result != 0) {
            BOOST_LOG(warning) << "Encoder probe failed before HTTP capability advertisement; reporting current encoder capabilities.";
          }
        }
        current_key = build_probe_cache_key(nullptr, shutdown.get());
        probe_status = encoder_probe_status_for_key(current_key);
      }
    }

    // Capability globals describe the last successful probe, which may belong
    // to a different adapter key. Never publish those stale positive values
    // when the current identity has not produced a successful probe.
    if (probe_complete) {
      *probe_complete = probe_status.successful;
    }
    if (adapter_identity) {
      *adapter_identity = current_key.adapter_identity;
    }
    if (!probe_status.successful) {
      log_probe_cache_miss(current_key);
      return {};
    }
    return probe_status.advertised_capabilities;
  }

  void reset_display(
    std::shared_ptr<platf::display_t> &disp,
    const platf::mem_type_e &type,
    const std::string &display_name,
    const config_t &config,
    const std::optional<platf::adapter_id_t> &required_adapter = std::nullopt
  ) {
    // After a recent display-helper APPLY (topology change), the display subsystem
    // may need time to settle. Use more retries with progressive delays.
    int max_attempts = 2;
    std::chrono::milliseconds base_delay = 200ms;

    for (int x = 0; x < max_attempts; ++x) {
      disp.reset();
      disp = platf::display(type, display_name, config, required_adapter);
      if (disp) {
        disp->recovery_capture_instance = capture_recovery::observations().begin_capture();
        break;
      }

      // The capture code depends on us to sleep between failures.
      // Use progressive delays for topology changes to give the display time to settle.
      auto delay = base_delay + std::chrono::milliseconds(x * 100);
      std::this_thread::sleep_for(delay);
    }
  }

  /**
   * @brief Update the list of display names before or during a stream.
   * @details This will attempt to keep `current_display_index` pointing at the same display.
   * @param dev_type The encoder device type used for display lookup.
   * @param display_names The list of display names to repopulate.
   * @param current_display_index The current display index or -1 if not yet known.
   */
  void refresh_displays(
    platf::mem_type_e dev_type,
    std::vector<std::string> &display_names,
    int &current_display_index,
    std::string &preferred_display_name,
    const std::optional<std::string> &required_output = std::nullopt,
    const bool require_exact_output = false,
    const bool log_failure = true
  ) {
    if (require_exact_output) {
      display_names = platf::display_names(dev_type);
      if (!required_output || required_output->empty()) {
        BOOST_LOG(error) << "Remote monitor capture has no assigned output; refusing global display selection.";
        display_names.clear();
        current_display_index = -1;
        return;
      }
      const auto exact = std::find_if(display_names.begin(), display_names.end(), [&](const auto &candidate) {
        return boost::iequals(candidate, *required_output);
      });
      if (exact == display_names.end()) {
        // This is a topology-owned target. Do not reuse a previous list or
        // index zero because that can silently capture a physical display.
        display_names.clear();
        current_display_index = -1;
        return;
      }
      current_display_index = static_cast<int>(std::distance(display_names.begin(), exact));
      return;
    }
    // It is possible that the output name may be empty even if it wasn't before (device disconnected) or vice-versa
    const auto runtime_output_override = config::runtime_output_name_override();
    const bool has_runtime_output_override = runtime_output_override.has_value();
    const auto output_name = display_device::map_output_name(config::get_active_output_name());
    std::string current_display_name;
    auto names_match = [](const std::string &lhs, const std::string &rhs) {
      return boost::iequals(lhs, rhs);
    };

    // If we have a current display index, let's start with that
    if (current_display_name.empty() && current_display_index >= 0 && current_display_index < display_names.size()) {
      current_display_name = display_names.at(current_display_index);
    }

    // Refresh the display names
    auto old_display_names = std::move(display_names);
    display_names = platf::display_names(dev_type);

    // If we now have no displays, let's put the old display array back and fail
    if (display_names.empty() && !old_display_names.empty()) {
      if (log_failure) {
        BOOST_LOG(error) << "No displays were found after reenumeration; retrying with backoff."sv;
      }
      display_names = std::move(old_display_names);
      return;
    } else if (display_names.empty()) {
      display_names.emplace_back(output_name);
    }

    // We now have a new display name list, so reset the index back to 0
    current_display_index = 0;

    if (has_runtime_output_override && !output_name.empty()) {
      for (int x = 0; x < display_names.size(); ++x) {
        if (names_match(display_names[x], output_name)) {
          current_display_index = x;
          return;
        }
      }

      BOOST_LOG(warning) << "Runtime display override [" << *runtime_output_override
                         << "] mapped to [" << output_name
                         << "] but was not found in the capture display list";
    }

    if (current_display_name.empty()) {
      current_display_name = display_device::map_output_name(config::video.output_name);
    }

    // If we had a name previously, let's try to find it in the new list
    if (!current_display_name.empty()) {
      for (int x = 0; x < display_names.size(); ++x) {
        if (names_match(display_names[x], current_display_name)) {
          current_display_index = x;
          return;
        }
      }

      // The old display was removed, so we'll start back at the first display again
      BOOST_LOG(warning) << "Previous active display ["sv << current_display_name << "] is no longer present"sv;

      // If the previous display disappeared, prefer moving back to configured output before
      // defaulting to index 0 (often primary physical display during transient display churn).
      if (!output_name.empty()) {
        for (int x = 0; x < display_names.size(); ++x) {
          if (names_match(display_names[x], output_name)) {
            current_display_index = x;
            return;
          }
        }
      }
    } else {
      for (int x = 0; x < display_names.size(); ++x) {
        if (names_match(display_names[x], output_name)) {
          current_display_index = x;
          return;
        }
      }
    }
  }

  void refresh_displays(
    platf::mem_type_e dev_type,
    std::vector<std::string> &display_names,
    int &current_display_index,
    const std::optional<std::string> &required_output,
    const bool require_exact_output = false,
    const bool log_failure = true
  ) {
    static std::string empty_preferred_display_name;
    refresh_displays(
      dev_type,
      display_names,
      current_display_index,
      empty_preferred_display_name,
      required_output,
      require_exact_output,
      log_failure
    );
  }

  void refresh_displays(platf::mem_type_e dev_type, std::vector<std::string> &display_names, int &current_display_index) {
    static std::string empty_str = "";
    refresh_displays(dev_type, display_names, current_display_index, empty_str, std::nullopt);
  }

  // The normal game keeps its shared capture worker. Only an explicit monitor
  // switch can replace its reserved connector with a different desktop.
  struct private_capture_t {
    private_capture_t(capture_source_e source, std::function<bool()> running):
        output(source == capture_source_e::active_output ? config::exclusive_private_capture_output() : std::nullopt),
        running(std::move(running)) {}

    const std::optional<std::string> output;
    std::optional<std::string> manual_output;
    std::function<bool()> running;
    std::chrono::steady_clock::time_point retry_deadline {};

    std::optional<std::string> select_switch(
      platf::mem_type_e dev_type, policy::capture_selection_e selection,
      int requested, const std::vector<std::string> &current_names,
      std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + 3s
    ) {
      return policy::select_manual_display_output(selection, requested, current_names);
    }

    std::shared_ptr<platf::display_t> open(
      platf::mem_type_e dev_type, const config_t &config,
      std::vector<std::string> &names, int &index,
      safe::event_t<int> &switch_event, std::uint64_t &generation, std::size_t failures
    ) {
      return nullptr;
    }

    bool wait_for_retry(std::size_t &failures) {
      const auto now = std::chrono::steady_clock::now();
      if (failures == 0) {
        BOOST_LOG(warning) << "Waiting for capture of private display '" << *output << "'.";
      }
      if (!running()) return false;
      if (now >= retry_deadline) {
        BOOST_LOG(error) << "Cannot capture private display '" << *output << "'. Ending capture after waiting for its connector.";
        return false;
      }
      std::this_thread::sleep_until(std::min(retry_deadline, now + policy::display_retry_delay(failures++)));
      return true;
    }
  };

  void captureThread(
    std::shared_ptr<safe::queue_t<capture_ctx_t>> capture_ctx_queue,
    sync_util::sync_t<std::weak_ptr<platf::display_t>> &display_wp,
    safe::signal_t &reinit_event,
    const encoder_t &encoder
  ) {
    std::vector<capture_ctx_t> capture_ctxs;

    auto fg = util::fail_guard([&]() {
      capture_ctx_queue->stop();

      // Stop all sessions listening to this thread
      for (auto &capture_ctx : capture_ctxs) {
        capture_ctx.images->stop();
      }
      for (auto &capture_ctx : capture_ctx_queue->unsafe()) {
        capture_ctx.images->stop();
      }
    });

    auto switch_display_event = mail::man->event<int>(mail::switch_display);
    std::uint64_t switch_display_generation {switch_display_event->generation()};
    std::optional<std::string> pending_switch_output;

    // Wait for the initial capture context or a request to stop the queue
    auto initial_capture_ctx = capture_ctx_queue->pop();
    if (!initial_capture_ctx) {
      return;
    }
    capture_ctxs.emplace_back(std::move(*initial_capture_ctx));
    private_capture_t private_capture {capture_ctxs.front().config.capture_source, [&] {
      return capture_ctx_queue->running() && (capture_ctx_queue->peek() ||
        std::ranges::any_of(capture_ctxs, [](const auto &ctx) { return ctx.images->running(); }));
    }};
    const auto manual_switch_selection =
      private_capture.output ? policy::capture_selection_e::exclusive_private :
      capture_ctxs.front().config.capture_source == capture_source_e::active_output ?
        video::policy::capture_selection_e::process_preferred :
        video::policy::capture_selection_e::exact_output;

    std::vector<std::string> display_names;
    int display_p = -1;
    std::shared_ptr<platf::display_t> disp;
    std::size_t display_retry_failures = 0;
    config_t producer_config {};

    auto capture_pacing_for_display = [&]() {
      capture_pacing_context_t pacing;
      return pacing;
    };

    while (capture_ctx_queue->running()) {
      const auto demand = await_capture_config(capture_ctxs, *capture_ctx_queue, capture_pacing_for_display());
      if (!demand) {
        return;
      }
      producer_config = *demand;
      const auto &capture_config = producer_config;
      if (capture_config.capture_source == capture_source_e::synthetic_black) {
        disp = make_black_display(capture_config);
        if (disp) break;
        BOOST_LOG(error) << "Synthetic black capture is unavailable for the selected encoder backend.";
        return;
      }

      if (capture_config.capture_target_valid && !capture_config.capture_target_valid()) return;
      if (private_capture.output) {
        disp = private_capture.open(encoder.platform_formats->dev_type, capture_config, display_names, display_p,
                                    *switch_display_event, switch_display_generation, display_retry_failures);
        if (disp || !private_capture.wait_for_retry(display_retry_failures)) break;
        continue;
      }
      const auto exact_output = capture_config.capture_source == capture_source_e::exact_output;
      const auto required_output = exact_output ? capture_config.capture_output : std::nullopt;
      const bool log_display_retry = policy::should_log_display_retry(display_retry_failures);
      refresh_displays(encoder.platform_formats->dev_type, display_names, display_p, required_output, exact_output, log_display_retry);

      const bool allow_process_display_preference = video::policy::may_apply_process_display_preference(
        capture_config.capture_source == capture_source_e::active_output ?
          video::policy::capture_selection_e::process_preferred :
          video::policy::capture_selection_e::exact_output
      );
      if (!ensure_virtual_display_ready(display_names, display_p, allow_process_display_preference)) {
        wait_before_display_retry(display_retry_failures);
        continue;
      }

      if (auto requested = switch_display_event->view_if_newer(switch_display_generation)) {
        pending_switch_output = video::policy::select_manual_display_output(
          manual_switch_selection,
          *requested,
          display_names
        );
      }
      if (pending_switch_output) {
        if (auto requested_index = video::policy::resolve_display_output(*pending_switch_output, display_names)) {
          display_p = *requested_index;
        }
        pending_switch_output.reset();
      }

      if (log_display_retry) {
        BOOST_LOG(info) << "Capture worker selecting source=" << static_cast<int>(capture_config.capture_source)
                        << " output='" << display_names[display_p] << "'.";
      }
      disp = platf::display(encoder.platform_formats->dev_type, display_names[display_p], capture_config);
      if (disp) {
        disp->recovery_capture_instance = capture_recovery::observations().begin_capture();
        break;
      }

      wait_before_display_retry(display_retry_failures);
    }

    if (!disp) {
      return;
    }

    display_wp = disp;

    constexpr auto capture_buffer_size = 12;
    std::list<std::shared_ptr<platf::img_t>> imgs(capture_buffer_size);
    uint64_t image_pool_wait_count = 0;

    std::vector<std::optional<std::chrono::steady_clock::time_point>> imgs_used_timestamps;
    auto release_image_pool = [&]() {

      for (auto &img : imgs) {
        if (!img) {
          continue;
        }

        img.reset();
      }

      imgs_used_timestamps.clear();
    };
    auto release_image_pool_guard = util::fail_guard([&]() {
      release_image_pool();
    });

    const std::chrono::seconds trim_timeot = 3s;
    auto trim_imgs = [&]() {

      // count allocated and used within current pool
      size_t allocated_count = 0;
      size_t used_count = 0;
      for (const auto &img : imgs) {
        if (img) {
          allocated_count += 1;
          if (img.use_count() > 1) {
            used_count += 1;
          }
        }
      }

      // remember the timestamp of currently used count
      const auto now = std::chrono::steady_clock::now();
      if (imgs_used_timestamps.size() <= used_count) {
        imgs_used_timestamps.resize(used_count + 1);
      }
      imgs_used_timestamps[used_count] = now;

      // decide whether to trim allocated unused above the currently used count
      // based on last used timestamp and universal timeout
      size_t trim_target = used_count;
      for (size_t i = used_count; i < imgs_used_timestamps.size(); i++) {
        if (imgs_used_timestamps[i] && now - *imgs_used_timestamps[i] < trim_timeot) {
          trim_target = i;
        }
      }

      // trim allocated unused above the newly decided trim target
      if (allocated_count > trim_target) {
        size_t to_trim = allocated_count - trim_target;
        // prioritize trimming least recently used
        for (auto it = imgs.rbegin(); it != imgs.rend(); it++) {
          auto &img = *it;
          if (img && img.use_count() == 1) {
            img.reset();
            to_trim -= 1;
            if (to_trim == 0) {
              break;
            }
          }
        }
        // forget timestamps that no longer relevant
        imgs_used_timestamps.resize(trim_target + 1);
      }
    };

    auto pull_free_image_callback = [&](std::shared_ptr<platf::img_t> &img_out) -> bool {
      img_out.reset();
      std::optional<std::chrono::steady_clock::time_point> wait_start;
      uint32_t wait_iterations = 0;
      while (capture_ctx_queue->running()) {
        // pick first allocated but unused
        for (auto it = imgs.begin(); it != imgs.end(); it++) {
          if (*it && it->use_count() == 1) {
            img_out = *it;
            if (it != imgs.begin()) {
              // move image to the front of the list to prioritize its reusal
              imgs.erase(it);
              imgs.push_front(img_out);
            }
            break;
          }
        }
        // otherwise pick first unallocated
        if (!img_out) {
          for (auto it = imgs.begin(); it != imgs.end(); it++) {
            if (!*it) {
              // allocate image
              *it = disp->alloc_img();
              img_out = *it;
              if (it != imgs.begin()) {
                // move image to the front of the list to prioritize its reusal
                imgs.erase(it);
                imgs.push_front(img_out);
              }
              break;
            }
          }
        }
        if (img_out) {
          if (wait_start) {
            const auto wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - *wait_start).count();
            ++image_pool_wait_count;
            if (image_pool_wait_count <= 5 || wait_ms > 1.5 || image_pool_wait_count % 120 == 0) {
              BOOST_LOG(debug) << "Capture image pool waited " << wait_ms
                               << "ms for a free image"
                               << " iterations=" << wait_iterations
                               << " count=" << image_pool_wait_count;
            }
          }

          // trim allocated but unused portion of the pool based on timeouts
          trim_imgs();
          img_out->frame_timestamp.reset();
          img_out->host_processing_timestamp.reset();
          img_out->capture_pacing_timestamp.reset();
          return true;
        } else {
          if (!wait_start) {
            wait_start = std::chrono::steady_clock::now();
          }
          ++wait_iterations;
          // sleep and retry if image pool is full
          std::this_thread::sleep_for(1ms);
        }
      }
      return false;
    };

    // Capture takes place on this thread
    platf::set_thread_name("video::capture");
    platf::adjust_thread_priority(platf::thread_priority_e::critical);

    while (capture_ctx_queue->running()) {
      bool artificial_reinit = false;
      const bool event_driven_capture = disp->is_event_driven_capture();

      auto push_captured_image_callback = [&](std::shared_ptr<platf::img_t> &&img, bool frame_captured) -> bool {
        if (event_driven_capture) {
          bool new_context_needs_frame = false;
          while (auto pending_context = capture_ctx_queue->pop(0ms)) {
            auto new_context = std::move(*pending_context);
            if (!frame_captured && new_context.images->running()) {
              new_context_needs_frame = true;
            }
            capture_ctxs.emplace_back(std::move(new_context));
          }

          if (new_context_needs_frame) {
            disp->request_refresh();
          }
        }

        KITTY_WHILE_LOOP(auto capture_ctx = std::begin(capture_ctxs), capture_ctx != std::end(capture_ctxs), {
          if (!capture_ctx->images->running()) {
            capture_ctx = capture_ctxs.erase(capture_ctx);

            continue;
          }

          if (frame_captured) {
            capture_ctx->images->raise(img);
          }

          ++capture_ctx;
        })

        if (!capture_ctx_queue->running()) {
          return false;
        }

        if (!event_driven_capture) {
          while (auto pending_context = capture_ctx_queue->pop(0ms)) {
            capture_ctxs.emplace_back(std::move(*pending_context));
          }
        }

        const auto pacing = capture_pacing_for_display();
        if (const auto demand = capture_config_for_consumers(capture_ctxs, pacing); demand && !same_capture_demand(producer_config, *demand, pacing)) {
          // Reuse the existing serialized teardown: all encoders release the
          // old display before its single replacement is created. This also
          // refreshes WGC admission and the capture loop's pacing state.
          artificial_reinit = true;
          return false;
        }

        if (auto requested = switch_display_event->view_if_newer(switch_display_generation)) {
          pending_switch_output = private_capture.select_switch(
            encoder.platform_formats->dev_type, manual_switch_selection, *requested, display_names
          );
          if (*requested < 0 || pending_switch_output) {
            artificial_reinit = true;
            return false;
          }
        }

        return true;
      };

      auto status = disp->capture(push_captured_image_callback, pull_free_image_callback, &display_cursor);

      if (artificial_reinit && status != platf::capture_e::error) {
        BOOST_LOG(debug) << "Capture restart: source=explicit-display-switch";
        status = platf::capture_e::reinit;

        artificial_reinit = false;
      }

      // Close the async session admission gate only for a reinit before draining
      // the queue. Every capture return still publishes terminal geometry to
      // already-admitted contexts, without changing non-reinit encoder teardown.
      input::geometry::terminalize_capture_contexts(
        reinit_event,
        *capture_ctx_queue,
        capture_ctxs,
        status == platf::capture_e::reinit,
        [](const auto &capture_ctx) { return capture_ctx.images->running(); },
        [&](auto &capture_ctx) {
          raise_touch_port_if_geometry_changed(capture_ctx.touch_port_events, disp.get(), capture_ctx.config);
        }
      );

      switch (status) {
        case platf::capture_e::reinit:
          {
            disp->prepare_for_reinit();

            // Some classes of images contain references to the display --> display won't delete unless img is deleted.
            //
            // D3D capture images additionally own cross-device SHARED keyed-mutex surfaces
            // that the per-client encoder devices still have open. Freeing them now (the old
            // behavior, on a detached thread) races the encoders' teardown and the GPU's
            // deferred eviction during the mode change, which can bugcheck the kernel video
            // memory manager (VIDEO_MEMORY_MANAGEMENT_INTERNAL 0x10e) when a second client is
            // connected. These surfaces hold no display reference, so deferring them does not
            // block the use_count() wait below; hold them until every encoder has dropped its
            // display reference, then free them once no device still has them open.
            release_image_pool();

            // display_wp is modified in this thread only
            // Wait for the other shared_ptr's of display to be destroyed.
            // New displays will only be created in this thread.
            while (display_wp->use_count() != 1) {
              // If capture is being torn down (stream/session ending), stop waiting on
              // encoder threads that may still hold a display reference while blocked in a
              // slow or hung driver call. Spinning here until those threads are force-joined
              // is what lets a wedged reinit escalate into the 10s teardown watchdog crash.
              if (!capture_ctx_queue->running()) {
                return;
              }

              // Free images that weren't consumed by the encoders. These can reference the display and prevent
              // the ref count from reaching 1. We do this here rather than on the encoder thread to avoid race
              // conditions where the encoding loop might free a good frame after reinitializing if we capture
              // a new frame here before the encoder has finished reinitializing.
              KITTY_WHILE_LOOP(auto capture_ctx = std::begin(capture_ctxs), capture_ctx != std::end(capture_ctxs), {
                if (!capture_ctx->images->running()) {
                  capture_ctx = capture_ctxs.erase(capture_ctx);
                  continue;
                }

                while (capture_ctx->images->pop(0ms)) {}

                ++capture_ctx;
              });

              std::this_thread::sleep_for(20ms);
            }

            // Metadata was observed by this exact capture instance. Let it
            // advance that observation only after every old encoder released
            // its display reference, then republish it for encoder selection.
            if (disp->commit_pending_capture_metadata()) {
              display_wp = disp;
              reinit_event.reset();
              continue;
            }

            while (auto pending_context = capture_ctx_queue->pop(0ms)) {
              if (pending_context->images->running()) {
                capture_ctxs.emplace_back(std::move(*pending_context));
              }
            }
            std::size_t display_retry_failures = 0;
            while (capture_ctx_queue->running()) {
              const auto demand = await_capture_config(capture_ctxs, *capture_ctx_queue, capture_pacing_for_display());
              if (!demand) {
                return;
              }
              producer_config = *demand;

              // Release the display before reenumerating displays, since some capture backends
              // only support a single display session per device/application.
              disp.reset();

              // Refresh display names since a display removal might have caused the reinitialization
              if (capture_ctxs.front().config.capture_target_valid && !capture_ctxs.front().config.capture_target_valid()) return;
              if (private_capture.output) {
                disp = private_capture.open(encoder.platform_formats->dev_type, producer_config, display_names, display_p,
                                            *switch_display_event, switch_display_generation, display_retry_failures);
                if (disp) {
                  proc::proc.display_name = display_names[display_p];
                  break;
                }
                if (!private_capture.wait_for_retry(display_retry_failures)) break;
                continue;
              }
              const auto exact_output = capture_ctxs.front().config.capture_source == capture_source_e::exact_output;
              const auto required_output = exact_output ? capture_ctxs.front().config.capture_output : std::nullopt;
              refresh_displays(encoder.platform_formats->dev_type, display_names, display_p, proc::proc.display_name, required_output, exact_output, policy::should_log_display_retry(display_retry_failures));

              const bool allow_process_display_preference = video::policy::may_apply_process_display_preference(
                capture_ctxs.front().config.capture_source == capture_source_e::active_output ?
                  video::policy::capture_selection_e::process_preferred :
                  video::policy::capture_selection_e::exact_output
              );
              if (!ensure_virtual_display_ready(display_names, display_p, allow_process_display_preference)) {
                wait_before_display_retry(display_retry_failures);
                continue;
              }

              // Process any pending display switch with the new list of displays.
              // Negative values mean "reinit only; keep display selection logic intact".
              if (auto requested = switch_display_event->view_if_newer(switch_display_generation)) {
                pending_switch_output = video::policy::select_manual_display_output(
                  manual_switch_selection,
                  *requested,
                  display_names
                );
              }
              if (pending_switch_output) {
                if (auto requested_index = video::policy::resolve_display_output(*pending_switch_output, display_names)) {
                  display_p = *requested_index;
                }
                pending_switch_output.reset();
              }

              // reset_display() will sleep between retries
              reset_display(disp, encoder.platform_formats->dev_type, display_names[display_p], producer_config);
              if (disp) {
                if (!exact_output) {
                  proc::proc.display_name = display_names[display_p];
                }
                break;
              }
              wait_before_display_retry(display_retry_failures);
            }
            if (!disp) {
              return;
            }

            display_wp = disp;

            reinit_event.reset();
            continue;
          }
        case platf::capture_e::error:
        case platf::capture_e::ok:
        case platf::capture_e::timeout:
        case platf::capture_e::interrupted:
          return;
        default:
          BOOST_LOG(error) << "Unrecognized capture status ["sv << (int) status << ']';
          return;
      }
    }
  }

  int encode_avcodec(
    int64_t frame_nr,
    avcodec_encode_session_t &session,
    safe::mail_raw_t::queue_t<packet_t> &packets,
    void *channel_data,
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp,
    std::optional<std::chrono::steady_clock::time_point> capture_timestamp,
    std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp,
    const bool drain = false
  ) {
    auto &frame = session.device->frame;
    frame->pts = frame_nr;

    auto &ctx = session.avcodec_ctx;

    auto &sps = session.sps;
    auto &vps = session.vps;

    // send the frame to the encoder, or with drain, the end of input so it emits what it holds
    auto ret = avcodec_send_frame(ctx.get(), drain ? nullptr : frame);
    if (ret < 0) {
      char err_str[AV_ERROR_MAX_STRING_SIZE] {0};
      BOOST_LOG(error) << "Could not send a frame for encoding: "sv << av_make_error_string(err_str, AV_ERROR_MAX_STRING_SIZE, ret);

      return -1;
    }

    while (ret >= 0) {
      auto packet = std::make_unique<packet_raw_avcodec>();
      auto av_packet = packet.get()->av_packet;

      ret = avcodec_receive_packet(ctx.get(), av_packet);
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return 0;
      } else if (ret < 0) {
        return ret;
      }

      if (av_packet->flags & AV_PKT_FLAG_KEY) {
        BOOST_LOG(debug) << "Frame "sv << frame_nr << ": IDR Keyframe (AV_FRAME_FLAG_KEY)"sv;
      }

      if ((frame->flags & AV_FRAME_FLAG_KEY) && !(av_packet->flags & AV_PKT_FLAG_KEY)) {
        BOOST_LOG(error) << "Encoder did not produce IDR frame when requested!"sv;
      }

      if (session.inject) {
        if (session.inject == 1) {
          auto h264 = cbs::make_sps_h264(ctx.get(), av_packet);

          sps = std::move(h264.sps);
        } else {
          auto hevc = cbs::make_sps_hevc(ctx.get(), av_packet);

          sps = std::move(hevc.sps);
          vps = std::move(hevc.vps);

          session.replacements.emplace_back(
            std::string_view((char *) std::begin(vps.old), vps.old.size()),
            std::string_view((char *) std::begin(vps._new), vps._new.size())
          );
        }

        session.inject = 0;

        session.replacements.emplace_back(
          std::string_view((char *) std::begin(sps.old), sps.old.size()),
          std::string_view((char *) std::begin(sps._new), sps._new.size())
        );
      }

      if (av_packet && av_packet->pts == frame_nr) {
        packet->frame_timestamp = frame_timestamp;
        packet->capture_timestamp = capture_timestamp ? capture_timestamp : frame_timestamp;
        packet->host_processing_timestamp = host_processing_timestamp;
      }

      packet->replacements = &session.replacements;
      packet->channel_data = channel_data;
      if (webrtc_stream::has_active_sessions()) {
        webrtc_stream::submit_video_packet(*packet);
      }
      packet->packet_enqueue_timestamp = std::chrono::steady_clock::now();
      packets->raise(std::move(packet));
    }

    return 0;
  }

  int encode_vt(
    int64_t frame_nr,
    vt_encode_session_t &session,
    safe::mail_raw_t::queue_t<packet_t> &packets,
    void *channel_data,
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp,
    std::optional<std::chrono::steady_clock::time_point> capture_timestamp,
    std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp
  ) {
    auto encoded_frame = session.encode_frame(static_cast<uint64_t>(frame_nr));
    if (encoded_frame.data.empty()) {
      BOOST_LOG(error) << "VideoToolbox native returned empty packet"sv;
      return -1;
    }

    auto packet = std::make_unique<packet_raw_generic>(std::move(encoded_frame.data), encoded_frame.frame_index, encoded_frame.idr);
    packet->channel_data = channel_data;
    packet->frame_timestamp = frame_timestamp;
    packet->capture_timestamp = capture_timestamp ? capture_timestamp : frame_timestamp;
    packet->host_processing_timestamp = host_processing_timestamp;
    if (webrtc_stream::has_active_sessions()) {
      webrtc_stream::submit_video_packet(*packet);
    }
    packet->packet_enqueue_timestamp = std::chrono::steady_clock::now();
    packets->raise(std::move(packet));

    return 0;
  }

  int encode(
    int64_t frame_nr,
    encode_session_t &session,
    safe::mail_raw_t::queue_t<packet_t> &packets,
    void *channel_data,
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp,
    std::optional<std::chrono::steady_clock::time_point> capture_timestamp,
    std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp
  ) {
    thread_local logging::min_max_avg_periodic_logger<double> encode_duration_logger(debug, "Video encode call duration", "ms");
    const auto encode_start = std::chrono::steady_clock::now();
    int result = -1;
    if (auto avcodec_session = dynamic_cast<avcodec_encode_session_t *>(&session)) {
      result = encode_avcodec(frame_nr, *avcodec_session, packets, channel_data, frame_timestamp, capture_timestamp, host_processing_timestamp);
    } else if (auto vt_session = dynamic_cast<vt_encode_session_t *>(&session)) {
      result = encode_vt(frame_nr, *vt_session, packets, channel_data, frame_timestamp, capture_timestamp, host_processing_timestamp);
    }

    encode_duration_logger.collect_and_log(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - encode_start).count());
    return result;
  }

  // Raise hdr_info unless it matches what this session last raised. Some clients
  // (moonlight-xbox) perform a full HDMI display mode-set for every HDR mode message,
  // so a redundant one on reinit costs seconds of black screen mid-stream.
  void raise_hdr_info_if_changed(safe::mail_raw_t::event_t<hdr_info_t> &event, std::optional<hdr_info_raw_t> &last_hdr_info, hdr_info_t hdr_info) {
    if (last_hdr_info && last_hdr_info->enabled == hdr_info->enabled &&
        std::memcmp(&last_hdr_info->metadata, &hdr_info->metadata, sizeof(hdr_info->metadata)) == 0) {
      return;
    }

    last_hdr_info = *hdr_info;
    event->raise(std::move(hdr_info));
  }

  std::unique_ptr<avcodec_encode_session_t> make_avcodec_encode_session(
    platf::display_t *disp,
    const encoder_t &encoder,
    const config_t &config,
    int width,
    int height,
    std::unique_ptr<platf::avcodec_encode_device_t> encode_device,
    const std::optional<encoder_t::codec_flags_t> &probe_flags
  ) {
    auto platform_formats = dynamic_cast<const encoder_platform_formats_avcodec *>(encoder.platform_formats.get());
    if (!platform_formats) {
      return nullptr;
    }

    bool hardware = platform_formats->avcodec_base_dev_type != AV_HWDEVICE_TYPE_NONE;

    const auto &video_format = encoder.codec_from_config(config);
    const auto codec_flags = probe_flags ? *probe_flags : video_format.capability_flags();
    if (!codec_flags[encoder_t::PASSED] || (disp && !disp->is_codec_supported(video_format.name, config))) {
      BOOST_LOG(error) << encoder.name << ": "sv << video_format.name << " mode not supported"sv;
      return nullptr;
    }

    if (config.dynamicRange && !codec_flags[encoder_t::DYNAMIC_RANGE]) {
      BOOST_LOG(error) << video_format.name << ": dynamic range not supported"sv;
      return nullptr;
    }

    if (config.chromaSamplingType == 1 && !codec_flags[encoder_t::YUV444]) {
      BOOST_LOG(error) << video_format.name << ": YUV 4:4:4 not supported"sv;
      return nullptr;
    }

    auto codec = avcodec_find_encoder_by_name(video_format.name.c_str());
    if (!codec) {
      BOOST_LOG(error) << "Couldn't open ["sv << video_format.name << ']';

      return nullptr;
    }

    auto colorspace = encode_device->colorspace;
    if (!encode_device->initialize_hardware_device()) {
      BOOST_LOG(error) << encoder.name << ": failed to initialize the hardware encode device"sv;
      return nullptr;
    }
    auto sw_fmt = (colorspace.bit_depth == 8 && config.chromaSamplingType == 0)  ? platform_formats->avcodec_pix_fmt_8bit :
                  (colorspace.bit_depth == 8 && config.chromaSamplingType == 1)  ? platform_formats->avcodec_pix_fmt_yuv444_8bit :
                  (colorspace.bit_depth == 10 && config.chromaSamplingType == 0) ? platform_formats->avcodec_pix_fmt_10bit :
                  (colorspace.bit_depth == 10 && config.chromaSamplingType == 1) ? platform_formats->avcodec_pix_fmt_yuv444_10bit :
                                                                                   AV_PIX_FMT_NONE;

    // Allow up to 1 retry to apply the set of fallback options.
    //
    // Note: If we later end up needing multiple sets of
    // fallback options, we may need to allow more retries
    // to try applying each set.
    avcodec_ctx_t ctx;
    for (int retries = 0; retries < 2; retries++) {
      ctx.reset(avcodec_alloc_context3(codec));
      ctx->width = config.width;
      ctx->height = config.height;
      ctx->time_base = AVRational {1, config.framerate};
      ctx->framerate = AVRational {config.framerate, 1};
      if (config.framerateX100 > 0) {
        AVRational fps = video::framerateX100_to_rational(config.framerateX100);
        ctx->framerate = fps;
        ctx->time_base = AVRational {fps.den, fps.num};
      }

      switch (config.videoFormat) {
        case 0:
          // 10-bit h264 encoding is not supported by our streaming protocol
          assert(!config.dynamicRange);
          ctx->profile = (config.chromaSamplingType == 1) ? AV_PROFILE_H264_HIGH_444_PREDICTIVE : AV_PROFILE_H264_HIGH;
          break;

        case 1:
          if (config.chromaSamplingType == 1) {
            // HEVC uses the same RExt profile for both 8 and 10 bit YUV 4:4:4 encoding
            ctx->profile = AV_PROFILE_HEVC_REXT;
          } else {
            ctx->profile = config.dynamicRange ? AV_PROFILE_HEVC_MAIN_10 : AV_PROFILE_HEVC_MAIN;
          }
          break;

        case 2:
          // AV1 supports both 8 and 10 bit encoding with the same Main profile
          // but YUV 4:4:4 sampling requires High profile
          ctx->profile = (config.chromaSamplingType == 1) ? AV_PROFILE_AV1_HIGH : AV_PROFILE_AV1_MAIN;
          break;
      }

      // B-frames delay decoder output, so never use them
      ctx->max_b_frames = 0;

      // Use an infinite GOP length since I-frames are generated on demand
      // Exception: encoders with FIXED_GOP_SIZE flag don't support on-demand IDR
      if (encoder.flags & FIXED_GOP_SIZE) {
        // Fixed GOP for encoders that don't support on-demand IDR (e.g. Media Foundation)
        ctx->gop_size = 120;  // ~2 seconds at 60 FPS - larger to reduce oversized IDR frame frequency
        ctx->keyint_min = 120;
      } else {
        ctx->gop_size = encoder.flags & LIMITED_GOP_SIZE ?
                          std::numeric_limits<std::int16_t>::max() :
                          std::numeric_limits<int>::max();
        ctx->keyint_min = std::numeric_limits<int>::max();
      }

      // Some client decoders have limits on the number of reference frames
      if (config.numRefFrames) {
        if (codec_flags[encoder_t::REF_FRAMES_RESTRICT]) {
          ctx->refs = config.numRefFrames;
        } else {
          BOOST_LOG(warning) << "Client requested reference frame limit, but encoder doesn't support it!"sv;
        }
      }

      // We forcefully reset the flags to avoid clash on reuse of AVCodecContext
      ctx->flags = 0;
      ctx->flags |= AV_CODEC_FLAG_CLOSED_GOP | AV_CODEC_FLAG_LOW_DELAY;

      ctx->flags2 |= AV_CODEC_FLAG2_FAST;

      auto avcodec_colorspace = avcodec_colorspace_from_sunshine_colorspace(colorspace);

      ctx->color_range = avcodec_colorspace.range;
      ctx->color_primaries = avcodec_colorspace.primaries;
      ctx->color_trc = avcodec_colorspace.transfer_function;
      ctx->colorspace = avcodec_colorspace.matrix;

      // Used by cbs::make_sps_hevc
      ctx->sw_pix_fmt = sw_fmt;

      if (hardware) {
        avcodec_buffer_t encoding_stream_context;

        ctx->pix_fmt = platform_formats->avcodec_dev_pix_fmt;

        // Create the base hwdevice context
        auto buf_or_error = platform_formats->init_avcodec_hardware_input_buffer(encode_device.get());
        if (buf_or_error.has_right()) {
          return nullptr;
        }
        encoding_stream_context = std::move(buf_or_error.left());

        // If this encoder requires derivation from the base, derive the desired type
        if (platform_formats->avcodec_derived_dev_type != AV_HWDEVICE_TYPE_NONE) {
          avcodec_buffer_t derived_context;

          // Allow the hwdevice to prepare for this type of context to be derived
          if (encode_device->prepare_to_derive_context(platform_formats->avcodec_derived_dev_type)) {
            return nullptr;
          }

          auto err = av_hwdevice_ctx_create_derived(&derived_context, platform_formats->avcodec_derived_dev_type, encoding_stream_context.get(), 0);
          if (err) {
            char err_str[AV_ERROR_MAX_STRING_SIZE] {0};
            BOOST_LOG(error) << "Failed to derive device context: "sv << av_make_error_string(err_str, AV_ERROR_MAX_STRING_SIZE, err);

            return nullptr;
          }

          encoding_stream_context = std::move(derived_context);
        }

        // Initialize avcodec hardware frames
        {
          avcodec_buffer_t frame_ref {av_hwframe_ctx_alloc(encoding_stream_context.get())};

          auto frame_ctx = (AVHWFramesContext *) frame_ref->data;
          frame_ctx->format = ctx->pix_fmt;
          frame_ctx->sw_format = sw_fmt;
          frame_ctx->height = ctx->height;
          frame_ctx->width = ctx->width;
          frame_ctx->initial_pool_size = 0;

          // Allow the hwdevice to modify hwframe context parameters
          encode_device->init_hwframes(frame_ctx);

          if (auto err = av_hwframe_ctx_init(frame_ref.get()); err < 0) {
            return nullptr;
          }

          ctx->hw_frames_ctx = av_buffer_ref(frame_ref.get());
        }

        ctx->slices = config.slicesPerFrame;
      } else /* software */ {
        ctx->pix_fmt = sw_fmt;

        // Clients will request for the fewest slices per frame to get the
        // most efficient encode, but we may want to provide more slices than
        // requested to ensure we have enough parallelism for good performance.
        ctx->slices = std::max(config.slicesPerFrame, config::video.min_threads);
      }

      if (encoder.flags & SINGLE_SLICE_ONLY) {
        ctx->slices = 1;
      }

      ctx->thread_type = FF_THREAD_SLICE;
      ctx->thread_count = ctx->slices;

      AVDictionary *options {nullptr};
      auto handle_option = [&options, &config](const encoder_t::option_t &option) {
        std::visit(
          util::overloaded {
            [&](int v) {
              av_dict_set_int(&options, option.name.c_str(), v, 0);
            },
            [&](int *v) {
              av_dict_set_int(&options, option.name.c_str(), *v, 0);
            },
            [&](std::optional<int> *v) {
              if (*v) {
                av_dict_set_int(&options, option.name.c_str(), **v, 0);
              }
            },
            [&](const std::function<int()> &v) {
              av_dict_set_int(&options, option.name.c_str(), v(), 0);
            },
            [&](const encoder_t::option_t::optional_int_function_t &v) {
              if (const auto value = v.evaluate()) {
                av_dict_set_int(&options, option.name.c_str(), *value, 0);
              }
            },
            [&](const std::string &v) {
              av_dict_set(&options, option.name.c_str(), v.c_str(), 0);
            },
            [&](std::string *v) {
              if (!v->empty()) {
                av_dict_set(&options, option.name.c_str(), v->c_str(), 0);
              }
            },
            [&](const std::function<const std::string(const config_t &cfg)> &v) {
              av_dict_set(&options, option.name.c_str(), v(config).c_str(), 0);
            }
          },
          option.value
        );
      };

      // Apply common options, then format-specific overrides
      for (auto &option : video_format.common_options) {
        handle_option(option);
      }
      for (auto &option : (config.dynamicRange ? video_format.hdr_options : video_format.sdr_options)) {
        handle_option(option);
      }
      if (config.chromaSamplingType == 1) {
        for (auto &option : (config.dynamicRange ? video_format.hdr444_options : video_format.sdr444_options)) {
          handle_option(option);
        }
      }
      if (retries > 0) {
        for (auto &option : video_format.fallback_options) {
          handle_option(option);
        }
      }

      const auto bitrate = std::int64_t(config.bitrate) * 1000;
      ctx->rc_max_rate = bitrate;
      ctx->bit_rate = bitrate;

      if (encoder.flags & CBR_WITH_VBR) {
        // Ensure rc_max_bitrate != bit_rate to force VBR mode
        ctx->bit_rate--;
      } else {
        ctx->rc_min_rate = bitrate;
      }

      if (encoder.flags & RELAXED_COMPLIANCE) {
        ctx->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
      }

      if (!(encoder.flags & NO_RC_BUF_LIMIT)) {
        std::int64_t buffer_size;
        if (!hardware && (ctx->slices > 1 || config.videoFormat == 1)) {
          // Use a larger rc_buffer_size for software encoding when slices are enabled,
          // because libx264 can severely degrade quality if the buffer is too small.
          // libx265 encounters this issue more frequently, so always scale the
          // buffer by 1.5x for software HEVC encoding.
          buffer_size = bitrate / std::max(1, (config.framerate * 10) / 15);
        } else {
          buffer_size = bitrate / std::max(1, config.framerate);

        }
        ctx->rc_buffer_size = static_cast<int>(std::min<std::int64_t>(buffer_size, std::numeric_limits<int>::max()));
      }

      // Allow the encoding device a final opportunity to set/unset or override any options
      encode_device->init_codec_options(ctx.get(), &options);

      auto status = avcodec_open2(ctx.get(), codec, &options);
      if (status) {
        char err_str[AV_ERROR_MAX_STRING_SIZE] {0};

        if (!video_format.fallback_options.empty() && retries == 0) {
          BOOST_LOG(info)
            << "Retrying with fallback configuration options for ["sv << video_format.name << "] after error: "sv
            << av_make_error_string(err_str, AV_ERROR_MAX_STRING_SIZE, status);

          continue;
        } else {
          BOOST_LOG(error)
            << "Could not open codec ["sv
            << video_format.name << "]: "sv
            << av_make_error_string(err_str, AV_ERROR_MAX_STRING_SIZE, status);

          return nullptr;
        }
      }

      // Successfully opened the codec
      break;
    }

    avcodec_frame_t frame {av_frame_alloc()};
    frame->format = ctx->pix_fmt;
    frame->width = ctx->width;
    frame->height = ctx->height;
    frame->color_range = ctx->color_range;
    frame->color_primaries = ctx->color_primaries;
    frame->color_trc = ctx->color_trc;
    frame->colorspace = ctx->colorspace;
    frame->chroma_location = ctx->chroma_sample_location;

    // Attach HDR metadata to the AVFrame, using the metadata resolved at encode-device
    // creation so the SEI always matches the control-channel metadata (and never reflects
    // a display that transiently reads SDR during a reinit).
    if (colorspace_is_hdr(colorspace)) {
      if (encode_device->hdr_metadata_valid) {
        const auto &hdr_metadata = encode_device->hdr_metadata;
        auto mdm = av_mastering_display_metadata_create_side_data(frame.get());

        mdm->display_primaries[0][0] = av_make_q(hdr_metadata.displayPrimaries[0].x, 50000);
        mdm->display_primaries[0][1] = av_make_q(hdr_metadata.displayPrimaries[0].y, 50000);
        mdm->display_primaries[1][0] = av_make_q(hdr_metadata.displayPrimaries[1].x, 50000);
        mdm->display_primaries[1][1] = av_make_q(hdr_metadata.displayPrimaries[1].y, 50000);
        mdm->display_primaries[2][0] = av_make_q(hdr_metadata.displayPrimaries[2].x, 50000);
        mdm->display_primaries[2][1] = av_make_q(hdr_metadata.displayPrimaries[2].y, 50000);

        mdm->white_point[0] = av_make_q(hdr_metadata.whitePoint.x, 50000);
        mdm->white_point[1] = av_make_q(hdr_metadata.whitePoint.y, 50000);

        mdm->min_luminance = av_make_q(hdr_metadata.minDisplayLuminance, 10000);
        mdm->max_luminance = av_make_q(hdr_metadata.maxDisplayLuminance, 1);

        mdm->has_luminance = hdr_metadata.maxDisplayLuminance != 0 ? 1 : 0;
        mdm->has_primaries = hdr_metadata.displayPrimaries[0].x != 0 ? 1 : 0;

        if (hdr_metadata.maxContentLightLevel != 0 || hdr_metadata.maxFrameAverageLightLevel != 0) {
          auto clm = av_content_light_metadata_create_side_data(frame.get());

          clm->MaxCLL = hdr_metadata.maxContentLightLevel;
          clm->MaxFALL = hdr_metadata.maxFrameAverageLightLevel;
        }
      } else {
        BOOST_LOG(warning) << "No HDR metadata available to attach to the encoded stream";
      }
    }

    std::unique_ptr<platf::avcodec_encode_device_t> encode_device_final;

    if (!encode_device->data) {
      auto software_encode_device = std::make_unique<avcodec_software_encode_device_t>();

      if (software_encode_device->init(width, height, frame.get(), sw_fmt, hardware)) {
        return nullptr;
      }
      software_encode_device->colorspace = colorspace;

      encode_device_final = std::move(software_encode_device);
    } else {
      encode_device_final = std::move(encode_device);
    }

    if (encode_device_final->set_frame(frame.release(), ctx->hw_frames_ctx)) {
      return nullptr;
    }

    encode_device_final->apply_colorspace();

    auto session = std::make_unique<avcodec_encode_session_t>(
      std::move(ctx),
      std::move(encode_device_final),

      // 0 ==> don't inject, 1 ==> inject for h264, 2 ==> inject for hevc
      config.videoFormat <= 1 ? (1 - (int) codec_flags[encoder_t::VUI_PARAMETERS]) * (1 + config.videoFormat) : 0
    );

    return session;
  }

  using initialization_cancel_t = std::function<bool()>;

  std::unique_ptr<vt_encode_session_t> make_vt_encode_session(const config_t &client_config, std::unique_ptr<platf::vt_encode_device_t> encode_device) {
    if (!encode_device->init_encoder(client_config, encode_device->colorspace)) {
      return nullptr;
    }
    return std::make_unique<vt_encode_session_t>(std::move(encode_device));
  }

  std::unique_ptr<encode_session_t> make_encode_session(
    platf::display_t *disp,
    const encoder_t &encoder,
    const config_t &config,
    int width,
    int height,
    std::unique_ptr<platf::encode_device_t> encode_device,
    std::optional<encoder_t::codec_flags_t> probe_flags = std::nullopt) {
    if (dynamic_cast<platf::avcodec_encode_device_t *>(encode_device.get())) {
      auto avcodec_encode_device = boost::dynamic_pointer_cast<platf::avcodec_encode_device_t>(std::move(encode_device));
      return make_avcodec_encode_session(disp, encoder, config, width, height, std::move(avcodec_encode_device), probe_flags);
    } else if (dynamic_cast<platf::vt_encode_device_t *>(encode_device.get())) {
      auto vt_encode_device = boost::dynamic_pointer_cast<platf::vt_encode_device_t>(std::move(encode_device));
      return make_vt_encode_session(config, std::move(vt_encode_device));
    }

    return nullptr;
  }

  std::unique_ptr<platf::encode_device_t> make_encode_device(
    platf::display_t &disp,
    const encoder_t &encoder,
    const config_t &config);

  bool destroy_encode_session_bounded(std::unique_ptr<encode_session_t> &session, std::string_view reason) {
    if (!session) {
      return true;
    }

    auto owned_session = std::move(session);
    const bool completed = run_with_timeout(
      [owned_session = std::move(owned_session)]() mutable {
        std::lock_guard lock {encode_session_teardown_mutex};
        owned_session.reset();
      },
      5s);
    if (!completed) {
      BOOST_LOG(error) << "Encoder " << reason << " teardown exceeded 5 seconds; abandoning that session"sv;
    }
    return completed;
  }

  enum class encode_run_result_e {
    completed,
    initialization_failed,
  };

  encode_run_result_e encode_run(
    int &frame_nr,  // Store progress of the frame number
    safe::mail_t mail,
    img_event_t images,
    config_t &config,
    std::shared_ptr<platf::display_t> disp,
    std::unique_ptr<platf::encode_device_t> encode_device,
    std::unique_ptr<encode_session_t> prepared_session,
    safe::signal_t &reinit_event,
    const encoder_t &encoder,
    hdr_info_t pending_hdr_info,
    void *channel_data,
    initialization_cancel_t initialization_cancelled,
    std::optional<hdr_info_raw_t> &last_hdr_info,
    rtx_hdr_metadata_refresh_state_t &rtx_hdr_metadata_refresh
  ) {
    const encoder_t *session_encoder = &encoder;
    const int effective_encoding_framerate_milli_fps = framerate_policy::effective_encoding_framerate_milli_fps(
      config.encodingFramerate,
      config.framerate
    );
    auto session = prepared_session ?
                     std::move(prepared_session) :
                     make_encode_session(
                       disp.get(), encoder, config, disp->width, disp->height,
                       std::move(encode_device));
    if (!session) {
      return encode_run_result_e::initialization_failed;
    }
    const auto session_encoder_flags = session_encoder->flags;

    auto shutdown_event = mail->event<bool>(mail::shutdown);
    auto touch_port_event = mail->event<input::touch_port_t>(mail::touch_port);

    bool force_sync_teardown = false;

    // To speed up encoder reinit, we will complete the encoder teardown in a
    // separate thread if supported. This will move expensive processing off the
    // encoder thread to allow us to restart encoding as soon as possible. If a
    // driver hang occurs, this thread may never exit, but it will allow streaming
    // to continue without requiring a full restart of Sunshine.
    auto fail_guard = util::fail_guard([session_encoder_flags, &session, &force_sync_teardown, &reinit_event, shutdown_event] {
      if (session_encoder_flags & OWNER_THREAD_TEARDOWN) {
        // Conversion devices that keep a graphics context current on this
        // encoding thread must also be destroyed here.
        std::lock_guard lock {encode_session_teardown_mutex};
        session.reset();
        return;
      }
      const bool shutdown_teardown = shutdown_event && shutdown_event->peek();
      // A display reinit (resolution/HDR/colorspace change) frees the capture surfaces this
      // encoder's device has open. Force an ordered synchronous teardown whenever a reinit
      // is in progress so this encoder releases its surfaces before the capture side frees them.
      const bool sync_teardown = force_sync_teardown || shutdown_teardown || reinit_event.peek();
      if ((session_encoder_flags & ASYNC_TEARDOWN) && !sync_teardown) {
        std::thread encoder_teardown_thread {[session = std::move(session)]() mutable {
          BOOST_LOG(info) << "Starting async encoder teardown";
          {
            std::lock_guard lg {encode_session_teardown_mutex};
            session.reset();
          }
          BOOST_LOG(info) << "Async encoder teardown complete";
        }};
        encoder_teardown_thread.detach();
      } else {
        if ((session_encoder_flags & ASYNC_TEARDOWN) && sync_teardown) {
          BOOST_LOG(debug) << "Using synchronous encoder teardown during "
                           << (shutdown_teardown ? "shutdown"sv : "capture reinit"sv);
        }

        // Destroy the session here, under the teardown mutex, rather than letting it die at
        // scope exit. During a capture reinit both video threads reach this point at the same
        // moment; serialize device destruction between them.
        if (dynamic_cast<avcodec_encode_session_t *>(session.get())) {
          // A wedged driver can block avcodec session destruction indefinitely.
          // During shutdown that blocks videoThread.join();
          // during reinit it prevents capture recovery. Run destruction on a helper
          // thread and abandon it if it overruns. An abandoned
          // session leaks, but the stream host survives.
          std::promise<void> done;
          auto done_future = done.get_future();
          std::thread teardown_thread {[session = std::move(session), done = std::move(done)]() mutable {
            std::lock_guard lg {encode_session_teardown_mutex};
            session.reset();
            done.set_value();
          }};
          const bool completed = done_future.wait_for(5s) == std::future_status::ready;
          if (completed) {
            teardown_thread.join();
          } else {
            BOOST_LOG(error) << "Encoder teardown did not finish within 5 seconds; abandoning the session to keep the stream host alive"sv;
            teardown_thread.detach();
          }
        } else {
          std::lock_guard lg {encode_session_teardown_mutex};
          session.reset();
        }
      }
    });

    if (config.encodingFramerate <= 0) {
      const int fallback_fps = effective_encoding_framerate_milli_fps;
      BOOST_LOG(warning) << "Encoding framerate missing; falling back to " << fallback_fps;
      config.encodingFramerate = fallback_fps;
    }

    // set max frame time based on client-requested target framerate.
    double minimum_fps_target = (config::video.minimum_fps_target > 0.0) ? config::video.minimum_fps_target * 1000 : std::max(config.encodingFramerate / 5, 10000);
    auto max_frametime = std::chrono::nanoseconds(1000ms) * 1000 / minimum_fps_target;
    auto encode_frame_threshold = std::chrono::nanoseconds(1000ms) * 1000 / config.encodingFramerate;
    auto frame_variation_threshold = encode_frame_threshold / 4;
    BOOST_LOG(info) << "Minimum FPS target set to ~"sv << (minimum_fps_target / 2000) << "fps ("sv << max_frametime * 2 << ")"sv;
    BOOST_LOG(info) << "Encoding Frame threshold: "sv << encode_frame_threshold;

    auto packets = mail::man->queue<packet_t>(mail::video_packets);
    auto idr_events = mail->event<bool>(mail::idr);
    auto hdr_event = mail->event<hdr_info_t>(mail::hdr);
    auto invalidate_ref_frames_events = mail->event<std::pair<int64_t, int64_t>>(mail::invalidate_ref_frames);
    auto bitrate_events = mail->event<int>(mail::dynamic_bitrate);

    {
      // Load a dummy image into the AVFrame to ensure we have something to encode
      // even if we timeout waiting on the first frame. This is a relatively large
      // allocation which can be freed immediately after convert(), so we do this
      // in a separate scope.
      auto dummy_img = disp->alloc_img();
      if (!dummy_img || disp->dummy_img(dummy_img.get()) || session->convert(*dummy_img)) {
        return encode_run_result_e::completed;
      }
    }

    if (initialization_cancelled()) {
      force_sync_teardown = true;
      return encode_run_result_e::completed;
    }
    session->request_idr_frame();
    raise_hdr_info_if_changed(hdr_event, last_hdr_info, std::move(pending_hdr_info));

    if (config.input_only) {
      BOOST_LOG(info) << "Input only session, video will not be captured."sv;

      const auto now = std::chrono::steady_clock::now();
      const auto dummy_frame_index = static_cast<uint64_t>(frame_nr++);
      if (encode(dummy_frame_index, *session, packets, channel_data, now, now, now)) {
        BOOST_LOG(error) << "Could not encode dummy video packet"sv;
        return encode_run_result_e::completed;
      }
      // VideoToolbox emits asynchronously, so a frame's packet only comes out of a later call.
      // Input-only sessions have no later frame, so drain the encoder for it.
      if (auto *avcodec_session = dynamic_cast<avcodec_encode_session_t *>(session.get());
          avcodec_session && encode_avcodec(dummy_frame_index, *avcodec_session, packets, channel_data, now, now, now, true)) {
        BOOST_LOG(error) << "Could not drain the input-only dummy packet"sv;
        return encode_run_result_e::completed;
      }

      while (true) {
        if (shutdown_event->peek() || !images->running() || (reinit_event.peek())) {
          return encode_run_result_e::completed;
        } else {
          std::this_thread::sleep_for(300ms);
        }
      }
    }

    std::optional<std::chrono::steady_clock::time_point> encode_frame_timestamp;
    encode_bootstrap_state_t bootstrap_state {.allow_placeholder_before_first_real = frame_nr <= 1};

    // Per-session encode-loop accounting. When several clients share one capture target, a
    // single client can freeze while the others stream fine, and nothing else in the log
    // distinguishes a session that is encoding live frames from one that is starved or gated.
    // The channel_data pointer is a stable per-session tag for correlating these lines.
    struct {
      uint64_t popped_real = 0;
      uint64_t popped_placeholder = 0;
      uint64_t pop_timeouts = 0;
      uint64_t gate_skipped = 0;
      uint64_t converted = 0;
      uint64_t repeated_inputs = 0;
      uint64_t encoded = 0;
      std::chrono::steady_clock::time_point last_log = std::chrono::steady_clock::now();
    } loop_stats;

    // A keyframe request that arrived with an input the conversion then reported as a repeat.
    bool retry_idr = false;

    while (true) {
      raise_touch_port_if_geometry_changed(touch_port_event, disp.get(), config);
      if (auto now = std::chrono::steady_clock::now(); now - loop_stats.last_log >= 10s) {
        BOOST_LOG(debug) << "Encode loop [" << channel_data << "] " << config.width << 'x' << config.height
                         << ": popped_real=" << loop_stats.popped_real
                         << " popped_placeholder=" << loop_stats.popped_placeholder
                         << " pop_timeouts=" << loop_stats.pop_timeouts
                         << " gate_skipped=" << loop_stats.gate_skipped
                         << " converted=" << loop_stats.converted
                         << " repeated_inputs=" << loop_stats.repeated_inputs
                         << " encoded=" << loop_stats.encoded
                         << " frame_nr=" << frame_nr;
        loop_stats = {};
        loop_stats.last_log = now;
      }
      // Break out of the encoding loop if any of the following are true:
      // a) The stream is ending
      // b) Sunshine is quitting
      // c) The capture side is waiting to reinit and we've encoded at least one frame
      //
      // If we have to reinit before we have received any captured frames, we will encode
      // the blank dummy frame just to let Moonlight know that we're alive.
      // Capture can change before the first encoded packet too.
      const bool reinit_pending = reinit_event.peek();
      if (shutdown_event->peek() || !images->running() || reinit_pending) {
        force_sync_teardown = reinit_pending;
        break;
      }

      // Apply any runtime bitrate change, coalescing rapid ABR updates to the latest value so a
      // burst of requests causes at most one reconfigure/rebuild. Encoders that can reconfigure the
      // live encoder do so seamlessly; encoders that cannot (avcodec-based) report failure and we rebuild this
      // session by breaking out, so capture_async re-enters with config (held by reference) anew.
      std::optional<int> latest_bitrate;
      while (bitrate_events->peek()) {
        if (auto new_bitrate = bitrate_events->pop(0ms)) {
          latest_bitrate = *new_bitrate;
        }
      }
      if (latest_bitrate) {
        config.bitrate = *latest_bitrate;
        config.client_requested_bitrate = *latest_bitrate;
        if (session->set_bitrate(*latest_bitrate)) {
          BOOST_LOG(info) << "Applied runtime bitrate "sv << *latest_bitrate << " kbps (live)"sv;
        } else {
          BOOST_LOG(info) << "Rebuilding encoder to apply runtime bitrate "sv << *latest_bitrate << " kbps"sv;
          break;
        }
      }

      bool requested_idr_frame = std::exchange(retry_idr, false);

      while (invalidate_ref_frames_events->peek()) {
        if (auto frames = invalidate_ref_frames_events->pop(0ms)) {
          // A failed invalidation requests an IDR inside the backend. Carry it
          // through duplicate-input skips just like an explicit client IDR.
          requested_idr_frame |= !session->invalidate_ref_frames(frames->first, frames->second);
        }
      }

      if (idr_events->peek()) {
        requested_idr_frame = true;
        idr_events->pop();
      }

      if (requested_idr_frame) {
        session->request_idr_frame();
      }

      std::optional<std::chrono::steady_clock::time_point> frame_timestamp;
      std::optional<std::chrono::steady_clock::time_point> capture_timestamp;
      std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp;
      bool placeholder_input = bootstrap_state.current_input_placeholder;

      // Encode at a minimum FPS to avoid image quality issues with static content
      if (!requested_idr_frame || images->peek()) {
        auto image_wait_budget = max_frametime;
        if (bootstrap_state.should_encode_placeholder()) {
          // Waiting for minimum FPS between bootstrap placeholders needlessly
          // delays the first packet.
          image_wait_budget = decltype(max_frametime)::zero();
        }

        auto img = images->pop(image_wait_budget);
        raise_touch_port_if_geometry_changed(touch_port_event, disp.get(), config);
        if (img) {
          placeholder_input = is_placeholder_capture_image(*img);
          if (placeholder_input) {
            ++loop_stats.popped_placeholder;
          } else {
            ++loop_stats.popped_real;
          }
          if (!placeholder_input && bootstrap_state.current_input_placeholder) {
            session->request_idr_frame();
          }
          if (!placeholder_input) {
            capture_timestamp = img->frame_timestamp;
            frame_timestamp = capture_timestamp;
            host_processing_timestamp = img->host_processing_timestamp;
          }
          if (session->convert(*img)) {
            BOOST_LOG(error) << "Could not convert image"sv;
            break;
          }

          // Direct WGC input reads the helper's live frame, so the conversion reports
          // which frame it actually got. Pixels this session already sent would only
          // repeat that frame; wait for the next capture instead.
          const auto converted = policy::resolve_converted_input(session->converted_frame(), capture_timestamp, host_processing_timestamp);
          if (!converted.encode) {
            ++loop_stats.repeated_inputs;
            // Skipping must not delay a requested keyframe until the next capture: carry
            // it into the next iteration, which encodes the last input without waiting.
            retry_idr = policy::retry_idr_after_repeat(converted, requested_idr_frame);
            continue;
          }
          ++loop_stats.converted;

          bootstrap_state.current_input_placeholder = placeholder_input;

          if (!placeholder_input) {
            bootstrap_state.real_frame_seen = true;
            // Direct WGC input can convert a newer frame than the one claimed: the
            // converted frame's stamps replace the claimed ones, and the pacing
            // smoothing below starts from them.
            capture_timestamp = converted.frame_timestamp;
            host_processing_timestamp = converted.host_processing_timestamp;
            frame_timestamp = capture_timestamp;
            if (!encode_frame_timestamp) {
              encode_frame_timestamp = *frame_timestamp;
            }

            const auto time_diff = (*frame_timestamp > *encode_frame_timestamp)
              ? (*frame_timestamp - *encode_frame_timestamp)
              : (*encode_frame_timestamp - *frame_timestamp);
            if (time_diff < frame_variation_threshold) {
              *frame_timestamp = *encode_frame_timestamp;
            } else {
              *encode_frame_timestamp = *frame_timestamp;
            }

            *encode_frame_timestamp += encode_frame_threshold;
          } else {
            frame_timestamp.reset();
            host_processing_timestamp.reset();
          }

        } else if (!images->running()) {
          break;
        } else {
          ++loop_stats.pop_timeouts;
          placeholder_input = bootstrap_state.current_input_placeholder;
        }
      }

      if (placeholder_input && !bootstrap_state.should_encode_placeholder()) {
        ++loop_stats.gate_skipped;
        continue;
      }

      if (encode(frame_nr++, *session, packets, channel_data, frame_timestamp, capture_timestamp, host_processing_timestamp)) {
        BOOST_LOG(error) << "Could not encode video packet"sv;
        break;
      }
      ++loop_stats.encoded;

      if (placeholder_input) {
        bootstrap_state.placeholder_encoded = true;
      }

      session->request_normal_frame();

      // While streaming check to see if the mouse is present and enable Mouse Keys to force the cursor to appear
      // This is useful for KVM switch scenarios where mouse may disappear during streaming
      platf::enable_mouse_keys();
    }
    return encode_run_result_e::completed;
  }

  input::touch_port_t make_port(platf::display_t *display, const config_t &config) {
    float wd = display->width;
    float hd = display->height;

    float wt = config.width;
    float ht = config.height;

    auto scalar = std::fminf(wt / wd, ht / hd);

    // we initialize scalar_tpcoords and logical dimensions to default values in case they are not set (non-KMS)
    float scalar_tpcoords = 1.0f;
    int display_env_logical_width = 0;
    int display_env_logical_height = 0;
    if (display->logical_width > 0 && display->logical_height > 0 &&
        display->env_logical_width > 0 && display->env_logical_height > 0) {
      float lwd = display->logical_width;
      float lhd = display->logical_height;
      scalar_tpcoords = std::fminf(wd / lwd, hd / lhd);
      display_env_logical_width = display->env_logical_width;
      display_env_logical_height = display->env_logical_height;
    }

    auto w2 = scalar * wd;
    auto h2 = scalar * hd;

    auto offsetX = (config.width - w2) * 0.5f;
    auto offsetY = (config.height - h2) * 0.5f;

    input::touch_port_t result {
      {
        display->offset_x,
        display->offset_y,
        config.width,
        config.height,
        0,
        0,
        display->input_output_name,
      },
      display->env_width,
      display->env_height,
      offsetX,
      offsetY,
      1.0f / scalar,
      scalar_tpcoords,
      display_env_logical_width,
      display_env_logical_height
    };

    if (auto geometry = display->input_geometry_snapshot()) {
      input::geometry::apply_snapshot_to_port(result, *geometry);
    }
    return result;
  }

  void publish_touch_port(
    const safe::mail_raw_t::event_t<input::touch_port_t> &event,
    input::touch_port_t port
  ) {
    input::geometry::publish_monotonic_port(event, std::move(port));
  }

  void raise_touch_port_if_geometry_changed(
    const safe::mail_raw_t::event_t<input::touch_port_t> &event,
    platf::display_t *display,
    const config_t &config
  ) {
    input::geometry::publish_port_if_geometry_changed(event, make_port(display, config));
  }

  std::unique_ptr<platf::encode_device_t> make_encode_device(
    platf::display_t &disp,
    const encoder_t &encoder,
    const config_t &config) {
    std::unique_ptr<platf::encode_device_t> result;

    const bool display_is_hdr = disp.is_hdr();
    bool hdr_display = display_is_hdr;

    auto colorspace = colorspace_from_client_config(config, hdr_display);

    platf::pix_fmt_e pix_fmt;
    if (config.chromaSamplingType == 1) {
      // YUV 4:4:4
      if (!(encoder.flags & YUV444_SUPPORT)) {
        // Encoder can't support YUV 4:4:4 regardless of hardware capabilities
        return {};
      }
      pix_fmt = (colorspace.bit_depth == 10) ?
                  encoder.platform_formats->pix_fmt_yuv444_10bit :
                  encoder.platform_formats->pix_fmt_yuv444_8bit;
    } else {
      // YUV 4:2:0
      pix_fmt = (colorspace.bit_depth == 10) ?
                  encoder.platform_formats->pix_fmt_10bit :
                  encoder.platform_formats->pix_fmt_8bit;
    }

    {
      auto encoder_name = encoder.codec_from_config(config).name;

      BOOST_LOG(info) << "Creating encoder " << logging::bracket(encoder_name);

      auto color_coding = colorspace.colorspace == colorspace_e::bt2020    ? "HDR (Rec. 2020 + SMPTE 2084 PQ)" :
                          colorspace.colorspace == colorspace_e::rec601    ? "SDR (Rec. 601)" :
                          colorspace.colorspace == colorspace_e::rec709    ? "SDR (Rec. 709)" :
                          colorspace.colorspace == colorspace_e::bt2020sdr ? "SDR (Rec. 2020)" :
                                                                             "unknown";

      BOOST_LOG(info) << "Color coding: " << color_coding;
      BOOST_LOG(info) << "Color depth: " << colorspace.bit_depth << "-bit";
      BOOST_LOG(info) << "Color range: " << (colorspace.full_range ? "JPEG" : "MPEG");
    }

    if (dynamic_cast<const encoder_platform_formats_avcodec *>(encoder.platform_formats.get())) {
      result = disp.make_avcodec_encode_device(pix_fmt);
    } else if (dynamic_cast<const encoder_platform_formats_vt *>(encoder.platform_formats.get())) {
      result = disp.make_vt_encode_device(pix_fmt);
    }

    if (result) {
      result->colorspace = colorspace;
      result->rtx_hdr_active = config.rtx_hdr_active;

      // Resolve the stream's HDR metadata once, here, so every consumer (control-channel
      // HDR mode message, mastering-display SEI) reports the same values. Never query the
      // display while it reads SDR: on Windows get_hdr_metadata() succeeds unconditionally
      // and would return SDR-mode luminance, which clients like moonlight-xbox push straight
      // into the HDMI HDR InfoFrame.
      if (colorspace_is_hdr(colorspace)) {
        if (display_is_hdr && disp.get_hdr_metadata(result->hdr_metadata)) {
          result->hdr_metadata_valid = true;
        } else {
          BOOST_LOG(error) << "Couldn't get display hdr metadata when colorspace selection indicates it should have one";
        }
      }
    }

    return result;
  }

  std::optional<sync_session_t> make_synced_session(std::shared_ptr<platf::display_t> disp, const encoder_t &encoder, platf::img_t &img, sync_session_ctx_t &ctx) {
    sync_session_t encode_session;

    encode_session.ctx = &ctx;
    initialization_cancel_t initialization_cancelled = [&]() {
      return ctx.shutdown_event && ctx.shutdown_event->peek();
    };

    std::unique_ptr<platf::encode_device_t> encode_device;
    std::unique_ptr<encode_session_t> session;
    bool session_hdr_metadata_valid = false;
    SS_HDR_METADATA session_hdr_metadata {};
    {
      encode_device = make_encode_device(*disp, encoder, ctx.config);
      if (encode_device) {
        session_hdr_metadata_valid = encode_device->hdr_metadata_valid;
        session_hdr_metadata = encode_device->hdr_metadata;
      }
    }
    if (!encode_device && !session) return std::nullopt;

    // absolute mouse coordinates require that the dimensions of the screen are known
    publish_touch_port(ctx.touch_port_events, make_port(disp.get(), ctx.config));

    if (!session) {
      session = make_encode_session(
        disp.get(), encoder, ctx.config, img.width, img.height,
        std::move(encode_device));
    }
    if (!session) {
      return std::nullopt;
    }

    // Load the initial image to prepare for encoding
    if (session->convert(img)) {
      BOOST_LOG(error) << "Could not convert initial image"sv;
      return std::nullopt;
    }

    if (initialization_cancelled()) {
      destroy_encode_session_bounded(session, "cancelled encoder initialization"sv);
      return std::nullopt;
    }
    session->request_idr_frame();
    // Update client with our current HDR stream state
    hdr_info_t hdr_info = std::make_unique<hdr_info_raw_t>(false);
    if (session_hdr_metadata_valid) {
      hdr_info = std::make_unique<hdr_info_raw_t>(true, session_hdr_metadata);
    }
    raise_hdr_info_if_changed(ctx.hdr_events, ctx.last_hdr_info, std::move(hdr_info));

    encode_session.bootstrap.allow_placeholder_before_first_real = ctx.frame_nr <= 1;
    encode_session.session = std::move(session);

    return encode_session;
  }

  encode_e encode_run_sync(
    std::vector<std::unique_ptr<sync_session_ctx_t>> &synced_session_ctxs,
    encode_session_ctx_queue_t &encode_session_ctx_queue,
    std::vector<std::string> &display_names,
    int &display_p,
    std::uint64_t &switch_display_generation,
    std::optional<std::string> &pending_switch_output,
    private_capture_t &private_capture
  ) {
    const auto *enc_ptr = chosen_encoder;
    if (!enc_ptr) {
      BOOST_LOG(error) << "No encoder available for sync encoding"sv;
      return encode_e::error;
    }
    const auto &encoder = *enc_ptr;

    std::shared_ptr<platf::display_t> disp;

    auto switch_display_event = mail::man->event<int>(mail::switch_display);

    if (synced_session_ctxs.empty()) {
      auto ctx = encode_session_ctx_queue.pop();
      if (!ctx) {
        return encode_e::ok;
      }

      synced_session_ctxs.emplace_back(std::make_unique<sync_session_ctx_t>(std::move(*ctx)));
    }
    const auto manual_switch_selection =
      private_capture.output ? policy::capture_selection_e::exclusive_private :
      synced_session_ctxs.front()->config.capture_source == capture_source_e::active_output ?
        video::policy::capture_selection_e::process_preferred :
        video::policy::capture_selection_e::exact_output;

    std::size_t display_retry_failures = 0;
    while (encode_session_ctx_queue.running()) {
      // Admit queued peers before checking shutdown. A peer can disconnect
      // while the first session is still waiting for its capture display.
      while (auto pending_ctx = encode_session_ctx_queue.pop(0ms)) {
        synced_session_ctxs.emplace_back(std::make_unique<sync_session_ctx_t>(std::move(*pending_ctx)));
      }
      // Capture readiness may outlive the client. Release stopped sessions here
      // rather than waiting for a display before acknowledging their shutdown.
      std::erase_if(synced_session_ctxs, [](const auto &ctx) {
        if (!ctx->shutdown_event->peek()) {
          return false;
        }
        ctx->join_event->raise(true);
        return true;
      });
      if (synced_session_ctxs.empty()) {
        return encode_e::ok;
      }
      // Refresh display names since a display removal might have caused the reinitialization
      if (synced_session_ctxs.front()->config.capture_target_valid && !synced_session_ctxs.front()->config.capture_target_valid()) return encode_e::error;
      if (private_capture.output) {
        disp = private_capture.open(encoder.platform_formats->dev_type, synced_session_ctxs.front()->config, display_names, display_p,
                                    *switch_display_event, switch_display_generation, display_retry_failures);
        if (disp || !private_capture.wait_for_retry(display_retry_failures)) break;
        continue;
      }
      const auto exact_output = synced_session_ctxs.front()->config.capture_source == capture_source_e::exact_output;
      const auto required_output = exact_output ? synced_session_ctxs.front()->config.capture_output : std::nullopt;
      refresh_displays(encoder.platform_formats->dev_type, display_names, display_p, required_output, exact_output, policy::should_log_display_retry(display_retry_failures));

      const bool allow_process_display_preference = video::policy::may_apply_process_display_preference(
        synced_session_ctxs.front()->config.capture_source == capture_source_e::active_output ?
          video::policy::capture_selection_e::process_preferred :
          video::policy::capture_selection_e::exact_output
      );
      if (!ensure_virtual_display_ready(display_names, display_p, allow_process_display_preference)) {
        wait_before_display_retry(display_retry_failures);
        continue;
      }

      // Process any pending display switch with the new list of displays.
      // Negative values mean "reinit only; keep display selection logic intact".
      if (auto requested = switch_display_event->view_if_newer(switch_display_generation)) {
        pending_switch_output = video::policy::select_manual_display_output(
          manual_switch_selection,
          *requested,
          display_names
        );
      }
      if (pending_switch_output) {
        if (auto requested_index = video::policy::resolve_display_output(*pending_switch_output, display_names)) {
          display_p = *requested_index;
        }
        pending_switch_output.reset();
      }

      // reset_display() will sleep between retries
      reset_display(disp, encoder.platform_formats->dev_type, display_names[display_p], synced_session_ctxs.front()->config);
      if (disp) {
        break;
      }
      wait_before_display_retry(display_retry_failures);
    }

    if (!disp) {
      return encode_e::error;
    }
    const bool event_driven_capture = disp->is_event_driven_capture();

    auto img = disp->alloc_img();
    if (!img || disp->dummy_img(img.get())) {
      return encode_e::error;
    }

    std::vector<sync_session_t> synced_sessions;
    for (auto &ctx : synced_session_ctxs) {
      auto synced_session = make_synced_session(disp, encoder, *img, *ctx);
      if (!synced_session) {
        return encode_e::error;
      }

      synced_sessions.emplace_back(std::move(*synced_session));
    }

    const auto bootstrap_image = img;
    auto ec = platf::capture_e::ok;
    while (encode_session_ctx_queue.running()) {
      auto push_captured_image_callback = [&](std::shared_ptr<platf::img_t> &&img, bool frame_captured) -> bool {
        if (frame_captured && !img) {
          BOOST_LOG(error) << "Capture backend reported a frame without an image"sv;
          ec = platf::capture_e::error;
          return false;
        }

        if (!frame_captured && !img) img = bootstrap_image;
        if (event_driven_capture && !frame_captured && encode_session_ctx_queue.peek()) {
          disp->request_refresh();
        }

        while (!event_driven_capture || frame_captured) {
          auto encode_session_ctx = encode_session_ctx_queue.pop(0ms);
          if (!encode_session_ctx) break;

          synced_session_ctxs.emplace_back(std::make_unique<sync_session_ctx_t>(std::move(*encode_session_ctx)));

          auto encode_session = make_synced_session(disp, encoder, *img, *synced_session_ctxs.back());
          if (!encode_session) {
            ec = platf::capture_e::error;
            return false;
          }

          synced_sessions.emplace_back(std::move(*encode_session));
        }

        KITTY_WHILE_LOOP(auto pos = std::begin(synced_sessions), pos != std::end(synced_sessions), {
          auto ctx = pos->ctx;
          raise_touch_port_if_geometry_changed(ctx->touch_port_events, disp.get(), ctx->config);
          if (ctx->shutdown_event->peek()) {
            // Let waiting thread know it can delete shutdown_event
            ctx->join_event->raise(true);

            pos = synced_sessions.erase(pos);
            synced_session_ctxs.erase(std::find_if(std::begin(synced_session_ctxs), std::end(synced_session_ctxs), [&ctx_p = ctx](auto &ctx) {
              return ctx.get() == ctx_p;
            }));

            if (synced_sessions.empty()) {
              if (!event_driven_capture) {
                return false;
              }
              if (!encode_session_ctx_queue.wait_for_data(50ms)) {
                return false;
              }
              disp->request_refresh();
            }

            continue;
          }

          bool idr_requested = false;
          if (ctx->idr_events->peek()) {
            idr_requested = true;
            pos->session->request_idr_frame();
            ctx->idr_events->pop();
          }
          if (ctx->bitrate_events->peek()) {
            // Coalesce rapid ABR updates to the latest requested value.
            std::optional<int> latest_bitrate;
            while (ctx->bitrate_events->peek()) {
              if (auto new_bitrate = ctx->bitrate_events->pop(0ms)) {
                latest_bitrate = *new_bitrate;
              }
            }
            if (latest_bitrate) {
              ctx->config.bitrate = *latest_bitrate;
              ctx->config.client_requested_bitrate = *latest_bitrate;
              if (pos->session->set_bitrate(*latest_bitrate)) {
                BOOST_LOG(info) << "Applied runtime bitrate "sv << *latest_bitrate << " kbps (live, sync)"sv;
              } else {
                // avcodec encoder: rebuild synced sessions from their (now-updated) ctx config.
                BOOST_LOG(info) << "Rebuilding encoder to apply runtime bitrate "sv << *latest_bitrate << " kbps (sync)"sv;
                ec = platf::capture_e::reinit;
                return false;
              }
            }
          }

          std::optional<std::chrono::steady_clock::time_point> frame_timestamp;
          std::optional<std::chrono::steady_clock::time_point> capture_timestamp;
          std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp;
          bool placeholder_input = pos->bootstrap.current_input_placeholder;

          if (frame_captured) {
            placeholder_input = is_placeholder_capture_image(*img);
            if (!placeholder_input && pos->bootstrap.current_input_placeholder) {
              pos->session->request_idr_frame();
            }

            if (!placeholder_input) {
              capture_timestamp = img->frame_timestamp;
              host_processing_timestamp = img->host_processing_timestamp;
            }

            if (pos->session->convert(*img)) {
              BOOST_LOG(error) << "Could not convert image"sv;
              ctx->shutdown_event->raise(true);

              continue;
            }

            // Direct WGC input: encode the frame the conversion actually read, and
            // skip pixels this session already sent rather than repeating them.
            const auto converted = policy::resolve_converted_input(pos->session->converted_frame(), capture_timestamp, host_processing_timestamp);
            if (!converted.encode && !policy::retry_idr_after_repeat(converted, idr_requested)) {
              ++pos;
              continue;
            }
            // Otherwise a requested keyframe is not delayed behind the repeat: the last
            // input is encoded as the IDR now, unstamped like the no-new-frame path.

            pos->bootstrap.current_input_placeholder = placeholder_input;

            if (!placeholder_input) {
              pos->bootstrap.real_frame_seen = true;
              capture_timestamp = converted.frame_timestamp;
              host_processing_timestamp = converted.host_processing_timestamp;
              frame_timestamp = capture_timestamp;
            }
          } else {
            placeholder_input = pos->bootstrap.current_input_placeholder;
          }

          if (placeholder_input && !pos->bootstrap.should_encode_placeholder()) {
            ++pos;
            continue;
          }

          if (encode(ctx->frame_nr++, *pos->session, ctx->packets, ctx->channel_data, frame_timestamp, capture_timestamp, host_processing_timestamp)) {
            BOOST_LOG(error) << "Could not encode video packet"sv;
            ctx->shutdown_event->raise(true);

            continue;
          }

          if (placeholder_input) {
            pos->bootstrap.placeholder_encoded = true;
          }

          pos->session->request_normal_frame();

          ++pos;
        })

        if (auto requested = switch_display_event->view_if_newer(switch_display_generation)) {
          pending_switch_output = private_capture.select_switch(
            encoder.platform_formats->dev_type, manual_switch_selection, *requested, display_names
          );
          if (*requested < 0 || pending_switch_output) {
            ec = platf::capture_e::reinit;
            return false;
          }
        }

        if (!encode_session_ctx_queue.running()) {
          return false;
        }

        return true;
      };

      auto pull_free_image_callback = [&img](std::shared_ptr<platf::img_t> &img_out) -> bool {
        img_out = img;
        img_out->frame_timestamp.reset();
        img_out->host_processing_timestamp.reset();
        img_out->capture_pacing_timestamp.reset();
        return true;
      };

      auto status = disp->capture(push_captured_image_callback, pull_free_image_callback, &display_cursor);
      // capture() terminalizes this display's geometry before returning. Make
      // the terminal mapping visible to every active synchronous session before
      // tearing down their encoder state or returning to the caller.
      for (auto &ctx : synced_session_ctxs) {
        raise_touch_port_if_geometry_changed(ctx->touch_port_events, disp.get(), ctx->config);
      }
      if (status == platf::capture_e::reinit && ec == platf::capture_e::ok) {
        // Synchronous encoders share this thread, so destroying their sessions
        // is the equivalent of the async worker's display-reference barrier.
        synced_sessions.clear();
        if (disp->commit_pending_capture_metadata()) {
          for (auto &ctx : synced_session_ctxs) {
            auto session = make_synced_session(disp, encoder, *img, *ctx);
            if (!session) return encode_e::error;
            synced_sessions.emplace_back(std::move(*session));
          }
          continue;
        }
      }
      switch (status) {
        case platf::capture_e::reinit:
        case platf::capture_e::error:
        case platf::capture_e::ok:
        case platf::capture_e::timeout:
        case platf::capture_e::interrupted:
          return ec != platf::capture_e::ok ? ec : status;
      }
    }

    return encode_e::ok;
  }

  void captureThreadSync() {
    auto ref = capture_thread_sync.ref();

    std::vector<std::unique_ptr<sync_session_ctx_t>> synced_session_ctxs;

    auto &ctx = ref->encode_session_ctx_queue;
    auto lg = util::fail_guard([&]() {
      ctx.stop();

      for (auto &ctx : synced_session_ctxs) {
        ctx->shutdown_event->raise(true);
        ctx->join_event->raise(true);
      }

      for (auto &ctx : ctx.unsafe()) {
        ctx.shutdown_event->raise(true);
        ctx.join_event->raise(true);
      }
    });

    // Encoding and capture take place on this thread. Late frames here turn into
    // late hand-offs to the broadcast thread, producing the burst-then-idle pattern
    // the send pacer is meant to absorb. Runs at critical (THREAD_PRIORITY_HIGHEST /
    // nice -15, not a realtime class) — the same level the async capture thread uses.
    platf::set_thread_name("video::capture_sync");
    platf::adjust_thread_priority(platf::thread_priority_e::critical);

    std::vector<std::string> display_names;
    int display_p = -1;
    auto switch_display_event = mail::man->event<int>(mail::switch_display);
    std::uint64_t switch_display_generation {switch_display_event->generation()};
    std::optional<std::string> pending_switch_output;
    private_capture_t private_capture {capture_source_e::active_output, [&] {
      return ctx.running() && (ctx.peek() || std::ranges::any_of(synced_session_ctxs, [](const auto &session) {
        return !session->shutdown_event->peek();
      }));
    }};
    while (encode_run_sync(
             synced_session_ctxs,
             ctx,
             display_names,
             display_p,
             switch_display_generation,
             pending_switch_output,
             private_capture
           ) == encode_e::reinit) {}
  }

  /**
   * @brief Stream colorspace and HDR info for a PyroWave session.
   *
   * Shares the source state and metadata lifetime of codec streams.
   * Synthesized HDR uses SDR capture and session-owned HDR10 metadata.
   */
  sunshine_colorspace_t pyrowave_session_colorspace(platf::display_t &disp, const config_t &config, hdr_info_t &hdr_info) {
    const bool display_is_hdr = disp.is_hdr();
    bool hdr_display = display_is_hdr || config.rtx_hdr_active;

    const auto colorspace = colorspace_from_client_config(config, hdr_display);

    hdr_info = std::make_unique<hdr_info_raw_t>(false);
    if (colorspace_is_hdr(colorspace)) {
      SS_HDR_METADATA metadata {};
      if (display_is_hdr && disp.get_hdr_metadata(metadata)) {
        hdr_info = std::make_unique<hdr_info_raw_t>(true, metadata);
      } else {
        BOOST_LOG(error) << "Couldn't get display hdr metadata when colorspace selection indicates it should have one";
      }
    }

    const auto color_coding = colorspace.colorspace == colorspace_e::bt2020    ? "HDR (Rec. 2020 + SMPTE 2084 PQ)" :
                              colorspace.colorspace == colorspace_e::rec601    ? "SDR (Rec. 601)" :
                              colorspace.colorspace == colorspace_e::rec709    ? "SDR (Rec. 709)" :
                              colorspace.colorspace == colorspace_e::bt2020sdr ? "SDR (Rec. 2020)" :
                                                                                 "unknown";
    BOOST_LOG(info) << "Creating encoder [pyrowave]";
    BOOST_LOG(info) << "Color coding: " << color_coding;
    BOOST_LOG(info) << "Color depth: " << colorspace.bit_depth << "-bit";
    BOOST_LOG(info) << "Color range: " << (colorspace.full_range ? "JPEG" : "MPEG");
    return colorspace;
  }

  /**
   * @brief Encode loop of a PyroWave session (docs/pyrowave-protocol.md).
   *
   * PyroWave bypasses encoder_t: every frame is intra-coded, so IDR requests and
   * reference frame invalidation need no action, and a bitrate change only moves the
   * per-frame byte budget. When no new capture arrives within the minimum-FPS
   * interval (by default a fifth of the stream rate), the last image is encoded again.
   *
   * @return true when the capture side is reinitializing and the session should
   *         continue with the new display; false when the stream is over or the
   *         encoder failed.
   */
  bool encode_run_pyrowave(
    int &frame_nr,
    safe::mail_t mail,
    img_event_t images,
    config_t &config,
    int maximum_wire_kbps,
    int audio_control_reserve_kbps,
    std::shared_ptr<platf::display_t> disp,
    const sunshine_colorspace_t &colorspace,
    safe::signal_t &reinit_event,
    void *channel_data,
    hdr_info_t pending_hdr_info,
    std::optional<hdr_info_raw_t> &last_hdr_info
  ) {
    pyrowave::host::session_params_t params;
    params.width = config.width;
    params.height = config.height;
    params.yuv444 = config.chromaSamplingType == 1;
    params.colorspace = colorspace;
    params.rtx_hdr = config.rtx_hdr_active;
    params.framerate = config.framerate;
    params.bitrate_kbps = config.bitrate;
    params.framing = config.pyrowave_framing;
    params.packetsize = config.packetsize;
    params.frame_header_bytes = config.pyrowave_frame_header_bytes;
    params.critical_fec_percentage = config::stream.pyrowave_critical_fec_percentage;
    params.min_parity_shards = config.pyrowave_min_parity_shards;
    params.critical_fec = params.critical_fec_percentage > 0;

    auto encoder = pyrowave::host::make_encoder(params, disp);
    if (!encoder) {
      BOOST_LOG(error) << "PyroWave: could not create the encoder for "sv << config.width << 'x' << config.height;
      return false;
    }
    // Serialize GPU device destruction with the other encoders' teardown.
    auto destroy_encoder = util::fail_guard([&encoder]() {
      std::lock_guard lg {encode_session_teardown_mutex};
      encoder.reset();
    });

    // Independent frames recover from packet loss on the next submission. Default
    // to the negotiated cadence. With record FEC, image size stays bounded by
    // that cadence's allowance and slower submissions leave room for parity.
    const double minimum_fps_target = (config::video.minimum_fps_target > 0.0) ?
                                        std::min(config::video.minimum_fps_target, double(config.framerate)) :
                                        double(config.framerate);
    const std::chrono::duration<double, std::milli> max_frametime {1000.0 / minimum_fps_target};

    auto shutdown_event = mail->event<bool>(mail::shutdown);
    auto touch_port_event = mail->event<input::touch_port_t>(mail::touch_port);
    auto packets = mail::man->queue<packet_t>(mail::video_packets);
    auto idr_events = mail->event<bool>(mail::idr);
    auto hdr_event = mail->event<hdr_info_t>(mail::hdr);
    auto invalidate_ref_frames_events = mail->event<std::pair<int64_t, int64_t>>(mail::invalidate_ref_frames);
    auto bitrate_events = mail->event<int>(mail::dynamic_bitrate);

    // Encoded until the first capture arrives, so the client sees the stream come up.
    std::shared_ptr<platf::img_t> last_img = disp->alloc_img();
    if (!last_img || disp->dummy_img(last_img.get())) {
      BOOST_LOG(error) << "PyroWave: could not allocate the initial frame"sv;
      return false;
    }

    std::vector<std::uint8_t> frame;
    std::size_t critical_bytes = 0;
    pyrowave::policy::detail_fec_controller_t detail_fec_controller(config.framerate);
    while (true) {
      raise_touch_port_if_geometry_changed(touch_port_event, disp.get(), config);
      // Capture can change before the first encoded packet too.
      const bool reinit_pending = reinit_event.peek();
      if (shutdown_event->peek() || !images->running() || reinit_pending) {
        return reinit_pending && !shutdown_event->peek() && images->running();
      }

      std::optional<int> latest_bitrate;
      while (bitrate_events->peek()) {
        if (auto new_bitrate = bitrate_events->pop(0ms)) {
          latest_bitrate = *new_bitrate;
        }
      }
      if (latest_bitrate) {
        config.client_requested_bitrate = std::clamp(*latest_bitrate, 0, maximum_wire_kbps);
        config.bitrate = std::max(0, config.client_requested_bitrate - audio_control_reserve_kbps);
        encoder->set_bitrate(config.bitrate);
      }
      if (idr_events->peek()) idr_events->pop();
      if (invalidate_ref_frames_events->peek()) invalidate_ref_frames_events->pop();


      std::optional<std::chrono::steady_clock::time_point> frame_timestamp;
      std::optional<std::chrono::steady_clock::time_point> host_processing_timestamp;
      if (auto img = images->pop(max_frametime)) {
        if (!is_placeholder_capture_image(*img)) {
          frame_timestamp = img->frame_timestamp;
          host_processing_timestamp = img->host_processing_timestamp;
        }
        last_img = std::move(img);
      } else if (!images->running()) {
        return false;
      }
      raise_touch_port_if_geometry_changed(touch_port_event, disp.get(), config);

      const auto submitted_at = std::chrono::steady_clock::now();
      encoder->on_frame(submitted_at);
      const int result = encoder->encode(*last_img, frame, critical_bytes);
      if (result < 0) {
        BOOST_LOG(error) << "PyroWave: encoding failed; ending the video stream"sv;
        return false;
      }
      if (result > 0) {
        continue;
      }

      if (pending_hdr_info) raise_hdr_info_if_changed(hdr_event, last_hdr_info, std::move(pending_hdr_info));
      // Every PyroWave frame is intra-coded; refreshed metadata precedes it.

      const auto detail_fec = params.critical_fec && params.framing == pyrowave::policy::framing_e::records ?
                                detail_fec_controller.observe(frame, submitted_at, config.bitrate) :
                                pyrowave::policy::detail_fec_t {};
      auto packet = std::make_unique<packet_raw_generic>(std::move(frame), frame_nr++, true);
      frame = {};
      packet->channel_data = channel_data;
      packet->pyrowave_critical_bytes = critical_bytes;
      packet->pyrowave_detail_fec_percentage = detail_fec.percentage;
      packet->pyrowave_frame_wire_budget = detail_fec.frame_wire_budget;
      packet->frame_timestamp = frame_timestamp;
      packet->host_processing_timestamp = host_processing_timestamp;
      packet->packet_enqueue_timestamp = std::chrono::steady_clock::now();
      // Replace this session's pending frame when sending falls behind, without
      // discarding frames belonging to other sessions.
      packets->raise_latest(std::move(packet), [channel_data](const packet_t &pending) {
        return pending->channel_data == channel_data;
      });

      // While streaming check to see if the mouse is present and enable Mouse Keys to force the cursor to appear
      // This is useful for KVM switch scenarios where mouse may disappear during streaming
      platf::enable_mouse_keys();
    }
  }

  void capture_async(
    safe::mail_t mail,
    config_t &config,
    void *channel_data
  ) {
    auto shutdown_event = mail->event<bool>(mail::shutdown);
    auto touch_port_event = mail->event<input::touch_port_t>(mail::touch_port);

    auto images = std::make_shared<img_event_t::element_type>();
    // DXGI allows only one duplication per process/output. Normal mirror
    // clients must share that producer, including WGC's secure-desktop fallback.
    // Exact Remote Monitor outputs and synthetic Input stay session-local.
    capture_source_lease_t source {
      config.capture_source,
      capture_thread_async,
      start_capture_async,
      end_capture_async
    };
    if (!source.get()) {
      return;
    }
    auto &source_ctx = *source.get();
    auto lg = util::fail_guard([&]() {
      images->stop();
      shutdown_event->raise(true);
    });

    if (!source_ctx.capture_ctx_queue->try_raise(capture_ctx_t {images, config, touch_port_event})) {
      BOOST_LOG(error) << "Shared capture session queue is full or stopped; rejecting the session."sv;
      return;
    }

    // Retain the link ceiling and original overhead across encoder reinitialization.
    const int initial_wire_kbps = config.client_requested_bitrate > 0 ? config.client_requested_bitrate : config.bitrate;
    const int audio_control_reserve_kbps = std::max(0, initial_wire_kbps - config.bitrate);
    const int maximum_wire_kbps = config.pyrowave_link_bitrate_limit_kbps > 0 ?
                                  config.pyrowave_link_bitrate_limit_kbps : std::numeric_limits<int>::max();

    if (!source_ctx.capture_ctx_queue->running()) {
      return;
    }

    int frame_nr = 1;

    // Suppress duplicate client HDR messages across capture reinitialization.
    std::optional<hdr_info_raw_t> last_hdr_info;
    rtx_hdr_metadata_refresh_state_t rtx_hdr_metadata_refresh;

    auto hdr_event = mail->event<hdr_info_t>(mail::hdr);

    // Encoding takes place on this thread (async-capture mode; capture lives in
    // capture_thread_async at critical already). Match it so neither half of the
    // pipeline waits on the other for a scheduler quantum. Critical is
    // THREAD_PRIORITY_HIGHEST / nice -15, not a realtime class.
    platf::adjust_thread_priority(platf::thread_priority_e::critical);

    while (!shutdown_event->peek() && images->running()) {
      // Wait for the main capture event when the display is being reinitialized
      if (source_ctx.reinit_event.peek()) {
        std::this_thread::sleep_for(20ms);
        continue;
      }
      // Wait for the display to be ready
      std::shared_ptr<platf::display_t> display;
      {
        auto lg = source_ctx.display_wp.lock();
        if (source_ctx.display_wp->expired()) {
          continue;
        }

        display = source_ctx.display_wp->lock();
      }

      if (config.videoFormat == 3) {
        hdr_info_t hdr_info;
        const auto colorspace = pyrowave_session_colorspace(*display, config, hdr_info);

        // absolute mouse coordinates require that the dimensions of the screen are known
        publish_touch_port(touch_port_event, make_port(display.get(), config));
        if (!encode_run_pyrowave(frame_nr, mail, images, config, maximum_wire_kbps, audio_control_reserve_kbps,
                                display, colorspace, source_ctx.reinit_event, channel_data, std::move(hdr_info), last_hdr_info)) {
          // Shutdown, or an encoder failure: end the session either way.
          return;
        }
        continue;
      }

      auto *enc_ptr = chosen_encoder;
      if (!enc_ptr) {
        BOOST_LOG(error) << "No encoder available for async capture"sv;
        return;
      }
      auto &encoder = *enc_ptr;
      initialization_cancel_t initialization_cancelled = [&]() {
        return shutdown_event->peek() || source_ctx.reinit_event.peek() || !images->running();
      };

      std::unique_ptr<platf::encode_device_t> encode_device;
      std::unique_ptr<encode_session_t> prepared_session;
      bool session_hdr_metadata_valid = false;
      SS_HDR_METADATA session_hdr_metadata {};
      {
        encode_device = make_encode_device(*display, encoder, config);
        if (encode_device) {
          session_hdr_metadata_valid = encode_device->hdr_metadata_valid;
          session_hdr_metadata = encode_device->hdr_metadata;
        }
      }
      if (!encode_device && !prepared_session) {
        return;
      }
      auto &session_encoder = *enc_ptr;

      // absolute mouse coordinates require that the dimensions of the screen are known
      publish_touch_port(touch_port_event, make_port(display.get(), config));

      hdr_info_t pending_hdr_info = std::make_unique<hdr_info_raw_t>(false);
      if (session_hdr_metadata_valid) pending_hdr_info = std::make_unique<hdr_info_raw_t>(true, session_hdr_metadata);
      const auto encode_result = encode_run(
        frame_nr,
        mail,
        images,
        config,
        display,
        std::move(encode_device),
        std::move(prepared_session),
        source_ctx.reinit_event,
        session_encoder,
        std::move(pending_hdr_info),
        channel_data,
        initialization_cancelled,
        last_hdr_info,
        rtx_hdr_metadata_refresh
      );
      if (encode_result == encode_run_result_e::initialization_failed) {
        continue;
      }
    }
  }

  void capture(
    safe::mail_t mail,
    config_t config,
    void *channel_data
  ) {
    // Snapshot the encoder pointer to avoid races with concurrent probe_encoders() calls
    auto *encoder = chosen_encoder;
    if (!encoder) {
      BOOST_LOG(error) << "No encoder available for capture"sv;
      return;
    }

    auto idr_events = mail->event<bool>(mail::idr);

    idr_events->raise(true);
    // PyroWave sessions always run on the async path (see encode_run_pyrowave).
    if ((encoder->flags & PARALLEL_ENCODING) || config.capture_source != capture_source_e::active_output ||
        config.videoFormat == 3) {
      capture_async(std::move(mail), config, channel_data);
    } else {
      safe::signal_t join_event;
      auto ref = capture_thread_sync.ref();
      auto shutdown_event = mail->event<bool>(mail::shutdown);
      sync_session_ctx_t session_ctx {
        &join_event,
        shutdown_event,
        mail::man->queue<packet_t>(mail::video_packets),
        std::move(idr_events),
        mail->event<hdr_info_t>(mail::hdr),
        mail->event<input::touch_port_t>(mail::touch_port),
        mail->event<int>(mail::dynamic_bitrate),
        config,
        1,
        channel_data,
      };
      if (!video::policy::try_admit_capture_session(
            ref->encode_session_ctx_queue,
            std::move(session_ctx),
            *shutdown_event,
            join_event
          )) {
        BOOST_LOG(error) << "Shared capture session queue is full or stopped; rejecting the session."sv;
        return;
      }

      // Wait for join signal
      join_event.view();
    }
  }

  enum validate_flag_e {
    VUI_PARAMS = 0x01,  ///< VUI parameters
  };

  int validate_config(
    std::shared_ptr<platf::display_t> disp,
    const encoder_t &encoder,
    const config_t &config,
    safe::signal_t *shutdown,
    const encoder_t::codec_flags_t &probe_flags
  ) {
    const int max_attempts = config.videoFormat >= 1 ? 3 : 1;  // HEVC/AV1 can fail transiently during probing
    const auto probe_timeout = std::chrono::seconds {60};
    const int max_probe_submissions = 256;
    const auto probe_start = std::chrono::steady_clock::now();
    const auto probe_deadline = probe_start + probe_timeout;
    const auto codec_name = [&]() -> std::string_view {
      switch (config.videoFormat) {
        case 0:
          return "H.264"sv;
        case 1:
          return "HEVC"sv;
        case 2:
          return "AV1"sv;
        default:
          return "codec"sv;
      }
    }();

    for (int attempt = 1; attempt <= max_attempts; ++attempt) {
      if (shutdown && shutdown->peek()) {
        return -1;
      }
      auto validate_once = [&]() -> util::optional_t<int> {
        std::unique_ptr<encode_session_t> session;
        {
          auto encode_device = make_encode_device(*disp, encoder, config);
          if (encode_device && !(shutdown && shutdown->peek())) {
            session = make_encode_session(
              disp.get(), encoder, config, disp->width, disp->height,
              std::move(encode_device), probe_flags);
          }
        }
        if (!session) {
          return util::false_v<util::optional_t<int>>;
        }
        auto bounded_probe_teardown = util::fail_guard([&]() {
          if (encoder.flags & OWNER_THREAD_TEARDOWN) {
            // Apply the same context ownership rule during probes and live capture.
            std::lock_guard lock {encode_session_teardown_mutex};
            session.reset();
            return;
          }
          destroy_encode_session_bounded(session, "probe"sv);
        });

        if (shutdown && shutdown->peek()) {
          return util::false_v<util::optional_t<int>>;
        }

        auto probe_img = disp->alloc_img();
        if (!probe_img || disp->dummy_img(probe_img.get()) || session->convert(*probe_img)) {
          return util::false_v<util::optional_t<int>>;
        }

        session->request_idr_frame();

        // Use a probe-local mail/queue to avoid stale packets from previous encoder sessions.
        auto probe_mail = std::make_shared<safe::mail_raw_t>();
        auto packets = probe_mail->queue<packet_t>(mail::video_packets);

        // Bound the whole codec probe by both submissions and wall time. The deadline
        // is shared by HEVC/AV1 retries below.
        for (int probe_attempts = 0; !packets->peek(); ++probe_attempts) {
          if (shutdown && shutdown->peek()) {
            return util::false_v<util::optional_t<int>>;
          }
          const auto now = std::chrono::steady_clock::now();
          if (probe_attempts >= max_probe_submissions || now >= probe_deadline) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - probe_start);
            BOOST_LOG(error) << "Encoder probe produced no packet after "sv << probe_attempts
                             << " submissions in " << elapsed.count() << "ms; treating "sv
                             << codec_name << " as unsupported."sv;
            return util::false_v<util::optional_t<int>>;
          }

          // Every submitted surface needs a unique PTS. Reusing frame index 1 for
          // hundreds of probe submissions violates the normal encoder contract and
          // makes delayed/catch-up output indistinguishable from a duplicate frame.
          const auto probe_frame_index = static_cast<int64_t>(probe_attempts) + 1;
          if (encode(probe_frame_index, *session, packets, nullptr, {}, {}, {})) {
            return util::false_v<util::optional_t<int>>;
          }
        }

        auto packet = packets->pop();
        if (!packet->is_idr()) {
          BOOST_LOG(error) << "First packet type is not an IDR frame"sv;
          return util::false_v<util::optional_t<int>>;
        }

        int flag = 0;

        // This check only applies for H.264 and HEVC
        if (config.videoFormat <= 1) {
          if (auto packet_avcodec = dynamic_cast<packet_raw_avcodec *>(packet.get())) {
            if (cbs::validate_sps(packet_avcodec->av_packet, config.videoFormat ? AV_CODEC_ID_H265 : AV_CODEC_ID_H264)) {
              flag |= VUI_PARAMS;
            }
          } else {
            // Don't check it for non-avcodec encoders.
            flag |= VUI_PARAMS;
          }
        }

        return flag;
      };

      auto result = validate_once();
      if (shutdown && shutdown->peek()) {
        return -1;
      }
      if (result) {
        return *result;
      }

      if (attempt < max_attempts) {
        BOOST_LOG(debug) << "Encoder probe: failed to validate "sv << codec_name << " config (attempt "sv
                         << attempt << "/" << max_attempts << "), retrying."sv;
        std::this_thread::sleep_for(std::chrono::milliseconds {50});
      } else {
        break;
      }
    }

    return -1;
  }

  // Codec validation needs tentative flags in the encoder-opening code.
  // Keep them private until validation ends.
  struct encoder_probe_flags_t {
    encoder_t::codec_flags_t h264, hevc, av1;

    const encoder_t::codec_flags_t &for_codec(const int format) const {
      switch (format) {
        case 1:
          return hevc;
        case 2:
          return av1;
        default:
          return h264;
      }
    }

    void publish(encoder_t &encoder) const {
      encoder.h264.capabilities.store(h264.to_ulong(), std::memory_order_relaxed);
      encoder.hevc.capabilities.store(hevc.to_ulong(), std::memory_order_relaxed);
      encoder.av1.capabilities.store(av1.to_ulong(), std::memory_order_relaxed);
    }
  };

  bool validate_encoder(
    const encoder_t &encoder,
    const bool expect_failure,
    const std::optional<platf::adapter_id_t> &required_adapter,
    std::optional<platf::adapter_id_t> *actual_adapter,
    const std::string &probe_display_name,
    const int hevc_mode,
    const int av1_mode,
    safe::signal_t *shutdown,
    encoder_probe_flags_t &flags
  ) {
    const auto cancelled = [shutdown]() { return shutdown && shutdown->peek(); };
    if (cancelled()) {
      return false;
    }
    if (actual_adapter) {
      actual_adapter->reset();
    }
    std::shared_ptr<platf::display_t> disp;

    BOOST_LOG(info) << "Trying encoder ["sv << encoder.name << ']';
    auto fg = util::fail_guard([&]() {
      if (!cancelled()) {
        BOOST_LOG(info) << "Encoder ["sv << encoder.name << "] failed"sv;
      }
    });

    auto test_hevc = hevc_mode >= 2 || (hevc_mode == 0 && !(encoder.flags & H264_ONLY));
    auto test_av1 = av1_mode >= 2 || (av1_mode == 0 && !(encoder.flags & H264_ONLY));

    flags.h264.set();
    flags.hevc.set();
    flags.av1.set();

    auto clear_capabilities = [&]() {
      flags.h264.reset();
      flags.hevc.reset();
      flags.av1.reset();
    };

    const auto validate_probe_config = [&](const config_t &config) {
      return validate_config(disp, encoder, config, shutdown, flags.for_codec(config.videoFormat));
    };

    const auto reset_probe_display = [&](const config_t &probe_config) {
      if (cancelled()) {
        disp.reset();
        return;
      }
      {
        reset_display(
          disp,
          encoder.platform_formats->dev_type,
          probe_display_name,
          probe_config,
          required_adapter
        );
      }
    };

    // First, test encoder viability
    config_t config_max_ref_frames {1920, 1080, 60, 6000, 1000, 1, 1, 1, 0, 0, 0};
    config_t config_autoselect {1920, 1080, 60, 6000, 1000, 1, 0, 1, 0, 0, 0};

    // The capability cache stores values, never a live GPU device. Keep the
    // probe source local to this validation so success, failure, and exceptions
    // all release it, even when the caller is a long-lived startup/worker thread.
    // All codec/ref-frame checks below still share this source until HDR needs
    // a different format.
    reset_probe_display(config_autoselect);

    if (!disp || cancelled()) {
      clear_capabilities();
      return false;
    }
    const auto initial_probe_adapter = disp->capture_adapter_id();
    if (required_adapter && (!initial_probe_adapter || *initial_probe_adapter != *required_adapter)) {
      clear_capabilities();
      BOOST_LOG(error)
        << "Encoder probe display did not initialize on its required adapter; refusing cross-adapter validation.";
      return false;
    }
    if (!disp->is_codec_supported(encoder.h264.name, config_autoselect)) {
      fg.disable();
      clear_capabilities();
      BOOST_LOG(info) << "Encoder ["sv << encoder.name << "] is not supported on this GPU"sv;
      return false;
    }

    // If we're expecting failure, use the autoselect ref config first since that will always succeed
    // if the encoder is available.
    auto max_ref_frames_h264 = expect_failure ? -1 : validate_probe_config(config_max_ref_frames);
    auto autoselect_h264 = max_ref_frames_h264 >= 0 ? max_ref_frames_h264 : validate_probe_config(config_autoselect);
    if (cancelled()) {
      return false;
    }
    if (autoselect_h264 < 0) {
      clear_capabilities();
      BOOST_LOG(warning) << "Encoder ["sv << encoder.name
                         << "] failed H.264 validation before HEVC/AV1 capability probing completed; higher codec support is unknown"sv;
      return false;
    } else if (expect_failure) {
      // We expected failure, but actually succeeded. Do the max_ref_frames probe we skipped.
      max_ref_frames_h264 = validate_probe_config(config_max_ref_frames);
    }

    std::vector<std::pair<validate_flag_e, encoder_t::flag_e>> packet_deficiencies {
      {VUI_PARAMS, encoder_t::VUI_PARAMETERS},
    };

    for (auto [validate_flag, encoder_flag] : packet_deficiencies) {
      flags.h264[encoder_flag] = (max_ref_frames_h264 & validate_flag && autoselect_h264 & validate_flag);
    }

    flags.h264[encoder_t::REF_FRAMES_RESTRICT] = max_ref_frames_h264 >= 0;
    flags.h264[encoder_t::PASSED] = true;

    if (cancelled()) {
      return false;
    }
    if (test_hevc) {
      config_max_ref_frames.videoFormat = 1;
      config_autoselect.videoFormat = 1;

      if (disp->is_codec_supported(encoder.hevc.name, config_autoselect)) {
        auto max_ref_frames_hevc = validate_probe_config(config_max_ref_frames);

        // If H.264 succeeded with max ref frames specified, assume that we can count on
        // HEVC to also succeed with max ref frames specified if HEVC is supported.
        auto autoselect_hevc = (max_ref_frames_hevc >= 0 || max_ref_frames_h264 >= 0) ?
                                 max_ref_frames_hevc :
                                 validate_probe_config(config_autoselect);

        for (auto [validate_flag, encoder_flag] : packet_deficiencies) {
          flags.hevc[encoder_flag] = (max_ref_frames_hevc & validate_flag && autoselect_hevc & validate_flag);
        }

        flags.hevc[encoder_t::REF_FRAMES_RESTRICT] = max_ref_frames_hevc >= 0;
        flags.hevc[encoder_t::PASSED] = max_ref_frames_hevc >= 0 || autoselect_hevc >= 0;
      } else {
        BOOST_LOG(info) << "Encoder ["sv << encoder.hevc.name << "] is not supported on this GPU"sv;
        flags.hevc.reset();
      }
    } else {
      // Clear all cap bits for HEVC if we didn't probe it
      flags.hevc.reset();
    }

    if (cancelled()) {
      return false;
    }
    if (test_av1) {
      config_max_ref_frames.videoFormat = 2;
      config_autoselect.videoFormat = 2;

      if (disp->is_codec_supported(encoder.av1.name, config_autoselect)) {
        auto max_ref_frames_av1 = validate_probe_config(config_max_ref_frames);

        // If H.264 succeeded with max ref frames specified, assume that we can count on
        // AV1 to also succeed with max ref frames specified if AV1 is supported.
        auto autoselect_av1 = (max_ref_frames_av1 >= 0 || max_ref_frames_h264 >= 0) ?
                                max_ref_frames_av1 :
                                validate_probe_config(config_autoselect);

        for (auto [validate_flag, encoder_flag] : packet_deficiencies) {
          flags.av1[encoder_flag] = (max_ref_frames_av1 & validate_flag && autoselect_av1 & validate_flag);
        }

        flags.av1[encoder_t::REF_FRAMES_RESTRICT] = max_ref_frames_av1 >= 0;
        flags.av1[encoder_t::PASSED] = max_ref_frames_av1 >= 0 || autoselect_av1 >= 0;
      } else {
        BOOST_LOG(info) << "Encoder ["sv << encoder.av1.name << "] is not supported on this GPU"sv;
        flags.av1.reset();
      }
    } else {
      // Clear all cap bits for AV1 if we didn't probe it
      flags.av1.reset();
    }

    if (cancelled()) {
      return false;
    }
    // Test HDR and YUV444 support
    {
      // H.264 is special because encoders may support YUV 4:4:4 without supporting 10-bit color depth
      if (encoder.flags & YUV444_SUPPORT) {
        config_t config_h264_yuv444 {1920, 1080, 60, 6000, 1000, 1, 0, 1, 0, 0, 1};
        flags.h264[encoder_t::YUV444] = disp->is_codec_supported(encoder.h264.name, config_h264_yuv444) &&
                                          validate_probe_config(config_h264_yuv444) >= 0;
      } else {
        flags.h264[encoder_t::YUV444] = false;
      }

      const config_t generic_hdr_config = {1920, 1080, 60, 6000, 1000, 1, 0, 3, 1, 1, 0};

      // A capture backend can reject HDR entirely (stock Gamescope is SDR).
      // Keep its successful SDR probes instead of failing the whole encoder
      // when constructing an unsupported HDR capture surface.
      if (cancelled()) {
        return false;
      }
      if (disp->is_codec_supported(encoder.hevc.name, generic_hdr_config) ||
          disp->is_codec_supported(encoder.av1.name, generic_hdr_config)) {
        // Reset the synthetic surface since we're switching from SDR to HDR.
        // The D3D adapter remains exact while the fake source format changes to
        // FP16, exercising the real 10-bit encoder conversion path.
        reset_probe_display(generic_hdr_config);
        if (!disp || cancelled()) {
          return false;
        }
        const auto hdr_probe_adapter = disp->capture_adapter_id();
        if (required_adapter && (!hdr_probe_adapter || *hdr_probe_adapter != *required_adapter)) {
          BOOST_LOG(error)
            << "HDR encoder probe display did not initialize on its required adapter; refusing cross-adapter validation.";
          return false;
        }

        auto test_hdr_and_yuv444 = [&](auto &flag_map, auto video_format) {
          auto config = generic_hdr_config;
          config.videoFormat = video_format;

          if (cancelled() || !flag_map[encoder_t::PASSED]) {
            return;
          }

          auto encoder_codec_name = encoder.codec_from_config(config).name;

          flag_map[encoder_t::YUV444] = false;

          // Test the mandatory HDR 4:2:0 path first. Some encoders support AV1/HEVC
          // Main10 but reject optional 4:4:4, and that must not mask HDR support.
          // Keep DYNAMIC_RANGE tentatively enabled while probing because validate_config()
          // gates dynamicRange configs on the current codec capability bit.
          config.chromaSamplingType = 0;
          if (disp->is_codec_supported(encoder_codec_name, config) &&
              validate_probe_config(config) >= 0) {
            flag_map[encoder_t::DYNAMIC_RANGE] = true;
          } else {
            flag_map[encoder_t::DYNAMIC_RANGE] = false;
            return;
          }

          // Test optional HDR 4:4:4 after 4:2:0 has already established HDR support.
          config.chromaSamplingType = 1;
          if (!cancelled() && (encoder.flags & YUV444_SUPPORT) &&
              disp->is_codec_supported(encoder_codec_name, config) &&
              validate_probe_config(config) >= 0) {
            flag_map[encoder_t::YUV444] = true;
          }
        };

        // HDR is not supported with H.264. Don't bother even trying it.
        flags.h264[encoder_t::DYNAMIC_RANGE] = false;

        test_hdr_and_yuv444(flags.hevc, 1);
        test_hdr_and_yuv444(flags.av1, 2);
      } else {
        flags.h264[encoder_t::DYNAMIC_RANGE] = false;
        flags.hevc[encoder_t::DYNAMIC_RANGE] = false;
        flags.av1[encoder_t::DYNAMIC_RANGE] = false;
        flags.hevc[encoder_t::YUV444] = false;
        flags.av1[encoder_t::YUV444] = false;
      }
    }

    if (cancelled()) {
      return false;
    }
    flags.h264[encoder_t::VUI_PARAMETERS] = flags.h264[encoder_t::VUI_PARAMETERS] && !config::sunshine.flags[config::flag::FORCE_VIDEO_HEADER_REPLACE];
    flags.hevc[encoder_t::VUI_PARAMETERS] = flags.hevc[encoder_t::VUI_PARAMETERS] && !config::sunshine.flags[config::flag::FORCE_VIDEO_HEADER_REPLACE];

    if (!flags.h264[encoder_t::VUI_PARAMETERS]) {
      BOOST_LOG(warning) << encoder.name << ": h264 missing sps->vui parameters"sv;
    }
    if (flags.hevc[encoder_t::PASSED] && !flags.hevc[encoder_t::VUI_PARAMETERS]) {
      BOOST_LOG(warning) << encoder.name << ": hevc missing sps->vui parameters"sv;
    }

    if (actual_adapter) {
      *actual_adapter = disp->capture_adapter_id();
    }
    fg.disable();
    return true;
  }

  /**
   * @brief Check whether PyroWave can encode on the capture adapter.
   * @return The active_pyrowave_mode for this probe: 2 when available, else 1.
   */
  int probe_pyrowave(const std::optional<platf::adapter_id_t> &adapter) {
    if (!config::video.pyrowave) {
      BOOST_LOG(info) << "PyroWave is disabled by configuration"sv;
      return 1;
    }
    (void) adapter;
    return 1;
  }

  static std::optional<int> probe_encoders_impl(safe::signal_t *shutdown) {
    const auto cancelled = [shutdown]() { return shutdown && shutdown->peek(); };
    std::unique_lock lock(encoder_probe_mutex, std::defer_lock);
    if (shutdown) {
      // A discovery request can still answer from the cache while another
      // probe owns the encoder. Never queue behind a driver during shutdown.
      if (cancelled() || !lock.try_lock() || cancelled()) {
        return std::nullopt;
      }
    } else {
      lock.lock();
    }
    const auto probe_target = resolve_probe_target(true, shutdown);
    if (cancelled()) {
      return std::nullopt;
    }
    const auto &required_adapter = probe_target.required_adapter;
    const auto cache_key = build_probe_cache_key(&probe_target);
    if (!shutdown) {
      mark_probe_attempted(cache_key);
    }
    // Attempt ownership is frozen with the target selected at probe start.
    // A topology/configuration change during validation must remain unattempted
    // under its new key so the next request can probe it immediately.
    auto final_attempt_key_guard = util::fail_guard([&]() {
      if (cancelled()) {
        return;
      }
      try {
        mark_probe_attempted(cache_key);
      } catch (...) {
        BOOST_LOG(warning) << "Unable to record the final encoder probe adapter key.";
      }
    });
    const bool hevc_mode_auto = config::video.hevc_mode == 0;
    const bool av1_mode_auto = config::video.av1_mode == 0;
    const bool wants_hdr = (config::video.hevc_mode == 3) || (config::video.av1_mode == 3);
    const bool wants_hevc = config::video.hevc_mode >= 2 || hevc_mode_auto;
    const bool wants_hevc_hdr = config::video.hevc_mode == 3 || hevc_mode_auto;
    const bool wants_av1 = config::video.av1_mode >= 2 || av1_mode_auto;
    const bool wants_av1_hdr = config::video.av1_mode == 3 || av1_mode_auto;

    if (probe_cache_matches(cache_key, wants_hdr, wants_hevc, wants_hevc_hdr, wants_av1, wants_av1_hdr)) {
      BOOST_LOG(debug) << "Encoder probe skipped (cached success).";
      return 0;
    }

    if (cancelled()) {
      return std::nullopt;
    }
    if (!allow_encoder_probing()) {
      // Error already logged
      update_probe_cache(cache_key, false, false, false, false, false, false);
      return -1;
    }
    const auto previous_encoder = chosen_encoder;
    int hevc_mode = config::video.hevc_mode;
    int av1_mode = config::video.av1_mode;

    std::map<encoder_t *, encoder_probe_flags_t> probe_flags;

    auto encoder_list = encoders;

    // Use a local variable for encoder selection during probing so that
    // chosen_encoder is never null while concurrent capture threads may read it.
    encoder_t *new_encoder = nullptr;
    std::optional<platf::adapter_id_t> candidate_probe_adapter;
    std::optional<platf::adapter_id_t> successful_probe_adapter;
    const auto run_validation = [&](encoder_t &encoder, const bool expect_failure,
                                    const std::optional<platf::adapter_id_t> &adapter,
                                    std::optional<platf::adapter_id_t> *observed_adapter) {
      auto &flags = probe_flags[&encoder];
      const bool valid = validate_encoder(
        encoder, expect_failure, adapter, observed_adapter, probe_target.display_name,
        hevc_mode, av1_mode, shutdown, flags
      );
      if (!shutdown) {
        flags.publish(encoder);
      }
      return valid;
    };
    const auto validate_probe_encoder = [&](encoder_t &encoder, const bool expect_failure) {
      candidate_probe_adapter.reset();
      return run_validation(encoder, expect_failure, required_adapter, &candidate_probe_adapter);
    };

    auto adjust_encoder_constraints = [&](encoder_t *encoder) {
      const auto &flags = probe_flags.at(encoder);
      // If we can't satisfy both the encoder and codec requirement, prefer the encoder over codec support
      if (hevc_mode == 3 && !flags.hevc[encoder_t::DYNAMIC_RANGE]) {
        BOOST_LOG(warning) << "Encoder ["sv << encoder->name << "] does not support HEVC Main10 on this system"sv;
        hevc_mode = 0;
      } else if (hevc_mode == 2 && !flags.hevc[encoder_t::PASSED]) {
        BOOST_LOG(warning) << "Encoder ["sv << encoder->name << "] does not support HEVC on this system"sv;
        hevc_mode = 0;
      }

      if (av1_mode == 3 && !flags.av1[encoder_t::DYNAMIC_RANGE]) {
        BOOST_LOG(warning) << "Encoder ["sv << encoder->name << "] does not support AV1 Main10 on this system"sv;
        av1_mode = 0;
      } else if (av1_mode == 2 && !flags.av1[encoder_t::PASSED]) {
        BOOST_LOG(warning) << "Encoder ["sv << encoder->name << "] does not support AV1 on this system"sv;
        av1_mode = 0;
      }
    };

    if (!config::video.encoder.empty()) {
      // If there is a specific encoder specified, use it if it passes validation
      KITTY_WHILE_LOOP(auto pos = std::begin(encoder_list), pos != std::end(encoder_list), {
        auto encoder = *pos;

        if (encoder->name == config::video.encoder) {
          // Remove the encoder from the list entirely if it fails validation
          const bool valid = validate_probe_encoder(*encoder, previous_encoder && previous_encoder != encoder);
          if (cancelled()) {
            return std::nullopt;
          }
          if (!valid) {
            pos = encoder_list.erase(pos);
            break;
          }

          // We will return an encoder here even if it fails one of the codec requirements specified by the user
          adjust_encoder_constraints(encoder);

          successful_probe_adapter = candidate_probe_adapter;
          new_encoder = encoder;
          break;
        }

        pos++;
      });

      if (new_encoder == nullptr) {
        BOOST_LOG(error) << "Couldn't find any working encoder matching ["sv << config::video.encoder << ']';
      }
    }

    BOOST_LOG(info) << "// Testing for available encoders, this may generate errors. You can safely ignore those errors. //"sv;

    // If we haven't found an encoder yet, but we want one with specific codec support, search for that now.
    if (new_encoder == nullptr && (hevc_mode >= 2 || av1_mode >= 2)) {
      KITTY_WHILE_LOOP(auto pos = std::begin(encoder_list), pos != std::end(encoder_list), {
        auto encoder = *pos;

        // Remove the encoder from the list entirely if it fails validation
        const bool valid = validate_probe_encoder(*encoder, previous_encoder && previous_encoder != encoder);
        if (cancelled()) {
          return std::nullopt;
        }
        if (!valid) {
          pos = encoder_list.erase(pos);
          continue;
        }

        const auto &flags = probe_flags.at(encoder);
        // Skip it if it doesn't support the specified codec at all
        if ((hevc_mode >= 2 && !flags.hevc[encoder_t::PASSED]) ||
            (av1_mode >= 2 && !flags.av1[encoder_t::PASSED])) {
          pos++;
          continue;
        }

        // Skip it if it doesn't support HDR on the specified codec
        if ((hevc_mode == 3 && !flags.hevc[encoder_t::DYNAMIC_RANGE]) ||
            (av1_mode == 3 && !flags.av1[encoder_t::DYNAMIC_RANGE])) {
          pos++;
          continue;
        }

        successful_probe_adapter = candidate_probe_adapter;
        new_encoder = encoder;
        break;
      });

      if (new_encoder == nullptr) {
        BOOST_LOG(error) << "Couldn't find any working encoder that meets HEVC/AV1 requirements"sv;
      }
    }

    // If no encoder was specified or the specified encoder was unusable, keep trying
    // the remaining encoders until we find one that passes validation.
    if (new_encoder == nullptr) {
      KITTY_WHILE_LOOP(auto pos = std::begin(encoder_list), pos != std::end(encoder_list), {
        auto encoder = *pos;

        // If we've used a previous encoder and it's not this one, we expect this encoder to
        // fail to validate. It will use a slightly different order of checks to more quickly
        // eliminate failing encoders.
        const bool valid = validate_probe_encoder(*encoder, previous_encoder && previous_encoder != encoder);
        if (cancelled()) {
          return std::nullopt;
        }
        if (!valid) {
          pos = encoder_list.erase(pos);
          continue;
        }

        // We will return an encoder here even if it fails one of the codec requirements specified by the user
        adjust_encoder_constraints(encoder);

        successful_probe_adapter = candidate_probe_adapter;
        new_encoder = encoder;
        break;
      });
    }

    if (cancelled()) {
      return std::nullopt;
    }
    if (new_encoder == nullptr) {
      BOOST_LOG(fatal) << "Unable to initialize a working video encoder during startup."sv;
      // Encoders are validated on a captured frame, so without the permission every one fails.
      const bool screen_capture_denied = !platf::is_screen_capture_allowed();
      if (screen_capture_denied) {
        BOOST_LOG(fatal) << "Sunshine Enhanced isn't allowed to record the screen. Allow it in 'System Settings' -> "
                            "'Privacy & Security', then restart SunshineEnhanced."sv;
      } else if (!config::video.adapter_name.empty() || !config::video.adapter_pnp_id.empty()) {
        BOOST_LOG(fatal) << "Please ensure the selected GPU is available and its encoder driver is working."sv;
      } else {
        BOOST_LOG(fatal) << "Please check the GPU driver and configured encoder."sv;
      }
      if (cancelled()) {
        return std::nullopt;
      }
      update_probe_cache(cache_key, false, false, false, false, false, false);
      return -1;
    }

    BOOST_LOG(info);
    BOOST_LOG(info) << "// Ignore any errors mentioned above, they are not relevant. //"sv;
    BOOST_LOG(info);

    auto &encoder = *new_encoder;
    const auto &flags = probe_flags.at(new_encoder);

    const std::array<bool, 3> yuv444_for_codec {
      flags.h264[encoder_t::PASSED] && flags.h264[encoder_t::YUV444],
      flags.hevc[encoder_t::PASSED] && flags.hevc[encoder_t::YUV444],
      flags.av1[encoder_t::PASSED] && flags.av1[encoder_t::YUV444],
    };

    BOOST_LOG(debug) << "------  h264 ------"sv;
    for (int x = 0; x < encoder_t::MAX_FLAGS; ++x) {
      auto flag = (encoder_t::flag_e) x;
      BOOST_LOG(debug) << encoder_t::from_flag(flag) << (flags.h264[flag] ? ": supported"sv : ": unsupported"sv);
    }
    BOOST_LOG(debug) << "-------------------"sv;
    BOOST_LOG(info) << "Found H.264 encoder: "sv << encoder.h264.name << " ["sv << encoder.name << ']';

    if (flags.hevc[encoder_t::PASSED]) {
      BOOST_LOG(debug) << "------  hevc ------"sv;
      for (int x = 0; x < encoder_t::MAX_FLAGS; ++x) {
        auto flag = (encoder_t::flag_e) x;
        BOOST_LOG(debug) << encoder_t::from_flag(flag) << (flags.hevc[flag] ? ": supported"sv : ": unsupported"sv);
      }
      BOOST_LOG(debug) << "-------------------"sv;

      BOOST_LOG(info) << "Found HEVC encoder: "sv << encoder.hevc.name << " ["sv << encoder.name << ']';
    }

    if (flags.av1[encoder_t::PASSED]) {
      BOOST_LOG(debug) << "------  av1 ------"sv;
      for (int x = 0; x < encoder_t::MAX_FLAGS; ++x) {
        auto flag = (encoder_t::flag_e) x;
        BOOST_LOG(debug) << encoder_t::from_flag(flag) << (flags.av1[flag] ? ": supported"sv : ": unsupported"sv);
      }
      BOOST_LOG(debug) << "-------------------"sv;

      BOOST_LOG(info) << "Found AV1 encoder: "sv << encoder.av1.name << " ["sv << encoder.name << ']';
    }

    if (hevc_mode == 0) {
      hevc_mode = flags.hevc[encoder_t::PASSED] ? (flags.hevc[encoder_t::DYNAMIC_RANGE] ? 3 : 2) : 1;
    }

    if (av1_mode == 0) {
      av1_mode = flags.av1[encoder_t::PASSED] ? (flags.av1[encoder_t::DYNAMIC_RANGE] ? 3 : 2) : 1;
    }

    // PyroWave does not use the selected encoder, only the capture adapter it validated on.
    if (cancelled()) {
      return std::nullopt;
    }
    const int pyrowave_mode = probe_pyrowave(successful_probe_adapter ? successful_probe_adapter : required_adapter);
    if (cancelled()) {
      return std::nullopt;
    }

    const bool hevc_passed = flags.hevc[encoder_t::PASSED];
    const bool hevc_hdr_supported = flags.hevc[encoder_t::DYNAMIC_RANGE];
    const bool av1_passed = flags.av1[encoder_t::PASSED];
    const bool av1_hdr_supported = flags.av1[encoder_t::DYNAMIC_RANGE];
    const bool cache_hdr_supported = hevc_hdr_supported || av1_hdr_supported;
    auto successful_cache_key = cache_key;
    const advertised_encoder_capabilities_t successful_capabilities {
      .hevc_mode = hevc_mode,
      .av1_mode = av1_mode,
      .pyrowave_mode = pyrowave_mode,
      .yuv444_for_codec = yuv444_for_codec,
    };
    if (cancelled()) {
      return std::nullopt;
    }
    if (shutdown) {
      for (const auto &[candidate, candidate_flags] : probe_flags) {
        candidate_flags.publish(*candidate);
      }
    }
    update_probe_cache(
      successful_cache_key,
      true,
      cache_hdr_supported,
      hevc_passed,
      hevc_hdr_supported,
      av1_passed,
      av1_hdr_supported,
      successful_capabilities
    );
    // Publish the new encoder only after the probe has fully succeeded,
    // so concurrent capture threads never observe a null chosen_encoder.
    active_hevc_mode = hevc_mode;
    active_av1_mode = av1_mode;
    active_pyrowave_mode = pyrowave_mode;
    last_encoder_probe_supported_ref_frames_invalidation = (encoder.flags & REF_FRAMES_INVALIDATION);
    last_encoder_probe_supported_yuv444_for_codec = yuv444_for_codec;
    chosen_encoder = new_encoder;
    return 0;
  }

  int probe_encoders() {
    return probe_encoders_impl(nullptr).value_or(-1);
  }

  util::Either<avcodec_buffer_t, int> vt_init_avcodec_hardware_input_buffer(platf::avcodec_encode_device_t *encode_device) {
    avcodec_buffer_t hw_device_buf;

    auto status = av_hwdevice_ctx_create(&hw_device_buf, AV_HWDEVICE_TYPE_VIDEOTOOLBOX, nullptr, nullptr, 0);
    if (status < 0) {
      char string[AV_ERROR_MAX_STRING_SIZE];
      BOOST_LOG(error) << "Failed to create a VideoToolbox device: "sv << av_make_error_string(string, AV_ERROR_MAX_STRING_SIZE, status);
      return -1;
    }

    return hw_device_buf;
  }

  int start_capture_async(capture_thread_async_ctx_t &capture_thread_ctx) {
    capture_thread_ctx.encoder_p = chosen_encoder;
    capture_thread_ctx.reinit_event.reset();

    capture_thread_ctx.capture_ctx_queue = std::make_shared<safe::queue_t<capture_ctx_t>>(30);

    capture_thread_ctx.capture_thread = std::thread {
      captureThread,
      capture_thread_ctx.capture_ctx_queue,
      std::ref(capture_thread_ctx.display_wp),
      std::ref(capture_thread_ctx.reinit_event),
      std::ref(*capture_thread_ctx.encoder_p)
    };

    return 0;
  }

  void end_capture_async(capture_thread_async_ctx_t &capture_thread_ctx) {
    capture_thread_ctx.capture_ctx_queue->stop();

    capture_thread_ctx.capture_thread.join();
  }

  int start_capture_sync(capture_thread_sync_ctx_t &ctx) {
    std::thread {&captureThreadSync}.detach();
    return 0;
  }

  void end_capture_sync(capture_thread_sync_ctx_t &ctx) {
  }

  platf::mem_type_e map_base_dev_type(AVHWDeviceType type) {
    switch (type) {
      case AV_HWDEVICE_TYPE_D3D11VA:
        return platf::mem_type_e::dxgi;
      case AV_HWDEVICE_TYPE_VAAPI:
        return platf::mem_type_e::vaapi;
      case AV_HWDEVICE_TYPE_CUDA:
        return platf::mem_type_e::cuda;
      case AV_HWDEVICE_TYPE_VULKAN:
        return platf::mem_type_e::vulkan;
      case AV_HWDEVICE_TYPE_NONE:
        return platf::mem_type_e::system;
      case AV_HWDEVICE_TYPE_VIDEOTOOLBOX:
        return platf::mem_type_e::videotoolbox;
      default:
        return platf::mem_type_e::unknown;
    }

    return platf::mem_type_e::unknown;
  }

  platf::pix_fmt_e map_pix_fmt(AVPixelFormat fmt) {
    switch (fmt) {
      case AV_PIX_FMT_VUYX:
        return platf::pix_fmt_e::ayuv;
      case AV_PIX_FMT_XV30:
        return platf::pix_fmt_e::y410;
      case AV_PIX_FMT_YUV420P10:
        return platf::pix_fmt_e::yuv420p10;
      case AV_PIX_FMT_YUV420P:
        return platf::pix_fmt_e::yuv420p;
      case AV_PIX_FMT_NV12:
        return platf::pix_fmt_e::nv12;
      case AV_PIX_FMT_P010:
        return platf::pix_fmt_e::p010;
      default:
        return platf::pix_fmt_e::unknown;
    }

    return platf::pix_fmt_e::unknown;
  }

}  // namespace video
