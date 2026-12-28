#include "Emu/PBD/core/match/pbd_spectator_reports.h"

#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <chrono>
#include <utility>

namespace pbd::spectator
{
	namespace
	{
		// A file's size, and the last number a session gives a report and a press.
		constexpr std::size_t maximum_bytes = 4096;
		constexpr u32 maximum_reports = 131072, maximum_presses = 65536;
		// A report the launcher's folder refuses for a moment is kept and written later; the watch plays on meanwhile. As
		// long as the watch waits for input that does not come.
		constexpr std::chrono::seconds report_patience{60};
	} // namespace

	report_writer::report_writer(const std::filesystem::path& directory, const manifest& identity, bool background)
		: m_binding(hex(identity.binding)), m_generation(std::to_string(identity.generation)),
		  m_reports({directory, "spectator-native"}, background, report_patience), m_presses({directory, "spectator-pad"})
	{
	}

	bool report_writer::flush() const noexcept
	{
		return m_reports.flush();
	}

	value report_writer::heading(std::string_view schema) const
	{
		return value::object({{"schema", value::string(std::string(schema))}, {"bindingDigest", value::string(m_binding)},
			{"generation", value::string(m_generation)}});
	}

	bool report_writer::report(u64 native_generation, u32 game, std::string_view type, value details)
	{
		if (m_reports.sent() >= maximum_reports)
			return false;
		auto content = heading("pbd-spectator-consumer-2");
		content.fields.emplace_back("nativeGeneration", value::string(std::to_string(native_generation)));
		content.fields.emplace_back("gameNumber", value::number(game));
		content.fields.emplace_back("serial", value::number(m_reports.sent() + 1));
		content.fields.emplace_back("type", value::string(std::string(type)));
		for (auto& field : details.fields)
			content.fields.push_back(std::move(field));
		auto text = pbd::json::serialize(content) + '\n';
		return text.size() <= maximum_bytes && !m_reports.send(std::move(text));
	}

	bool report_writer::press(const spectator_ui::press& pressed, bool shown, u64 ui_revision, const spectator_ui::turn_notice* turn)
	{
		if (m_presses.sent() >= maximum_presses)
			return false;
		auto content = heading("pbd-spectator-pad-1");
		content.fields.emplace_back("serial", value::number(m_presses.sent() + 1));
		content.fields.emplace_back("button", value::string(std::string(spectator_ui::button_name(pressed.which))));
		content.fields.emplace_back("chatOpen", value::boolean(pressed.chat_open));
		content.fields.emplace_back("shown", value::boolean(shown));
		content.fields.emplace_back("uiRevision", value::number(ui_revision));
		if (turn)
			content.fields.emplace_back("turn", value::string(turn->id));
		auto text = pbd::json::serialize(content) + '\n';
		return text.size() <= maximum_bytes && !m_presses.send(std::move(text));
	}
} // namespace pbd::spectator
