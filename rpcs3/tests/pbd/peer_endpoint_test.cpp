#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS // Compare parsed addresses with Winsock on canonical dotted quads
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

	struct sockets
	{
		sockets()
		{
			check(pbd::socket::startup());
		}
		~sockets()
		{
			pbd::socket::cleanup();
		}
	};

	const std::uint16_t port = htons(7000);
	const endpoint v4{family::v4, {192, 0, 2, 7}, port};
	const endpoint v6 = groups({0x2001, 0xdb8, 0, 0, 0, 0, 0, 5}, port);
} // namespace

// The peer's address follows an authenticated message from elsewhere only before the target is confirmed or once it is silent.
PBD_TEST(PbdPeerEndpoint, TheTargetMovesOnlyBeforeItsFirstMessageOrAfterItsSilence)
{
	const endpoint target{family::v4, {192, 0, 2, 7}, 1}, moved{family::v4, {192, 0, 2, 7}, 2}, relay{family::v4, {127, 0, 0, 1}, 3};
	constexpr std::uint64_t heard = 1'000'000;
	check(may_learn(moved, target, {.learns = true}, heard));
	check(!may_learn(moved, target, {}, heard), "an address moved without a key or without learning");
	const target_state confirmed{.learns = true, .confirmed = true, .last_valid_us = heard};
	check(!may_learn(moved, target, confirmed, heard + path_quiet_us) && may_learn(moved, target, confirmed, heard + path_quiet_us + 1));
	check(!may_learn(moved, target, {.learns = true, .confirmed = true}, heard + path_quiet_us + 1), "between keys no silence is counted");
	// A protected link reaches or leaves the relay's local port by command, however silent the target is.
	const target_state guarded{.learns = true, .protected_link = true};
	check(may_learn(moved, target, guarded, heard) && !may_learn(relay, target, guarded, heard) && !may_learn(moved, relay, guarded, heard));
	check(may_learn(relay, target, {.learns = true}, heard));
}

PBD_TEST(PbdPeerEndpoint, OnlyADottedQuadIsAnIpv4Address)
{
	check(parse_address("192.0.2.7", port) == v4 && make_v4(::inet_addr("192.0.2.7"), port) == v4);
	check(host_port(v4) == 7000);
	check(!is_loopback(v4));
	const auto loopback4 = parse_address("127.0.0.1", port);
	check(loopback4 && loopback4->kind == family::v4 && is_loopback(*loopback4));
	const auto other127 = parse_address("127.0.0.2", port);
	check(other127 && !is_loopback(*other127)); // Only exactly 127.0.0.1 binds loopback.
	check(!parse_address("not-an-address", port));
	check(!parse_address("255.255.255.255", port)); // The broadcast address is refused.
	check(!parse_address("127.1", port));
	check(!parse_address("1", port));
	check(!parse_address("0x7f.0.0.1", port));
}

PBD_TEST(PbdPeerEndpoint, EverySpellingOfAnIpv6AddressIsTheSameEndpoint)
{
	check(parse_address("2001:db8::5", port) == v6);
	check(v6.address[0] == 0x20 && v6.address[1] == 0x01 && v6.address[2] == 0x0d && v6.address[3] == 0xb8 && v6.address[15] == 5);
	check(!is_loopback(v6));
	check(parse_address("2001:0DB8:0000:0000:0000:0000:0000:0005", port) == v6);
	check(!parse_address("[2001:db8::5]", port)); // The launcher passes IPv6 without brackets.
	const auto loopback6 = parse_address("::1", port);
	check(loopback6 && loopback6->kind == family::v6 && *loopback6 == groups({0, 0, 0, 0, 0, 0, 0, 1}, port) && is_loopback(*loopback6));
	// An IPv4-mapped literal is the IPv4 peer it names (an IPv6-only socket could not reach it).
	check(parse_address("::ffff:192.0.2.7", port) == v4);
}

PBD_TEST(PbdPeerEndpoint, FamilyAddressAndPortAllCount)
{
	check(v6 != *parse_address("2001:db8::5", htons(7001)));
	check(v6 != *parse_address("2001:db8::6", port));
	std::array<std::uint8_t, 16> v4_bytes_as_v6{};
	v4_bytes_as_v6[0] = 192;
	v4_bytes_as_v6[2] = 2;
	v4_bytes_as_v6[3] = 7;
	check(make_v6(v4_bytes_as_v6, port) != v4);
	check(endpoint{} != v4 && endpoint{} == endpoint{});
}

// With the lengths sendto and recvfrom use.
PBD_TEST(PbdPeerEndpoint, SocketAddressesConvertBothWays)
{
	sockaddr_storage storage{};
	check(to_sockaddr(v6, storage) == static_cast<int>(sizeof(sockaddr_in6)));
	const auto& in6 = reinterpret_cast<const sockaddr_in6&>(storage);
	check(in6.sin6_family == AF_INET6 && in6.sin6_port == port && in6.sin6_scope_id == 0);
	check(from_sockaddr(storage, sizeof(sockaddr_in6)) == v6);
	check(from_sockaddr(storage, sizeof(sockaddr_in)).kind == family::none);
	check(to_sockaddr(v4, storage) == static_cast<int>(sizeof(sockaddr_in)));
	const auto& in4 = reinterpret_cast<const sockaddr_in&>(storage);
	check(in4.sin_family == AF_INET && in4.sin_addr.s_addr == ::inet_addr("192.0.2.7") && in4.sin_port == port);
	check(from_sockaddr(storage, sizeof(sockaddr_in)) == v4);
	check(to_sockaddr(endpoint{}, storage) == 0);
	check(from_sockaddr(storage, sizeof(storage)).kind == family::none);
}

// The pinned source is only ever a global unicast IPv6 address: none for an IPv4 peer, and none toward ::1 (whose source is
// ::1, or no route at all without IPv6), so loopback sessions keep binding ::1.
PBD_TEST(PbdPeerEndpoint, NoSourceIsPinnedForAnIpv4OrALocalPeer)
{
	const sockets started;
	check(!v6_source_toward(v4));
	check(!v6_source_toward(*parse_address("::1", port)));
}

PBD_TEST(PbdPeerEndpoint, TheSharedTargetReturnsWhatWasStored)
{
	shared_endpoint shared;
	check(shared.load() == endpoint{});
	shared.store(v6);
	check(shared.load() == v6);
	shared.store(v4);
	check(shared.load() == v4);
}

// Logs name an endpoint by its private label: stable for the same address and port, different for another port or address,
// and never the address itself.
PBD_TEST(PbdPeerEndpoint, LogsNameAnEndpointByALabel)
{
	const auto label = private_label(v4);
	check(label.size() == 11 && label.starts_with("v4-") && label == private_label(v4));
	check(label.find_first_not_of("0123456789abcdef", 3) == std::string::npos);
	auto other_port = v4;
	other_port.port = htons(7001);
	check(private_label(other_port) != label && private_label(v6) != label && private_label(v6).starts_with("v6-"));
	check(text(v4) == "public " + label + ":7000");
	check(text(endpoint{}).starts_with("none none-"));
}

// A log line says an endpoint's scope, private label and port; run files write the scope beside the label. Without the
// address, a report still tells a session on this PC, on a private network and over the internet apart, and a dropped
// datagram's source port still shows.
PBD_TEST(PbdPeerEndpoint, LogsTellLocalPrivateAndPublicAddressesApart)
{
	const auto scope_of = [](const char* address)
	{
		const auto parsed = parse_address(address, port);
		check(parsed.has_value());
		const auto said = text(*parsed);
		return said.substr(0, said.find(' '));
	};
	for (const char* address : {"127.0.0.1", "127.0.0.2", "::1"})
		check(scope_of(address) == "loopback", address);
	// The private ranges (both ends of 172.16/12, 100.64/10, fc00::/7 and fe80::/10, whose masks end inside a byte), then the
	// addresses just outside them, which are public.
	for (const char* address : {"10.0.0.2", "172.16.0.1", "172.31.255.254", "192.168.1.20", "169.254.3.4", "100.64.0.1", "100.127.255.254"})
		check(scope_of(address) == "private", address);
	for (const char* address : {"fc00::1", "fd12:3456::1", "fe80::1", "febf::1"})
		check(scope_of(address) == "private", address);
	for (const char* address : {"11.0.0.1", "172.15.255.254", "172.32.0.1", "192.169.0.1", "169.253.0.1", "100.63.255.254", "100.128.0.1", "192.0.2.7"})
		check(scope_of(address) == "public", address);
	for (const char* address : {"2001:db8::5", "fbff::1", "fec0::1"})
		check(scope_of(address) == "public", address);
}

PBD_TEST(PbdPeerEndpoint, AFailedPrivateLabelOmitsTheWholeNotice)
{
	bool reported = false;
	pbd::peer_endpoint::report_binding({}, {}, true, [](const auto&) -> std::string
		{
			throw std::bad_alloc{};
		},
		[&](const auto&, const auto&)
		{
			reported = true;
		});
	check(!reported);
}
