/**
 * @file src/platform/macos/connection_path.h
 * @brief Tells whether a client reached the Mac directly (over USB, or from the Mac's own network) or through a router.
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>

/**
 * @brief How a client's connection reaches the Mac, read from the Mac's routing table.
 * @details The routing table holds the default routes and, as host entries, the ARP and NDP
 *          neighbors with their hardware addresses. A client on the Mac's network is a neighbor
 *          with its own hardware address. One behind a router, on the internet or forwarded by a
 *          router that puts its own address on the traffic (as a NAT66 port forward does), is
 *          either no neighbor at all or has the hardware address of the router the default route
 *          goes through.
 *
 *          macOS shows other devices' neighbor entries only to a process with Local Network access.
 *          Without it, IPv4 neighbors are left out, and hardware addresses read 02:00:00:00:00:00.
 */
namespace platf::macos_connection_path {
  /// A hardware (Ethernet or Wi-Fi) address.
  using mac_address_t = std::array<std::uint8_t, 6>;

  /// An entry of the routing table, as a routing table dump has it.
  struct route_t {
    boost::asio::ip::address destination;  ///< The address or network the entry is for.
    std::optional<boost::asio::ip::address> gateway;  ///< The router a route goes through.
    std::optional<mac_address_t> link_address;  ///< A neighbor entry's hardware address, unless macOS hid it.
    bool is_default = false;  ///< Whether it's a default route, for every destination.
  };

  /// How a client reached the Mac.
  enum class path_e {
    usb,  ///< Over USB.
    this_mac,  ///< From the Mac itself.
    neighbor,  ///< From a device on the Mac's network.
    router,  ///< Forwarded by the router, with its address.
    beyond_network,  ///< From beyond the Mac's network, or a device whose hardware address macOS hid.
    unreadable,  ///< From an address that couldn't be read.
  };

  /**
   * @brief Read the entries of a routing table dump (sysctl NET_RT_DUMP or NET_RT_FLAGS).
   * @details Entries that aren't IPv4 or IPv6 are skipped, and a dump that ends mid-entry ends
   *          the list. Link-local IPv6 addresses lose the interface index the kernel embeds in them.
   * @param dump The routing messages.
   * @return The entries.
   */
  std::vector<route_t> parse_routes(std::span<const std::byte> dump);

  /**
   * @brief The hardware addresses of the routers the default routes go through.
   * @param routes The routing table.
   * @return The routers' addresses that are known, each once.
   */
  std::vector<mac_address_t> gateway_macs(const std::vector<route_t> &routes);

  /**
   * @brief A neighbor's hardware address.
   * @param routes The routing table.
   * @param address The neighbor's address; an IPv6 interface (scope) is ignored.
   * @return The hardware address, or nullopt when the routing table has none for the address.
   */
  std::optional<mac_address_t> neighbor_mac(const std::vector<route_t> &routes, const boost::asio::ip::address &address);

  /**
   * @brief Whether the routing table shows any hardware address, which macOS hides from a process without Local Network access.
   * @param routes The routing table.
   * @return True when at least one entry has a hardware address.
   */
  bool hardware_addresses_visible(const std::vector<route_t> &routes);

  /**
   * @brief How a client reached the Mac.
   * @param client_address The client's address, as text.
   * @param usb Whether the client streams over USB.
   * @param routes The routing table.
   * @return The path.
   */
  path_e classify(const std::string &client_address, bool usb, const std::vector<route_t> &routes);

  /**
   * @brief Whether a path reaches the Mac directly, without a router in between.
   * @param path The path.
   * @return True over USB, from the Mac itself, and from a device on its network.
   */
  bool is_direct(path_e path);

  /**
   * @brief A path in words, for the log.
   * @param path The path.
   * @return The description.
   */
  std::string_view describe(path_e path);

  /**
   * @brief Stable machine-readable identifier for a connection path, for API responses and history storage.
   * @param path The path.
   * @return One of `"usb"`, `"this_mac"`, `"neighbor"`, `"router"`, `"beyond_network"`, or `""` when unreadable.
   */
  std::string_view key(path_e path);

  /**
   * @brief The Mac's routing table: its routes, and its IPv4 and IPv6 neighbors.
   * @return The entries, or none when the table can't be read.
   */
  std::vector<route_t> read_routes();

  /**
   * @brief The routing table the native app read for this process, or the Mac's own when the app gave none.
   * @details macOS grants Local Network access by the bundle's main executable. When Sunshine Enhanced runs
   *          as the native app's service, that executable is the app, so only the app's copy of the
   *          table shows other devices' hardware addresses (see native_host::routing_table()).
   * @param app_dump The routing messages the app sent, or nullopt when there is no app or it didn't answer.
   * @return The entries.
   */
  std::vector<route_t> read_routes(const std::optional<std::vector<std::byte>> &app_dump);
}  // namespace platf::macos_connection_path
