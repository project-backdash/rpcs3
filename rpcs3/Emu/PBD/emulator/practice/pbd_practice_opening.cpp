#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frames.h"
#include "pbd_practice_start.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace start = pbd::practice::start;

std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::opening_request()
{
	if (engine.game_overlay.enabled && !match.peer.enabled)
	{
		auto& entry = practice.opening;
		const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		const auto now = session_clock::now();
		if (entry.root != engine.game_overlay.dir || entry.generation != generation)
		{
			pbd::custom_photo::pending.cancel(entry.portrait_ticket);
			if (entry.wanted || !entry.refusal.empty())
				pbd::game_overlay::publish({});
			entry = {};
			entry.root = engine.game_overlay.dir;
			entry.generation = generation;
		}

		entry.inspect(now);
		if (entry.wanted || !entry.refusal.empty())
		{
			if (!entry.released)
				entry.input_held = true;
			if (!entry.ready && entry.refusal.empty() && now >= entry.deadline)
				entry.refuse(now, "practice_start_timeout");
			u32 mode = 0, scene = 0, pending = 0;
			const bool context = read_word(pbd::supported_game::game_mode_address, mode) && read_word(pbd::supported_game::scene_address, scene) &&
			                     read_word(pbd::supported_game::subscene_address, pending);
			if (context && mode != 10 && entry.refusal.empty())
				entry.refuse(now, "practice_start_mode_changed");
			prepare_opening_selection(entry, now, context, mode, scene, pending);
			advance_opening_selection(entry, now, context, mode, scene, pending);
			entry.publish_result(mode);
			if (!entry.ready || !entry.published)
			{
				if (!entry.refusal.empty())
					entry.input_held = true;
				practice.dummy.mask_ui = true;
				pbd::practice::input_claim().store(true, std::memory_order_release);
				pbd::practice::publish({});
				auto card = pbd::game_overlay::selection_card({});
				card.title = entry.refusal.empty() ? "Starting Practice" : "Practice could not start";
				card.subtitle = entry.refusal.empty() ? "Loading your fighter and stage." : "Returning to the launcher.";
				pbd::game_overlay::publish(card);
				if (!entry.refusal.empty() && now - entry.failed_at >= std::chrono::seconds(3))
				{
					Emu.CallFromMainThread([]
						{
							Emu.Kill(true, false);
						});
					return replay_control_result::stopped;
				}
				return replay_control_result::go;
			}
			if (entry.wanted && entry.wanted->portrait)
			{
				// A new opening leaves both fighters at their reset positions. Hold physical input until the loaded
				// costume has drawn, then save a local screenshot of the player's own fighter, taken before host overlays.
				entry.input_held = true;
				practice.dummy.mask_ui = true;
				pbd::practice::input_claim().store(true, std::memory_order_release);
				pbd::practice::publish({});
				if (++entry.portrait_frames == 30)
					entry.portrait_ticket = pbd::custom_photo::pending.request(generation, pbd::custom_photo::pending.latest_flip() + 2);
				bool done = entry.portrait_frames > 600;
				if (auto photo = pbd::custom_photo::pending.take(entry.portrait_ticket))
				{
					const auto png = pbd::custom_photo::encode_png(pbd::custom_photo::portrait(*photo, true));
					if (!png.empty() && png.size() <= 1024 * 1024)
					{
						const auto path = (entry.root / "custom-portrait.png").u8string();
						const std::string filename(path.begin(), path.end());
						fs::file file(filename, fs::write_new + fs::isfile);
						const bool written = file && file.write(png.data(), png.size()) == png.size();
						file.close();
						if (!written)
							fs::remove_file(filename);
						pbd_session_log.notice("custom-portrait-1: row %u, flip %u, written %u", entry.wanted->character_row, photo->flip, written);
					}
					done = true;
				}
				if (done)
				{
					pbd::custom_photo::pending.cancel(entry.portrait_ticket);
					Emu.CallFromMainThread([]
						{
							Emu.Kill(true, false);
						});
					return replay_control_result::stopped;
				}
				return replay_control_result::go;
			}
			if (!entry.released)
			{
				entry.released = true;
				entry.input_held = false;
				practice.dummy.mask_ui = false;
				practice.dummy.ignore_until_release = true;
				pbd::game_overlay::publish({});
			}
		}
	}
	return std::nullopt;
}

void pbd::practice::start::state::inspect(std::chrono::steady_clock::time_point now)
{
	if (!inspected)
	{
		inspected = true;
		const auto file = root / "practice-start.json";
		std::error_code ec;
		if (std::filesystem::exists(file, ec))
		{
			const auto text = pbd::json::detail::read_text(file);
			const auto parsed = text.value ? start::parse(*text.value) : pbd::json::result<start::request>{{}, text.error};
			if (parsed.value)
				wanted = *parsed.value;
			else
				refuse(now, "invalid_practice_start");
			// A rewind or a fresh PPU thread cannot replay this one startup request.
			std::filesystem::rename(file, root / "practice-start-consumed.json", ec);
			if (ec)
				refuse(now, "practice_start_consume_failed");
			deadline = now + std::chrono::seconds(65);
		}
		else if (ec)
			refuse(now, "practice_start_read_failed");
	}
}

void pbd::session_runtime::practice_control_steps::prepare_opening_selection(pbd::practice::start::state& entry, session_clock::time_point now, bool context, u32 mode, u32 scene, u32 pending)
{
	if (entry.refusal.empty() && !entry.prepared && context && scene == 3 && pending == 44 &&
		pbd::practice::native::boundary_ready(ppu))
	{
		const auto tables = pbd::hidden_selection::read_native_tables();
		const auto chooser = pbd::hidden_selection::read_native_observation(0);
		if (tables && chooser && chooser->verified && chooser->grid_mode == 1)
		{
			u32 manager = 0, resource = 0;
			if (!pbd::hidden_selection::pinned_binary() || !read_word(game_address::scene_manager, manager) || !read_word(game_address::scene_request, resource) ||
				!start::selection_boundary(mode, scene, pending, manager, resource))
				entry.refuse(now, "practice_start_selector_owner");
			u32 default_dummy = 0;
			auto* memory = practice_memory;
			if (memory)
				memory->tables = *tables;
			if (memory && memory->saved.pick)
				default_dummy = memory->saved.pick->dummy_row;
			else if (!read_word(game_address::selected_rows[1], default_dummy))
				default_dummy = entry.wanted->character_row;
			const auto selected = start::resolve(*entry.wanted, *tables, default_dummy);
			if (!selected)
				entry.refuse(now, "practice_start_costume_unavailable");
			else if (entry.refusal.empty())
			{
				entry.loaded.wanted = *selected;
				entry.prepared = true;
			}
		}
	}
}

void pbd::session_runtime::practice_control_steps::advance_opening_selection(pbd::practice::start::state& entry, session_clock::time_point now, bool context, u32 mode, u32 scene, u32 pending)
{
	if (entry.prepared && !entry.ready && entry.refusal.empty())
	{
		if (!entry.load_requested && context && scene == 3 && pending == 44)
		{
			const auto& selected = entry.loaded.wanted;
			const pbd::replay_native::choices choices{selected.rows[0], selected.rows[1], selected.stage};
			const char* refusal = "practice_start_resource_request_failed";
			// Scheduler work raised after the owner is serviced waits until the setters return (see owner_guard).
			bool requested = pbd::replay_native::service_owner(ppu, entry.generation, &refusal);
			if (requested)
			{
				const pbd::replay_native::owner_guard admission(ppu);
				requested = pbd::replay_native::prepare_resources(ppu, entry.generation, choices, &refusal,
					pbd::replay_native::resource_mode::practice);
			}
			if (!requested)
				entry.refuse(now, refusal);
			else
			{
				entry.load_requested = true;
			}
		}
		if (context && start::look_boundary(entry.load_requested, entry.looks_written, mode, scene, pending))
		{
			write_opening_looks(entry);
			entry.looks_written = true;
		}
		start::snapshot sample;
		sample.mode = mode;
		sample.scene = scene;
		// The round phase is separate from the scene manager's idle pending value 44.
		sample.models_ready = read_word(game_address::pending_phase, sample.pending) && read_word(pbd::supported_game::stage_address, sample.stage) && read_word(game_address::battle_counter, sample.counter) &&
		                      read_word(game_address::selected_rows[0], sample.rows[0]) && read_word(game_address::selected_rows[1], sample.rows[1]) &&
		                      pbd::practice::native::start_models_match(entry.loaded.wanted.rows);
		const auto progress = entry.loaded.step(sample);
		if (progress == start::progress::refused)
			entry.refuse(now, "practice_start_readback_changed");
		entry.ready = progress == start::progress::ready;
	}
}

void pbd::practice::start::state::publish_result(std::uint32_t mode)
{
	if (!published && (ready || !refusal.empty()))
	{
		const auto text = fmt::format("{\"schema\":\"pbd-practice-start-result-1\",\"id\":%s,\"state\":\"%s\",\"characterRow\":%u,\"costume\":%u,\"playerRow\":%u,\"dummyRow\":%u,\"stage\":%u,\"mode\":%u,\"advancingFrames\":%u,\"reason\":%s}\n",
			pbd::json::quoted(wanted ? wanted->id : std::string{}), ready ? "ready" : "unavailable",
			wanted ? wanted->character_row : 0, wanted ? wanted->costume : 0,
			loaded.wanted.rows[0], loaded.wanted.rows[1], loaded.wanted.stage, mode,
			loaded.advancing, pbd::json::quoted(refusal));
		published = practice_store::commit_text(root / "practice-start-result.json", text);
	}
}

void pbd::practice::start::state::refuse(std::chrono::steady_clock::time_point now, const char* reason)
{
	if (refusal.empty())
	{
		refusal = reason;
		failed_at = now;
	}
}

// With PBD_CUSTOM_LOOKS=1 writes the requested looks at the resource-scene boundary, before the loader reads them; the
// page is in the checkpoint's static ranges, so later checkpoints keep them.
void pbd::session_runtime::practice_control_steps::write_opening_looks(const pbd::practice::start::state& entry)
{
	namespace look = pbd::custom_look;
	const char* enabled = pbd::configuration::current().find("PBD_CUSTOM_LOOKS");
	if (!entry.wanted || !entry.wanted->custom || !enabled || std::string_view(enabled) != "1" || !pbd::custom_catalogue::current())
		return;
	u32 humans = 0;
	const bool humans_read = read_word(game_address::human_mask, humans);
	for (u32 side = 0; side < 2; ++side)
	{
		look::look wanted{entry.loaded.wanted.rows[side]};
		if (side == 0)
		{
			wanted = *entry.wanted->custom;
			wanted.row = entry.loaded.wanted.rows[0];
		}
		const auto* row = look::catalogue_row(wanted.row);
		if (!row)
		{
			log_error("Practice look: row %u of side %u is outside the costume table; its record was left alone.", wanted.row, side);
			continue;
		}
		const bool showable = look::normalise(wanted).has_value();
		const look::look worn = look::shown(wanted);
		std::array<u8, look::blocks_size> saved{}, held{};
		bool written = vm::try_access(look::save_blocks_address(row->fighter), saved.data(), look::blocks_size, false);
		auto blocks = look::record_blocks(saved, worn);
		written = written && vm::try_access(look::record_address(side), blocks.data(), look::blocks_size, true) &&
		          vm::try_access(look::record_address(side), held.data(), look::blocks_size, false) && held == blocks;
		pbd_session_log.notice("Practice look at resource boundary %u: side %u, row %u (fighter %u, costume %u) wears items %04x %04x %04x %04x and colours %d %d %d%s; "
							   "record %s; humans word %s.",
			index, side, worn.row, row->fighter, row->costume, worn.items[0], worn.items[1], worn.items[2], worn.items[3], worn.colours[0],
			worn.colours[1], worn.colours[2], showable ? "" : " (the wanted look is not one the game could show)",
			written ? "written" : "not written", humans_read ? fmt::format("0x%x", humans) : std::string("unread"));
	}
}
