#pragma once

// The files a spectating game writes for the launcher: numbered reports of what it has played (spectator-native-N.json)
// and the spectator's own button presses (spectator-pad-N.json). docs/design/spectator-wire.md has their fields.

#include "Emu/PBD/core/match/pbd_spectator_manifest.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace pbd::spectator
{
	class report_writer
	{
		std::string m_binding, m_generation;
		numbered_files::outgoing_series m_reports, m_presses;

		// Retain a denied report and all its successors in order, including when the watcher has to poll them.
		static constexpr std::chrono::seconds report_patience{60};
		value heading(std::string_view schema) const;

	public:
		// Only delivery can change at startup. Once a serial has been issued the same writer must own all the rest.
		template <typename Start>
		static numbered_files::outgoing_series open_reports(const std::filesystem::path& directory, bool background, Start start)
		{
			numbered_files::series files{directory, "spectator-native"};
			if (background)
			{
				try
				{
					return start(files);
				}
				catch (...)
				{
					return numbered_files::outgoing_series(std::move(files), numbered_files::outgoing_series::delivery::polled, report_patience);
				}
			}
			return numbered_files::outgoing_series(std::move(files));
		}

		// `background`: a thread of its own writes the reports, two for every packet the game plays.
		report_writer(const std::filesystem::path& directory, const manifest& identity, bool background);
		// A packet owes a receipt now and a proof when its last frame plays. Leave room for all earlier proofs,
		// any opening reports still due, the game end and a final stop or refusal.
		enum class intake
		{
			ready,
			wait,
			failed
		};
		static constexpr u32 maximum_reports = 131072;
		static constexpr intake packet_room(u64 sent, std::size_t available, std::size_t outstanding)
		{
			const auto needed = outstanding + 4;
			if (needed > maximum_reports - sent)
				return intake::failed;
			return available < needed ? intake::wait : intake::ready;
		}
		intake packet_room(std::size_t outstanding) const noexcept
		{
			return m_reports.error() ? intake::failed : packet_room(m_reports.sent(), m_reports.available(), outstanding);
		}

		// `details` are the fields that only this type of report has. False when it cannot be written, or when an earlier one
		// could not: no report follows a missing one.
		bool report(u64 native_generation, u32 game, std::string_view type, value details);
		bool poll() noexcept
		{
			m_reports.poll();
			return !m_reports.error();
		}
		// Waits until every report is on disk. False when one could not be written.
		bool flush() const noexcept;
		// `turn` is the spectator's turn on screen when the button went down, if any: it tells which one the press answers. A
		// failed write leaves the number available for a retry.
		bool press(const spectator_ui::press& pressed, bool shown, u64 ui_revision, const spectator_ui::turn_notice* turn);
		u64 presses() const
		{
			return m_presses.sent();
		}
	};
} // namespace pbd::spectator
