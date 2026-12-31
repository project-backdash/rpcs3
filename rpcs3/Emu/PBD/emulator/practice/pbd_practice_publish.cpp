// Practice's menu as the overlay draws it: the view published each frame, the native menu's rows and Remember's
// notices.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"

namespace category = pbd::practice::categories;

namespace
{
	using namespace pbd::session_runtime;

	// The rail of categories and which one is in view.
	void publish_categories(practice_menu_state& menu, practice_view& view, dummy_state dummy)
	{
		struct category_text
		{
			const char* name;
			const char* help;
		};
		// The menu's rail of categories, in the order of pbd::practice::categories.
		constexpr std::array<category_text, category::count> rail{{
			{"Practice Settings", "Choose the training mode: the game's dummy options, or actions you record for the dummy."},
			{"Restart Settings", "Restart the fight and choose where both fighters start."},
			{"Display Settings", "Choose what Practice shows on screen."},
			{"Move List", "Open your character's command list. Choose one of the dummy's moves in a Dummy Action, or several in Action After a Hit or Block."},
			{"Character Selection", "Pick new characters without leaving Practice."},
			{"Stage Selection", "Pick another stage without leaving Practice."},
			{"Settings", "Volume, resolution, window, VSync, audio output and display."},
			{"Exit Practice", "Leave Practice and return to the launcher."},
		}};
		menu.page = std::min<u32>(menu.page, category::count - 1);
		for (u32 at = 0; at < category::count; ++at)
			view.pages[at] = rail[at].name;
		view.page = menu.page;
		view.rail_focus = menu.open && menu.rail_focus &&
		                  dummy != dummy_state::confirm &&
		                  !menu.dropdown_open;
		view.rail_help = rail[view.page].help;
		view.section =
			dummy == dummy_state::confirm ? "Defense" : view.pages[view.page];
	}
} // namespace

void pbd::session_runtime::practice_control_steps::publish_menu_identity()
{
	const bool previous_menu = practice.view.native_menu;
	const u32 previous_context = practice.view.mouse_context;
	practice.view.native_menu = (practice.menu.open || practice.dummy.state == dummy_state::confirm) &&
	                            practice.native.pause_valid && practice.native.paused && !practice.resume_settling();
	// Each visible visit gets an identity of its own, so a click queued for an earlier visit is not carried out in this one.
	if (practice.view.native_menu && (!previous_menu || ((previous_context ^ cursor().pointer_context()) & pbd::practice::mouse::scope::page_mask)))
		++practice.menu.mouse_revision;
	if (practice.view.native_menu && !practice.menu.generation)
		++practice.menu.generation;
	practice.view.menu_generation = practice.menu.generation;
	practice.view.mouse_context = cursor().pointer_context();
	practice.view.mouse_emulation = static_cast<u64>(Emu.GetEmulationIdentifier());
	practice.view.mouse_revision = practice.menu.mouse_revision;
	if (!practice.view.native_menu)
		practice.view.mouse_row_base = 0;
	practice.view.mouse_pages = practice.menu.open && practice.dummy.state != dummy_state::confirm &&
	                            !practice.menu.dropdown_open && !practice.menu.move_list.open &&
	                            practice.menu.confirm == pbd::practice::confirm_kind::none;
	const auto pause_scene = practice.pause_scene(run.in_match);
	pbd::practice::input_claim().store(pbd::practice::controls::claims_input(pause_scene) || practice.dummy.ignore_until_release ||
										   practice.restart.reset_request.has_value(),
		std::memory_order_release);
	pbd::practice::paint::claim_paint(pbd::practice::controls::claims_paint(pause_scene, practice.view.native_menu),
		static_cast<u64>(Emu.GetEmulationIdentifier()));
	practice.view.hud_visible = run.in_match && !practice.native.paused;
	if (practice.menu.hint_pending && run.in_match)
	{
		practice.menu.hint_pending = false;
		practice.view.show_notice("{start} Practice Menu\tHold {start}+{select} for 2 seconds to exit", std::chrono::seconds(8));
	}
	// Another pad took Player 1 over: Practice says which, as its own toast.
	if (auto controller = pbd::controller_takeover::take_new(practice.controller_notice))
		practice.view.show_notice(std::move(*controller), std::chrono::milliseconds(pbd::controller_takeover::notice_ms));
}

u32 pbd::session_runtime::practice_control_steps::publish_dummy_state()
{
	practice.view.inputs = practice.found.history.inputs();
	const u32 timer_frames =
		practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::confirm || practice.dummy.state == dummy_state::ready ?
			static_cast<u32>(practice.dummy.pending.words.size()) :
			practice.dummy.play_pos;
	// The dummy's state for the top-centre band; the player-facing slot names follow the menu ("Dummy Action N").
	practice.view.dummy = practice.dummy.state;
	practice.view.dummy_frames = timer_frames;
	if (practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready)
		practice.view.dummy_slot = practice.dummy.record_name();
	else
		practice.view.dummy_slot.clear();
	return timer_frames;
}

// What SELECT+Circle does to the dummy in the fight now, or nullptr when it does nothing.
const char* pbd::session_runtime::practice_control_steps::dummy_chord()
{
	if (!practice.dummy.enabled)
		return nullptr;
	const bool offense = practice.training_mode == pbd::practice::training_mode::offense;
	if (offense && practice.offense.reaction.kind != pbd::practice::after_contact::none)
		return practice.offense_off ? "Start Reaction" : "Stop Reaction";
	// The movement is turned off and on whether or not it plays now.
	if (offense && !practice.movement.input_sequence.empty())
		return practice.offense_off ? "Start Movement" : "Stop Movement";
	if (practice.dummy.state == dummy_state::playing)
		return "Stop Dummy";
	const bool defense = practice.training_mode == pbd::practice::training_mode::defense;
	return defense && (options().dummy_available() || options().movement_alone()) ? "Play Dummy" : nullptr;
}

// The control bar in the fight: only the buttons that do something in the current state.
void pbd::session_runtime::practice_control_steps::publish_control_hints(bool situation_ready, bool remembered_ready, bool r3_remembers)
{
	auto& bar = practice.view.prompts;
	bar = {};
	if (practice.dummy.state == dummy_state::recording)
	{
		bar.add("{start}", "Stop Recording");
		bar.add("{select}+{circle}", "Stop Recording");
		return;
	}
	const bool ready = practice.dummy.state == dummy_state::ready;
	// Control Hints = Hide (or Training Overlay = Hide) clears the bar during the fight, but not while a take is ready to
	// start or being recorded: the bar is the only place that shows how to start and stop it.
	if (!ready && !pbd::practice::shown_displays(practice.view).control_hints)
		return;
	if (ready)
	{
		// The player controls the dummy; START goes back to the menu without a take.
		bar.add("{select}+{circle}", "Start Recording");
		bar.add("{start}", "Cancel");
	}
	else
	{
		bar.add("{start}", "Menu");
		// The dummy's chord stands beside Menu so longer restart hints cannot push it off the bar.
		if (const char* chord = dummy_chord())
			bar.add("{select}+{circle}", chord);
	}
	if (situation_ready)
	{
		bar.add("{select}+{cross}", "Centre Restart");
		if (r3_remembers)
			bar.add("{r3}", "Remember this moment");
	}
	if (situation_ready && !ready)
	{
		if (remembered_ready)
			bar.add(pbd::practice::controls::return_buttons(practice.button_map), "Back to it");
		bar.add("{select}+{dpad:udlr}", "Wall Restart");
	}
	if (!ready)
		bar.add("{start}+{select}", "Exit (Hold)");
}

void pbd::session_runtime::practice_control_steps::publish()
{
	if (!restored)
		native_route().route_dummy(index);
	practice.view.expire_notice(session_clock::now());
	// The menu and the take's question are shown only over the game's pause: a game running under either is paused again.
	if ((practice.menu.open || practice.dummy.state == dummy_state::confirm) && practice.native.pause_valid && !practice.native.paused &&
		!practice.pause.requested)
	{
		practice.pause.requested = true;
		practice.pause.injected = false;
	}
	publish_menu_identity();
	const u32 timer_frames = publish_dummy_state();
	if (practice.view.native_menu)
		publish_categories(practice.menu, practice.view, practice.dummy.state);
	else
	{
		practice.view.pages = {};
		practice.view.section.clear();
		practice.view.rail_help.clear();
		practice.view.rail_focus = false;
	}
	const bool situation_ready = pbd::game_lifecycle::requested() && can_change_situation();
	const bool moment_ready = refresh_remembered_moment();
	const bool remembered_ready = situation_ready && (moment_ready || pbd::game_lifecycle::placement_available(pbd::game_lifecycle::placement::remembered,
																		  lifecycle_scope(), practice.restart.placement));
	// R3 with an action is that action in the fight, and Remember Position is the Restart Settings row only.
	const bool r3_remembers = pbd::practice::controls::r3_remembers(practice.button_map);
	publish_control_hints(situation_ready, remembered_ready, r3_remembers);
	const bool decision = practice.dummy.state == dummy_state::confirm;
	practice.view.layout = decision ? pbd::practice::menu_layout::decision : pbd::practice::menu_layout::list;
	practice.view.header.clear();
	practice.view.dialog_title.clear();
	practice.view.menu_prompts = {};
	practice.view.menu_dropdown = {};
	practice.view.confirm = {};
	practice.view.list_legend = {};
	publish_native_menu(decision, remembered_ready, situation_ready, timer_frames);
	pbd::practice::publish(practice.presentation());
}

// The overlay gets this notice at once, without waiting for Practice's next publish.
void pbd::session_runtime::practice_state::moment_remembered()
{
	view.show_notice(fmt::format("Moment remembered\t%s goes back to it", pbd::practice::controls::return_buttons(button_map)), std::chrono::seconds(2));
	pbd::practice::publish(view);
}

void pbd::session_runtime::practice_state::position_remembered()
{
	view.show_notice("Position remembered\tThe full moment couldn't be saved", std::chrono::seconds(3));
}

void pbd::session_runtime::practice_state::end_presentation()
{
	found.punish_word.reset();
	invalidate_input();
	pbd::practice::publish({});
	pbd::practice::input_claim().store(false, std::memory_order_release);
}
