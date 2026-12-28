#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_file_source.h"

#include "Crypto/sha256.h"

#include <fstream>

namespace pbd::replay_game_file
{
	pbd::json::result<game> read_file(const std::filesystem::path& source, std::string_view expected_sha256)
	{
		const auto size = std::filesystem::file_size(source);
		const auto written = std::filesystem::last_write_time(source);
		if (!size || size > max_file_bytes)
			return {{}, "replay_file_size"};
		std::ifstream stream(source, std::ios::binary);
		std::string text(static_cast<std::size_t>(size) + 1, '\0');
		stream.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (stream.bad() || stream.gcount() != static_cast<std::streamsize>(size) ||
			std::filesystem::file_size(source) != size || std::filesystem::last_write_time(source) != written)
			return {{}, "replay_file_changed"};
		text.resize(static_cast<std::size_t>(size));
		if (!expected_sha256.empty())
		{
			std::array<unsigned char, 32> hash{};
			if (mbedtls_sha256_ret(reinterpret_cast<const unsigned char*>(text.data()), text.size(), hash.data(), 0) ||
				pbd::json::lower_hex(hash) != expected_sha256)
				return {{}, "replay_file_digest"};
		}
		auto parsed = parse(text);
		if (auto refusal = playback_refusal(parsed); !refusal.empty())
			return {{}, std::move(refusal)};
		return parsed;
	}
} // namespace pbd::replay_game_file
