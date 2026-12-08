/**
 * @file src/platform/macos/permissions.mm
 * @brief Queries macOS privacy permissions for the streaming service.
 */
// standard includes
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// platform includes
#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/sysctl.h>

// local includes
#include "native_host.h"
#include "permissions.h"

namespace platf::macos_permissions {
  namespace {
    constexpr std::array<std::uint8_t, 6> k_zero_mac = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    constexpr std::array<std::uint8_t, 6> k_broadcast_mac = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    constexpr std::array<std::uint8_t, 6> k_hidden_placeholder_mac = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};

    /**
     * @brief Round a BSD routing sockaddr length up to Darwin's 4-byte alignment.
     * @param len The sockaddr's `sa_len`.
     * @return Aligned stride in bytes.
     */
    constexpr std::size_t rta_roundup(const std::size_t len) noexcept {
      constexpr std::size_t align = sizeof(std::uint32_t);
      return len > 0 ? ((len + align - 1) & ~(align - 1)) : align;
    }

    /**
     * @brief Read one sysctl routing table slice from this process.
     * @param family Address family (`AF_UNSPEC`, `AF_INET`, `AF_INET6`).
     * @param operation `NET_RT_DUMP` or `NET_RT_FLAGS`.
     * @param flags Additional route flags (such as `RTF_LLINFO`).
     * @param out Buffer appended with raw routing messages.
     */
    void append_sysctl_routes(const int family, const int operation, const int flags, std::vector<std::byte> &out) {
      int mib[6] = {CTL_NET, PF_ROUTE, 0, family, operation, flags};
      for (int attempt = 0; attempt < 3; ++attempt) {
        std::size_t needed = 0;
        if (sysctl(mib, 6, nullptr, &needed, nullptr, 0) != 0 || needed == 0) {
          return;
        }
        std::vector<std::byte> chunk(needed + needed / 4 + 1024);
        std::size_t actual = chunk.size();
        if (sysctl(mib, 6, chunk.data(), &actual, nullptr, 0) == 0) {
          out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(actual));
          return;
        }
        if (errno != ENOMEM) {
          return;
        }
      }
    }

    /**
     * @brief Read the routing table for Local Network inspection.
     * @details Prefers the native app's routing table when running as its child process, because
     *          macOS grants Local Network access to the bundle's main executable.
     * @return Raw routing messages, or empty if unreadable.
     */
    std::vector<std::byte> read_routing_dump() {
      if (native_host::active()) {
        if (auto from_app = native_host::routing_table(std::chrono::milliseconds {500})) {
          return *from_app;
        }
      }
      std::vector<std::byte> dump;
      append_sysctl_routes(AF_UNSPEC, NET_RT_DUMP, 0, dump);
      append_sysctl_routes(AF_INET, NET_RT_FLAGS, RTF_LLINFO, dump);
      append_sysctl_routes(AF_INET6, NET_RT_FLAGS, RTF_LLINFO, dump);
      return dump;
    }

    /**
     * @brief Check whether a destination sockaddr represents a default route (0.0.0.0 or ::).
     * @param sa Pointer to the sockaddr bytes.
     * @param available Bytes remaining in the routing message.
     * @return True if all address bits are zero for IPv4 or IPv6.
     */
    bool is_unspecified_ip(const std::byte *sa, const std::size_t available) {
      if (available < sizeof(sockaddr)) {
        return false;
      }
      sockaddr header {};
      std::memcpy(&header, sa, sizeof(header));
      if (header.sa_family == AF_INET && available >= sizeof(sockaddr_in)) {
        sockaddr_in sin {};
        std::memcpy(&sin, sa, sizeof(sin));
        return sin.sin_addr.s_addr == 0;
      }
      if (header.sa_family == AF_INET6 && available >= sizeof(sockaddr_in6)) {
        sockaddr_in6 sin6 {};
        std::memcpy(&sin6, sa, sizeof(sin6));
        for (const auto byte : sin6.sin6_addr.s6_addr) {
          if (byte != 0) {
            return false;
          }
        }
        return true;
      }
      return false;
    }
  }  // namespace

  std::string_view to_string(const state_e state) noexcept {
    switch (state) {
      case state_e::granted:
        return "granted";
      case state_e::denied:
        return "denied";
      case state_e::unknown:
        return "unknown";
      case state_e::system_managed:
        return "system_managed";
    }
    return "unknown";
  }

  state_e local_network_state_from_routes(const std::span<const std::byte> dump) {
    if (dump.empty()) {
      return state_e::unknown;
    }

    bool saw_default_route = false;
    bool saw_placeholder_mac = false;
    std::size_t offset = 0;

    while (offset + sizeof(rt_msghdr) <= dump.size()) {
      rt_msghdr rtm {};
      std::memcpy(&rtm, dump.data() + offset, sizeof(rtm));
      if (rtm.rtm_msglen < sizeof(rt_msghdr) || offset + rtm.rtm_msglen > dump.size()) {
        break;
      }

      const std::size_t msg_end = offset + rtm.rtm_msglen;
      std::size_t cursor = offset + sizeof(rt_msghdr);
      const bool is_neighbor = (rtm.rtm_flags & RTF_LLINFO) != 0 && (rtm.rtm_flags & RTF_LOCAL) == 0;
      const bool has_gateway_flag = (rtm.rtm_flags & RTF_GATEWAY) != 0;

      for (int bit = 0; bit < RTAX_MAX && cursor < msg_end; ++bit) {
        const int flag = 1 << bit;
        if ((rtm.rtm_addrs & flag) == 0) {
          continue;
        }
        const std::size_t remaining = msg_end - cursor;
        if (remaining < sizeof(std::uint8_t) * 2) {
          break;
        }
        const auto sa_len = static_cast<std::size_t>(std::to_integer<std::uint8_t>(dump[cursor]));
        const auto sa_family = std::to_integer<std::uint8_t>(dump[cursor + 1]);
        const std::size_t step = rta_roundup(sa_len);
        if (sa_len > remaining || cursor + step > msg_end) {
          break;
        }

        if (flag == RTA_DST && has_gateway_flag && is_unspecified_ip(dump.data() + cursor, sa_len)) {
          saw_default_route = true;
        }

        if (flag == RTA_GATEWAY && is_neighbor && sa_family == AF_LINK && sa_len >= offsetof(sockaddr_dl, sdl_data)) {
          sockaddr_dl sdl {};
          const std::size_t copy_len = std::min(sa_len, sizeof(sdl));
          std::memcpy(&sdl, dump.data() + cursor, copy_len);
          const std::size_t mac_offset = offsetof(sockaddr_dl, sdl_data) + sdl.sdl_nlen;
          if (sdl.sdl_alen == 6 && mac_offset + 6 <= sa_len) {
            std::array<std::uint8_t, 6> mac {};
            std::memcpy(mac.data(), dump.data() + cursor + mac_offset, 6);
            if (mac == k_hidden_placeholder_mac) {
              saw_placeholder_mac = true;
            } else if (mac != k_zero_mac && mac != k_broadcast_mac && (mac[0] & 0x01) == 0) {
              return state_e::granted;
            }
          }
        }

        cursor += step;
      }

      offset = msg_end;
    }

    if (saw_placeholder_mac || saw_default_route) {
      return state_e::denied;
    }
    return state_e::unknown;
  }

  snapshot_t current(const bool uses_legacy_audio_sink) {
    snapshot_t snap;
    snap.screen_recording = CGPreflightScreenCaptureAccess() ? state_e::granted : state_e::denied;
    snap.accessibility = CGPreflightPostEventAccess() ? state_e::granted : state_e::denied;

    if (uses_legacy_audio_sink) {
      switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
        case AVAuthorizationStatusAuthorized:
          snap.system_audio = state_e::granted;
          break;
        case AVAuthorizationStatusDenied:
        case AVAuthorizationStatusRestricted:
          snap.system_audio = state_e::denied;
          break;
        case AVAuthorizationStatusNotDetermined:
        default:
          snap.system_audio = state_e::unknown;
          break;
      }
    } else {
      // Core Audio Process Tap uses System Audio Recording Only (kTCCServiceAudioCapture),
      // which has no synchronous preflight API on macOS.
      snap.system_audio = state_e::system_managed;
    }

    snap.local_network = local_network_state_from_routes(read_routing_dump());
    return snap;
  }
}  // namespace platf::macos_permissions
