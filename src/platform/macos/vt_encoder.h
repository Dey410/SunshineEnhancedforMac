/**
 * @file src/platform/macos/vt_encoder.h
 * @brief Native synchronous VideoToolbox hardware encoder device for macOS.
 */
#pragma once

// standard includes
#include <cstdint>
#include <functional>
#include <memory>

// local includes
#include "src/platform/common.h"

namespace platf {
  using vt_resolution_fn_t = std::function<void(void *display, int width, int height)>;
  using vt_pixel_format_fn_t = std::function<void(void *display, int pixel_format)>;

  /**
   * @brief Create a native synchronous VideoToolbox encode device.
   * @details Submits CVPixelBuffers directly to VTCompressionSession and waits for
   *          each frame's encoded packet before returning. Unlike FFmpeg's
   *          videotoolboxenc wrapper (which pops non-blockingly at most once per
   *          input frame and permanently traps trailing frames behind keepalive
   *          intervals on static desktops), every captured frame is emitted
   *          immediately with zero queue accumulation, exact on-demand IDR
   *          matching, real encode-latency reporting, and live bitrate updates.
   */
  std::unique_ptr<vt_encode_device_t> make_macos_vt_encode_device(
    void *display,
    pix_fmt_e pix_fmt,
    vt_resolution_fn_t resolution_fn,
    vt_pixel_format_fn_t pixel_format_fn);
}  // namespace platf
