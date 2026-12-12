// SPDX-License-Identifier: GPL-3.0-only
// SunshineEnhanced adaptation (2026-12-12). Wire layout and macOS conventions:
// The-Fried-Fish/CanvasHost @ 6c45d78, src/{mac_trackpad_gesture,pen_barrel_roll}.h,
// src/input.cpp and src/platform/macos/pen.cpp (True Zhuanjia and contributors).
// Sender: TrueZhuangJia/voidlink-c @ efed38d, src/{Input.h,InputStream.c,Limelight.h}.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <ostream>

namespace voidlink {
  constexpr std::uint32_t pen = 0x5500000B;
  constexpr std::uint32_t magnify = 0x5500000C;
  constexpr std::uint32_t rotate = 0x5500000E;
  constexpr std::size_t gesture_size = 13;
  constexpr std::size_t pen_size = 40;
  constexpr std::uint16_t unknown = 0xffff;
  using bytes_t = std::span<const std::uint8_t>;

  constexpr bool extension(std::uint32_t magic) {
    return magic == pen || magic == magnify || magic == rotate;
  }

  // The gesture float starts at byte 9, not an aligned float address.
  inline float number(bytes_t bytes, std::size_t offset) {
    const auto p = bytes.data() + offset;
    return std::bit_cast<float>(std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                                std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24);
  }

  inline std::uint16_t angle(bytes_t bytes, std::size_t offset) {
    return bytes[offset] | (bytes[offset + 1] << 8);
  }

  enum phase_e : std::uint8_t { begin = 1, change = 2, end = 4, cancel = 8 };

  inline bool valid_gesture(std::uint32_t magic, bytes_t bytes) {
    if (bytes.size() != gesture_size) return false;
    const auto phase = bytes[8];
    if (phase != begin && phase != change && phase != end && phase != cancel) return false;
    const auto delta = number(bytes, 9);
    // CanvasHost accepts positive scale factors (1 + delta) and at most a half turn.
    return std::isfinite(delta) && (magic == rotate ? std::abs(delta) <= 180.f : delta > -1.f);
  }

  inline bool valid_pen(bytes_t bytes) {
    if (bytes.size() != pen_size || bytes[8] > 7 || bytes[9] > 2 || (bytes[10] & ~7) ||
        bytes[11] || bytes[27] || bytes[38] || bytes[39]) return false;
    for (auto offset : {12, 16, 20, 28, 32}) {
      const auto value = number(bytes, offset);
      if (!std::isfinite(value) || value < 0 || value > 1) return false;
    }
    const auto azimuth = angle(bytes, 24);
    const auto roll = angle(bytes, 36);
    return (azimuth <= 360 || azimuth == unknown) && (bytes[26] <= 90 || bytes[26] == 0xff) &&
           (roll < 360 || roll == unknown);
  }

  // Reverse only an explicit barrel roll. Moonlight azimuth retains its original sign.
  constexpr std::uint16_t tablet_rotation(std::uint16_t azimuth, std::uint16_t roll) {
    if (roll == unknown) return azimuth == unknown ? 0 : azimuth;
    return (360 - roll) % 360;
  }

  // Independent sequences can overlap. Only change packets carry an increment.
  struct trackpad_t {
    bool zooming {};
    bool rotating {};

    void update(bool rotation, phase_e phase, float delta, auto emit) {
      auto &active = rotation ? rotating : zooming;
      if (phase == begin) {
        if (!active) active = emit(rotation, phase, 0.f);
      } else if (active) {
        emit(rotation, phase, phase == change ? delta : 0.f);
        if (phase == end || phase == cancel) active = false;
      }
    }

    void cancel_all(auto emit) {
      update(false, cancel, 0, emit);
      update(true, cancel, 0, emit);
    }
  };

  inline void write_capabilities(std::ostream &out, bool available, bool pen_enabled, bool trackpad_enabled) {
    if (!available) return;
    if (pen_enabled) out << "a=x-ss-general.penBarrelRoll:1\n";
    if (trackpad_enabled) {
      out << "a=x-ss-general.macTrackpadSimulation:1\n"
          << "a=x-ss-general.macTrackpadRotate:1\n";
    }
  }
}  // namespace voidlink
