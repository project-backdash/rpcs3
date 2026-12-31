#pragma once

// The input callback's Practice memory for one run, present only when the launcher names a store; used on the owner
// thread only.

#include "Emu/PBD/core/practice/pbd_practice_store.h"
#include "pbd_practice_set_editor.h"
#include "pbd_practice_sets.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"

#include <map>
#include <memory>
#include <optional>
#include <set>

namespace pbd::practice_store
{
	// Change checks run at most once in this many fresh boundaries; a change is written at the first check after it.
	inline constexpr u32 save_interval = 30;
	// A silent options restore that has not run in this many boundaries is given up and the fight resumes.
	inline constexpr u32 restore_limit = 300;

	// Restart Position as saved, and back. Remembered (tied to one stage load) and the round start are saved as Centre.
	inline restart_position saved_restart(pbd::game_lifecycle::placement value)
	{
		using pbd::game_lifecycle::placement;
		switch (value)
		{
		case placement::left_wall: return restart_position::left_wall;
		case placement::right_wall: return restart_position::right_wall;
		case placement::foreground_wall: return restart_position::foreground_wall;
		case placement::background_wall: return restart_position::background_wall;
		case placement::random: return restart_position::random;
		default: return restart_position::centre;
		}
	}
	inline pbd::game_lifecycle::placement live_restart(restart_position value)
	{
		using pbd::game_lifecycle::placement;
		constexpr std::array<placement, 6> live{placement::centre, placement::left_wall, placement::right_wall, placement::foreground_wall,
			placement::background_wall, placement::random};
		return live[static_cast<std::size_t>(value)];
	}
	// A new fight keeps the chosen Restart Position; only Remembered, whose position belongs to the last stage load, falls back to
	// Centre.
	inline pbd::game_lifecycle::placement kept_restart(pbd::game_lifecycle::placement value)
	{
		return value == pbd::game_lifecycle::placement::remembered ? pbd::game_lifecycle::placement::centre : value;
	}

	struct memory
	{
		explicit memory(writer::commit_function commit = save_text)
			: files(std::move(commit))
		{
		}

		struct load_report
		{
			bool saved_profile = false;
			std::vector<refused_file> refused;
		};
		// Reads the store at launch. A file that could be neither read nor moved aside is still at its path, so nothing is
		// saved over it in this run.
		load_report load(std::filesystem::path store, const aside_function& aside = set_aside);

		void autosave(profile current, std::optional<recordings> current_slots, const std::string& when);

		std::filesystem::path root;
		writer files;
		// Live settings and per-character slots, including changes whose disk writes are pending or failed.
		profile saved;
		std::map<u32, recordings> library;
		recording_sets sets;
		std::map<u32, u32> set_position;
		std::optional<std::pair<u32, u32>> load_set_requested;
		std::optional<pbd::practice::recording_name_editor> set_editor;
		// The base character whose rows and slots are live, and the fight (session match) they were applied for.
		std::optional<u32> dummy;
		u32 applied_match = ~0u;
		u32 next_check = 0;
		std::optional<pbd::hidden_selection::tables> tables;
		// The saved game options, packed, while their silent pause is wanted (requested: the pause was asked for; queued: the
		// restore waits for the native call).
		std::optional<u32> restore;
		u32 restore_from = 0;
		bool restore_requested = false, restore_queued = false, restore_accepted = false;
		// Read only after this fight has its saved settings. If the silent restore failed,
		// keep the saved options until a player changes the game's defaults.
		template <typename Read>
		std::optional<game_options> options_to_save(u32 match, Read read)
		{
			if (match != applied_match || restore)
				return saved.options;
			const auto now = read();
			if (!now)
				return saved.options;
			if (restore_failed && !unchosen_options)
				unchosen_options = now;
			if (unchosen_options && *unchosen_options != *now)
				options_chosen();
			return restore_failed ? saved.options : now;
		}

		void finish_restore(bool accepted)
		{
			restore.reset();
			restore_failed = !accepted;
		}
		void options_chosen()
		{
			restore_failed = false;
			unchosen_options.reset();
		}

	private:
		bool restore_failed = false;
		std::optional<game_options> unchosen_options;

		void note_finished_writes();
		void take_changes(profile current, std::optional<recordings> current_slots);
		void write_changes(const std::string& when);

		bool profile_dirty = false;
		std::future<bool> profile_write;
		std::set<u32> dirty_slots;
		std::map<u32, std::future<bool>> slot_writes;
	};
} // namespace pbd::practice_store
