#pragma once

#include "Emu/PBD/core/util/pbd_json.h"
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <cstdint>

namespace pbd::confirmed_hash
{
	enum class arrival
	{
		immediate,
		deferred
	};
	struct comparison
	{
		std::uint32_t boundary, tick, mask;
		arrival path;
		std::array<std::uint64_t, 3> local, remote;
		bool equal;
	};

	// Both arrival paths use the same masked comparison and evidence contract.
	template <typename Recorder>
	bool compare_and_record(std::uint32_t boundary, std::uint32_t tick, std::uint32_t mask, arrival path,
		const std::array<std::uint64_t, 3>& local, const std::array<std::uint64_t, 3>& remote, Recorder record)
	{
		bool equal = true;
		for (std::uint32_t k = 0; k < 3; ++k)
			equal = equal && (!((mask >> k) & 1u) || remote[k] == local[k]);
		record(comparison{boundary, tick, mask, path, local, remote, equal});
		return equal;
	}
	inline std::optional<std::string> hash_row(const comparison& proof, std::uint32_t deferred_count)
	{
		const bool deferred = proof.path == arrival::deferred;
		if (deferred && proof.equal && deferred_count > 3 && proof.tick % 60 != 0)
			return {};
		std::string out;
		out.reserve(96);
		const auto number = [&](std::uint32_t value)
		{
			std::array<char, 10> digits{};
			const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value).ptr;
			out.append(digits.data(), end);
		};
		out += "{\"type\":\"hash\",\"boundary\":";
		number(proof.boundary);
		out += ",\"tick\":";
		number(proof.tick);
		out += ",\"equal\":";
		out += proof.equal ? "true" : "false";
		out += deferred ? ",\"deferred\":true}\n" : "}\n";
		return out;
	}

	inline std::string hash_word(std::uint64_t value)
	{
		std::array<char, 16> digits{};
		const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value, 16).ptr;
		return std::string(16 - static_cast<std::size_t>(end - digits.data()), '0') + std::string(digits.data(), end);
	}

	inline std::string mismatch_row(std::uint32_t session, std::uint32_t role, const comparison& proof, std::string_view cpu)
	{
		const auto hashes = [](const auto& words)
		{
			return "[\"" + hash_word(words[0]) + "\",\"" + hash_word(words[1]) + "\",\"" + hash_word(words[2]) + "\"]";
		};
		return "{\"type\":\"hash_mismatch\",\"session\":" + std::to_string(session) + ",\"role\":" + std::to_string(role) +
		       ",\"tick\":" + std::to_string(proof.tick) + ",\"mask\":" + std::to_string(proof.mask) +
		       ",\"local_hashes\":" + hashes(proof.local) + ",\"peer_hashes\":" + hashes(proof.remote) +
		       ",\"cpu_model\":" + pbd::json::quoted(cpu) + "}\n";
	}

} // namespace pbd::confirmed_hash
