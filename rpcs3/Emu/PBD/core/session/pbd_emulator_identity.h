#pragma once
#include "Emu/PBD/core/util/pbd_file_host.h"

#include "Crypto/sha256.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace pbd::emulator_identity
{
	// The SHA-256 of the file at `path` in lower-case hex, or empty when it cannot be read to its end, is empty, or is
	// over 1 GiB.
	inline std::string hash_file_sha256(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		if (!input)
			return {};
		mbedtls_sha256_context context{};
		mbedtls_sha256_init(&context);
		bool ok = mbedtls_sha256_starts_ret(&context, 0) == 0;
		std::array<unsigned char, 65536> bytes{};
		std::uint64_t total = 0;
		while (ok && input)
		{
			input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			const auto count = input.gcount();
			ok = count >= 0 && total + static_cast<std::uint64_t>(count) <= 1024ull * 1024 * 1024;
			total += ok ? static_cast<std::uint64_t>(count) : 0;
			ok = ok && mbedtls_sha256_update_ret(&context, bytes.data(), static_cast<std::size_t>(count)) == 0;
		}
		std::array<unsigned char, 32> hash{};
		ok = ok && input.eof() && total > 0 && mbedtls_sha256_finish_ret(&context, hash.data()) == 0;
		mbedtls_sha256_free(&context);
		return ok ? pbd::json::lower_hex(hash) : std::string{};
	}

	// The running emulator's SHA-256 in lower-case hex, or empty when it cannot be read. Hashed once: Windows does not
	// let the file of a running program change, and a standby watcher hashes it before its bind instead of during it.
	inline const std::string& executable_sha256()
	{
		static const std::string value = []() -> std::string
		{
			const auto path = pbd::file_host::executable_path();
			return path.empty() ? std::string{} : hash_file_sha256(path);
		}();
		return value;
	}
} // namespace pbd::emulator_identity
