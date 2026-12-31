#include "stdafx.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/session/pbd_host_entropy.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"

using namespace pbd::session_runtime;

namespace pbd::session_runtime
{
	// The restart that waits to be carried out: its log, and keeping it or dropping it when the game does not take it.
	struct pending_restart
	{
		practice_restart_state& restart;
		practice_view& view;
		practice_dummy& dummy;
		const bool& in_match;
		const u32 index;

		void retry(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt);
		void abandon(const char* reason);
		void log_receipt(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt);
	};
} // namespace pbd::session_runtime

namespace
{
	// The fighters' placements as a JSON array of [x, y, z, facing, yaw], the coordinates as their float bits.
	std::string placements_json(const std::array<pbd::game_lifecycle::actor_placement, 2>& fighters)
	{
		std::string text = "[";
		for (const auto& p : fighters)
			fmt::append(text, "%s[%u,%u,%u,%u,%u]", text.size() > 1 ? "," : "", static_cast<u32>(p.x), static_cast<u32>(p.y), static_cast<u32>(p.z),
				static_cast<u16>(p.facing), p.yaw_bits);
		return text + ']';
	}
} // namespace

std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::apply_reset()
{
	if (!practice.restart.reset_request)
		return std::nullopt;
	const auto observed = read_practice_pause();
	pending_restart pending{practice.restart, practice.view, practice.dummy, run.in_match, index};
	// A restart that cannot run is dropped with a log line and a toast, and the fight continues; it is never dropped
	// without the player seeing it.
	if (!run.in_match)
	{
		pending.abandon("left_match");
		return std::nullopt;
	}
	if (session_clock::now() >= practice.restart.reset_deadline)
	{
		pending.abandon("deadline");
		return std::nullopt;
	}
	// The game can say it runs again before it has reached a point where a restart is safe: the request waits, with the
	// player's input withheld.
	if (!observed.valid || observed.paused || !pbd::game_lifecycle::boundary_ready(ppu))
		return std::nullopt;

	auto command = *practice.restart.reset_request;
	practice.restart.reset_request.reset();
	const auto receipt = pbd::game_lifecycle::execute(ppu, command);
	pending.log_receipt(command, receipt);
	if (receipt.attempted && !receipt.preserved)
	{
		// The game's own reset did not run to its end, so the fight may be half-way through one: Practice ends, since trying
		// again could not put that right.
		practice.dummy.log(pbd::json::object_writer{}
				.string("type", "practice_reset_retired")
				.integer("request_id", receipt.request_id)
				.integer("boundary", index)
				.string("reason", receipt.reason)
				.line());
		pbd_session_log.error("Practice: Restart %u failed inside the native reset (%s) at boundary %u; ending Practice.",
			receipt.request_id, receipt.reason, index);
		report_fault("reset_failed");
		leave();
		return replay_control_result::stopped;
	}
	if (receipt.attempted)
		complete_reset(command, receipt);
	else
		pending.retry(command, receipt);
	if (!practice.restart.reset_request)
	{
		practice.dummy.ignore_until_release = true;
		practice.dummy.mask_ui = true;
	}
	publish();
	return std::nullopt;
}

// The fight a position belongs to: another match or another start of it makes a remembered position stale.
pbd::game_lifecycle::scope pbd::session_runtime::fight_scope(u32 matches, u32 match_start)
{
	const u64 generation = (u64{matches} << 32) | (u64{match_start} + 1);
	return pbd::game_lifecycle::observe_scope(generation, generation);
}

void pbd::session_runtime::practice_control_steps::remember_position()
{
	const bool native_call_ready = pbd::practice::native::boundary_ready(ppu);
	const auto token = pbd::game_lifecycle::capture_placement(ppu, lifecycle_scope());
	if (token)
	{
		practice.restart.placement = token;
		practice.restart.position = pbd::game_lifecycle::placement::remembered;
		if (practice.enabled && replays.playback.replay.takeover_fast)
		{
			practice.restart.request_moment(token->lifetime);
			replays.request_takeover_capture(index);
		}
	}
	practice.view.show_notice(token ? fmt::format("Position remembered\t%s restarts here", pbd::practice::controls::return_buttons(practice.button_map)) :
									  "Couldn't remember this position",
		std::chrono::seconds(3));
	practice.dummy.log(practice_row("practice_placement_capture", index)
			.boolean("saved", token.has_value())
			.boolean("native_call_ready", native_call_ready)
			.integer("stage", token ? token->lifetime.stage : umax)
			.integer("stage_generation", token ? token->lifetime.stage_generation : 0)
			.integer("pair_generation", token ? token->lifetime.pair_generation : 0)
			.value("positions", placements_json(token ? token->positions : std::array<pbd::game_lifecycle::actor_placement, 2>{}))
			.line());
	practice.dummy.ignore_until_release = true;
}

bool pbd::session_runtime::practice_control_steps::refresh_remembered_moment()
{
	const bool current = practice.restart.refresh_moment(run.in_match, [this]
		{
			return lifecycle_scope();
		},
		[this]
		{
			replays.forget_takeover();
		});
	return current && replays.playback.takeover.keyframe.checkpoint.valid;
}

// Goes back to the whole remembered fight, not only its position: the game's state at that boundary is restored at once.
void pbd::session_runtime::practice_control_steps::return_to_moment()
{
	restored = replays.restore_takeover(pbd::replay_takeover::action::practice_restart, pbd::replay_takeover::owner::practice, index);
	if (!restored)
	{
		practice.view.show_notice("Couldn't return to this moment\tRemember it again with {r3}", std::chrono::seconds(3));
		practice.dummy.ignore_until_release = true;
		return;
	}
	restart_after_restore(index);
	practice.restore_moment_display();
	pbd::practice::native::frame_restore(replays.playback.takeover.keyframe.frame_state);
	practice.restart.reset_request.reset();
	practice.pause.requested = false;
	practice.pause.resume_watch.clear();
	// A moment saved from the pause menu resumes through the game's ordinary START path.
	practice.pause.resume_native = read_practice_pause().paused;
	pause_menu().close_panel();
}

// Restarts the fight at a position: at once for a remembered moment, otherwise as a request the next boundaries carry out
// (apply_reset).
void pbd::session_runtime::practice_control_steps::queue_reset(pbd::game_lifecycle::placement target,
	pbd::game_lifecycle::placement_variant variant)
{
	if (!pbd::game_lifecycle::requested() || !can_change_situation())
		return;
	if (target == pbd::game_lifecycle::placement::remembered && refresh_remembered_moment())
	{
		return_to_moment();
		return;
	}
	if (!pbd::game_lifecycle::placement_available(target, lifecycle_scope(), practice.restart.placement))
	{
		practice.view.show_notice(target == pbd::game_lifecycle::placement::remembered ? "Remember a position first" :
																						 "This Restart Position isn't available here",
			std::chrono::seconds(3));
		practice.dummy.ignore_until_release = true;
		return;
	}
	pbd::game_lifecycle::practice_reset command;
	command.request_id = ++practice.restart.reset_serial;
	command.lifetime = lifecycle_scope();
	command.target = target;
	command.remembered = practice.restart.placement;
	// Both fighters return to a remembered position as they stood there.
	if (target != pbd::game_lifecycle::placement::remembered)
		command.variant = variant;
	if (target == pbd::game_lifecycle::placement::random)
		command.random_seed = host_random_word();
	// A request still pending is replaced whole, with a fresh retry allowance; its resume is already under way.
	const bool replacing = practice.restart.reset_request.has_value();
	if (replacing)
		practice.dummy.log(pbd::json::object_writer{}
				.string("type", "practice_reset_replaced")
				.integer("request_id", command.request_id)
				.integer("replaced", practice.restart.reset_request->request_id)
				.integer("boundary", index)
				.integer("target", static_cast<u32>(target))
				.line());
	practice.restart.reset_request = command;
	// Past restart_retry_frames (ten seconds of frames), so a restart pressed during a throw or a knockdown is never
	// cut off by the clock before the frame bound.
	practice.restart.reset_deadline = session_clock::now() + std::chrono::seconds(12);
	practice.restart.reset_retry_from = umax;
	// The game must acknowledge the ordinary resume before entering the full reset. Both input ports stay claimed meanwhile.
	if (!replacing)
		pause_menu().resume_native();
	practice.dummy.mask_ui = true;
}

// SELECT with Cross, R3 or a direction. Restart owns the chord's buttons until they are released.
void pbd::session_runtime::practice_control_steps::restart_chord(u16 chord)
{
	practice.restart.modifier_held = true;
	practice.chord_select_held = true;
	using pbd::game_lifecycle::placement;
	const auto variant = practice.restart.variant;
	if (chord & pad_bits::r3)
		queue_reset(placement::remembered, variant);
	else if (chord & pad_bits::cross)
		queue_reset(placement::centre, variant);
	else if (chord & pad_bits::left)
		queue_reset(placement::left_wall, variant);
	else if (chord & pad_bits::right)
		queue_reset(placement::right_wall, variant);
	else if (chord & pad_bits::down)
		queue_reset(placement::foreground_wall, variant);
	else if (chord & pad_bits::up)
		queue_reset(placement::background_wall, variant);
	run.ignore_pad_until_release = true;
}

// The game did not begin the reset, so nothing is half done. A refusal that can pass keeps the request waiting, with the
// player's input withheld.
void pbd::session_runtime::pending_restart::retry(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt)
{
	restart.reset_request = command;
	if (restart.reset_retry_from == umax || index < restart.reset_retry_from)
		restart.reset_retry_from = index;
	const u32 waited = index - restart.reset_retry_from;
	const bool retry = receipt.may_clear && waited < pbd::practice::controls::restart_retry_frames;
	// The first refusal, every 30th boundary of the wait and the last, so a wait through a whole throw names what
	// held the restart without a row per frame.
	if (!retry || waited % 30 == 0)
		dummy.log(pbd::json::object_writer{}
				.string("type", "practice_reset_not_taken")
				.integer("request_id", receipt.request_id)
				.integer("boundary", index)
				.string("reason", receipt.reason)
				.boolean("statistics_attempted", receipt.statistics_attempted)
				.boolean("retry", retry)
				.integer("retry_from", restart.reset_retry_from)
				.integer("waited", waited)
				.line());
	if (!retry)
		abandon(receipt.reason);
}

void pbd::session_runtime::pending_restart::abandon(const char* reason)
{
	dummy.log(pbd::json::object_writer{}
			.string("type", "practice_reset_abandoned")
			.integer("request_id", restart.reset_request->request_id)
			.integer("boundary", index)
			.string("reason", reason)
			.line());
	pbd_session_log.warning("Practice: Restart %u abandoned at boundary %u (%s).", restart.reset_request->request_id, index, reason);
	if (in_match)
		view.show_notice("The restart didn't run\tTry it again", std::chrono::seconds(3));
	restart.reset_request.reset();
	restart.reset_retry_from = umax;
	dummy.ignore_until_release = true;
	dummy.mask_ui = true;
}

void pbd::session_runtime::pending_restart::log_receipt(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt)
{
	const auto scope = [](const pbd::game_lifecycle::scope& lifetime)
	{
		return std::array<u64, 4>{lifetime.emulation_generation, lifetime.stage, lifetime.characters[0], lifetime.characters[1]};
	};
	dummy.log(pbd::json::object_writer{}
			.string("type", "practice_reset_receipt")
			.integer("request_id", receipt.request_id)
			.integer("boundary", index)
			.integer("stage", command.lifetime.stage)
			.integer("stage_generation", receipt.stage_generation)
			.integer("pair_generation", receipt.pair_generation)
			.integer("target", static_cast<u32>(command.target))
			.boolean("switched", command.variant.switched)
			.boolean("dummy_back", command.variant.dummy_back)
			.boolean("statistics_attempted", receipt.statistics_attempted)
			.boolean("attempted", receipt.attempted)
			.boolean("completed", receipt.completed)
			.boolean("preserved", receipt.preserved)
			.boolean("readback", receipt.readback)
			.boolean("placement_phase", receipt.placement_phase)
			.boolean("neutral_verified", receipt.neutral_verified)
			.integer("counter_before", receipt.counter_before)
			.integer("counter_after", receipt.counter_after)
			.string("reason", receipt.reason)
			.integer_array("scope_expected", scope(command.lifetime))
			.integer_array("scope_observed", scope(receipt.observed_lifetime))
			.value("applied_positions", placements_json(receipt.applied_positions))
			.value("positions", placements_json(receipt.positions))
			.line());
}

// A placement forgets the situation as a rewind does and drops the pending input now. A rewind releases the held words only
// after rejoining playback.
void pbd::session_runtime::practice_state::begin_placement()
{
	begin_rewind();
	completed.pending = false;
	chosen.clear();
}

void pbd::session_runtime::practice_control_steps::complete_reset(
	const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt)
{
	practice.begin_placement();
	capture().capture_mark("restart", index);
	// The game reset the fight, but the fighters may not stand where they were asked to: the fight goes on from there.
	if (!receipt.completed)
		practice.view.show_notice("The restart didn't run\tTry it again", std::chrono::seconds(3));
	else if (command.target >= pbd::game_lifecycle::placement::left_wall)
	{
		practice.restart.sides = {receipt.request_id, static_cast<u32>(command.target), 0, false, receipt.provisional_placement};
		if (receipt.phase_sides)
			side_log().row(index, 0, "wall_phase", *receipt.phase_sides, receipt.provisional_placement);
	}
	practice.restart_contact();
	if (practice.dummy.state == dummy_state::playing && !playback().dummy_begin_routine())
		practice.dummy.state = dummy_state::idle;
	practice.left_boundary(read_practice_pause());
	practice.restart.reset_retry_from = umax;
}

namespace pbd::session_runtime
{
	namespace
	{
		// The log of the walls a stage offers restarts at, once per stage load.
		struct wall_log
		{
			practice_wall_survey& survey;
			practice_dummy& dummy;
			const std::filesystem::path& directory;
			const u32 index;
			void report(const pbd::game_lifecycle::scope& lifetime);
			void write(u32 stage, const pbd::game_lifecycle::wall_report& report, const std::string& polygon_file);
			std::string write_polygons(u32 stage, const pbd::game_lifecycle::wall_report& report);
		};
	} // namespace
} // namespace pbd::session_runtime

// Once per stage load, when the fight is there to read: tried again every 30 calls while its walls cannot be read. Counted in
// calls rather than boundary numbers, which a Practice rewind can move backwards.
void pbd::session_runtime::practice_control_steps::report_walls()
{
	if (!pbd::game_lifecycle::requested() || !run.in_match || !practice.native.pause_valid)
		return;
	wall_log{practice.restart.walls, practice.dummy, run.directory, index}.report(lifecycle_scope());
}

void pbd::session_runtime::wall_log::report(const pbd::game_lifecycle::scope& lifetime)
{
	if (lifetime.stage == ~0u)
		return;
	if (lifetime != survey.scope)
		survey = {lifetime};
	if (survey.reported)
		return;
	if (survey.wait)
	{
		--survey.wait;
		return;
	}
	survey.wait = 30;
	const auto walls = pbd::game_lifecycle::survey_walls(lifetime);
	if (!walls.read && ++survey.attempts < 20)
		return;
	survey.reported = true;
	write(lifetime.stage, walls, pbd::configuration::current().dump_match() ? write_polygons(lifetime.stage, walls) : std::string{});
}

void pbd::session_runtime::wall_log::write(u32 stage, const pbd::game_lifecycle::wall_report& report, const std::string& polygon_file)
{
	const auto& count = report.counts;
	const auto offered = [&](u32 at)
	{
		return report.available[at] ? "yes" : "no";
	};
	pbd_session_log.notice("Practice walls: stage %u at boundary %u, collision %s: %u polygons, %u walls, %u floors; "
						   "skipped %u inactive, %u malformed, %u sloped, %u misshapen, %u off the floor, %u facing away (kept as obstacles); "
						   "path %s%s%s; Left Wall %s, Right Wall %s, Foreground Wall %s, Background Wall %s%s%s.",
		stage, index, report.read ? "read" : "not read", count.polygons, count.walls, count.floors,
		count.inactive, count.malformed, count.sloped, count.shape, count.off_floor, count.facing_away,
		report.path, *report.reason ? " - " : "", report.reason, offered(0), offered(1), offered(2), offered(3),
		polygon_file.empty() ? "" : "; polygons in ", polygon_file.c_str());
	const auto skipped = pbd::json::object_writer{}
	                         .integer("inactive", count.inactive)
	                         .integer("malformed", count.malformed)
	                         .integer("sloped", count.sloped)
	                         .integer("shape", count.shape)
	                         .integer("off_floor", count.off_floor)
	                         .text();
	dummy.log(practice_row("practice_walls", index)
			.integer("stage", stage)
			.boolean("read", report.read)
			.string("reason", report.reason)
			.string("path", report.path)
			.integer("polygons", count.polygons)
			.integer("walls", count.walls)
			.integer("floors", count.floors)
			.value("skipped", skipped)
			.integer("facing_away", count.facing_away)
			.value("available", fmt::format("[%s,%s,%s,%s]", json_bool(report.available[0]), json_bool(report.available[1]),
									json_bool(report.available[2]), json_bool(report.available[3])))
			.string("dump", polygon_file)
			.line());
}

namespace
{
	// Four numbers as a JSON array; a number that is not finite is null.
	std::string json_numbers(const std::array<float, 4>& values)
	{
		std::string list = "[";
		for (const float value : values)
		{
			if (list.size() > 1)
				list += ',';
			list += std::isfinite(value) ? fmt::format("%.9g", static_cast<double>(value)) : std::string("null");
		}
		return list + ']';
	}

	// The stage's polygons as they were read, with the exact bits of their numbers, one polygon to a line.
	std::string wall_polygons_json(u32 stage, const pbd::game_lifecycle::wall_report& report)
	{
		std::string polygons = "[\n";
		polygons.reserve(report.raw.size() * 640 + 4);
		for (usz at = 0; at < report.raw.size(); ++at)
		{
			const auto& polygon = report.raw[at];
			std::array<u32, 20> bits{};
			for (u32 k = 0; k < bits.size(); ++k)
				bits[k] = std::bit_cast<u32>(k < 16 ? polygon.vertices[k / 4][k % 4] : polygon.normal[k - 16]);
			std::string vertices = "[";
			for (u32 v = 0; v < 4; ++v)
				vertices += (v ? "," : "") + json_numbers(polygon.vertices[v]);
			polygons += pbd::json::object_writer{}
			                .value("vertices", vertices + ']')
			                .value("normal", json_numbers(polygon.normal))
			                .boolean("active", polygon.active)
			                .integer_array("bits", bits)
			                .text();
			polygons += at + 1 < report.raw.size() ? ",\n" : "\n";
		}
		return pbd::json::object_writer{}
		    .integer("schema", 1)
		    .integer("stage", stage)
		    .string("path", report.path)
		    .string("reason", report.reason)
		    .integer("objects", report.objects)
		    .hex("digest", report.digest)
		    .value("polygons", polygons + ']')
		    .line();
	}
} // namespace

// Writes the polygons to the session's record when the walls came from the general rule or one is missing, and returns the
// file's name. The file is only for looking into it: one that cannot be written leaves Practice running.
std::string pbd::session_runtime::wall_log::write_polygons(u32 stage, const pbd::game_lifecycle::wall_report& report)
{
	const bool general = std::strcmp(report.path, "general") == 0;
	const bool complete = std::find(report.available.begin(), report.available.end(), false) == report.available.end();
	if (!report.read || (!general && complete) || directory.empty())
		return {};
	try
	{
		const auto name = fmt::format("practice-walls-stage-%u.json", stage);
		pbd::diagnostic_output out(pbd::env::to_utf8(directory / name), fs::write_new + fs::isfile);
		if (!out)
			return {};
		const auto text = wall_polygons_json(stage, report);
		return out.write(text.data(), text.size()) == text.size() ? name : std::string();
	}
	catch (...)
	{
		return {};
	}
}

void pbd::session_runtime::practice_state::change_arena()
{
	found.punish_word.reset();
	view.indicators = {};
	restart.placement.reset();
	restart.reset_request.reset();
	restart.position = pbd::practice_store::kept_restart(restart.position);
}
