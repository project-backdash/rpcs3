#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "pbd_practice_start.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	namespace
	{
		// Where the game stands while Practice opens; without read its words mean nothing.
		struct opening_scene
		{
			bool read = false;
			u32 mode = 0, scene = 0, pending = 0;
			bool selecting() const noexcept
			{
				return read && scene == pbd::supported_game::scene::character_select && pending == pbd::supported_game::scene::nothing_pending;
			}
		};
		// Opens Practice as the launcher asked.
		struct opening_steps
		{
			pbd::practice::start::state& entry;
			practice_dummy& dummy;
			const std::filesystem::path& root; // the launcher's folder with the request and its answer
			practice_store::memory* memory;
			ppu_thread& ppu;
			const u32 index;

			std::optional<replay_control_result> run();
			void observe_load(session_clock::time_point now);
			void hold_input();
			replay_control_result show_card(session_clock::time_point now);
			replay_control_result take_portrait();
			void prepare_selection(session_clock::time_point now, const opening_scene& seen);
			void request_load(session_clock::time_point now);
			void advance_selection(session_clock::time_point now, const opening_scene& seen);
			// Whether the player's own fighter wears what was asked for.
			bool write_looks();
		};
	} // namespace
} // namespace pbd::session_runtime

using namespace pbd::session_runtime;

namespace start = pbd::practice::start;

// The launcher's request to open Practice with a fighter, a costume and a stage. They are chosen in the game's own character
// select behind a card, and the fight is handed to the player once it runs with them. Nothing without a request.
std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::opening_request()
{
	if (!run.overlay.enabled || run.online)
		return std::nullopt;
	return opening_steps{practice.opening, practice.dummy, run.overlay.dir, practice_memory, ppu, index}.run();
}

std::optional<replay_control_result> pbd::session_runtime::opening_steps::run()
{
	const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	const auto now = session_clock::now();
	if (entry.root != root || entry.generation != generation)
	{
		pbd::custom_photo::pending.cancel(entry.portrait_ticket);
		if (entry.wanted || !entry.refusal.empty())
			pbd::game_overlay::publish({});
		entry = {};
		entry.root = root;
		entry.generation = generation;
	}

	entry.inspect(now);
	if (!entry.wanted && entry.refusal.empty())
		return std::nullopt;
	if (!entry.ready)
		observe_load(now);
	if (entry.ready && entry.wanted && entry.wanted->portrait && (!entry.looks_written || !entry.refusal.empty()))
	{
		entry.ready = false;
		entry.refuse(now, "practice_start_look_unavailable");
	}
	// A ready fight belongs to the player even if the launcher's folder is temporarily unwritable.
	// Retry the same result without holding the controllers or rerunning selection.
	entry.publish_result(now, memory ? &memory->files : nullptr);
	if (!entry.ready)
		return show_card(now);
	if (entry.wanted && entry.wanted->portrait)
		return take_portrait();
	if (!entry.released)
	{
		entry.released = true;
		entry.input_held = false;
		dummy.mask_ui = false;
		dummy.ignore_until_release = true;
		pbd::game_overlay::publish({});
	}
	return std::nullopt;
}

void pbd::session_runtime::opening_steps::observe_load(session_clock::time_point now)
{
	entry.input_held = true;
	opening_scene seen;
	seen.read = read_word(pbd::supported_game::game_mode_address, seen.mode) && read_word(pbd::supported_game::scene_address, seen.scene) &&
	            read_word(pbd::supported_game::subscene_address, seen.pending);
	if (seen.read)
		entry.result_mode = seen.mode;
	if (seen.read && seen.mode != pbd::supported_game::practice_mode && entry.refusal.empty())
		entry.refuse(now, "practice_start_mode_changed");
	prepare_selection(now, seen);
	const bool had_counter = entry.loaded.previous.has_value();
	advance_selection(now, seen);
	// The clock runs on while paused. A first matching frame sets the baseline even at expiry, but each
	// following frame must advance the counter until the fight passes its last check.
	const bool first_frame = !had_counter && entry.loaded.previous;
	if (entry.refusal.empty() && !entry.ready && !first_frame && !entry.loaded.advancing && now >= entry.deadline)
		entry.refuse(now, "practice_start_timeout");
}

// Keeps the player's buttons and Practice's own display away from a fight that is not the player's yet.
void pbd::session_runtime::opening_steps::hold_input()
{
	entry.input_held = true;
	dummy.mask_ui = true;
	pbd::practice::input_claim().store(true, std::memory_order_release);
	pbd::practice::publish({});
}

// The card over the loading. A request that failed shows why for three seconds and closes the game.
replay_control_result pbd::session_runtime::opening_steps::show_card(session_clock::time_point now)
{
	const bool refused = !entry.refusal.empty();
	hold_input();
	auto card = pbd::game_overlay::selection_card({});
	card.title = refused ? "Practice could not start" : "Starting Practice";
	card.subtitle = refused ? "Returning to the launcher." : "Loading your fighter and stage.";
	pbd::game_overlay::publish(card);
	if (!refused || now - entry.failed_at < std::chrono::seconds(3))
		return replay_control_result::go;
	close_practice_game();
	return replay_control_result::stopped;
}

// The launcher's picture of a custom look. A new opening leaves both fighters at their reset positions: once the loaded costume
// has drawn, the player's own fighter is saved from a frame taken before the overlays, and the game closes.
replay_control_result pbd::session_runtime::opening_steps::take_portrait()
{
	hold_input();
	// A first-use costume picture may still own the renderer's one capture slot.
	if (++entry.portrait_frames >= 30 && !entry.portrait_ticket && entry.portrait_frames <= 600)
		entry.portrait_ticket = pbd::custom_photo::pending.request(entry.generation, pbd::custom_photo::pending.latest_flip() + 2);
	const auto photo = pbd::custom_photo::pending.take(entry.portrait_ticket);
	if (!photo && entry.portrait_frames <= 600)
		return replay_control_result::go;
	if (photo)
	{
		const auto png = pbd::custom_photo::encode_png(pbd::custom_photo::portrait(*photo, true));
		const bool written = pbd::custom_photo::save_picture(entry.root / "custom-portrait.png", png);
		pbd_session_log.notice("custom-portrait-1: row %u, flip %u, written %u", entry.wanted->character_row, photo->flip, written);
	}
	pbd::custom_photo::pending.cancel(entry.portrait_ticket);
	close_practice_game();
	return replay_control_result::stopped;
}

void pbd::practice::start::state::inspect(std::chrono::steady_clock::time_point now)
{
	if (inspected)
		return;
	// Another program can hold the request for a moment: only a second of refusals decides.
	if (!first_look)
		first_look = now;
	const bool last_look = now - *first_look >= std::chrono::seconds(1);
	const auto file = root / "practice-start.json";
	std::error_code ec;
	const bool found = std::filesystem::exists(file, ec);
	if (ec && !last_look)
		return;
	if (found)
	{
		const auto text = pbd::json::read_text(file);
		if (!text.value && text.error == "read_failed" && !last_look)
			return;
		const auto parsed = text.value ? start::parse(*text.value) : pbd::json::result<start::request>{{}, text.error};
		// A rewind or a fresh PPU thread cannot replay this one startup request.
		std::filesystem::rename(file, root / "practice-start-consumed.json", ec);
		if (ec && parsed.value && !last_look)
			return;
		if (parsed.value)
			wanted = *parsed.value;
		else
			refuse(now, "invalid_practice_start");
		// This game reads it only once, and the launcher waits for the answer that names it.
		if (ec)
			pbd_session_log.warning("Practice start: the request could not be moved aside (%s).", ec.message());
		deadline = now + std::chrono::seconds(65);
	}
	else if (ec)
		refuse(now, "practice_start_read_failed");
	inspected = true;
}

// Once the game's character select stands ready: which rows and stage the request means there.
void pbd::session_runtime::opening_steps::prepare_selection(session_clock::time_point now, const opening_scene& seen)
{
	if (!entry.refusal.empty() || entry.prepared || !seen.selecting() || !pbd::practice::native::boundary_ready(ppu))
		return;
	const auto tables = pbd::hidden_selection::read_native_tables();
	const auto chooser = pbd::hidden_selection::read_native_observation(0);
	if (!tables || !chooser || !chooser->verified || chooser->grid_mode != game_address::fighter_grid)
		return;
	u32 manager = 0, resource = 0;
	if (!pbd::hidden_selection::pinned_binary() || !read_word(game_address::scene_manager, manager) || !read_word(game_address::scene_request, resource) ||
		!start::selection_boundary(seen.mode, seen.scene, seen.pending, manager, resource))
		entry.refuse(now, "practice_start_selector_owner");
	if (memory)
		memory->tables = *tables;
	// start::resolve finds another fighter for a row that cannot be used.
	const u32 default_dummy = memory && memory->saved.pick ? memory->saved.pick->dummy_row : dummy_row().value_or(umax);
	const auto selected = start::resolve(*entry.wanted, *tables, default_dummy);
	if (!selected)
		entry.refuse(now, "practice_start_costume_unavailable");
	else if (entry.refusal.empty())
	{
		entry.loaded.wanted = *selected;
		entry.prepared = true;
	}
}

// Asks the game to load the chosen fighters and stage, through its own routines.
void pbd::session_runtime::opening_steps::request_load(session_clock::time_point now)
{
	const auto& selected = entry.loaded.wanted;
	const char* refusal = "practice_start_resource_request_failed";
	entry.load_requested = pbd::replay_native::service_owner(ppu, entry.generation, &refusal);
	if (entry.load_requested)
	{
		// Scheduler work that comes in now waits until the game's routines have returned.
		const pbd::replay_native::owner_guard guard(ppu);
		entry.load_requested = pbd::replay_native::prepare_resources(ppu, entry.generation, {selected.rows[0], selected.rows[1], selected.stage},
			&refusal, pbd::replay_native::resource_mode::practice);
	}
	if (!entry.load_requested)
		entry.refuse(now, refusal);
}

// Loads the selection, writes the looks on the way and watches for the fight to run with exactly what was chosen.
void pbd::session_runtime::opening_steps::advance_selection(session_clock::time_point now, const opening_scene& seen)
{
	if (!entry.prepared || entry.ready || !entry.refusal.empty())
		return;
	if (!entry.load_requested && seen.selecting())
		request_load(now);
	if (seen.read && start::look_boundary(entry.load_requested, entry.looks_written, seen.mode, seen.scene, seen.pending))
	{
		const bool worn = write_looks();
		entry.looks_written = true;
		// A picture of another outfit is no picture of this one.
		if (!worn && entry.wanted->portrait && entry.wanted->custom)
			entry.refuse(now, "practice_start_look_unavailable");
	}
	start::snapshot sample;
	sample.scene_read = seen.read;
	sample.mode = seen.mode;
	sample.scene = seen.scene;
	// The round phase comes from its own word, not from the subscene word, which holds nothing_pending.
	sample.models_ready = seen.read && read_word(game_address::pending_phase, sample.pending) && read_word(pbd::supported_game::stage_address, sample.stage) &&
	                      read_word(game_address::battle_counter, sample.counter) && read_word(game_address::selected_rows[0], sample.rows[0]) &&
	                      read_word(game_address::selected_rows[1], sample.rows[1]) && pbd::practice::native::start_models_match(entry.loaded.wanted.rows);
	const auto progress = entry.loaded.step(sample);
	if (progress == start::progress::refused)
		entry.refuse(now, "practice_start_readback_changed");
	entry.ready = progress == start::progress::ready;
}

void pbd::practice::start::state::publish_result(std::chrono::steady_clock::time_point now, practice_store::writer* files)
{
	if (published || (!ready && refusal.empty()) || now < next_publish)
		return;
	if (reply.valid())
	{
		if (reply.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;
		published = reply.get();
		if (!published)
			next_publish = now + std::chrono::milliseconds(250);
		return;
	}
	auto text = pbd::json::object_writer{}
	                .string("schema", "pbd-practice-start-result-1")
	                .string("id", wanted ? wanted->id : std::string{})
	                .string("state", ready ? "ready" : "unavailable")
	                .integer("characterRow", wanted ? wanted->character_row : 0)
	                .integer("costume", wanted ? wanted->costume : 0)
	                .integer("playerRow", loaded.wanted.rows[0])
	                .integer("dummyRow", loaded.wanted.rows[1])
	                .integer("stage", loaded.wanted.stage)
	                .integer("mode", result_mode)
	                .integer("advancingFrames", loaded.advancing)
	                .string("reason", refusal)
	                .line();
	const auto file = root / "practice-start-result.json";
	// Once the player has the pad, use the existing save thread for retries. The job owns the
	// reply bytes and path. Only the boundary checks the result or changes the opening state.
	if (released && files)
	{
		reply = files->submit(file, [text = std::move(text)]() mutable
			{
				return std::move(text);
			});
		return;
	}
	published = practice_store::commit_text(file, text);
	if (!published)
		next_publish = now + std::chrono::milliseconds(250);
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
bool pbd::session_runtime::opening_steps::write_looks()
{
	namespace look = pbd::custom_look;
	const char* enabled = pbd::configuration::current().find("PBD_CUSTOM_LOOKS");
	if (!entry.wanted || !entry.wanted->custom || !enabled || std::string_view(enabled) != "1" || !pbd::custom_catalogue::current())
		return false;
	bool own_worn = false;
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
			pbd_session_log.error("Practice look: row %u of side %u is outside the costume table; its record was left alone.", wanted.row, side);
			continue;
		}
		const bool showable = look::normalise(wanted).has_value();
		const look::look worn = look::shown(wanted);
		const bool written = look::write_record(pbd::guest_memory::access, side, worn);
		pbd_session_log.notice(
			"Practice look at resource boundary %u: side %u, row %u (fighter %u, costume %u) wears items %04x %04x %04x %04x and colours %d %d %d%s; "
			"record %s; humans word %s.",
			index, side, worn.row, row->fighter, row->costume, worn.items[0], worn.items[1], worn.items[2], worn.items[3], worn.colours[0], worn.colours[1],
			worn.colours[2], showable ? "" : " (the wanted look is not one the game could show)", written ? "written" : "not written",
			humans_read ? fmt::format("0x%x", humans) : std::string("unread"));
		if (side == 0)
			own_worn = written && showable;
	}
	return own_worn;
}
