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
		bool append(const std::filesystem::path& path, const std::string& text) noexcept
		{
			try
			{
				if (!m_file)
				{
					const auto utf8 = path.u8string();
					if (!m_file.open(std::string(utf8.begin(), utf8.end()), fs::write + fs::create + fs::append + fs::isfile))
						return false;
				}
				const auto line = text + '\n';
				// Flush at the game boundary so process loss cannot strand finished rows in a user-space buffer.
				return m_file.write_checked(line.data(), line.size()) == line.size() && m_file.sync_checked();
			}
			catch (...)
			{
				return false;
			}
		}
	};
} // namespace pbd::match_summary
