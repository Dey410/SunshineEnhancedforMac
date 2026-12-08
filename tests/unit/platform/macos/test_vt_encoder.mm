/**
 * @file tests/unit/platform/macos/test_vt_encoder.mm
 * @brief Component tests for the native synchronous VideoToolbox encoder on macOS.
 */
#include "../../../tests_common.h"

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <cstring>
#include <memory>
#include <vector>

#include <src/cbs.h>
#include <src/config.h>
#include <src/platform/macos/av_img_t.h>
#include <src/platform/macos/vt_encoder.h>
#include <src/video_colorspace.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

#define AVMediaType AVMediaType_FFmpeg
#include <src/video.h>
#undef AVMediaType

namespace config {
  video_t video {};
}

namespace {
  std::shared_ptr<platf::av_img_t> make_test_image(int width, int height, OSType pixfmt, uint8_t luma_seed) {
    NSDictionary *attrs = @{(NSString *) kCVPixelBufferIOSurfacePropertiesKey: @{}};
    CVPixelBufferRef pb = nullptr;
    if (CVPixelBufferCreate(kCFAllocatorDefault, width, height, pixfmt, (__bridge CFDictionaryRef) attrs, &pb) != kCVReturnSuccess || !pb) {
      return nullptr;
    }

    CVPixelBufferLockBaseAddress(pb, 0);
    const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    auto *y_base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    for (int row = 0; row < height; ++row) {
      std::memset(y_base + static_cast<size_t>(row) * y_stride, static_cast<uint8_t>((luma_seed + row) % 200 + 20), y_stride);
    }
    const size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const size_t uv_height = CVPixelBufferGetHeightOfPlane(pb, 1);
    auto *uv_base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    std::memset(uv_base, 128, uv_stride * uv_height);
    CVPixelBufferUnlockBaseAddress(pb, 0);

    CMVideoFormatDescriptionRef fmt = nullptr;
    CMSampleBufferRef sb = nullptr;
    const CMSampleTimingInfo timing {kCMTimeInvalid, kCMTimeZero, kCMTimeInvalid};
    if (CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pb, &fmt) == noErr && fmt) {
      CMSampleBufferCreateReadyWithImageBuffer(kCFAllocatorDefault, pb, fmt, &timing, &sb);
      CFRelease(fmt);
    }
    CVPixelBufferRelease(pb);
    if (!sb) {
      return nullptr;
    }

    auto img = std::make_shared<platf::av_img_t>();
    img->sample_buffer = std::make_shared<platf::av_sample_buf_t>(sb);
    CFRelease(sb);
    img->pixel_buffer = std::make_shared<platf::av_pixel_buf_t>(img->sample_buffer->buf);
    img->data = img->pixel_buffer->data();
    img->width = width;
    img->height = height;
    img->row_pitch = static_cast<int>(CVPixelBufferGetBytesPerRow(img->pixel_buffer->buf));
    img->pixel_pitch = 1;
    return img;
  }

  bool has_annexb_start_code(const std::vector<std::uint8_t> &bytes) {
    return bytes.size() >= 5 &&
           bytes[0] == 0x00 && bytes[1] == 0x00 && bytes[2] == 0x00 && bytes[3] == 0x01;
  }

  void run_sync_codec_test(
    int video_format,
    platf::pix_fmt_e pix_fmt,
    video::sunshine_colorspace_t colorspace,
    int vt_coder = 0) {
    config::video.vt.vt_allow_sw = 1;
    config::video.vt.vt_require_sw = 0;
    config::video.vt.vt_realtime = 1;
    config::video.vt.vt_coder = vt_coder;

    int configured_width = 0;
    int configured_height = 0;
    int configured_pixfmt = 0;

    auto dev = platf::make_macos_vt_encode_device(
      nullptr,
      pix_fmt,
      [&](void *, int w, int h) {
        configured_width = w;
        configured_height = h;
      },
      [&](void *, int fmt) {
        configured_pixfmt = fmt;
      });
    ASSERT_NE(dev, nullptr);

    const OSType initial_cv_fmt = pix_fmt == platf::pix_fmt_e::p010 ?
                                    kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange :
                                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    EXPECT_EQ(configured_pixfmt, static_cast<int>(initial_cv_fmt));

    video::config_t cfg {};
    cfg.width = 1280;
    cfg.height = 720;
    cfg.framerate = 120;
    cfg.bitrate = 20000;
    cfg.videoFormat = video_format;
    cfg.dynamicRange = (pix_fmt == platf::pix_fmt_e::p010) ? 1 : 0;
    cfg.chromaSamplingType = 0;

    if (video::colorspace_is_hdr(colorspace)) {
      SS_HDR_METADATA meta {};
      meta.displayPrimaries[0] = {34000, 16000};
      meta.displayPrimaries[1] = {13250, 34500};
      meta.displayPrimaries[2] = {7500, 3000};
      meta.whitePoint = {15635, 16450};
      meta.maxDisplayLuminance = 1000;
      meta.minDisplayLuminance = 50;
      meta.maxContentLightLevel = 1000;
      meta.maxFrameAverageLightLevel = 140;
      dev->set_hdr_metadata(meta);
    }

    ASSERT_TRUE(dev->init_encoder(cfg, colorspace));
    EXPECT_EQ(configured_width, 1280);
    EXPECT_EQ(configured_height, 720);

    const OSType expected_cv_fmt = pix_fmt == platf::pix_fmt_e::p010 ?
                                     (colorspace.full_range ?
                                        kCVPixelFormatType_420YpCbCr10BiPlanarFullRange :
                                        kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange) :
                                     (colorspace.full_range ?
                                        kCVPixelFormatType_420YpCbCr8BiPlanarFullRange :
                                        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    EXPECT_EQ(configured_pixfmt, static_cast<int>(expected_cv_fmt));

    // Every submitted frame must emit its exact frame_index synchronously (zero queue lag),
    // respect on-demand IDR requests, and not degenerate into all-IDR output on P-frames.
    int non_idr_count = 0;
    for (std::uint64_t idx = 1; idx <= 8; ++idx) {
      if (idx == 4) {
        EXPECT_TRUE(dev->set_bitrate(12000));
      }
      auto img = make_test_image(1280, 720, expected_cv_fmt, static_cast<uint8_t>(idx * 17));
      ASSERT_NE(img, nullptr);
      ASSERT_EQ(dev->convert(*img), 0);

      const bool want_idr = (idx == 1 || idx == 6);
      const auto packet = dev->encode_frame(idx, want_idr);
      ASSERT_FALSE(packet.data.empty()) << "empty packet for frame " << idx;
      EXPECT_EQ(packet.frame_index, idx);
      EXPECT_TRUE(has_annexb_start_code(packet.data));
      if (want_idr) {
        EXPECT_TRUE(packet.idr) << "expected IDR on frame " << idx;
        AVPacket *pkt = av_packet_alloc();
        ASSERT_NE(pkt, nullptr);
        pkt->data = const_cast<uint8_t *>(packet.data.data());
        pkt->size = static_cast<int>(packet.data.size());
        const int codec_id = video_format == 0 ? AV_CODEC_ID_H264 : AV_CODEC_ID_H265;
        EXPECT_TRUE(cbs::validate_sps(pkt, codec_id)) << "SPS VUI validation failed for frame " << idx;
        pkt->data = nullptr;
        pkt->size = 0;
        av_packet_free(&pkt);
      } else if (!packet.idr) {
        ++non_idr_count;
      }
    }
    EXPECT_GT(non_idr_count, 0) << "expected non-IDR delta frames when not forcing IDR";
    config::video.vt.vt_coder = 0;
  }
}  // namespace

TEST(MacosNativeVideoToolbox, EncodesHevcSdrSynchronouslyWithLiveBitrateAndExactIdr) {
  run_sync_codec_test(1, platf::pix_fmt_e::nv12, {video::colorspace_e::rec709, false, 8});
}

TEST(MacosNativeVideoToolbox, EncodesHevcSdrFullRangeSynchronously) {
  run_sync_codec_test(1, platf::pix_fmt_e::nv12, {video::colorspace_e::rec709, true, 8});
}

TEST(MacosNativeVideoToolbox, EncodesHevcHdr10Synchronously) {
  run_sync_codec_test(1, platf::pix_fmt_e::p010, {video::colorspace_e::bt2020, false, 10});
}

TEST(MacosNativeVideoToolbox, EncodesHevcHdr10FullRangeSynchronously) {
  run_sync_codec_test(1, platf::pix_fmt_e::p010, {video::colorspace_e::bt2020, true, 10});
}

TEST(MacosNativeVideoToolbox, EncodesH264SdrSynchronouslyWithoutAllIdrBug) {
  run_sync_codec_test(0, platf::pix_fmt_e::nv12, {video::colorspace_e::rec709, false, 8});
}

TEST(MacosNativeVideoToolbox, EncodesH264WithCabacAndCavlcEntropyCoders) {
  run_sync_codec_test(0, platf::pix_fmt_e::nv12, {video::colorspace_e::rec709, false, 8}, 1);
  run_sync_codec_test(0, platf::pix_fmt_e::nv12, {video::colorspace_e::rec709, false, 8}, 2);
}

TEST(MacosNativeVideoToolbox, RejectsUnsupportedYuv444ChromaSampling) {
  auto dev = platf::make_macos_vt_encode_device(nullptr, platf::pix_fmt_e::nv12, nullptr, nullptr);
  ASSERT_NE(dev, nullptr);
  video::config_t cfg {};
  cfg.width = 1280;
  cfg.height = 720;
  cfg.framerate = 60;
  cfg.bitrate = 20000;
  cfg.videoFormat = 1;
  cfg.chromaSamplingType = 1;
  EXPECT_FALSE(dev->init_encoder(cfg, {video::colorspace_e::rec709, false, 8}));
}
