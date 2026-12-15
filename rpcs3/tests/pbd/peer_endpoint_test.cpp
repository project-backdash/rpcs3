#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS // inet_addr stays the IPv4 parser, exactly as in the peer socket setup
#endif
#include "pbd_test.h"

#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"

#include <string>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

using pbd::test::check;

namespace
{
	using namespace pbd::peer_endpoint;

	endpoint groups(const std::array<unsigned, 8>& value, std::uint16_t port_network)
	{
		std::array<std::uint8_t, 16> bytes{};
		for (std::size_t i = 0; i < 8; i++)
		{
			bytes[2 * i] = static_cast<std::uint8_t>(value[i] >> 8);
			bytes[2 * i + 1] = static_cast<std::uint8_t>(value[i]);
		}
		return make_v6(bytes, port_network);
	}
} // namespace

static void canonical_ipv6_text(std::uint16_t port)
{
	// RFC 5952 text.
	check(address_text(groups({0, 0, 0, 0, 0, 0, 0, 0}, port)) == "::");
	check(address_text(groups({1, 0, 0, 0, 0, 0, 0, 0}, port)) == "1::");
	check(address_text(groups({1, 0, 0, 2, 0, 0, 0, 3}, port)) == "1:0:0:2::3");      // the longest run
	check(address_text(groups({1, 0, 0, 2, 3, 0, 0, 4}, port)) == "1::2:3:0:0:4");    // the first of equal runs
	check(address_text(groups({1, 0, 2, 3, 4, 5, 6, 7}, port)) == "1:0:2:3:4:5:6:7"); // a single zero group stays
	check(address_text(groups({0x2001, 0xdb8, 0xa, 0xbc, 0xdef, 0x1234, 0xffff, 0x10}, port)) == "2001:db8:a:bc:def:1234:ffff:10");
	check(address_text(endpoint{}) == "none");
}

PBD_TEST(PbdPeerEndpoint, Checks)
{
	check(pbd::socket::startup());
	const std::uint16_t port = htons(7000);

	// IPv4 text: inet_addr decides; address_text gives the dotted form back.
	const auto v4 = parse_address("192.0.2.7", port);
	check(v4 && v4->kind == family::v4 && v4->port == port);
	check(v4->address[0] == 192 && v4->address[1] == 0 && v4->address[2] == 2 && v4->address[3] == 7 && v4->address[4] == 0 && v4->address[15] == 0);
	check(address_text(*v4) == "192.0.2.7" && host_port(*v4) == 7000);
	check(!is_loopback(*v4));
	const auto loopback4 = parse_address("127.0.0.1", port);
	check(loopback4 && loopback4->kind == family::v4 && is_loopback(*loopback4));
	const auto other127 = parse_address("127.0.0.2", port);
	check(other127 && !is_loopback(*other127)); // Only exactly 127.0.0.1 binds loopback.
	check(!parse_address("not-an-address", port));
	check(!parse_address("255.255.255.255", port)); // The broadcast address is refused.
	check(!parse_address("127.1", port));           // Only a dotted quad is an IPv4 address.
	check(!parse_address("1", port));
	check(!parse_address("0x7f.0.0.1", port));
	check(!parse_address("[2001:db8::5]", port)); // The launcher passes IPv6 without brackets.

	// IPv6 literals.
	const auto v6 = parse_address("2001:db8::5", port);
	check(v6 && v6->kind == family::v6 && v6->port == port);
	check(v6->address[0] == 0x20 && v6->address[1] == 0x01 && v6->address[2] == 0x0d && v6->address[3] == 0xb8 && v6->address[15] == 5);
	check(address_text(*v6) == "2001:db8::5" && !is_loopback(*v6));
	const auto spelled = parse_address("2001:0DB8:0000:0000:0000:0000:0000:0005", port);
	check(spelled && *spelled == *v6);
	const auto loopback6 = parse_address("::1", port);
	check(loopback6 && loopback6->kind == family::v6 && is_loopback(*loopback6) && address_text(*loopback6) == "::1");
	// An IPv4-mapped literal is the IPv4 peer it names (an IPv6-only socket could not reach it).
	const auto mapped = parse_address("::ffff:192.0.2.7", port);
	check(mapped && *mapped == *v4);

	// Comparison: family, address and port all count.
	check(*v6 == *v6 && !(*v6 != *v6));
	check(*v6 != *parse_address("2001:db8::5", htons(7001)));
	check(*v6 != *parse_address("2001:db8::6", port));
	std::array<std::uint8_t, 16> v4_bytes_as_v6{};
	v4_bytes_as_v6[0] = 192;
	v4_bytes_as_v6[2] = 2;
	v4_bytes_as_v6[3] = 7;
	check(make_v6(v4_bytes_as_v6, port) != *v4);
	check(make_v4(::inet_addr("192.0.2.7"), port) == *v4);
	check(endpoint{} != *v4 && endpoint{} == endpoint{});

	canonical_ipv6_text(port);
	// sockaddr round trips with the lengths sendto and recvfrom use.
	sockaddr_storage storage{};
	check(to_sockaddr(*v6, storage) == static_cast<int>(sizeof(sockaddr_in6)));
	const auto& in6 = reinterpret_cast<const sockaddr_in6&>(storage);
	check(in6.sin6_family == AF_INET6 && in6.sin6_port == port && in6.sin6_scope_id == 0);
	check(from_sockaddr(storage, sizeof(sockaddr_in6)) == *v6);
	check(from_sockaddr(storage, sizeof(sockaddr_in)).kind == family::none);
	check(to_sockaddr(*v4, storage) == static_cast<int>(sizeof(sockaddr_in)));
	const auto& in4 = reinterpret_cast<const sockaddr_in&>(storage);
	check(in4.sin_family == AF_INET && in4.sin_addr.s_addr == ::inet_addr("192.0.2.7") && in4.sin_port == port);
	check(from_sockaddr(storage, sizeof(sockaddr_in)) == *v4);
	check(to_sockaddr(endpoint{}, storage) == 0);
	check(from_sockaddr(storage, sizeof(storage)).kind == family::none);

	// The pinned source is only ever a global unicast IPv6 address: none for an IPv4 peer, and none toward ::1 (whose source
	// is ::1, or no route at all without IPv6), so loopback sessions keep binding ::1.
	check(!v6_source_toward(*v4));
	check(!v6_source_toward(*loopback6));

	// The shared target hands back exactly what was stored.
	shared_endpoint shared;
	check(shared.load() == endpoint{});
	shared.store(*v6);
	check(shared.load() == *v6);
	shared.store(*v4);
	check(shared.load() == *v4);

	// Logs name an endpoint by its private label: stable for the same address and port, different for another port or
	// address, and never the address itself.
	const auto label = private_label(*v4);
	check(label.size() == 11 && label.starts_with("v4-") && label == private_label(*v4));
	check(label.find_first_not_of("0123456789abcdef", 3) == std::string::npos);
	auto other_port = *v4;
	other_port.port = htons(7001);
	check(private_label(other_port) != label && private_label(*v6) != label && private_label(*v6).starts_with("v6-"));

	// A log line says an endpoint's scope, private label and port; run files write the scope beside the label. Without the
	// address, a report still tells a session on this PC, on a private network and over the internet apart, and a dropped
	// datagram's source port still shows.
	check(text(*v4) == "public " + label + ":7000");
	const auto scope_of = [port](const char* address)
	{
		const auto parsed = parse_address(address, port);
		check(parsed.has_value());
		const auto said = text(*parsed);
		return said.substr(0, said.find(' '));
	};
	for (const char* address : {"127.0.0.1", "127.0.0.2", "::1"})
		check(scope_of(address) == "loopback");
	// The private ranges (both ends of 172.16/12, 100.64/10, fc00::/7 and fe80::/10, whose masks end inside a byte), then the
	// addresses just outside them, which are public.
	for (const char* address : {"10.0.0.2", "172.16.0.1", "172.31.255.254", "192.168.1.20", "169.254.3.4", "100.64.0.1", "100.127.255.254"})
		check(scope_of(address) == "private");
	for (const char* address : {"fc00::1", "fd12:3456::1", "fe80::1", "febf::1"})
		check(scope_of(address) == "private");
	for (const char* address : {"11.0.0.1", "172.15.255.254", "172.32.0.1", "192.169.0.1", "169.253.0.1", "100.63.255.254", "100.128.0.1", "192.0.2.7"})
		check(scope_of(address) == "public");
	for (const char* address : {"2001:db8::5", "fbff::1", "fec0::1"})
		check(scope_of(address) == "public");
	check(text(endpoint{}).starts_with("none none-"));

	pbd::socket::cleanup();
}
