#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_match_summary_file.h"

#include "Emu/PBD/core/session/pbd_match_summary.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include <utility>

namespace pbd::match_summary
{
	bool append_file::append(const std::filesystem::path& path, const std::string& text) noexcept
	{
		const auto write = [&]
		{
			if (!m_file)
			{
				const auto utf8 = pbd::env::to_utf8(path);
				fs::file opened(utf8, fs::read + fs::write + fs::create + fs::append + fs::isfile);
				if (!opened)
					return append_result::unwritten;
				// A previous process may have stopped halfway through a row. Inspect this handle once before adopting it.
				if (const auto size = opened.size())
				{
					char last{};
					if (opened.seek(-1, fs::seek_end) != size - 1 || opened.read_checked(&last, 1) != 1)
						return append_result::unwritten;
					m_broken = last != '\n';
				}
				m_path = path;
				m_file = std::move(opened);
			}
			else if (path != m_path)
				return append_result::unwritten;
			// The rest of a line that was cut short must not take this game's with it.
			const auto line = (m_broken ? "\n" : "") + text + '\n';
			// Flush each game on the record writer so process loss cannot strand finished rows in a user-space buffer.
			const auto stored = m_file.write_checked(line.data(), line.size());
			if (!stored)
				return append_result::unwritten;
			m_broken = stored != line.size();
			return m_broken ? append_result::partial : append_result::complete;
		};
		try
		{
			return store_row(write, [&]
				{
					return m_file.sync_checked();
				});
		}
		catch (...)
		{
			return false;
		}
	}
} // namespace pbd::match_summary
