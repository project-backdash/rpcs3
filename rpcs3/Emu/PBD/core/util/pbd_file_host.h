#pragma once
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
namespace pbd::set_channel
{
	struct publication_result;
}
namespace pbd::file_host
{
	enum class serial_publication
	{
		published,
		next_serial,
		failed
	};
	serial_publication publish_serial(const std::filesystem::path& destination, std::string_view text);
	bool utc(std::time_t clock, std::tm& value) noexcept;
	bool replace(const std::filesystem::path& temporary, const std::filesystem::path& destination);
	bool publish_new(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text);
	set_channel::publication_result publish_set(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text);
	FILE* open_new(const std::filesystem::path& path);
	bool sync(FILE* file);
	std::filesystem::path executable_path();
} // namespace pbd::file_host
