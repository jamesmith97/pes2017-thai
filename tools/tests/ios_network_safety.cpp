#include "network_safety.h"

#include <arpa/inet.h>
#include <cstdint>
#include <iostream>
#include <string>

namespace {
uint32_t IPv4(unsigned a, unsigned b, unsigned c, unsigned d) {
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(c) << 8) |
           static_cast<uint32_t>(d);
}

bool CheckIPv4(unsigned a, unsigned b, unsigned c, unsigned d, bool expected) {
    const bool actual = pes17::ios::net::IsNonPublicIPv4Address(IPv4(a, b, c, d));
    if (actual == expected) return true;
    std::cerr << "IPv4 policy mismatch for " << a << "." << b << "." << c << "." << d
              << ": expected " << expected << ", got " << actual << "\n";
    return false;
}

bool CheckIPv6(const char* text, bool expected) {
    in6_addr address{};
    if (inet_pton(AF_INET6, text, &address) != 1) {
        std::cerr << "Invalid IPv6 test literal: " << text << "\n";
        return false;
    }
    const bool actual = pes17::ios::net::IsNonPublicIPv6Address(address);
    if (actual == expected) return true;
    std::cerr << "IPv6 policy mismatch for " << text
              << ": expected " << expected << ", got " << actual << "\n";
    return false;
}
}

int main() {
    bool ok = true;
    ok &= CheckIPv4(8, 8, 8, 8, false);
    ok &= CheckIPv4(1, 1, 1, 1, false);
    ok &= CheckIPv4(0, 0, 0, 0, true);
    ok &= CheckIPv4(10, 2, 3, 4, true);
    ok &= CheckIPv4(100, 63, 255, 255, false);
    ok &= CheckIPv4(100, 64, 0, 0, true);
    ok &= CheckIPv4(100, 127, 255, 255, true);
    ok &= CheckIPv4(100, 128, 0, 0, false);
    ok &= CheckIPv4(127, 0, 0, 1, true);
    ok &= CheckIPv4(169, 254, 1, 1, true);
    ok &= CheckIPv4(172, 15, 255, 255, false);
    ok &= CheckIPv4(172, 16, 0, 0, true);
    ok &= CheckIPv4(172, 31, 255, 255, true);
    ok &= CheckIPv4(172, 32, 0, 0, false);
    ok &= CheckIPv4(192, 0, 2, 1, true);
    ok &= CheckIPv4(192, 168, 1, 1, true);
    ok &= CheckIPv4(198, 18, 0, 1, true);
    ok &= CheckIPv4(198, 20, 0, 1, false);
    ok &= CheckIPv4(198, 51, 100, 7, true);
    ok &= CheckIPv4(203, 0, 113, 5, true);
    ok &= CheckIPv4(224, 0, 0, 1, true);
    ok &= CheckIPv4(240, 0, 0, 1, true);

    ok &= CheckIPv6("2606:4700:4700::1111", false);
    ok &= CheckIPv6("2001:4860:4860::8888", false);
    ok &= CheckIPv6("4000::1", true);
    ok &= CheckIPv6("64:ff9b::808:808", true);
    ok &= CheckIPv6("2001::1", true);
    ok &= CheckIPv6("2002:0808:0808::1", true);
    ok &= CheckIPv6("3fff::1", true);
    ok &= CheckIPv6("::", true);
    ok &= CheckIPv6("::1", true);
    ok &= CheckIPv6("fe80::1", true);
    ok &= CheckIPv6("fd00::1", true);
    ok &= CheckIPv6("ff02::1", true);
    ok &= CheckIPv6("2001:db8::1", true);
    ok &= CheckIPv6("::ffff:8.8.8.8", false);
    ok &= CheckIPv6("::ffff:100.64.0.1", true);
    ok &= CheckIPv6("::ffff:192.168.1.10", true);

    if (!ok) return 1;
    std::cout << "IOS_NETWORK_SAFETY_SELF_TESTS_OK\n";
    return 0;
}
