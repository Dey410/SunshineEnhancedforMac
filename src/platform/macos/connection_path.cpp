/**
 * @file src/platform/macos/connection_path.cpp
 * @brief Tells whether a client reached the Mac directly (over USB, or from the Mac's own network) or through a router.
 */
// standard includes
#include <algorithm>
#include <cerrno>
#include <cstring>

// platform includes
#include <arpa/inet.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/sysctl.h>

// local includes
#include "connection_path.h"

namespace platf::macos_connection_path {
  namespace {
    namespace ip = boost::asio::ip;

    /// What macOS shows in place of a hardware address it hides.
    constexpr mac_address_t hidden_mac {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};

    /// Each address in a routing message takes its length rounded up to 32 bits, or 32 bits when empty.
    std::size_t padded_length(const std::size_t length) {
      return length == 0 ? sizeof(std::uint32_t) : 1 + ((length - 1) | (sizeof(std::uint32_t) - 1));
    }

    /// An address from a routing message, copied out so it's aligned. A short one (as netmasks are) reads as zeros past its end.
    sockaddr_storage copy_address(const std::byte *data, const std::size_t available) {
      sockaddr_storage storage {};
      const auto length = std::min({static_cast<std::size_t>(std::to_integer<std::uint8_t>(data[0])), available, sizeof(storage)});
      std::memcpy(&storage, data, length);
      return storage;
    }

    std::optional<ip::address> ip_of(const sockaddr_storage &storage) {
      if (storage.ss_family == AF_INET) {
        sockaddr_in in;
        std::memcpy(&in, &storage, sizeof(in));
        return ip::address_v4 {ntohl(in.sin_addr.s_addr)};
      }
      if (storage.ss_family == AF_INET6) {
        sockaddr_in6 in6;
        std::memcpy(&in6, &storage, sizeof(in6));
        ip::address_v6::bytes_type bytes;
        std::memcpy(bytes.data(), &in6.sin6_addr, bytes.size());
        // The kernel keeps a link-local address's interface index in its third and fourth bytes.
        if (bytes[0] == 0xfe && (bytes[1] & 0xc0) == 0x80) {
          bytes[2] = 0;
          bytes[3] = 0;
        }
        return ip::address_v6 {bytes};
      }
      return std::nullopt;
    }

    std::optional<mac_address_t> mac_of(const sockaddr_storage &storage) {
      if (storage.ss_family != AF_LINK) {
        return std::nullopt;
      }
      sockaddr_dl link;
      std::memcpy(&link, &storage, sizeof(link));
      const std::size_t offset = offsetof(sockaddr_dl, sdl_data) + link.sdl_nlen;
      mac_address_t mac;
      if (link.sdl_alen != mac.size() || offset + mac.size() > sizeof(storage)) {
        return std::nullopt;
      }
      std::memcpy(mac.data(), reinterpret_cast<const std::uint8_t *>(&storage) + offset, mac.size());
      if (mac == hidden_mac) {
        return std::nullopt;
      }
      return mac;
    }

    /// The address without an IPv6 interface, and an IPv4 address mapped into IPv6 as plain IPv4.
    ip::address plain(const ip::address &address) {
      if (!address.is_v6()) {
        return address;
      }
      const auto v6 = address.to_v6();
      if (v6.is_v4_mapped()) {
        return ip::make_address_v4(ip::v4_mapped, v6);
      }
      return ip::address_v6 {v6.to_bytes()};
    }

    /// Whether a netmask leaves every address in, as a default route's does. A missing one does too.
    bool matches_everything(const std::optional<sockaddr_storage> &netmask) {
      if (!netmask) {
        return true;
      }
      const auto address = ip_of(*netmask);
      return !address || address->is_unspecified();
    }

    std::vector<route_t> dump_routes(int family, int operation, int flags) {
      int mib[] = {CTL_NET, PF_ROUTE, 0, family, operation, flags};
      // The table can grow between asking for its size and reading it.
      for (int attempt = 0; attempt < 3; ++attempt) {
        std::size_t size = 0;
        if (sysctl(mib, static_cast<u_int>(std::size(mib)), nullptr, &size, nullptr, 0) != 0) {
          return {};
        }
        std::vector<std::byte> dump(size + size / 4 + 1024);
        size = dump.size();
        if (sysctl(mib, static_cast<u_int>(std::size(mib)), dump.data(), &size, nullptr, 0) == 0) {
          return parse_routes(std::span {dump.data(), size});
        }
        if (errno != ENOMEM) {
          return {};
        }
      }
      return {};
    }
  }  // namespace

  std::vector<route_t> parse_routes(const std::span<const std::byte> dump) {
    std::vector<route_t> routes;
    std::size_t offset = 0;
    while (offset + sizeof(rt_msghdr) <= dump.size()) {
      rt_msghdr header;
      std::memcpy(&header, dump.data() + offset, sizeof(header));
      if (header.rtm_msglen < sizeof(rt_msghdr) || offset + header.rtm_msglen > dump.size()) {
        break;
      }
      const auto *cursor = dump.data() + offset + sizeof(rt_msghdr);
      const auto *end = dump.data() + offset + header.rtm_msglen;
      offset += header.rtm_msglen;
      if (header.rtm_version != RTM_VERSION) {
        continue;
      }

      std::array<std::optional<sockaddr_storage>, RTAX_MAX> addresses;
      for (int index = 0; index < RTAX_MAX && cursor < end; ++index) {
        if ((header.rtm_addrs & (1 << index)) == 0) {
          continue;
        }
        const auto available = static_cast<std::size_t>(end - cursor);
        addresses[index] = copy_address(cursor, available);
        cursor += std::min(padded_length(std::to_integer<std::uint8_t>(cursor[0])), available);
      }

      const auto destination = addresses[RTAX_DST] ? ip_of(*addresses[RTAX_DST]) : std::nullopt;
      if (!destination) {
        continue;
      }
      route_t route {.destination = *destination};
      if (addresses[RTAX_GATEWAY]) {
        route.gateway = ip_of(*addresses[RTAX_GATEWAY]);
        route.link_address = mac_of(*addresses[RTAX_GATEWAY]);
      }
      route.is_default = (header.rtm_flags & RTF_GATEWAY) != 0 && route.gateway && destination->is_unspecified() &&
                         matches_everything(addresses[RTAX_NETMASK]);
      routes.push_back(std::move(route));
    }
    return routes;
  }

  std::vector<mac_address_t> gateway_macs(const std::vector<route_t> &routes) {
    std::vector<mac_address_t> macs;
    for (const auto &route : routes) {
      if (!route.is_default) {
        continue;
      }
      const auto mac = neighbor_mac(routes, *route.gateway);
      if (mac && std::find(macs.begin(), macs.end(), *mac) == macs.end()) {
        macs.push_back(*mac);
      }
    }
    return macs;
  }

  std::optional<mac_address_t> neighbor_mac(const std::vector<route_t> &routes, const boost::asio::ip::address &address) {
    const auto wanted = plain(address);
    for (const auto &route : routes) {
      if (route.link_address && route.destination == wanted) {
        return route.link_address;
      }
    }
    return std::nullopt;
  }

  bool hardware_addresses_visible(const std::vector<route_t> &routes) {
    return std::any_of(routes.begin(), routes.end(), [](const route_t &route) {
      return route.link_address.has_value();
    });
  }

  path_e classify(const std::string &client_address, const bool usb, const std::vector<route_t> &routes) {
    if (usb) {
      return path_e::usb;
    }
    boost::system::error_code ec;
    const auto address = ip::make_address(client_address, ec);
    if (ec) {
      return path_e::unreadable;
    }
    if (plain(address).is_loopback()) {
      return path_e::this_mac;
    }
    const auto mac = neighbor_mac(routes, address);
    if (!mac) {
      return path_e::beyond_network;
    }
    const auto routers = gateway_macs(routes);
    return std::find(routers.begin(), routers.end(), *mac) == routers.end() ? path_e::neighbor : path_e::router;
  }

  bool is_direct(const path_e path) {
    return path == path_e::usb || path == path_e::this_mac || path == path_e::neighbor;
  }

  std::string_view describe(const path_e path) {
    switch (path) {
      case path_e::usb:
        return "over USB";
      case path_e::this_mac:
        return "from this Mac";
      case path_e::neighbor:
        return "from a device on this Mac's network";
      case path_e::router:
        return "through the router, which forwards it with its own address";
      case path_e::beyond_network:
        return "from beyond this Mac's network";
      case path_e::unreadable:
        break;
    }
    return "from an address that couldn't be read";
  }

  std::string_view key(const path_e path) {
    switch (path) {
      case path_e::usb:
        return "usb";
      case path_e::this_mac:
        return "this_mac";
      case path_e::neighbor:
        return "neighbor";
      case path_e::router:
        return "router";
      case path_e::beyond_network:
        return "beyond_network";
      case path_e::unreadable:
        break;
    }
    return "";
  }

  std::vector<route_t> read_routes(const std::optional<std::vector<std::byte>> &app_dump) {
    if (app_dump) {
      if (auto routes = parse_routes(*app_dump); !routes.empty()) {
        return routes;
      }
    }
    return read_routes();
  }

  std::vector<route_t> read_routes() {
    // The full dump has the default routes; the neighbors come from their own dumps.
    auto routes = dump_routes(AF_UNSPEC, NET_RT_DUMP, 0);
    for (const int family : {AF_INET, AF_INET6}) {
      auto neighbors = dump_routes(family, NET_RT_FLAGS, RTF_LLINFO);
      routes.insert(routes.end(), neighbors.begin(), neighbors.end());
    }
    return routes;
  }
}  // namespace platf::macos_connection_path
