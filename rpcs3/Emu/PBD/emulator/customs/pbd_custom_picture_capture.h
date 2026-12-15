#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Private picture observation at the costume boundary.
namespace pbd::custom_editor
{
	namespace
	{
		// Pictures observe play without owning input; encoding and publication run on a separate host thread.
		void capture_worn_picture(ppu_thread& ppu, u64 generation)
		{
			struct capture_state
			{
				u64 generation = 0, ticket = 0, after_flip = 0;
				u32 side = 0, waits = 0;
				bool loaded = false, loading = false, was_visible = false;
				u32 mode = ~0u, scene = ~0u, phase = ~0u;
				std::filesystem::path root;
				std::vector<custom_wire::drawn> looks, saving;
				custom_photo::entry_pose pose;
			};
			static thread_local capture_state state;
			if (state.generation != generation)
			{
				custom_photo::pending.cancel(state.ticket);
				state = {};
				state.generation = generation;
				const auto path = configuration::current().path("PBD_CUSTOM_PICTURES");
				if (path.is_absolute() && path.filename() == "picture-looks.json")
				{
					state.root = path.parent_path() / "photos";
					pbd_custom_editor_log.notice("First-use picture contract: %s", configuration::current().utf8_path("PBD_CUSTOM_PICTURES"));
				}
			}
			if (state.root.empty())
			{
				state.pose.finish();
				return;
			}
			if (!practice::native::boundary_readable(ppu) || !hidden_selection::pinned_binary())
				return;
			const auto mode = practice::native::word(supported_game::game_mode_address);
			const auto scene = practice::native::word(supported_game::scene_address);
			const auto phase = practice::native::word(game_address::pending_phase);
			const bool visible = output_gain::output().visible();
			const bool neutral = state.pose.observe(mode, scene, phase, visible);
			const bool loading = scene == 2;
			const bool reload = !state.loaded || (loading && !state.loading) || (visible && !state.was_visible);
			state.loading = loading;
			state.was_visible = visible;
			if (reload)
			{
				state.loaded = true;
				state.looks = custom_files::read_picture_looks(state.root.parent_path() / "picture-looks.json");
				pbd_custom_editor_log.notice("First-use picture index: %u local identities.", state.looks.size());
			}
			if (!state.looks.empty() && (state.mode != mode || state.scene != scene || state.phase != phase))
				pbd_custom_editor_log.notice("First-use picture opening: mode %u scene %u phase %u visible %u neutral %u.", mode, scene, phase, visible, neutral);
			state.mode = mode;
			state.scene = scene;
			state.phase = phase;
			// Pictures are taken only in local Practice: an online opening varies with the peer and the stage, so online
			// games show the saved pictures but never take one.
			if (mode != 10)
			{
				custom_photo::pending.cancel(state.ticket);
				state.ticket = 0;
				state.looks.insert(state.looks.end(), state.saving.begin(), state.saving.end());
				state.saving.clear();
				return;
			}
			// Observe loading while hidden, but never request a hidden frame or discard the remembered opening.
			if (!visible)
			{
				custom_photo::pending.cancel(state.ticket);
				state.ticket = 0;
				state.looks.insert(state.looks.end(), state.saving.begin(), state.saving.end());
				state.saving.clear();
				return;
			}
			const auto file_for = [&](const custom_wire::drawn& value)
			{
				if (!value.slot)
					return state.root / ("costume-" + std::string(value.value[0] < 10 ? "0" : "") + std::to_string(value.value[0]) + ".jpg");
				const auto* row = custom_look::catalogue_row(value.value[0]);
				return state.root / (std::string(custom_files::character_ids[row->fighter]) + "-" +
										(value.slot < 10 ? "0" : "") + std::to_string(value.slot) + ".jpg");
			};
			const auto worn_for = [](const auto& blocks, u32 row) -> std::optional<custom_look::look>
			{
				const auto* entry = custom_look::catalogue_row(row);
				if (entry && !entry->dressable)
					return custom_look::normalise(custom_look::look{row});
				return custom_look::read_record(blocks, row);
			};
			if (!neutral)
			{
				if (state.ticket || !state.saving.empty())
					pbd_custom_editor_log.notice("First-use picture opening ended before capture; retry on another load.");
				custom_photo::pending.cancel(state.ticket);
				state.ticket = 0;
				state.looks.insert(state.looks.end(), state.saving.begin(), state.saving.end());
				state.saving.clear();
				return;
			}
			if (state.ticket)
			{
				if (auto photo = custom_photo::pending.take(state.ticket))
				{
					std::vector<std::filesystem::path> targets;
					for (const auto& look : state.saving)
						targets.push_back(file_for(look));
					const auto flip = photo->flip;
					if (!custom_photo::save_async(std::move(*photo), state.side, std::move(targets)))
						state.looks.insert(state.looks.end(), state.saving.begin(), state.saving.end());
					else
						pbd_custom_editor_log.notice("custom-first-use-picture-1: side %u flip %u queued", state.side, flip);
					state.ticket = 0;
					state.saving.clear();
				}
				else if (++state.waits > 600)
				{
					custom_photo::pending.cancel(state.ticket);
					state.ticket = 0;
					state.saving.clear();
				}
				return;
			}
			if (!state.saving.empty())
			{
				if (custom_photo::pending.latest_flip() >= state.after_flip)
				{
					state.waits = 0;
					state.ticket = custom_photo::pending.request(generation, custom_photo::pending.latest_flip() + 2);
					if (!state.ticket)
						state.saving.clear();
				}
				return;
			}
			for (u32 side = 0; side < 2; ++side)
			{
				be_t<u16> row{};
				std::array<u8, custom_look::blocks_size> blocks{};
				if (!vm::try_access(replay_memory::actors + side * replay_memory::actor_stride + replay_memory::actor_row, &row, sizeof(row), false) ||
					!vm::try_access(custom_look::record_address(side), blocks.data(), blocks.size(), false))
					continue;
				const auto worn = worn_for(blocks, row);
				if (!worn)
					continue;
				const auto identity = custom_wire::pack(*worn);
				for (auto it = state.looks.begin(); it != state.looks.end();)
				{
					if (it->value != identity)
					{
						++it;
						continue;
					}
					std::error_code error;
					if (std::filesystem::exists(file_for(*it), error))
						it = state.looks.erase(it);
					else
					{
						state.saving.push_back(*it);
						it = state.looks.erase(it);
					}
				}
				if (!state.saving.empty())
				{
					state.side = side;
					// Wait for the fade only while the player stays neutral. The countdown already keeps online poses neutral.
					state.after_flip = custom_photo::pending.latest_flip() + (mode == 10 ? 120 : 0);
					return;
				}
			}
			// Actors may still describe the preceding fight during loading; keep observing until the new cards exist.
		}
	}
}
