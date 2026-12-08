/**
 * @file src/platform/macos/vt_encoder.mm
 * @brief Native synchronous VideoToolbox hardware encoder device for macOS.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

// platform includes
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/macos/av_img_t.h"
#include "src/platform/macos/vt_encoder.h"
#include "src/video_colorspace.h"

// Avoid conflict between AVFoundation/CoreMedia and libavutil both defining AVMediaType.
#define AVMediaType AVMediaType_FFmpeg
#include "src/video.h"
#undef AVMediaType

namespace platf {
  using namespace std::literals;

  namespace {
    constexpr std::uint8_t annexb_start_code[4] = {0x00, 0x00, 0x00, 0x01};
    constexpr auto encode_completion_timeout = std::chrono::seconds(2);

    void append_u16_be(std::vector<std::uint8_t> &out, std::uint16_t value) {
      out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
      out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    }

    void append_u32_be(std::vector<std::uint8_t> &out, std::uint32_t value) {
      out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
      out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
      out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
      out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    }

    bool sample_is_keyframe(CMSampleBufferRef sample_buffer) {
      CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample_buffer, false);
      if (!attachments || CFArrayGetCount(attachments) == 0) {
        return true;
      }
      auto *dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
      if (!dict) {
        return true;
      }
      auto *not_sync = static_cast<CFBooleanRef>(CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync));
      return not_sync == nullptr || !CFBooleanGetValue(not_sync);
    }

    void append_start_code(std::vector<std::uint8_t> &out) {
      out.insert(out.end(), std::begin(annexb_start_code), std::end(annexb_start_code));
    }

    bool append_parameter_sets(
      CMFormatDescriptionRef fmt,
      CMVideoCodecType codec,
      bool is_idr,
      int &nal_header_len_out,
      std::vector<std::uint8_t> &out) {
      nal_header_len_out = 4;
      if (codec == kCMVideoCodecType_AV1) {
        return true;
      }
      if (!fmt) {
        return false;
      }

      size_t param_count = 0;
      OSStatus status = noErr;
      if (codec == kCMVideoCodecType_H264) {
        status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, nullptr, nullptr, &param_count, &nal_header_len_out);
      } else if (codec == kCMVideoCodecType_HEVC) {
        status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, nullptr, nullptr, &param_count, &nal_header_len_out);
      } else {
        return false;
      }
      if (status != noErr || nal_header_len_out <= 0 || nal_header_len_out > 4) {
        return false;
      }
      if (!is_idr) {
        return true;
      }

      for (size_t i = 0; i < param_count; ++i) {
        const uint8_t *ps_ptr = nullptr;
        size_t ps_size = 0;
        if (codec == kCMVideoCodecType_H264) {
          status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &ps_ptr, &ps_size, nullptr, nullptr);
        } else {
          status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &ps_ptr, &ps_size, nullptr, nullptr);
        }
        if (status != noErr || !ps_ptr || ps_size == 0) {
          return false;
        }
        append_start_code(out);
        out.insert(out.end(), ps_ptr, ps_ptr + ps_size);
      }
      return true;
    }

    bool extract_annexb_sample(
      CMSampleBufferRef sample_buffer,
      CMVideoCodecType codec,
      bool is_idr,
      std::vector<std::uint8_t> &out) {
      out.clear();
      if (!sample_buffer || !CMSampleBufferDataIsReady(sample_buffer)) {
        return false;
      }

      CMBlockBufferRef block_buffer = CMSampleBufferGetDataBuffer(sample_buffer);
      if (!block_buffer) {
        return false;
      }
      const size_t total_len = CMBlockBufferGetDataLength(block_buffer);
      if (total_len == 0) {
        return false;
      }

      int nal_header_len = 4;
      CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sample_buffer);
      if (!append_parameter_sets(fmt, codec, is_idr, nal_header_len, out)) {
        return false;
      }

      // Copy into a contiguous view when needed (usually already contiguous).
      std::vector<std::uint8_t> scratch;
      const std::uint8_t *src = nullptr;
      if (CMBlockBufferIsRangeContiguous(block_buffer, 0, total_len)) {
        char *data_ptr = nullptr;
        size_t len_at_offset = 0;
        if (CMBlockBufferGetDataPointer(block_buffer, 0, &len_at_offset, nullptr, &data_ptr) == kCMBlockBufferNoErr &&
            data_ptr && len_at_offset >= total_len) {
          src = reinterpret_cast<const std::uint8_t *>(data_ptr);
        }
      }
      if (!src) {
        scratch.resize(total_len);
        if (CMBlockBufferCopyDataBytes(block_buffer, 0, total_len, scratch.data()) != kCMBlockBufferNoErr) {
          return false;
        }
        src = scratch.data();
      }

      if (codec == kCMVideoCodecType_AV1) {
        out.insert(out.end(), src, src + total_len);
        return !out.empty();
      }

      out.reserve(out.size() + total_len + 16);
      size_t offset = 0;
      const auto header_size = static_cast<size_t>(nal_header_len);
      while (offset + header_size <= total_len) {
        size_t nal_len = 0;
        for (size_t b = 0; b < header_size; ++b) {
          nal_len = (nal_len << 8) | src[offset + b];
        }
        offset += header_size;
        if (nal_len == 0 || offset + nal_len > total_len) {
          return false;
        }
        append_start_code(out);
        out.insert(out.end(), src + offset, src + offset + nal_len);
        offset += nal_len;
      }
      return !out.empty();
    }

    void apply_hdr_metadata_properties(VTCompressionSessionRef session, const SS_HDR_METADATA &meta) {
      if (!session) {
        return;
      }
      // SMPTE ST 2086 / CTA-861.3 MasteringDisplayColorVolume: 24 bytes big-endian
      // Primary order per ISO/IEC 23008-2 D.2.28 & Apple VideoToolbox is G, B, R, WP.
      // SS_HDR_METADATA stores displayPrimaries as [0]=R, [1]=G, [2]=B.
      if (meta.displayPrimaries[0].x != 0 || meta.maxDisplayLuminance != 0) {
        std::vector<std::uint8_t> mdcv;
        mdcv.reserve(24);
        append_u16_be(mdcv, meta.displayPrimaries[1].x);  // G.x
        append_u16_be(mdcv, meta.displayPrimaries[1].y);  // G.y
        append_u16_be(mdcv, meta.displayPrimaries[2].x);  // B.x
        append_u16_be(mdcv, meta.displayPrimaries[2].y);  // B.y
        append_u16_be(mdcv, meta.displayPrimaries[0].x);  // R.x
        append_u16_be(mdcv, meta.displayPrimaries[0].y);  // R.y
        append_u16_be(mdcv, meta.whitePoint.x);
        append_u16_be(mdcv, meta.whitePoint.y);
        append_u32_be(mdcv, static_cast<std::uint32_t>(meta.maxDisplayLuminance) * 10000u);
        append_u32_be(mdcv, static_cast<std::uint32_t>(meta.minDisplayLuminance));
        NSData *mdcv_data = [NSData dataWithBytes:mdcv.data() length:mdcv.size()];
        (void) VTSessionSetProperty(session, kVTCompressionPropertyKey_MasteringDisplayColorVolume, (__bridge CFDataRef) mdcv_data);
      }

      if (meta.maxContentLightLevel != 0 || meta.maxFrameAverageLightLevel != 0) {
        std::vector<std::uint8_t> cll;
        cll.reserve(4);
        append_u16_be(cll, meta.maxContentLightLevel);
        append_u16_be(cll, meta.maxFrameAverageLightLevel);
        NSData *cll_data = [NSData dataWithBytes:cll.data() length:cll.size()];
        (void) VTSessionSetProperty(session, kVTCompressionPropertyKey_ContentLightLevelInfo, (__bridge CFDataRef) cll_data);
      }
    }

    bool apply_bitrate_properties(VTCompressionSessionRef session, int bitrate_kbps) {
      if (!session || bitrate_kbps <= 0) {
        return false;
      }
      const std::int64_t bps = static_cast<std::int64_t>(bitrate_kbps) * 1000LL;
      const OSStatus avg_status = VTSessionSetProperty(
        session,
        kVTCompressionPropertyKey_AverageBitRate,
        (__bridge CFTypeRef) @(bps));
      if (avg_status != noErr) {
        BOOST_LOG(warning) << "VideoToolbox: failed to set AverageBitRate="sv << bps << " (status="sv << avg_status << ")"sv;
        return false;
      }
      // Allow brief IDR headroom (1.5x over a 1s window) while bounding bursts.
      const std::int64_t max_bytes_per_sec = std::max<std::int64_t>(1, (bps * 3) / 16);
      NSArray *limits = @[@(max_bytes_per_sec), @(1.0)];
      (void) VTSessionSetProperty(session, kVTCompressionPropertyKey_DataRateLimits, (__bridge CFTypeRef) limits);
      return true;
    }

    OSType cv_pixel_format_for(pix_fmt_e pix_fmt, bool full_range) {
      if (pix_fmt == pix_fmt_e::p010) {
        return full_range ?
                 kCVPixelFormatType_420YpCbCr10BiPlanarFullRange :
                 kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
      }
      return full_range ?
               kCVPixelFormatType_420YpCbCr8BiPlanarFullRange :
               kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    }

    class macos_vt_encode_device_t final: public vt_encode_device_t {
    public:
      macos_vt_encode_device_t(
        void *display,
        pix_fmt_e pix_fmt,
        vt_resolution_fn_t resolution_fn,
        vt_pixel_format_fn_t pixel_format_fn):
          display_ {display},
          pix_fmt_ {pix_fmt},
          resolution_fn_ {std::move(resolution_fn)},
          pixel_format_fn_ {std::move(pixel_format_fn)} {
        if (pixel_format_fn_) {
          pixel_format_fn_(display_, static_cast<int>(cv_pixel_format_for(pix_fmt_, false)));
        }
      }

      ~macos_vt_encode_device_t() override {
        destroy_session();
        if (pixel_buffer_) {
          CVPixelBufferRelease(pixel_buffer_);
          pixel_buffer_ = nullptr;
        }
      }

      int convert(platf::img_t &img) override {
        auto *av_img = static_cast<av_img_t *>(&img);
        if (!av_img || !av_img->pixel_buffer || !av_img->pixel_buffer->buf) {
          return -1;
        }
        CVPixelBufferRef next = av_img->pixel_buffer->buf;
        CVPixelBufferRetain(next);
        if (pixel_buffer_) {
          CVPixelBufferRelease(pixel_buffer_);
        }
        pixel_buffer_ = next;
        return 0;
      }

      bool init_encoder(const video::config_t &client_config, const video::sunshine_colorspace_t &cs) override {
        @autoreleasepool {
          destroy_session();

          if (client_config.chromaSamplingType != 0) {
            // Apple VideoToolbox does not expose a YUV 4:4:4 profile on macOS.
            BOOST_LOG(warning) << "VideoToolbox native: YUV 4:4:4 is not supported by Apple VideoToolbox"sv;
            return false;
          }

          switch (client_config.videoFormat) {
            case 0:
              if (cs.bit_depth > 8 || client_config.dynamicRange != 0) {
                return false;
              }
              codec_ = kCMVideoCodecType_H264;
              break;
            case 1:
              codec_ = kCMVideoCodecType_HEVC;
              break;
            case 2:
              codec_ = kCMVideoCodecType_AV1;
              break;
            default:
              return false;
          }

          width_ = client_config.width;
          height_ = client_config.height;
          fps_ = std::max(1, client_config.framerate);
          colorspace = cs;

          if (resolution_fn_) {
            resolution_fn_(display_, width_, height_);
          }
          if (pixel_format_fn_) {
            pixel_format_fn_(display_, static_cast<int>(cv_pixel_format_for(pix_fmt_, cs.full_range)));
          }

          NSMutableDictionary *encoder_spec = [NSMutableDictionary dictionary];
          if (config::video.vt.vt_require_sw) {
            encoder_spec[(NSString *) kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder] = @NO;
          } else if (config::video.vt.vt_allow_sw) {
            encoder_spec[(NSString *) kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder] = @YES;
          } else {
            encoder_spec[(NSString *) kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder] = @YES;
          }

          VTCompressionSessionRef new_session = nullptr;
          const OSStatus create_status = VTCompressionSessionCreate(
            kCFAllocatorDefault,
            width_,
            height_,
            codec_,
            (__bridge CFDictionaryRef) encoder_spec,
            nullptr,
            nullptr,
            &macos_vt_encode_device_t::output_callback,
            this,
            &new_session);
          if (create_status != noErr || !new_session) {
            BOOST_LOG(info) << "VideoToolbox native: could not create encoder for format="sv
                            << client_config.videoFormat << " ("sv << width_ << 'x' << height_
                            << "), status="sv << create_status;
            return false;
          }
          session_ = new_session;

          const CFBooleanRef realtime_val = config::video.vt.vt_realtime ? kCFBooleanTrue : kCFBooleanFalse;
          (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_RealTime, realtime_val);
          (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
          (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_AllowOpenGOP, kCFBooleanFalse);
          (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef) @(0));
          (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ExpectedFrameRate, (__bridge CFTypeRef) @(fps_));

          if (codec_ == kCMVideoCodecType_H264) {
            (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel);
            if (config::video.vt.vt_coder == 1) {
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CABAC);
            } else if (config::video.vt.vt_coder == 2) {
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CAVLC);
            }
            // Intentionally omit ReferenceBufferCount for H.264: on Apple Silicon,
            // ReferenceBufferCount=1 produces all-IDR output (LizardByte/Sunshine#5013).
          } else if (codec_ == kCMVideoCodecType_HEVC) {
            const CFStringRef profile = (cs.bit_depth == 10 || pix_fmt_ == pix_fmt_e::p010) ?
                                          kVTProfileLevel_HEVC_Main10_AutoLevel :
                                          kVTProfileLevel_HEVC_Main_AutoLevel;
            (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ProfileLevel, profile);
            const int refs = client_config.numRefFrames > 0 ? client_config.numRefFrames : 1;
            (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ReferenceBufferCount, (__bridge CFTypeRef) @(refs));
          } else if (codec_ == kCMVideoCodecType_AV1) {
            const int refs = client_config.numRefFrames > 0 ? client_config.numRefFrames : 1;
            (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ReferenceBufferCount, (__bridge CFTypeRef) @(refs));
          }

          // Signal explicit VUI color metadata so clients decode colors accurately.
          switch (cs.colorspace) {
            case video::colorspace_e::bt2020:
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_2020);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_2020);
              break;
            case video::colorspace_e::bt2020sdr:
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_2020);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_2020);
              break;
            case video::colorspace_e::rec601:
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_SMPTE_C);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4);
              break;
            case video::colorspace_e::rec709:
            default:
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
              (void) VTSessionSetProperty(session_, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
              break;
          }

          if (video::colorspace_is_hdr(cs) && hdr_metadata_valid) {
            apply_hdr_metadata_properties(session_, hdr_metadata);
          }

          const int initial_bitrate = std::max(1, client_config.bitrate);
          apply_bitrate_properties(session_, initial_bitrate);

          const OSStatus prepare_status = VTCompressionSessionPrepareToEncodeFrames(session_);
          if (prepare_status != noErr) {
            BOOST_LOG(error) << "VideoToolbox native: VTCompressionSessionPrepareToEncodeFrames failed (status="sv
                             << prepare_status << ")"sv;
            destroy_session();
            return false;
          }

          return true;
        }
      }

      vt_encoded_frame_t encode_frame(std::uint64_t frame_index, bool force_idr) override {
        @autoreleasepool {
          if (!session_ || !pixel_buffer_) {
            return {};
          }

          {
            std::lock_guard lock {cb_mutex_};
            pending_ = {};
            pending_.expected_frame_index = frame_index;
            pending_.ready = false;
          }

          NSDictionary *frame_props = force_idr ?
                                        @{(NSString *) kVTEncodeFrameOptionKey_ForceKeyFrame: @YES} :
                                        nil;
          const CMTime pts = CMTimeMake(static_cast<int64_t>(frame_index), fps_);
          const CMTime duration = CMTimeMake(1, fps_);
          VTEncodeInfoFlags info_flags = 0;

          const OSStatus encode_status = VTCompressionSessionEncodeFrame(
            session_,
            pixel_buffer_,
            pts,
            duration,
            (__bridge CFDictionaryRef) frame_props,
            reinterpret_cast<void *>(static_cast<std::uintptr_t>(frame_index)),
            &info_flags);
          if (encode_status != noErr) {
            BOOST_LOG(error) << "VideoToolbox native: VTCompressionSessionEncodeFrame failed (status="sv
                             << encode_status << ")"sv;
            return {};
          }

          // Force immediate completion of this frame so it is never held behind a
          // future keepalive interval (critical when minimum_fps_target is low).
          const OSStatus complete_status = VTCompressionSessionCompleteFrames(session_, pts);
          if (complete_status != noErr) {
            BOOST_LOG(error) << "VideoToolbox native: VTCompressionSessionCompleteFrames failed (status="sv
                             << complete_status << ")"sv;
            return {};
          }

          std::unique_lock lock {cb_mutex_};
          const bool completed = cb_cv_.wait_for(lock, encode_completion_timeout, [&] {
            return pending_.ready;
          });
          if (!completed) {
            BOOST_LOG(error) << "VideoToolbox native: timed out waiting for frame "sv << frame_index;
            return {};
          }
          if (pending_.status != noErr || pending_.data.empty()) {
            BOOST_LOG(error) << "VideoToolbox native: callback produced no data for frame "sv
                             << frame_index << " (status="sv << pending_.status << ")"sv;
            return {};
          }

          vt_encoded_frame_t out;
          out.data = std::move(pending_.data);
          out.frame_index = pending_.frame_index;
          out.idr = pending_.idr;
          return out;
        }
      }

      bool set_bitrate(int bitrate_kbps) override {
        @autoreleasepool {
          return apply_bitrate_properties(session_, bitrate_kbps);
        }
      }

      void set_hdr_metadata(const SS_HDR_METADATA &metadata) override {
        @autoreleasepool {
          hdr_metadata = metadata;
          hdr_metadata_valid = true;
          if (session_ && video::colorspace_is_hdr(colorspace)) {
            apply_hdr_metadata_properties(session_, metadata);
          }
        }
      }

    private:
      struct callback_result_t {
        std::uint64_t expected_frame_index = 0;
        std::uint64_t frame_index = 0;
        std::vector<std::uint8_t> data;
        OSStatus status = noErr;
        bool idr = false;
        bool ready = false;
      };

      void destroy_session() {
        if (session_) {
          VTCompressionSessionInvalidate(session_);
          CFRelease(session_);
          session_ = nullptr;
        }
      }

      static void output_callback(
        void *output_callback_ref_con,
        void *source_frame_ref_con,
        OSStatus status,
        VTEncodeInfoFlags info_flags,
        CMSampleBufferRef sample_buffer) {
        auto *self = static_cast<macos_vt_encode_device_t *>(output_callback_ref_con);
        if (!self) {
          return;
        }

        const auto frame_index = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(source_frame_ref_con));
        std::vector<std::uint8_t> encoded_bytes;
        bool is_idr = false;
        OSStatus effective_status = status;

        if (effective_status == noErr && (info_flags & kVTEncodeInfo_FrameDropped) == 0 && sample_buffer) {
          is_idr = sample_is_keyframe(sample_buffer);
          if (!extract_annexb_sample(sample_buffer, self->codec_, is_idr, encoded_bytes)) {
            effective_status = -1;
          }
        } else if (effective_status == noErr) {
          effective_status = -1;
        }

        {
          std::lock_guard lock {self->cb_mutex_};
          if (frame_index == self->pending_.expected_frame_index || !self->pending_.ready) {
            self->pending_.frame_index = frame_index;
            self->pending_.data = std::move(encoded_bytes);
            self->pending_.status = effective_status;
            self->pending_.idr = is_idr;
            self->pending_.ready = true;
          }
        }
        self->cb_cv_.notify_one();
      }

      void *display_ = nullptr;
      pix_fmt_e pix_fmt_ = pix_fmt_e::nv12;
      vt_resolution_fn_t resolution_fn_;
      vt_pixel_format_fn_t pixel_format_fn_;

      VTCompressionSessionRef session_ = nullptr;
      CVPixelBufferRef pixel_buffer_ = nullptr;
      CMVideoCodecType codec_ = kCMVideoCodecType_HEVC;
      int width_ = 0;
      int height_ = 0;
      int fps_ = 60;

      std::mutex cb_mutex_;
      std::condition_variable cb_cv_;
      callback_result_t pending_;
    };
  }  // namespace

  std::unique_ptr<vt_encode_device_t> make_macos_vt_encode_device(
    void *display,
    pix_fmt_e pix_fmt,
    vt_resolution_fn_t resolution_fn,
    vt_pixel_format_fn_t pixel_format_fn) {
    if (pix_fmt != pix_fmt_e::nv12 && pix_fmt != pix_fmt_e::p010) {
      return nullptr;
    }
    return std::make_unique<macos_vt_encode_device_t>(
      display,
      pix_fmt,
      std::move(resolution_fn),
      std::move(pixel_format_fn));
  }
}  // namespace platf
