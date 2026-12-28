#pragma once
#include <filesystem>
#include <string>

namespace pbd::emulator_identity
{
	// The SHA-256 of the file at `path` in lower-case hex, or empty when it cannot be read to its end, is empty, or is
	// over 1 GiB.
	std::string hash_file_sha256(const std::filesystem::path& path);

	// The running emulator's SHA-256 in lower-case hex, or empty when it cannot be read. Hashed once: Windows does not
	// let the file of a running program change, and a standby watcher hashes it before its bind instead of during it.
	const std::string& executable_sha256();
} // namespace pbd::emulator_identity
