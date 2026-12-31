#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>

// The peer's UDP endpoint. PBD_PEER_ADDRESS selects one socket family for the session;
// endpoint comparisons include the family, so identical IPv4 and IPv6 address bytes never match.
namespace pbd::peer_endpoint
{
	enum class family : std::uint8_t
	{
		none = 0,
		v4 = 4,
		v6 = 6,
	};

	struct endpoint
	{
		family kind = family::none;
		std::array<std::uint8_t, 16> address{}; // Network byte order. IPv4 uses the first four bytes; the rest stay zero.
		std::uint16_t port = 0;                 // Network byte order, as in sin_port / sin6_port.

		bool operator==(const endpoint&) const = default;
	};

	// address_network and port_network are in network byte order (s_addr, sin_port).
	endpoint make_v4(std::uint32_t address_network, std::uint16_t port_network) noexcept;
	endpoint make_v6(const std::array<std::uint8_t, 16>& address, std::uint16_t port_network) noexcept;
	std::uint16_t host_port(const endpoint& value) noexcept;

	// ::ffff:a.b.c.d names an IPv4 host; an IPv6-only socket cannot reach it, so parse_address returns it as that IPv4 peer.
	bool is_v4_mapped(const std::array<std::uint8_t, 16>& address) noexcept;

	// Only 127.0.0.1 and ::1 select a loopback bind; other addresses in 127/8 do not.
	bool is_loopback(const endpoint& value) noexcept;

	// The host supplies the socket calls. Both families use the same local port in network byte order.
	// A loopback peer binds only loopback. A LAN peer must accept traffic on the real interface.
	template <typename V6Only, typename Source, typename Bind, typename Report>
	const char* bind_socket(const endpoint& remote, std::uint16_t port, V6Only v6_only, Source source, Bind bind_local, Report report)
	{
		const bool loopback = is_loopback(remote);
		endpoint local{remote.kind, {}, port};
		if (loopback)
			local.address = remote.address;
		if (remote.kind == family::v4)
		{
			if (local == remote)
				return "peer_self_endpoint";
			return bind_local(local) ? nullptr : "peer_bind_failed";
		}
		if (remote.kind != family::v6)
			return "peer_address_invalid";
		// Never accept IPv4-mapped traffic on the IPv6 socket.
		if (!v6_only())
			return "peer_v6only_failed";

		// Bind the source the launcher's handshake used. Otherwise a new temporary IPv6 address
		// mid-set can move sends to a source the other PC's firewall drops. If that address
		// is unavailable, bind the zero address and let the system choose per send.
		bool pinned = false;
		if (!loopback)
		{
			if (const auto chosen = source())
			{
				local.address = *chosen;
				pinned = true;
			}
		}
		bool bound = bind_local(local);
		if (!bound && pinned)
		{
			local.address = {};
			pinned = false;
			bound = bind_local(local);
		}
		if (local == remote)
			return "peer_self_endpoint";
		if (!bound)
			return "peer_bind_failed";
		if (!loopback)
			report(local, pinned);
		return nullptr;
	}

	// What the launcher says of the way to the other PC. The relay is a port on this PC that forwards to it, so a loopback
	// address alone does not tell where the other game runs.
	enum class route : std::uint8_t
	{
		unstated,
		direct,
		relay,
	};

	// Whether the other game is known to run on this PC.
	bool on_this_pc(const endpoint& remote, route stated) noexcept;

	// Which kind of network an endpoint is on (loopback, private, public or none) without naming the endpoint, so a
	// report can tell sessions apart.
	const char* scope(const endpoint& value) noexcept;

	// How logs and run files name an endpoint: a per-process salted hash, so a log shows an address change without the
	// address.
	std::string private_label(const endpoint& value);

	// What a log line says of an endpoint: scope, private label and port.
	std::string text(const endpoint& value);

	// A target that has sent nothing valid for this long is taken as gone: its address may move, and a protected match asks
	// for recovery. A PC sends with every frame, and every 10 ms while it holds, so this is at least thirty messages lost in a
	// row, never one bad moment.
	inline constexpr std::uint64_t path_quiet_us = 500'000;

	// What the asking thread knows of the current target when an authenticated message comes from another address.
	struct target_state
	{
		bool learns = false;             // The session follows its peer to a new address, and has a key to know it by.
		bool protected_link = false;     // Path commands may move this link between a direct address and the local relay port.
		bool confirmed = false;          // The target has sent a valid message.
		std::uint64_t last_valid_us = 0; // When it last did, 0 before the first.
	};

	// Whether that message may move the target to its own address: until the target's first valid message, and again once the
	// target has fallen silent (NAT rebinding, a port the other side's router changed after its first reply). A protected
	// link enters and leaves the local relay port only by a committed path command.
	bool may_learn(const endpoint& from, const endpoint& target, const target_state& state, std::uint64_t arrival_us) noexcept;

	// The session thread updates the send target during setup and endpoint learning; both it and the receiver read it.
	// The lock keeps family, address and port together in each snapshot.
	class shared_endpoint
	{
		mutable std::mutex m_mutex;
		endpoint m_value{};

	public:
		endpoint load() const;
		void store(const endpoint& value);
	};
} // namespace pbd::peer_endpoint
