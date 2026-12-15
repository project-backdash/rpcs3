#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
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
	inline endpoint make_v4(std::uint32_t address_network, std::uint16_t port_network) noexcept
	{
		endpoint result;
		result.kind = family::v4;
		std::memcpy(result.address.data(), &address_network, 4);
		result.port = port_network;
		return result;
	}

	inline endpoint make_v6(const std::array<std::uint8_t, 16>& address, std::uint16_t port_network) noexcept
	{
		endpoint result;
		result.kind = family::v6;
		result.address = address;
		result.port = port_network;
		return result;
	}

	inline std::uint16_t host_port(const endpoint& value) noexcept
	{
		std::array<std::uint8_t, 2> bytes{};
		std::memcpy(bytes.data(), &value.port, 2);
		return static_cast<std::uint16_t>(bytes[0] << 8 | bytes[1]);
	}

	// ::ffff:a.b.c.d names an IPv4 host; an IPv6-only socket cannot reach it, so parse_address returns it as that IPv4 peer.
	inline bool is_v4_mapped(const std::array<std::uint8_t, 16>& address) noexcept
	{
		for (std::size_t i = 0; i < 10; i++)
			if (address[i])
				return false;
		return address[10] == 0xff && address[11] == 0xff;
	}

	// Only 127.0.0.1 and ::1 select a loopback bind; other addresses in 127/8 do not.
	inline bool is_loopback(const endpoint& value) noexcept
	{
		if (value.kind == family::v4)
			return value.address[0] == 127 && value.address[1] == 0 && value.address[2] == 0 && value.address[3] == 1;
		if (value.kind != family::v6)
			return false;
		for (std::size_t i = 0; i < 15; i++)
			if (value.address[i])
				return false;
		return value.address[15] == 1;
	}

	// Which kind of network an endpoint is on (loopback, private, public or none) without naming the endpoint, so a
	// report can tell sessions apart.
	inline const char* scope(const endpoint& value) noexcept
	{
		const auto& a = value.address;
		if (value.kind == family::v4)
		{
			if (a[0] == 127)
				return "loopback";
			const bool lan = a[0] == 10 || (a[0] == 172 && (a[1] & 0xf0) == 16) || (a[0] == 192 && a[1] == 168);
			const bool link_local = a[0] == 169 && a[1] == 254, carrier_nat = a[0] == 100 && (a[1] & 0xc0) == 64;
			return lan || link_local || carrier_nat ? "private" : "public";
		}
		if (value.kind != family::v6)
			return "none";
		if (is_loopback(value))
			return "loopback";
		const bool unique_local = (a[0] & 0xfe) == 0xfc, link_local = a[0] == 0xfe && (a[1] & 0xc0) == 0x80;
		return unique_local || link_local ? "private" : "public";
	}

	// IPv4: dotted quad. IPv6: the RFC 5952 form (lowercase, no leading zeros, the first longest run of two or more zero
	// groups shortened to "::"), so a logged address can be compared with what the launcher passed.
	inline std::string address_text(const endpoint& value)
	{
		std::string out;
		if (value.kind == family::v4)
		{
			for (std::size_t i = 0; i < 4; i++)
			{
				if (i)
					out += '.';
				out += std::to_string(value.address[i]);
			}
			return out;
		}
		if (value.kind != family::v6)
			return "none";
		std::array<unsigned, 8> group{};
		for (std::size_t i = 0; i < 8; i++)
			group[i] = static_cast<unsigned>(value.address[2 * i]) << 8 | value.address[2 * i + 1];
		std::size_t zero_at = 8, zero_length = 0;
		for (std::size_t i = 0; i < 8;)
		{
			if (group[i])
			{
				i++;
				continue;
			}
			std::size_t end = i;
			while (end < 8 && !group[end])
				end++;
			if (end - i > zero_length)
			{
				zero_at = i;
				zero_length = end - i;
			}
			i = end;
		}
		if (zero_length < 2)
			zero_at = 8;
		constexpr char digits[] = "0123456789abcdef";
		for (std::size_t i = 0; i < 8; i++)
		{
			if (i == zero_at)
			{
				out += "::";
				i += zero_length - 1;
				continue;
			}
			if (!out.empty() && out.back() != ':')
				out += ':';
			bool leading = true;
			for (int shift = 12; shift >= 0; shift -= 4)
			{
				const unsigned digit = (group[i] >> shift) & 15;
				if (leading && digit == 0 && shift)
					continue;
				leading = false;
				out += digits[digit];
			}
		}
		return out;
	}

	// How logs and run files name an endpoint: a per-process salted hash, so a log shows an address change without the
	// address.
	inline std::string private_label(const endpoint& value)
	{
		static const std::uint64_t salt = []
		{
			std::random_device device;
			return std::uint64_t{device()} << 32 | device();
		}();
		std::uint64_t hash = 0xcbf29ce484222325ull ^ salt;
		const auto mix = [&hash](std::uint8_t byte)
		{
			hash = (hash ^ byte) * 0x100000001b3ull;
		};
		mix(static_cast<std::uint8_t>(value.kind));
		for (const auto byte : value.address)
			mix(byte);
		mix(static_cast<std::uint8_t>(value.port));
		mix(static_cast<std::uint8_t>(value.port >> 8));
		constexpr char digits[] = "0123456789abcdef";
		std::string out = value.kind == family::v6 ? "v6-" : value.kind == family::v4 ? "v4-" :
		                                                                                "none-";
		for (int shift = 60; shift >= 32; shift -= 4)
			out += digits[(hash >> shift) & 15];
		return out;
	}

	// What a log line says of an endpoint: scope, private label and port.
	inline std::string text(const endpoint& value)
	{
		return std::string(scope(value)) + ' ' + private_label(value) + ':' + std::to_string(host_port(value));
	}

	// The session thread updates the send target during setup and endpoint learning; both it and the receiver read it.
	// The lock keeps family, address and port together in each snapshot.
	class shared_endpoint
	{
		mutable std::mutex m_mutex;
		endpoint m_value{};

	public:
		endpoint load() const
		{
			std::lock_guard lock(m_mutex);
			return m_value;
		}

		void store(const endpoint& value)
		{
			std::lock_guard lock(m_mutex);
			m_value = value;
		}
	};

} // namespace pbd::peer_endpoint
