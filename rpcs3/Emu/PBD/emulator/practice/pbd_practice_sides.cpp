// Which side of the screen each fighter is on, and the log of the sides after a wall restart.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/emulator/game/pbd_fighter_side.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"
#include "Emu/System.h"

// Samples both fighters' screen sides once per Practice boundary on the owner thread, with the game's input sides
// beside them.
void pbd::session_runtime::practice_sides::read(ppu_thread& ppu)
{
	const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	pbd::fighter_side::screen_sides screen;
	if (pbd::fighter_side::read(ppu, generation, screen))
		projected = screen;
	else
		projected.reset();
	pbd::fighter_side::input_sides converted;
	if (pbd::fighter_side::read_input(generation, converted))
		input = converted;
	else
		input.reset();
	std::optional<std::array<bool, 2>> known;
	if (input)
		known = input->on_right;
	else if (projected)
		known = projected->on_right;
	if (known)
		for (u32 fighter = 0; fighter < 2; ++fighter)
			last[fighter] = (*known)[fighter] ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left;
}

// practice_reset_sides: what the camera and screen-side rule read after a wall restart. Read-only.
void pbd::session_runtime::practice_side_log::row(u32 index, u32 after, const char* at,
	const pbd::game_lifecycle::sides_sample& sample, bool provisional)
{
	const auto real = [](u32 bits)
	{
		const float value = std::bit_cast<float>(bits);
		return std::isfinite(value) ? fmt::format("%.1f", static_cast<double>(value)) : std::string("null");
	};
	std::string fighters = "[";
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& fighter = sample.fighters[side];
		if (side)
			fighters += ',';
		fighters += pbd::json::object_writer{}
		                .value("bone", fmt::format("[%s,%s]", real(fighter.bone_x), real(fighter.bone_z)))
		                .value("position", fmt::format("[%s,%s]", real(fighter.x), real(fighter.z)))
		                .integer("projected", static_cast<s32>(fighter.projected))
		                .integer("right", fighter.right)
		                .integer("move", fighter.move)
		                .text();
	}
	const std::string screen_sides = after && sides.projected ?
	                                     fmt::format("[%s,%s]", json_bool(sides.projected->on_right[0]), json_bool(sides.projected->on_right[1])) :
	                                     std::string("null");
	const std::string input_sides = after && sides.input ?
	                                    fmt::format("[%s,%s]", json_bool(sides.input->on_right[0]), json_bool(sides.input->on_right[1])) :
	                                    std::string("null");
	fighters += ']';
	const auto camera = pbd::json::object_writer{}
	                        .integer("mode", sample.camera_mode)
	                        .integer("yaw", sample.camera_yaw)
	                        .integer("frames", sample.camera_frames)
	                        .value("eye", fmt::format("[%s,%s,%s]", real(sample.eye[0]), real(sample.eye[1]), real(sample.eye[2])))
	                        .value("target", fmt::format("[%s,%s,%s]", real(sample.target[0]), real(sample.target[1]), real(sample.target[2])))
	                        .text();
	dummy.log(pbd::json::object_writer{}
			.string("type", "practice_reset_sides")
			.integer("request_id", followed.request)
			.integer("boundary", index)
			.integer("after", after)
			.string("at", at)
			.integer("target", followed.target)
			.boolean("provisional", provisional)
			.value("fighters", fighters)
			.value("on_right", screen_sides)
			.value("input_on_right", input_sides)
			.value("camera", camera)
			.integer_array("flip", std::array{sample.flip_flag, sample.flip_mode})
			.line());
}

// Called after the sides are read at every Practice boundary. The restart's own boundary is passed over (no frame has
// run since the reset); after it, only boundaries whose frame really ran are logged.
void pbd::session_runtime::practice_side_log::follow(u32 index)
{
	if (!followed.request)
		return;
	if (!in_match)
	{
		followed.request = 0;
		return;
	}
	if (!followed.armed)
	{
		followed.armed = true;
		return;
	}
	if (!frame_advanced)
		return;
	constexpr u32 rows = 6;
	row(index, ++followed.logged, "boundary", pbd::game_lifecycle::read_sides(), followed.provisional);
	if (followed.logged >= rows)
		followed.request = 0;
}

std::optional<pbd::practice::movement::screen_side> pbd::session_runtime::practice_sides::of(u32 fighter) const
{
	const bool* right = input     ? &input->on_right[fighter] :
	                    projected ? &projected->on_right[fighter] :
	                                nullptr;
	if (!right)
		return std::nullopt;
	return *right ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left;
}

pbd::practice::movement::screen_side pbd::session_runtime::practice_sides::dummy() const
{
	return of(1).value_or(last[1].value_or(pbd::practice::movement::screen_side::right));
}
