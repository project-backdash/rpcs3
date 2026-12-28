#pragma once

#include "Utilities/File.h"
#include <filesystem>
#include <string>

namespace pbd::match_summary
{
	// Each game goes straight to an append handle. Reusing a folder preserves its older sessions in file order.
	class append_file
	{
		fs::file m_file;

	public:
		bool append(const std::filesystem::path& path, const std::string& text) noexcept;
	};
} // namespace pbd::match_summary
