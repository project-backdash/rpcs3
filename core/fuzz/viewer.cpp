// The replay viewer over a stranger's recording: the file, a zero byte, then what the player does. The game and its rounds
// come from the file, and the viewer's own menus, seeks, takes and kept moments run over them as pbd_replay_viewer_commands.cpp
// and pbd_replay_session_rewind.cpp run them.
#include "input_bytes.h"
#include "require.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/PBD/core/replay/pbd_start_capsule.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using pbd::fuzz::require;
namespace viewer = pbd::replay_viewer;
namespace rewind_plan = pbd::replay_rewind;
using phase = pbd::replay_takeover::phase;
using u32 = std::uint32_t;

namespace
{
	class session
	{
		const pbd::replay_game_file::game& file;
		std::vector<u32> starts;
		u32 captured = 0, first_battle_input = 0, last;
		std::vector<viewer::round_row> rounds;
		std::vector<rewind_plan::point> points;
		viewer::controller controls;
		viewer::snapshot shown;
		std::array<viewer::command_history, 2> history;
		std::uint64_t now = 1;
		u32 offset = 0;
		phase take = phase::watching;
		bool paused = false;
		int speed = 0;

		viewer::context context() const
		{
			viewer::context out;
			out.paused = paused;
			out.in_match = true;
			out.speed = speed;
			out.takeover = take;
			const auto visible = viewer::visible_rounds(rounds, 1);
			out.round_count = static_cast<u32>(visible.size());
			out.fighting = offset >= first_battle_input;
			out.now_ms = now;
			out.round_focus = viewer::visible_focus(visible, round());
			out.clicks = viewer::l3;
			return out;
		}
		u32 round() const
		{
			return pbd::replay_game_file::recorded_round(captured, starts, offset).round;
		}
		u32 frame() const
		{
			return rewind_plan::recorded_frame(offset, 0, first_battle_input);
		}

		// A kept moment can only be one of this file's frames, and a restore never lands past the asked one.
		void seek(u32 target, u32 to_round = 0)
		{
			require(target <= last);
			const auto choice = rewind_plan::restore_choice(points, 1, target, false, to_round);
			require(!choice || *choice < points.size());
			// Coarse seeks may use a later round pin or the earliest retained moment. Exact seeks cannot.
			const auto exact = rewind_plan::restore_choice(points, 1, target, true, to_round);
			require(!exact || (*exact < points.size() && points[*exact].frame <= rewind_plan::last_checkpoint_frame(target)));
			if (exact && (target || !to_round))
				require(choice == exact);
			if (choice && points[*choice].frame <= last)
				offset = points[*choice].frame + first_battle_input;
		}

		void play(u32 boundaries)
		{
			for (; boundaries && offset + 1 < file.inputs.size(); --boundaries)
			{
				++offset;
				const u32 now_round = round();
				require(now_round <= 32 && (!now_round || starts[now_round - 1] <= offset));
				for (unsigned side = 0; side < 2; ++side)
					history[side].update(offset, file.inputs[offset].words[side]);
				if (offset < first_battle_input)
					continue;
				if (take == phase::armed)
					take = phase::controlling;
				const bool first = !rewind_plan::round_choice(points, 1, now_round);
				if (rewind_plan::capture_due(true, true, first, !points.empty(), points.empty() ? 0 : points.back().index, offset))
					points.push_back({offset, 1, frame(), now_round, first, 5 << 20, false});
				if (now_round)
					viewer::observe_round(rounds, 1, now_round, frame());
			}
			std::uint64_t total = points.size() * std::uint64_t{5 << 20};
			while (const auto gone = rewind_plan::eviction_choice(points, total, 40 << 20))
			{
				require(*gone && *gone + 1 < points.size());
				points.erase(points.begin() + static_cast<std::ptrdiff_t>(*gone));
				total -= 5 << 20;
			}
		}

		void carry_out(const viewer::action& action)
		{
			using viewer::command;
			if (action.resume)
				paused = false;
			switch (action.kind)
			{
			case command::pause: paused = !paused; break;
			case command::speed: speed = std::clamp(action.value, -2, 2); break;
			case command::seek_back:
			case command::seek_forward:
				seek(rewind_plan::step_target(frame(), action.kind == command::seek_back ? -300 : 300, last));
				break;
			case command::step_back: seek(rewind_plan::step_target(frame(), -1, last)); break;
			case command::previous_round:
			case command::next_round:
			case command::round:
			{
				u32 wanted = action.kind == command::previous_round ? viewer::previous_round_target(round(), offset >= first_battle_input) : round() + 1;
				if (action.kind == command::round)
				{
					const auto visible = viewer::visible_rounds(rounds, 1);
					require(action.value >= 0 && static_cast<u32>(action.value) < visible.size());
					wanted = visible[static_cast<u32>(action.value)].round;
				}
				if (const auto* row = viewer::find_round(rounds, 1, wanted))
					seek(std::min(row->fight, last), wanted);
				break;
			}
			case command::take_over:
				require(action.value == 1 || action.value == 2);
				shown.port = static_cast<u32>(action.value);
				take = offset >= first_battle_input ? phase::controlling : phase::armed;
				break;
			case command::start_take:
			case command::retry: take = phase::controlling; break;
			case command::return_replay: take = phase::watching; break;
			default: break;
			}
		}

		void draw()
		{
			shown.enabled = 1;
			shown.menu = static_cast<u32>(controls.menu);
			shown.choice = controls.choice;
			shown.take_choice = controls.take_choice;
			shown.paused = paused;
			shown.speed = static_cast<u32>(speed + 2);
			shown.round = round();
			shown.match = 1;
			shown.frame = frame();
			shown.takeover = take;
			shown.count = std::min(static_cast<u32>(rounds.size()), 255u);
			for (u32 k = 0; k < shown.count; ++k)
				shown.rounds[k] = rounds[k].round;
			shown.strip.left_name = file.names[0];
			shown.strip.right_name = file.names[1];
			const auto menu = viewer::menu_layout(shown);
			require(menu.count <= viewer::max_menu_rows && (!menu.count || menu.focus - menu.first < menu.count));
			require(viewer::prompts(shown, menu).count <= 8);
			(void)viewer::help_line(shown, menu);
			(void)viewer::status_line(shown);
			(void)viewer::badge_text(shown);
			(void)viewer::parts(shown, menu, pbd::watch_view::view::full, false);
		}

	public:
		explicit session(const pbd::replay_game_file::game& game)
			: file(game), starts(32)
		{
			for (const auto& saved : file.rounds)
			{
				captured |= 1u << (saved.number - 1);
				starts[saved.number - 1] = saved.ready.input_offset;
			}
			const auto battle = std::ranges::find_if(file.sync, [](const auto& fact)
				{
					return pbd::supported_game::battle_scene(fact.scene);
				});
			first_battle_input = static_cast<u32>(battle - file.sync.begin());
			last = rewind_plan::recorded_frame(static_cast<u32>(file.inputs.size()) - 1, 0, first_battle_input);
			viewer::include_recorded_rounds(rounds, 1, [&](u32 wanted) -> std::optional<u32>
				{
					if (!(captured >> (wanted - 1) & 1))
						return std::nullopt;
					return rewind_plan::recorded_frame(starts[wanted - 1], 0, first_battle_input);
				});
			require(std::ranges::is_sorted(rounds, {}, &viewer::round_row::round));
		}

		void step(pbd::fuzz::input_bytes& bytes)
		{
			const unsigned step = bytes.next();
			now += 50;
			switch (step & 3)
			{
			case 0: play(1 + bytes.next() * u32{8}); break;
			case 1:
				if (take == phase::controlling)
					take = phase::end_prompt;
				break;
			case 2: carry_out(controls.poll(static_cast<viewer::word>(bytes.number(2)), context())); break;
			default:
			{
				const unsigned row = bytes.next();
				carry_out(controls.pointer(step >> 7 ? viewer::pointer_options + row % 6 : row, context(), 0));
				break;
			}
			}
			draw();
		}
	};

	// The overlay's own readers of a start: who was placed, and the stock Ranked screens.
	void read_notices(const pbd::json::json_value& capsule)
	{
		const auto placed = pbd::replay_notices::read(capsule.find("placements"));
		if (!placed)
			return;
		for (const auto& side : *placed)
			require(!side || (side->total && side->done <= side->total));
		for (const u32 scene : {8u, 17u, 18u})
			(void)pbd::replay_notices::compose(*placed, scene, 0, true, {true, true}, {false, true}, {0, 1});
	}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	pbd::fuzz::input_bytes bytes(data, size);
	const auto file = pbd::replay_game_file::parse(bytes.take_until('\0'));
	if (!pbd::replay_game_file::playback_refusal(file).empty())
		return 0;
	read_notices(file.value->capsule);
	session watched(*file.value);
	while (!bytes.empty())
		watched.step(bytes);
	return 0;
}
