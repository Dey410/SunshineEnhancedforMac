/**
 * @file tests/unit/platform/macos/test_permissions.cpp
 * @brief Tests for macOS permission status reporting and Local Network routing-table inference.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// platform includes
#include <arpa/inet.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/socket.h>

// local includes
#include "src/platform/macos/permissions.h"

using namespace platf::macos_permissions;

namespace {
  /**
   * @brief Round a sockaddr length up to Darwin's 4-byte PF_ROUTE alignment.
   * @param len Raw sockaddr length.
   * @return Padded stride.
   */
  std::size_t align_rta(const std::size_t len) {
    constexpr std::size_t align = sizeof(std::uint32_t);
    return len > 0 ? ((len + align - 1) & ~(align - 1)) : align;
  }

  /**
   * @brief Append raw bytes to a byte vector.
   * @param out Destination buffer.
   * @param data Pointer to source bytes.
   * @param size Byte count.
   */
  void append_bytes(std::vector<std::byte> &out, const void *data, const std::size_t size) {
    const auto *raw = static_cast<const std::byte *>(data);
    out.insert(out.end(), raw, raw + size);
  }

  /**
   * @brief Append a routing message containing destination and link-layer gateway entries.
   * @param out Destination buffer.
   * @param flags `rtm_flags` value.
   * @param dst_ipv4 IPv4 destination string (e.g. `"0.0.0.0"` or `"192.168.1.31"`).
   * @param mac Optional 6-byte hardware address for an `AF_LINK` gateway entry.
   */
  void append_ipv4_route(std::vector<std::byte> &out, const int flags, const char *dst_ipv4, const std::optional<std::array<std::uint8_t, 6>> &mac) {
    sockaddr_in dst {};
    dst.sin_len = sizeof(dst);
    dst.sin_family = AF_INET;
    ASSERT_EQ(inet_pton(AF_INET, dst_ipv4, &dst.sin_addr), 1);

    std::vector<std::byte> payload;
    append_bytes(payload, &dst, sizeof(dst));
    payload.resize(align_rta(sizeof(dst)));

    int addrs = RTA_DST;
    if (mac) {
      addrs |= RTA_GATEWAY;
      sockaddr_dl sdl {};
      sdl.sdl_family = AF_LINK;
      sdl.sdl_nlen = 3;  // "en0"
      sdl.sdl_alen = 6;
      std::memcpy(sdl.sdl_data, "en0", 3);
      std::memcpy(sdl.sdl_data + 3, mac->data(), 6);
      sdl.sdl_len = static_cast<std::uint8_t>(offsetof(sockaddr_dl, sdl_data) + sdl.sdl_nlen + sdl.sdl_alen);
      const std::size_t before = payload.size();
      append_bytes(payload, &sdl, sdl.sdl_len);
      payload.resize(before + align_rta(sdl.sdl_len));
    }

    rt_msghdr rtm {};
    rtm.rtm_version = RTM_VERSION;
    rtm.rtm_type = RTM_GET;
    rtm.rtm_flags = flags;
    rtm.rtm_addrs = addrs;
    rtm.rtm_msglen = static_cast<u_short>(sizeof(rtm) + payload.size());

    append_bytes(out, &rtm, sizeof(rtm));
    out.insert(out.end(), payload.begin(), payload.end());
  }
}  // namespace

TEST(MacosPermissions, StateStringsMatchContract) {
  EXPECT_EQ(to_string(state_e::granted), "granted");
  EXPECT_EQ(to_string(state_e::denied), "denied");
  EXPECT_EQ(to_string(state_e::unknown), "unknown");
  EXPECT_EQ(to_string(state_e::system_managed), "system_managed");
}

TEST(MacosPermissions, EmptyOrOfflineDumpIsUnknown) {
  EXPECT_EQ(local_network_state_from_routes({}), state_e::unknown);

  // Local interface entry alone (RTF_LOCAL) does not prove neighbor visibility or network access.
  std::vector<std::byte> local_only;
  append_ipv4_route(local_only, RTF_HOST | RTF_LLINFO | RTF_LOCAL, "192.168.1.20", std::array<std::uint8_t, 6> {0x3c, 0x22, 0xfb, 0x11, 0x22, 0x33});
  EXPECT_EQ(local_network_state_from_routes(local_only), state_e::unknown);
}

TEST(MacosPermissions, RealNeighborMacMeansGranted) {
  std::vector<std::byte> dump;
  append_ipv4_route(dump, RTF_UP | RTF_GATEWAY, "0.0.0.0", std::nullopt);
  append_ipv4_route(dump, RTF_HOST | RTF_LLINFO, "192.168.1.31", std::array<std::uint8_t, 6> {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x10});
  EXPECT_EQ(local_network_state_from_routes(dump), state_e::granted);
}

TEST(MacosPermissions, PlaceholderMacOrDefaultRouteWithoutNeighborsMeansDenied) {
  std::vector<std::byte> hidden_mac;
  append_ipv4_route(hidden_mac, RTF_HOST | RTF_LLINFO, "192.168.1.1", std::array<std::uint8_t, 6> {0x02, 0x00, 0x00, 0x00, 0x00, 0x00});
  EXPECT_EQ(local_network_state_from_routes(hidden_mac), state_e::denied);

  std::vector<std::byte> default_only;
  append_ipv4_route(default_only, RTF_UP | RTF_GATEWAY, "0.0.0.0", std::nullopt);
  EXPECT_EQ(local_network_state_from_routes(default_only), state_e::denied);
}

TEST(MacosPermissions, TruncatedDumpDoesNotCrash) {
  std::vector<std::byte> dump;
  append_ipv4_route(dump, RTF_HOST | RTF_LLINFO, "192.168.1.31", std::array<std::uint8_t, 6> {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x10});
  dump.resize(dump.size() / 2);
  EXPECT_EQ(local_network_state_from_routes(dump), state_e::unknown);
}

TEST(MacosPermissions, CurrentSnapshotUsesSystemManagedForCoreAudioTap) {
  const auto snap = current(false);
  EXPECT_EQ(snap.system_audio, state_e::system_managed);
  EXPECT_NE(to_string(snap.screen_recording), "");
  EXPECT_NE(to_string(snap.accessibility), "");
}
