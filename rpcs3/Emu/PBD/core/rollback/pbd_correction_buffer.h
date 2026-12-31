#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace pbd::correction_journal
{
	// The game and writer share these bytes only until the writer advances the read position.
	// The file contains JSON lines. No queue headers or object representations reach it.
	enum class encoding : std::uint32_t
	{
		text,
		window,
		restore,
		remap,
	};

	struct header
	{
		encoding form;
		std::uint32_t length;
	};

	template <typename T>
	std::string_view bytes_of(const T& value) noexcept
	{
		static_assert(std::is_trivially_copyable_v<T>);
		return {reinterpret_cast<const char*>(&value), sizeof(value)};
	}

	// A record may cross the end of the queue. Either piece may end in the middle of a number.
	struct record_view
	{
		std::string_view first, second;

		void take(char* out, std::size_t size) noexcept
		{
			const auto n = std::min(first.size(), size);
			if (n)
			{
				std::memcpy(out, first.data(), n);
				first.remove_prefix(n);
			}
			if (n < size)
			{
				assert(size - n <= second.size());
				std::memcpy(out + n, second.data(), size - n);
				second.remove_prefix(size - n);
			}
		}

		template <typename T>
		T read() noexcept
		{
			static_assert(std::is_trivially_copyable_v<T>);
			T value;
			take(reinterpret_cast<char*>(&value), sizeof(value));
			return value;
		}

		std::string text(std::size_t size)
		{
			std::string result(size, '\0');
			take(result.data(), size);
			return result;
		}
	};

	template <std::size_t Capacity>
	class record_buffer
	{
		static_assert(Capacity > sizeof(header) && Capacity <= std::numeric_limits<std::uint32_t>::max());
		// Touch every page at open, before the first game boundary.
		std::array<char, Capacity> bytes{};

	public:
		void copy(std::uint64_t at, std::string_view part) noexcept
		{
			assert(part.size() <= Capacity);
			if (part.empty())
				return;
			const auto offset = static_cast<std::size_t>(at % Capacity);
			const auto n = std::min(part.size(), Capacity - offset);
			std::memcpy(bytes.data() + offset, part.data(), n);
			if (n < part.size())
				std::memcpy(bytes.data(), part.data() + n, part.size() - n);
		}

		record_view view(std::uint64_t at, std::size_t size) const noexcept
		{
			assert(size <= Capacity);
			const auto offset = static_cast<std::size_t>(at % Capacity);
			const auto n = std::min(size, Capacity - offset);
			return {{bytes.data() + offset, n}, {bytes.data(), size - n}};
		}
	};
} // namespace pbd::correction_journal
