#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/Memory/vm.h"
#include "util/types.hpp"

#include <initializer_list>
#include <optional>

// Guest code checks by digest over the emulator's memory. A word that cannot be read fails the check,
// so a check never reads past what the guest has mapped.
namespace pbd::guest_code
{
	inline bool try_read_word(u32 address, u32& value)
	{
		be_t<u32> word{};
		if (!vm::try_access(address, &word, sizeof(word), false))
			return false;
		value = word;
		return true;
	}

	inline bool read_word(u32 address, u32& value) noexcept
	{
		return try_read_word(address, value);
	}

	inline std::optional<u32> read_optional_word(u32 address)
	{
		u32 value{};
		if (!try_read_word(address, value))
			return std::nullopt;
		return value;
	}

	template <std::size_t N>
	bool matches(const code_digest::site<N>& code) noexcept
	{
		return code_digest::matches(code, read_word);
	}

	// The same check for words whose addresses are known only at the call, such as the probe's own address.
	inline bool matches(std::initializer_list<u32> addresses, const code_digest::digest& expected) noexcept
	{
		return code_digest::words_match(addresses, expected, read_word);
	}
} // namespace pbd::guest_code
