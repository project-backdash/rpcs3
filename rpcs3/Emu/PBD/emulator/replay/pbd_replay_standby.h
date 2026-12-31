#pragma once

#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pbd::replay_standby
{
	inline constexpr std::uint32_t history_extent = pbd::replay_game_file::max_inputs + 1024;
	inline constexpr std::string_view bind_file = "replay-standby-bind.json";
	inline constexpr std::string_view bound_file = "replay-standby-bound.json";
	inline constexpr std::string_view presentation_schema = "pbd-replay-standby-presentation-1";
	inline constexpr std::string_view picture_schema = "pbd-replay-standby-picture-1";
	bool requested() noexcept;
	bool shared() noexcept;
	enum class bind_choice
	{
		replay,
		watch,
		conflict,
		read_failed
	};

	// The replay file was read first. If the watch appeared since then, check for a competing replay again.
	template <typename Exists>
	bind_choice shared_choice(bool replay_read, Exists exists)
	{
		std::error_code ec;
		if (!exists("spectator-session.json", ec))
			return ec ? bind_choice::read_failed : bind_choice::replay;
		if (replay_read || exists(bind_file, ec))
			return bind_choice::conflict;
		return ec ? bind_choice::read_failed : bind_choice::watch;
	}

	struct bind_record
	{
		std::uint64_t generation = 0;
		std::uint32_t seed = 0;
		std::filesystem::path file;
		std::string checkpoint, emulator, recipe, replay;
	};
	struct read_result
	{
		std::optional<bind_record> value;
		const char* error = "replay_standby_bind_invalid";
	};
	std::string bound_text(const bind_record& value);
	std::string picture_text(const bind_record& value, const pbd::held_presentation::lifecycle& presentation);
	std::string presentation_text(const bind_record& value, const pbd::held_presentation::lifecycle& presentation);
	// The picture report and the presentation report, each a file and its text.
	using report_writer = pbd::numbered_files::background_writer<2, std::pair<std::filesystem::path, std::string>>;
	struct presentation_report
	{
		std::filesystem::path root;
		std::optional<bind_record> binding;
		bool published = false;
		bool picture_published = false;
		bool failure_told = false;
		bool lost = false; // the binding could not be kept, so neither report comes
		std::shared_ptr<report_writer> delivery;
	};
	// Written and polled by the input boundary's owner. Render/audio callbacks publish only atomic observations.
	presentation_report& current_report();
	std::shared_ptr<report_writer> start_reports();
	bool bind_presentation(const std::filesystem::path& root, const bind_record& binding,
		pbd::held_presentation::lifecycle& presentation = pbd::held_presentation::output(), std::shared_ptr<report_writer> (*launch)() = start_reports);
	// Queues the reports that are due; a thread of its own writes them. False once, when one could not be written: playback
	// goes on.
	bool playback_publish_presentation(pbd::held_presentation::lifecycle& presentation = pbd::held_presentation::output());
	read_result parse(std::string_view text);
	read_result read(const std::filesystem::path& root);
	template <typename Ready>
	const char* identity_refusal(const bind_record& value, const Ready& ready) noexcept
	{
		return value.generation != ready.native_generation ? "replay_standby_generation" :
		       value.checkpoint != ready.checkpoint        ? "replay_standby_checkpoint" :
		       value.emulator != ready.emulator            ? "replay_standby_emulator" :
		       value.recipe != ready.recipe                ? "replay_standby_recipe" :
		                                                     nullptr;
	}
} // namespace pbd::replay_standby
