#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "util/types.hpp"

#include <array>
#include <initializer_list>
#include <string>
#include <vector>

// Guest code checks by digest over the emulator's memory. A word that cannot be read fails the check,
// so a check never reads past what the guest has mapped.
namespace pbd::guest_code
{
	template <std::size_t N>
	bool matches(const code_digest::site<N>& code) noexcept
	{
		return code_digest::matches(code, guest_memory::read_word);
	}

	// The same check for words whose addresses are known only at the call, such as the probe's own address.
	inline bool matches(std::initializer_list<u32> addresses, const code_digest::digest& expected) noexcept
	{
		return code_digest::words_match(addresses, expected, guest_memory::read_word);
	}

	// Whether a whole routine, `bytes` bytes at `address`, has the SHA-256 `expected` in lowercase hex.
	inline bool body_matches(u32 address, u32 bytes, const char* expected) noexcept
	try
	{
		if (bytes < 4 * code_digest::min_words)
			return false;
		std::vector<u8> data(bytes);
		return pbd::guest_memory::access(address, data.data(), bytes, false) && pbd::json::lower_hex(code_digest::of(data)) == expected;
	}
	catch (...)
	{
		// An unreadable routine cannot authorize a placement or a replay projection.
		return false;
	}

	inline bool body_matches(const replay_memory::body_signature& code) noexcept
	{
		return body_matches(code.address, code.bytes, code.sha256);
	}
} // namespace pbd::guest_code
