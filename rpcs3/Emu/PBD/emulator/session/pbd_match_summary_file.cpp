#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_match_summary_file.h"

#include "Emu/PBD/core/util/pbd_env.h"

namespace pbd::match_summary
{
	bool append_file::append(const std::filesystem::path& path, const std::string& text) noexcept
	{
		try
		{
			if (!m_file)
			{
				const auto utf8 = pbd::env::to_utf8(path);
				if (!m_file.open(utf8, fs::write + fs::create + fs::append + fs::isfile))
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
} // namespace pbd::match_summary
