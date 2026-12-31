#include "stdafx.h"
#include "pbd_worn_picture.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"

#include <filesystem>
#include <string>

LOG_CHANNEL(pbd_customize_log, "PBD Customize");

namespace pbd::custom_photo
{
	namespace
	{
		struct moment
		{
			u32 mode = ~0u, scene = ~0u, phase = ~0u;
			bool operator==(const moment&) const = default;
		};

		struct capture_state
		{
			u64 generation = 0;
			u32 side = 0;
			bool loaded = false, loading = false, was_visible = false;
			moment last;
			std::filesystem::path root; // where the pictures go; empty when none are wanted
			picture_queue looks;
			entry_pose pose;

			void begin(u64 emulation)
			{
				looks.give_back(pending);
				*this = {};
				generation = emulation;
				const auto path = configuration::current().path("PBD_CUSTOM_PICTURES");
				if (path.is_absolute() && path.filename() == "picture-looks.json")
				{
					root = path.parent_path() / "photos";
					pbd_customize_log.notice("First-use picture contract: %s", configuration::current().utf8_path("PBD_CUSTOM_PICTURES"));
				}
			}

			// Reads the looks that want a picture when a game starts, at each load, and when the game is shown again.
			void read_looks(bool loads, bool visible)
			{
				const bool reload = !loaded || (loads && !loading) || (visible && !was_visible);
				loading = loads;
				was_visible = visible;
				if (!reload)
					return;
				loaded = true;
				looks.load(custom_files::read_picture_looks(root.parent_path() / "picture-looks.json"));
				pbd_customize_log.notice("First-use picture index: %u local identities.", looks.waiting().size());
			}

			std::filesystem::path file_for(const custom_wire::drawn& look) const
			{
				const auto numbered = [](u32 number)
				{
					return (number < 10 ? "0" : "") + std::to_string(number) + ".jpg";
				};
				if (!look.slot)
					return root / ("costume-" + numbered(look.value[0]));
				return root / (std::string(custom_files::fighter_of(look.value[0]).id) + "-" + numbered(look.slot));
			}

			// Hands the picture to the writer once the renderer has delivered it.
			void take_picture()
			{
				auto photo = looks.poll(pending, generation);
				if (!photo)
					return;
				std::vector<std::filesystem::path> targets;
				for (const auto& look : looks.capturing())
					targets.push_back(file_for(look));
				const auto flip = photo->flip;
				if (!save_async(std::move(*photo), side, std::move(targets)))
				{
					looks.give_back(pending);
					return;
				}
				looks.finish();
				pbd_customize_log.notice("custom-first-use-picture-1: side %u flip %u queued", side, flip);
			}

			// Asks for a picture of the first fighter who wears a look without one. During a load the fighters may still be the
			// last fight's, so this is tried again until the new ones are there.
			void request_picture()
			{
				for (u32 fighter = 0; fighter < 2; ++fighter)
				{
					const auto worn = worn_look(fighter);
					if (!worn)
						continue;
					const auto pictured = [&](const custom_wire::drawn& look)
					{
						std::error_code error;
						return std::filesystem::exists(file_for(look), error);
					};
					// Leave the opening's fade two seconds.
					if (looks.begin(custom_wire::pack(*worn), pending.latest_flip() + 120, pictured))
					{
						side = fighter;
						return;
					}
				}
			}

			static std::optional<custom_look::look> worn_look(u32 fighter)
			{
				be_t<u16> worn_row{};
				std::array<u8, custom_look::blocks_size> blocks{};
				if (!pbd::guest_memory::access(game_address::actor(fighter) + actor_field::row, &worn_row, sizeof(worn_row), false) ||
					!pbd::guest_memory::access(custom_look::record_address(fighter), blocks.data(), blocks.size(), false))
					return {};
				const u32 row = u16{worn_row};
				const auto* entry = custom_look::catalogue_row(row);
				if (entry && !entry->dressable)
					return custom_look::normalise(custom_look::look{row});
				return custom_look::read_record(blocks, row);
			}
		};
	} // namespace

	// Pictures observe play without owning input; encoding and publication run on a separate host thread.
	void capture_worn_look(ppu_thread& ppu, u64 generation)
	{
		static thread_local capture_state state;
		if (state.generation != generation)
			state.begin(generation);
		if (state.root.empty())
		{
			state.pose.finish();
			return;
		}
		if (!practice::native::boundary_readable(ppu))
			return;
		const auto mode = guest_memory::word(supported_game::game_mode_address);
		if (mode != supported_game::practice_mode)
		{
			state.pose.finish();
			state.looks.give_back(pending);
			state.was_visible = false;
			return;
		}
		const moment now{mode, guest_memory::word(supported_game::scene_address),
			guest_memory::word(game_address::pending_phase)};
		const bool visible = output_gain::output().visible();
		const bool neutral = state.pose.observe(now.mode, now.scene, now.phase, visible);
		state.read_looks(now.scene == supported_game::scene::resource_load, visible);
		if (!state.looks.waiting().empty() && now != state.last)
			pbd_customize_log.notice(
				"First-use picture opening: mode %u scene %u phase %u visible %u neutral %u.", now.mode, now.scene, now.phase, visible, neutral);
		state.last = now;
		// Pictures are taken only in local Practice: an online opening varies with the peer and the stage, so online
		// games show the saved pictures but never take one. A hidden game keeps its opening in mind and asks for no frame.
		if (!state.looks.ready(mode, neutral, hidden_selection::pinned_binary))
		{
			if (neutral && (!state.looks.waiting().empty() || !state.looks.capturing().empty()))
			{
				state.pose.finish();
				state.was_visible = false;
			}
			if (state.looks.capturing().empty())
				return;
			if (visible && !neutral)
				pbd_customize_log.notice("First-use picture opening ended before capture; retry on another load.");
			state.looks.give_back(pending);
		}
		else if (!state.looks.capturing().empty())
			state.take_picture();
		else
			state.request_picture();
	}
} // namespace pbd::custom_photo
