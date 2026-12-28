#pragma once

// The files a spectating game writes for the launcher: numbered reports of what it has played (spectator-native-N.json)
// and the spectator's own button presses (spectator-pad-N.json). docs/design/spectator-wire.md has their fields.

#include "Emu/PBD/core/match/pbd_spectator_manifest.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace pbd::spectator
{
	class report_writer
	{
		std::string m_binding, m_generation;
		numbered_files::outgoing_series m_reports, m_presses;

		value heading(std::string_view schema) const;

	public:
		// `background`: a thread of its own writes the reports, two for every packet the game plays.
		report_writer(const std::filesystem::path& directory, const manifest& identity, bool background);
		// `details` are the fields that only this type of report has. False when it cannot be written, or when an earlier one
		// could not: no report follows a missing one.
		bool report(u64 native_generation, u32 game, std::string_view type, value details);
		// Waits until every report is on disk. False when one could not be written.
		bool flush() const noexcept;
		// `turn` is the spectator's turn on screen when the button went down, if any: it tells which one the press answers. A
		// press that cannot be written is dropped, and the next one takes its number.
		bool press(const spectator_ui::press& pressed, bool shown, u64 ui_revision, const spectator_ui::turn_notice* turn);
		u64 presses() const
		{
			return m_presses.sent();
		}
	};
} // namespace pbd::spectator
