/**
 * @file tests/unit/platform/macos/test_connection_path.cpp
 * @brief Tests for telling a client on the Mac's network from one behind a router.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <algorithm>
#include <cstring>
#include <vector>

// platform includes
#include <arpa/inet.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/socket.h>

// local includes
#include "src/platform/macos/connection_path.h"

using namespace platf::macos_connection_path;

namespace {
  constexpr mac_address_t router_mac {0xb8, 0x60, 0x61, 0x7a, 0x60, 0x3c};
  constexpr mac_address_t ipad_mac {0x62, 0x39, 0xd5, 0x3b, 0xf3, 0xcc};
  constexpr mac_address_t hidden_mac {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};

  /// Builds routing messages as the kernel lays them out.
  class dump_t {
  public:
    /// Adds a message with these addresses, in RTAX order; an empty one is left out.
    void add(const int flags, const std::vector<std::vector<std::byte>> &addresses, const int version = RTM_VERSION) {
      std::vector<std::byte> body;
      int present = 0;
      for (std::size_t index = 0; index < addresses.size(); ++index) {
        if (addresses[index].empty()) {
          continue;
        }
        present |= 1 << index;
        body.insert(body.end(), addresses[index].begin(), addresses[index].end());
        body.resize((body.size() + 3) & ~std::size_t {3});
      }
      rt_msghdr header {};
      header.rtm_msglen = static_cast<u_short>(sizeof(header) + body.size());
      header.rtm_version = static_cast<u_char>(version);
      header.rtm_flags = flags;
      header.rtm_addrs = present;
      const auto *raw = reinterpret_cast<const std::byte *>(&header);
      bytes.insert(bytes.end(), raw, raw + sizeof(header));
      bytes.insert(bytes.end(), body.begin(), body.end());
    }

    std::vector<route_t> parse() const {
      return parse_routes(bytes);
    }

    std::vector<std::byte> bytes;
  };

  template<class T>
  std::vector<std::byte> raw(const T &value, const std::size_t length = sizeof(T)) {
    const auto *data = reinterpret_cast<const std::byte *>(&value);
    return {data, data + length};
  }

  std::vector<std::byte> v4(const char *text) {
    sockaddr_in address {};
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    inet_pton(AF_INET, text, &address.sin_addr);
    return raw(address);
  }

  std::vector<std::byte> v6(const char *text, const std::uint16_t embedded_interface = 0) {
    sockaddr_in6 address {};
    address.sin6_len = sizeof(address);
    address.sin6_family = AF_INET6;
    inet_pton(AF_INET6, text, &address.sin6_addr);
    address.sin6_addr.s6_addr[2] |= static_cast<std::uint8_t>(embedded_interface >> 8);
    address.sin6_addr.s6_addr[3] |= static_cast<std::uint8_t>(embedded_interface);
    return raw(address);
  }

  /// A netmask as the kernel sends it: only as long as its last nonzero byte.
  std::vector<std::byte> v4_mask(const char *text) {
    sockaddr_in mask {};
    mask.sin_family = AF_INET;
    inet_pton(AF_INET, text, &mask.sin_addr);
    std::size_t length = offsetof(sockaddr_in, sin_addr);
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(&mask.sin_addr);
    for (std::size_t i = 0; i < sizeof(mask.sin_addr); ++i) {
      if (bytes[i] != 0) {
        length = offsetof(sockaddr_in, sin_addr) + i + 1;
      }
    }
    mask.sin_len = static_cast<u_char>(length);
    return raw(mask, length);
  }

  std::vector<std::byte> link(const std::optional<mac_address_t> &mac, const char *name = "en0") {
    sockaddr_dl address {};
    address.sdl_len = sizeof(address);
    address.sdl_family = AF_LINK;
    address.sdl_nlen = static_cast<u_char>(std::strlen(name));
    std::memcpy(address.sdl_data, name, address.sdl_nlen);
    if (mac) {
      address.sdl_alen = static_cast<u_char>(mac->size());
      std::memcpy(address.sdl_data + address.sdl_nlen, mac->data(), mac->size());
    }
    return raw(address);
  }

  /// A Mac on a home network: the router at 10.0.0.1 and fe80::1, the iPad at 10.0.0.50 and fd03::50.
  dump_t home_network() {
    dump_t dump;
    dump.add(RTF_UP | RTF_GATEWAY | RTF_STATIC, {v4("0.0.0.0"), v4("10.0.0.1"), v4_mask("0.0.0.0")});
    dump.add(RTF_UP | RTF_GATEWAY, {v6("::"), v6("fe80::1", 7), v6("::")});
    dump.add(RTF_UP | RTF_CLONING, {v4("10.0.0.0"), link(std::nullopt), v4_mask("255.255.255.0")});
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v4("10.0.0.1"), link(router_mac)});
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v6("fe80::1", 7), link(router_mac)});
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v4("10.0.0.50"), link(ipad_mac)});
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v6("fd03::50"), link(ipad_mac)});
    // The router's NAT66 address, which remote clients arrive from.
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v6("fd03::1"), link(router_mac)});
    return dump;
  }

  /// The same network as a process without Local Network access sees it.
  dump_t hidden_network() {
    dump_t dump;
    dump.add(RTF_UP | RTF_GATEWAY | RTF_STATIC, {v4("0.0.0.0"), v4("10.0.0.1"), v4_mask("0.0.0.0")});
    dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v6("fd03::4db"), link(hidden_mac)});
    return dump;
  }
}  // namespace

TEST(ConnectionPath, ReadsRoutesAndNeighbors) {
  const auto routes = home_network().parse();
  ASSERT_EQ(routes.size(), 8u);
  EXPECT_TRUE(routes[0].is_default);
  EXPECT_EQ(routes[0].gateway, boost::asio::ip::make_address("10.0.0.1"));
  EXPECT_FALSE(routes[0].link_address);
  EXPECT_TRUE(routes[1].is_default);
  EXPECT_FALSE(routes[2].is_default);
  EXPECT_FALSE(routes[2].link_address);
  EXPECT_EQ(routes[3].destination, boost::asio::ip::make_address("10.0.0.1"));
  EXPECT_EQ(routes[3].link_address, router_mac);
}

TEST(ConnectionPath, DropsTheInterfaceTheKernelEmbedsInLinkLocalAddresses) {
  const auto routes = home_network().parse();
  EXPECT_EQ(routes[1].gateway, boost::asio::ip::make_address("fe80::1"));
  EXPECT_EQ(routes[4].destination, boost::asio::ip::make_address("fe80::1"));
}

TEST(ConnectionPath, AHiddenHardwareAddressIsUnknown) {
  const auto routes = hidden_network().parse();
  ASSERT_EQ(routes.size(), 2u);
  EXPECT_FALSE(routes[1].link_address);
  EXPECT_FALSE(hardware_addresses_visible(routes));
  EXPECT_TRUE(hardware_addresses_visible(home_network().parse()));
}

TEST(ConnectionPath, AVpnsHalfRoutesAreNotDefaultRoutes) {
  dump_t dump;
  dump.add(RTF_UP | RTF_GATEWAY, {v4("0.0.0.0"), v4("100.64.0.1"), v4_mask("128.0.0.0")});
  const auto routes = dump.parse();
  ASSERT_EQ(routes.size(), 1u);
  EXPECT_FALSE(routes[0].is_default);
}

TEST(ConnectionPath, ARouteThroughAnInterfaceIsNotADefaultRoute) {
  dump_t dump;
  dump.add(RTF_UP | RTF_GATEWAY, {v4("0.0.0.0"), link(std::nullopt, "utun3")});
  const auto routes = dump.parse();
  ASSERT_EQ(routes.size(), 1u);
  EXPECT_FALSE(routes[0].is_default);
  EXPECT_TRUE(gateway_macs(routes).empty());
}

TEST(ConnectionPath, SkipsEntriesThatArentIpOrHaveNoDestination) {
  dump_t dump;
  dump.add(RTF_UP, {link(ipad_mac)});
  dump.add(RTF_UP, {std::vector<std::byte> {}, v4("10.0.0.1")});
  dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v4("10.0.0.50"), link(ipad_mac)}, RTM_VERSION + 1);
  dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v4("10.0.0.50"), link(ipad_mac)});
  const auto routes = dump.parse();
  ASSERT_EQ(routes.size(), 1u);
  EXPECT_EQ(routes[0].link_address, ipad_mac);
}

TEST(ConnectionPath, StopsAtAnEntryCutShort) {
  auto dump = home_network();
  dump.bytes.resize(dump.bytes.size() - 1);
  EXPECT_EQ(dump.parse().size(), 7u);
}

TEST(ConnectionPath, StopsAtAnEntryWithABadLength) {
  dump_t dump;
  dump.add(RTF_UP | RTF_HOST | RTF_LLINFO, {v4("10.0.0.50"), link(ipad_mac)});
  rt_msghdr header;
  std::memcpy(&header, dump.bytes.data(), sizeof(header));
  header.rtm_msglen = 0;
  std::memcpy(dump.bytes.data(), &header, sizeof(header));
  EXPECT_TRUE(dump.parse().empty());
}

TEST(ConnectionPath, AnEmptyDumpHasNoRoutes) {
  EXPECT_TRUE(parse_routes({}).empty());
}

TEST(ConnectionPath, FindsTheRoutersHardwareAddressOnce) {
  EXPECT_EQ(gateway_macs(home_network().parse()), std::vector {router_mac});
}

TEST(ConnectionPath, ARouterThatIsntANeighborHasNoHardwareAddress) {
  dump_t dump;
  dump.add(RTF_UP | RTF_GATEWAY, {v4("0.0.0.0"), v4("10.0.0.1")});
  EXPECT_TRUE(gateway_macs(dump.parse()).empty());
}

TEST(ConnectionPath, FindsANeighborByAddressIgnoringItsInterface) {
  const auto routes = home_network().parse();
  EXPECT_EQ(neighbor_mac(routes, boost::asio::ip::make_address("10.0.0.50")), ipad_mac);
  EXPECT_EQ(neighbor_mac(routes, boost::asio::ip::make_address("fe80::1%en0")), router_mac);
  EXPECT_EQ(neighbor_mac(routes, boost::asio::ip::make_address("::ffff:10.0.0.50")), ipad_mac);
  EXPECT_FALSE(neighbor_mac(routes, boost::asio::ip::make_address("10.0.0.99")));
}

TEST(ConnectionPath, UsbAndTheMacItselfAreDirect) {
  const auto routes = home_network().parse();
  EXPECT_EQ(classify("203.0.113.9", true, routes), path_e::usb);
  EXPECT_EQ(classify("127.0.0.1", false, routes), path_e::this_mac);
  EXPECT_EQ(classify("::1", false, routes), path_e::this_mac);
  EXPECT_EQ(classify("::ffff:127.0.0.1", false, routes), path_e::this_mac);
}

TEST(ConnectionPath, ADeviceOnTheMacsNetworkIsANeighbor) {
  const auto routes = home_network().parse();
  EXPECT_EQ(classify("10.0.0.50", false, routes), path_e::neighbor);
  EXPECT_EQ(classify("fd03::50", false, routes), path_e::neighbor);
  EXPECT_EQ(classify("::ffff:10.0.0.50", false, routes), path_e::neighbor);
}

TEST(ConnectionPath, TrafficTheRouterForwardsComesFromTheRouter) {
  const auto routes = home_network().parse();
  EXPECT_EQ(classify("fd03::1", false, routes), path_e::router);
  EXPECT_EQ(classify("10.0.0.1", false, routes), path_e::router);
}

TEST(ConnectionPath, AClientOffTheMacsNetworkIsBeyondIt) {
  EXPECT_EQ(classify("203.0.113.9", false, home_network().parse()), path_e::beyond_network);
}

TEST(ConnectionPath, ANeighborWhoseHardwareAddressIsHiddenCountsAsBeyondTheNetwork) {
  EXPECT_EQ(classify("fd03::4db", false, hidden_network().parse()), path_e::beyond_network);
}

TEST(ConnectionPath, AnUnreadableAddressIsUnreadable) {
  EXPECT_EQ(classify("not an address", false, home_network().parse()), path_e::unreadable);
}

TEST(ConnectionPath, OnlyUsbTheMacAndNeighborsAreDirect) {
  EXPECT_TRUE(is_direct(path_e::usb));
  EXPECT_TRUE(is_direct(path_e::this_mac));
  EXPECT_TRUE(is_direct(path_e::neighbor));
  EXPECT_FALSE(is_direct(path_e::router));
  EXPECT_FALSE(is_direct(path_e::beyond_network));
  EXPECT_FALSE(is_direct(path_e::unreadable));
}

TEST(ConnectionPath, DescribesEveryPath) {
  EXPECT_EQ(describe(path_e::usb), "over USB");
  EXPECT_EQ(describe(path_e::this_mac), "from this Mac");
  EXPECT_EQ(describe(path_e::neighbor), "from a device on this Mac's network");
  EXPECT_EQ(describe(path_e::router), "through the router, which forwards it with its own address");
  EXPECT_EQ(describe(path_e::beyond_network), "from beyond this Mac's network");
  EXPECT_EQ(describe(path_e::unreadable), "from an address that couldn't be read");
}

TEST(ConnectionPath, MapsEveryPathToApiKey) {
  EXPECT_EQ(key(path_e::usb), "usb");
  EXPECT_EQ(key(path_e::this_mac), "this_mac");
  EXPECT_EQ(key(path_e::neighbor), "neighbor");
  EXPECT_EQ(key(path_e::router), "router");
  EXPECT_EQ(key(path_e::beyond_network), "beyond_network");
  EXPECT_EQ(key(path_e::unreadable), "");
}

TEST(ConnectionPath, ReadsThisMacsRoutingTable) {
  const auto routes = read_routes();
  ASSERT_FALSE(routes.empty());
  const bool has_default = std::any_of(routes.begin(), routes.end(), [](const route_t &route) {
    return route.is_default;
  });
  if (!has_default) {
    GTEST_SKIP() << "This Mac has no default route";
  }
  if (!hardware_addresses_visible(routes)) {
    GTEST_SKIP() << "This process has no Local Network access, so macOS hides hardware addresses";
  }
  // The router answered ARP or NDP for this Mac to reach anything beyond its network.
  EXPECT_FALSE(gateway_macs(routes).empty());
}

TEST(ConnectionPath, UsesTheTableTheAppRead) {
  const auto routes = read_routes(home_network().bytes);
  ASSERT_EQ(routes.size(), home_network().parse().size());
  EXPECT_EQ(classify("10.0.0.50", false, routes), path_e::neighbor);
  EXPECT_TRUE(hardware_addresses_visible(routes));
}

TEST(ConnectionPath, ReadsItsOwnTableWithoutTheApp) {
  EXPECT_FALSE(read_routes(std::nullopt).empty());
  EXPECT_FALSE(read_routes(std::vector<std::byte> {}).empty());  // the app read nothing
  dump_t foreign;
  foreign.add(RTF_UP, {v4("10.0.0.0")}, RTM_VERSION + 1);
  EXPECT_FALSE(read_routes(foreign.bytes).empty());  // nothing usable in what the app sent
}
