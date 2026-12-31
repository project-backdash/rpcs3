#pragma once

#include "Emu/Memory/vm.h"
#include "util/types.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <thread>

// Reads of the game's big-endian values from guest memory. A read fails, rather than faults, when any byte of the
// value is not mapped. The forms below differ only in how they report that failure to the code comparing the result.
//
// What a caller may rely on: a failure means that the memory is not there, never that the read lost a race. A range that
// stays readable is copied, however often a map or protection change elsewhere turns the VM's lock away. So a read of
// the title's data block (supported_game::data_block: scene and mode words, counters, select records, actors) does not
// fail while the title runs, and needs no second sample or remembered value. Memory the game allocates and frees, such
// as a move bank or a loader's block, can really be gone.
namespace pbd::guest_memory
{
	// try_access releases its range before returning false. With the requested permission still present the
	// conflicting operation is a map, unmap or protection change. It drains ranges, never PPU shares. Leave
	// our range free while it finishes and always let the VM check the mapping again under its own lock.
	template <typename Copy>
	bool transfer(u32 address, std::size_t bytes, bool write, Copy copy) noexcept
	{
		// Host buffers use size_t. A truncated length could make a short copy look complete.
		if (bytes > 0xffffffffu)
			return false;
		const auto size = static_cast<u32>(bytes);
		while (!copy(size))
		{
			if (!vm::check_addr(address, write ? vm::page_writable : vm::page_readable, size))
				return false;
			std::this_thread::yield();
		}
		return true;
	}

	inline bool access(u32 address, void* bytes, std::size_t count, bool write) noexcept
	{
		return transfer(address, count, write, [&](u32 size)
			{
				return vm::try_access(address, bytes, size, write);
			});
	}

	inline bool read_stream(u32 address, void* bytes, std::size_t count) noexcept
	{
		return transfer(address, count, false, [&](u32 size)
			{
				return vm::try_read_stream(address, bytes, size);
			});
	}

	// The value at `address`; empty when it cannot be read.
	template <typename T>
	std::optional<T> read(u32 address) noexcept
	{
		be_t<T> value{};
		if (!access(address, &value, sizeof(value), false))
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

	// Read adjacent fields in one VM access. Keep them in guest byte order so the caller can compare two snapshots.
	template <typename T, std::size_t N>
	bool read_array(u32 address, std::array<be_t<T>, N>& values) noexcept
	{
		static_assert(N > 0 && sizeof(values) <= 0xffffffffu);
		return access(address, values.data(), sizeof(values), false);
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
