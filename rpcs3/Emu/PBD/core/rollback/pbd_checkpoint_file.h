#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace pbd
{
	// Exact identity of one checkpoint file: normalized path, byte size and SHA-256 of contents.
	struct checkpoint_file
	{
		std::string path;
		std::uint64_t bytes = 0;
		std::array<std::uint8_t, 32> sha256{};

		bool operator==(const checkpoint_file&) const = default;
	};
} // namespace pbd
