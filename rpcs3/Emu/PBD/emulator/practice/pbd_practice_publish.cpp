// Practice's menu as the overlay draws it: the view published each frame, the native menu's rows and Remember's
// notices.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"

namespace category = pbd::practice::categories;

void pbd::session_runtime::practice_control_steps::publish_menu_identity()
{
	const bool previous_menu = practice.view.native_menu;
	const u32 previous_context = practice.view.mouse_context;
	practice.view.native_menu = (practice.menu.open || practice.dummy.state == dummy_state::confirm) &&
	                            practice.native.pause_valid && practice.native.paused && !practice.resume_settling();
	// Preview can return to the same recording decision without opening a new START menu. Give
	// each visible visit an identity so a queued action from the earlier visit cannot survive it.
	if (practice.view.native_menu && (!previous_menu || previous_context != pointer_context()))
		++practice.menu.mouse_revision;
	if (practice.view.native_menu && !practice.menu.generation)
		++practice.menu.generation;
	practice.view.menu_generation = practice.menu.generation;
	practice.view.mouse_context = pointer_context();
	practice.view.mouse_emulation = static_cast<u64>(Emu.GetEmulationIdentifier());
	practice.view.mouse_revision = practice.menu.mouse_revision;
	practice.view.mouse_row_base = 0;
	practice.view.mouse_pages = practice.menu.open && practice.dummy.state != dummy_state::confirm &&
	                            !practice.menu.dropdown_open && !practice.menu.move_list.open &&
	                            practice.menu.confirm == pbd::practice::confirm_kind::none;
	const auto pause_scene = practice.pause_scene(engine.session.in_match);
	pbd::practice::input_claim().store(pbd::practice::controls::claims_input(pause_scene) || practice.dummy.ignore_until_release ||
										   practice.restart.reset_request.has_value(),
		std::memory_order_release);
	pbd::practice::paint::claim_paint(pbd::practice::controls::claims_paint(pause_scene, practice.view.native_menu),
		static_cast<u64>(Emu.GetEmulationIdentifier()));
	practice.view.hud_visible = engine.session.in_match && !practice.native.paused;
	if (practice.menu.hint_pending && engine.session.in_match)
	{
		practice.menu.hint_pending = false;
		practice.show_notice("{start} Practice Menu\tHold {start}+{select} for 2 seconds to exit", std::chrono::seconds(8));
	}
	// Another pad took Player 1 over: Practice says which, as its own toast.
	if (auto controller = pbd::controller_takeover::take_new(practice.controller_notice))
		practice.show_notice(std::move(*controller), std::chrono::milliseconds(pbd::controller_takeover::notice_ms));
}

u32 pbd::session_runtime::practice_control_steps::publish_dummy_state()
{
	practice.view.inputs = practice.history.inputs();
	const u32 timer_frames = practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::confirm || practice.dummy.state == dummy_state::ready || practice.dummy.preview ?
	                             static_cast<u32>(practice.dummy.pending.words.size()) :
	                             practice.dummy.play_pos;
	practice.view.dummy_status = practice.dummy.state == dummy_state::recording ?
	                                 fmt::format("Recording %s  %.1f / 30.0 s   %s Stop",
										 practice.dummy.slots[practice.dummy.slot_index].name, timer_frames / 60.0,
										 practice.glyphs == pbd::game_overlay::glyph_family::xbox ? "MENU" : "START") :
	                             practice.dummy.state == dummy_state::playing ? (practice.dummy.preview ? "Preview" : fmt::format("Playing %s", practice.dummy.have_play_slot ? practice.dummy.slots[practice.dummy.play_slot].name : std::string(practice_movement_label()))) :
	                                                                            "";
	// Structured dummy state for the top-centre band; the player-facing slot names follow the menu ("Dummy Action N").
	practice.view.dummy = practice.dummy.state == dummy_state::recording ? pbd::practice::dummy_phase::recording :
	                      practice.dummy.state == dummy_state::ready     ? pbd::practice::dummy_phase::ready :
	                      practice.dummy.state == dummy_state::playing   ? (practice.dummy.preview ? pbd::practice::dummy_phase::preview : pbd::practice::dummy_phase::playing) :
	                                                                       pbd::practice::dummy_phase::idle;
	practice.view.dummy_frames = timer_frames;
	practice.view.dummy_limit = 1800;
	// Playback of the movement alone (no action chosen) shows the movement's name.
	practice.view.dummy_slot = practice.dummy.state == dummy_state::playing && !practice.dummy.preview ?
	                               (practice.dummy.have_play_slot ? practice_slot_name(practice.dummy.play_slot) : std::string(practice_movement_label())) :
	                               practice_record_name();
	return timer_frames;
}

void pbd::session_runtime::practice_control_steps::publish_categories()
{
	// The category rail.
	practice.menu.page = std::min<u32>(practice.menu.page, category::count - 1);
	practice.view.pages = {"Practice Settings", "Restart Settings", "Display Settings", "Move List",
		"Character Selection", "Stage Selection", "Settings", "Exit Practice"};
	practice.view.page_notes = {};
	practice.view.page_unavailable = {};
	practice.view.page = practice.menu.page;
	practice.view.rail_focus = practice.menu.open && practice.menu.rail_focus &&
	                           practice.dummy.state != dummy_state::confirm &&
	                           !practice.menu.dropdown_open;
	constexpr std::array<const char*, category::count> rail_help{
		"Choose the training mode: the game's dummy options, or actions you record for the dummy.",
		"Restart the fight and choose where both fighters start.",
		"Choose what Practice shows on screen.",
		"Open your character's command list. Choose one of the dummy's moves in a Dummy Action, or several in Action After a Hit or Block.",
		"Pick new characters without leaving Practice.",
		"Pick another stage without leaving Practice.",
		"Volume, resolution, window, VSync, audio output and display.",
		"Leave Practice and return to the launcher."};
	practice.view.rail_help = rail_help[practice.view.page];
	practice.view.section =
		practice.dummy.state == dummy_state::confirm ? "Defense" : practice.view.pages[practice.view.page];
}

void pbd::session_runtime::practice_control_steps::publish_control_hints(bool situation_ready, bool remembered_ready, bool r3_remembers)
{
	// In-game control bar: only chords the input owner above acts on in the current state.
	{
		auto& bar = practice.view.prompts;
		bar = {};
		if (practice.dummy.state == dummy_state::recording)
		{
			bar.add("{start}", "Stop Recording");
			bar.add("{select}+{circle}", "Stop Recording");
		}
		else if (practice.dummy.state == dummy_state::ready)
		{
			// Ready to record: the player controls the dummy; START goes back to the menu without a take.
			bar.add("{select}+{circle}", "Start Recording");
			bar.add("{start}", "Cancel");
			if (situation_ready)
			{
				bar.add("{select}+{cross}", "Restart");
				if (r3_remembers)
					bar.add("{r3}", "Remember this moment");
			}
		}
		else
		{
			bar.add("{start}", "Menu");
			// Keep the current dummy action beside Menu so longer restart hints cannot push its control off the bar.
			if (practice.dummy.enabled)
			{
				// Offense with a Movement Technique: the chord turns the movement off and on, whether or not it plays now.
				// An Action After a Hit or Block is a reaction the chord turns off and on too.
				if (practice.training_mode == pbd::practice::training_mode::offense &&
					practice.offense.after != pbd::practice::after_contact::none)
					bar.add("{select}+{circle}", practice.offense.movement_off ? "Start Reaction" : "Stop Reaction");
				else if (practice.training_mode == pbd::practice::training_mode::offense && !practice.movement.input_sequence.empty())
					bar.add("{select}+{circle}", practice.offense.movement_off ? "Start Movement" : "Stop Movement");
				else if (practice.dummy.state == dummy_state::playing)
					bar.add("{select}+{circle}", "Stop Dummy");
				else if (practice.training_mode == pbd::practice::training_mode::defense &&
						 (practice_dummy_available() || practice_movement_alone()))
					bar.add("{select}+{circle}", "Play Dummy");
			}
			if (situation_ready)
			{
				bar.add("{select}+{cross}", "Restart");
				if (r3_remembers)
					bar.add("{r3}", "Remember this moment");
				if (remembered_ready)
					bar.add(pbd::practice::controls::l3_loads(practice.button_map) ? "{l3}" : "{select}+{r3}", "Back to it");
				bar.add("{select}+{dpad:udlr}", "Wall Restart");
			}
			bar.add("{start}+{select}", "Exit (Hold)");
		}
		// Control Hints = Hide (or Training Overlay = Hide) clears the bar during the fight. Ready to record and recording
		// keep theirs: the bar is the only place those states show how to start and stop the take.
		if (!pbd::practice::shown_displays(practice.view).control_hints && practice.dummy.state != dummy_state::recording &&
			practice.dummy.state != dummy_state::ready)
			bar = {};
	}
}

void pbd::session_runtime::practice_control_steps::publish()
{
	log_health();
	if (!restored)
		practice_dummy_route(index);
	practice.expire_notice(session_clock::now());
	// The menu and the take's question are shown only over the game's pause: a game running under either is paused again.
	if ((practice.menu.open || practice.dummy.state == dummy_state::confirm) && practice.native.pause_valid && !practice.native.paused &&
		!practice.pause.requested)
	{
		practice.pause.requested = true;
		practice.pause.injected = false;
	}
	publish_menu_identity();
	const u32 timer_frames = publish_dummy_state();
	publish_categories();
	const bool situation_ready = pbd::game_lifecycle::requested() && practice_can_change_situation();
	const bool moment_ready = refresh_remembered_moment();
	const bool remembered_ready = situation_ready && (moment_ready ||
														 pbd::game_lifecycle::placement_available(pbd::game_lifecycle::placement::remembered, lifecycle_scope(), practice.restart.placement));
	// R3 with an action is that action in the fight, and Remember Position is the Restart Settings row only.
	const bool r3_remembers = pbd::practice::controls::r3_remembers(practice.button_map);
	publish_control_hints(situation_ready, remembered_ready, r3_remembers);
	const bool decision = practice.dummy.state == dummy_state::confirm;
	practice.view.layout = decision ? pbd::practice::menu_layout::decision : pbd::practice::menu_layout::list;
	practice.view.list_note.clear();
	practice.view.header.clear();
	practice.view.dialog_title.clear();
	practice.view.dialog_detail.clear();
	practice.view.menu_prompts = {};
	practice.view.menu_dropdown = {};
	practice.view.confirm = {};
	practice.view.list_legend = {};
	publish_native_menu(decision, remembered_ready, situation_ready, timer_frames);
	pbd::practice::publish(practice.presentation());
	practice_dummy_publish();
}

// Offense's Action After a Hit or Block as its row shows it: the input, the recorded Dummy Action, or the chosen moves (the
// move's own name for one, otherwise how many the dummy picks from at random).
std::string pbd::session_runtime::practice_control_steps::practice_reaction_name()
{
	using pbd::practice::after_contact;
	switch (practice.offense.after)
	{
	case after_contact::none: return "None";
	case after_contact::movement: return pbd::practice::movement::reaction_input_name(practice.offense.reaction_input);
	case after_contact::action: return practice_slot_name(practice.offense.reaction_slot);
	case after_contact::moves: break;
	}
	using pbd::practice::dummy_move::source;
	const auto& settings = practice.move_bank.get().link.reactions;
	return practice_moves_label(settings.after_hit.kind == source::moves ? settings.after_hit.ids : settings.after_guard.ids);
}

// Moves from the move list as a menu value: the move's own name for one, otherwise how many are picked from at random.
std::string pbd::session_runtime::practice_control_steps::practice_moves_label(const std::vector<u32>& ids)
{
	if (ids.size() != 1)
		return fmt::format("Random: %u moves", static_cast<u32>(ids.size()));
	const auto name = pbd::practice::dummy_move::picker_move_name(practice.move_bank.get(), ids[0]);
	return name ? pbd::practice::menu::shortened(std::string(*name), 26) : "1 move";
}

// The overlay gets this notice at once, without waiting for Practice's next publish.
void pbd::session_runtime::practice_state::moment_remembered()
{
	show_notice(pbd::practice::controls::l3_loads(button_map) ? "Moment remembered\t{l3} goes back to it" :
	                                                            "Moment remembered\t{select}+{r3} goes back to it",
		std::chrono::seconds(2));
	pbd::practice::publish(view);
}

void pbd::session_runtime::practice_state::position_remembered()
{
	show_notice("Position remembered\tThe full moment couldn't be saved", std::chrono::seconds(3));
}

void pbd::session_runtime::practice_state::end_presentation()
{
	invalidate_input();
	pbd::practice::publish({});
	pbd::practice::input_claim().store(false, std::memory_order_release);
}
