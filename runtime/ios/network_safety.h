#pragma once

#include <cstdint>
#include <netinet/in.h>

namespace pes17::ios::net {

// Host byte order. Reject private, shared, documentation, benchmarking,
// multicast, and reserved IPv4 ranges before an HTTPS download is started.
inline constexpr bool IsNonPublicIPv4Address(uint32_t ip) noexcept {
    return
        (ip & 0xff000000u) == 0x00000000u || // 0.0.0.0/8
        (ip & 0xff000000u) == 0x0a000000u || // 10.0.0.0/8
        (ip & 0xffc00000u) == 0x64400000u || // 100.64.0.0/10 (shared address space)
        (ip & 0xff000000u) == 0x7f000000u || // 127.0.0.0/8
        (ip & 0xffff0000u) == 0xa9fe0000u || // 169.254.0.0/16
        (ip & 0xfff00000u) == 0xac100000u || // 172.16.0.0/12
        (ip & 0xffffff00u) == 0xc0000000u || // 192.0.0.0/24
        (ip & 0xffffff00u) == 0xc0000200u || // 192.0.2.0/24
        (ip & 0xffffff00u) == 0xc0586300u || // 192.88.99.0/24
        (ip & 0xffff0000u) == 0xc0a80000u || // 192.168.0.0/16
        (ip & 0xfffe0000u) == 0xc6120000u || // 198.18.0.0/15
        (ip & 0xffffff00u) == 0xc6336400u || // 198.51.100.0/24
        (ip & 0xffffff00u) == 0xcb007100u || // 203.0.113.0/24
        (ip & 0xf0000000u) == 0xe0000000u || // 224.0.0.0/4 multicast
        (ip & 0xf0000000u) == 0xf0000000u;   // 240.0.0.0/4 reserved
}

// Reject non-public IPv6 scopes and apply the same IPv4 policy to IPv4-mapped
// IPv6 addresses. The address bytes are used directly to avoid host-endian
// ambiguity when extracting the mapped IPv4 address.
inline bool IsNonPublicIPv6Address(const in6_addr& address) noexcept {
    const uint8_t* bytes = address.s6_addr;

    // IPv4-mapped IPv6 uses the IPv4 policy, including public IPv4 addresses.
    if (IN6_IS_ADDR_V4MAPPED(&address)) {
        const uint32_t ipv4 =
            (static_cast<uint32_t>(bytes[12]) << 24) |
            (static_cast<uint32_t>(bytes[13]) << 16) |
            (static_cast<uint32_t>(bytes[14]) << 8) |
            static_cast<uint32_t>(bytes[15]);
        return IsNonPublicIPv4Address(ipv4);
    }
    if (IN6_IS_ADDR_UNSPECIFIED(&address) ||
        IN6_IS_ADDR_LOOPBACK(&address) ||
        IN6_IS_ADDR_MULTICAST(&address) ||
        IN6_IS_ADDR_LINKLOCAL(&address) ||
        IN6_IS_ADDR_SITELOCAL(&address) ||
        (bytes[0] & 0xfeu) == 0xfcu || // fc00::/7 unique-local
        (bytes[0] & 0xe0u) != 0x20u || // only 2000::/3 global-unicast space
        (bytes[0] == 0x20u && bytes[1] == 0x01u &&
         bytes[2] == 0x0du && bytes[3] == 0xb8u) || // 2001:db8::/32 documentation
        (bytes[0] == 0x20u && bytes[1] == 0x01u &&
         bytes[2] == 0x00u && (bytes[3] & 0xfeu) == 0x00u) || // 2001:0000::/23 protocol assignments
        (bytes[0] == 0x20u && bytes[1] == 0x02u) || // 2002::/16 6to4 (embedded IPv4)
        (bytes[0] == 0x3fu && (bytes[1] & 0xf0u) == 0xf0u)) { // 3fff::/20 documentation
        return true;
    }

    return false;
}

} // namespace pes17::ios::net
