#pragma once

#include "Emu/Memory/vm.h"
#include "util/types.hpp"

#include <optional>

// Reads of the game's big-endian values from guest memory. A read fails, rather than faults, when any byte of the
// value is not mapped. The forms below differ only in how they report that failure to the code comparing the result.
namespace pbd::guest_memory
{
	// The value at `address`; empty when it cannot be read.
	template <typename T>
	std::optional<T> read(u32 address) noexcept
	{
		be_t<T> value{};
		if (!vm::try_access(address, &value, sizeof(value), false))
			return std::nullopt;
		return value.value();
	}

	// The same read into `value`, which keeps its contents when the read fails. Suits a chain of reads that stops at
	// the first failure.
	template <typename T>
	bool read(u32 address, T& value) noexcept
	{
		const std::optional<T> result = read<T>(address);
		if (result)
			value = *result;
		return result.has_value();
	}

	// read<u32> as a single function, for the core's layout checks that take a `read(address, value) -> bool` reader.
	inline bool read_word(u32 address, u32& value) noexcept
	{
		return read(address, value);
	}

	// For a field compared with an expected pointer, id or count, where an unmapped field has to fail the comparison
	// as a mismatch does, and for the core's move-list readers. These return ~0u for it: wider than any halfword or
	// byte, and the address of no guest object. A word that holds ~0u reads the same as an unmapped one; use read()
	// where that difference matters.
	inline u32 word(u32 address) noexcept
	{
		return read<u32>(address).value_or(~0u);
	}

	inline u32 halfword(u32 address) noexcept
	{
		const std::optional<u16> value = read<u16>(address);
		return value ? u32{*value} : ~0u;
	}

	inline u32 byte(u32 address) noexcept
	{
		const std::optional<u8> value = read<u8>(address);
		return value ? u32{*value} : ~0u;
	}
} // namespace pbd::guest_memory
