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
		std::filesystem::path m_path;
		bool m_broken = false; // a write stopped inside its line

	public:
		bool append(const std::filesystem::path& path, const std::string& text) noexcept;
	};
} // namespace pbd::match_summary
