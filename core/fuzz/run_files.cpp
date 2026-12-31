// Runs a target once over every file of the folders given to it, for a compiler without a fuzzer.
#include "seed_record.h"
#include "Emu/PBD/core/util/pbd_small_file.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace
{
	std::string read_file(const std::filesystem::path& path)
	{
		if (std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))
		{
			auto file = pbd::small_file::read(path, std::numeric_limits<std::size_t>::max());
			if (file.value)
				return std::move(*file.value);
		}
		throw std::runtime_error("Could not read " + path.string());
	}
} // namespace

int main(int count, char** arguments)
try
{
	const bool fixed = count > 1 && std::string_view(arguments[1]) == "--fixed";
	unsigned files = 0;
	for (int k = fixed ? 2 : 1; k < count; ++k)
	{
		const std::filesystem::path directory(arguments[k]);
		std::set<std::string> expected;
		if (fixed)
		{
			std::istringstream records(read_file(directory.string() + ".manifest"));
			for (std::string line; std::getline(records, line);)
				if (!expected.insert(line).second)
					throw std::runtime_error("Duplicate seed record in " + directory.string());
			if (expected.empty() || !records.eof())
				throw std::runtime_error("Invalid seed manifest for " + directory.string());
		}
		for (const auto& entry : std::filesystem::directory_iterator(directory))
		{
			const auto bytes = read_file(entry.path());
			if (fixed && !expected.erase(pbd::fuzz::seed_record(entry.path().filename().string(), bytes)))
				throw std::runtime_error("Unexpected seed or changed bytes in " + entry.path().string());
			LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
			++files;
		}
		if (!expected.empty())
			throw std::runtime_error("Missing seed in " + directory.string() + ": " + *expected.begin());
	}
	std::printf("%u inputs\n", files);
	return files ? 0 : 1;
}
catch (const std::exception& error)
{
	std::fprintf(stderr, "%s\n", error.what());
	return 1;
}
