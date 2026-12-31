#pragma once

// What the steps that set a session up check with. A failed check throws, and the session ends with that name.

#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Crypto/sha256.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace pbd::session_runtime
{
	inline void require(bool condition, const char* message)
	{
		if (!condition)
			throw session_error{message};
	}

	// Whether a switch is present with exactly this ASCII value.
	template <typename Char>
	bool switch_is(const Char* value, std::string_view expected) noexcept
	{
		if (!value)
			return false;
		const std::basic_string_view<Char> text(value);
		return std::equal(text.begin(), text.end(), expected.begin(), expected.end(), [](Char a, char b)
			{
				return a == static_cast<Char>(static_cast<unsigned char>(b));
			});
	}

	inline std::string hash_hex(const void* bytes, usz size)
	{
		std::array<u8, 32> hash{};
		require(mbedtls_sha256_ret(static_cast<const u8*>(bytes), size, hash.data(), 0) == 0, "sha256_failed");
		return pbd::json::lower_hex(hash);
	}

	using pbd::emulator_identity::executable_sha256;

	inline bool lobby_executable_matches(std::string_view expected)
	{
		if (expected.size() != 64)
			return false;
		const auto& actual = executable_sha256();
		return !actual.empty() && actual == expected;
	}
} // namespace pbd::session_runtime
