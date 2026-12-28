#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <cstddef>
#include <cstring>
#include <random>

namespace pbd::peer_endpoint
{
	endpoint make_v4(std::uint32_t address_network, std::uint16_t port_network) noexcept
	{
		endpoint result;
		result.kind = family::v4;
		std::memcpy(result.address.data(), &address_network, 4);
		result.port = port_network;
		return result;
	}

	endpoint make_v6(const std::array<std::uint8_t, 16>& address, std::uint16_t port_network) noexcept
	{
		endpoint result;
		result.kind = family::v6;
		result.address = address;
		result.port = port_network;
		return result;
	}

	std::uint16_t host_port(const endpoint& value) noexcept
	{
		std::array<std::uint8_t, 2> network{};
		std::memcpy(network.data(), &value.port, 2);
		return bytes::be16(network.data());
	}

	bool is_v4_mapped(const std::array<std::uint8_t, 16>& address) noexcept
	{
		for (std::size_t i = 0; i < 10; i++)
			if (address[i])
				return false;
		return address[10] == 0xff && address[11] == 0xff;
	}

	bool is_loopback(const endpoint& value) noexcept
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

	bool on_this_pc(const endpoint& remote, route stated) noexcept
	{
		return stated == route::direct && is_loopback(remote);
	}

	const char* scope(const endpoint& value) noexcept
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

	std::string private_label(const endpoint& value)
	{
		static const std::uint64_t salt = []
		{
			std::random_device device;
			return std::uint64_t{device()} << 32 | device();
		}();
		fnv1a64 hash;
		hash.add_word(salt);
		hash.add_byte(static_cast<std::uint8_t>(value.kind));
		hash.add_bytes(value.address);
		hash.add_little_endian(value.port);
		const auto digits = pbd::json::fixed_hex(static_cast<std::uint32_t>(hash.value() >> 32));
		std::string out = value.kind == family::v6 ? "v6-" : value.kind == family::v4 ? "v4-" :
		                                                                                "none-";
		return out.append(digits.data(), digits.size());
	}

	std::string text(const endpoint& value)
	{
		return std::string(scope(value)) + ' ' + private_label(value) + ':' + std::to_string(host_port(value));
	}

	bool may_learn(const endpoint& from, const endpoint& target, const target_state& state, std::uint64_t arrival_us) noexcept
	{
		if (!state.learns || (state.protected_link && (is_loopback(from) || is_loopback(target))))
			return false;
		return !state.confirmed || (state.last_valid_us && arrival_us > state.last_valid_us + path_quiet_us);
	}

	endpoint shared_endpoint::load() const
	{
		std::lock_guard lock(m_mutex);
		return m_value;
	}

	void shared_endpoint::store(const endpoint& value)
	{
		std::lock_guard lock(m_mutex);
		m_value = value;
	}
} // namespace pbd::peer_endpoint
