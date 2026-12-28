// Replays and watched games of recorded holds: they run the ticks the two PCs ran, bit for bit.
#include "throw_break_playback.h"

#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_json.h"

using namespace throw_fixture;

PBD_TEST(PbdThrowBreakPlayback, HeldAndColdMatchesHaveIdenticalProofsRecordsAndWatchers)
{
	const world thrown = throw_world({{1, 15, 15, break_class::one}}), tackle = tackle_world(30);
	for (const pair_case& p : {break_case(thrown), tackle_case(tackle)})
		for (u16 side = 0; side < 2; ++side)
			for (u32 delay = 1; delay <= max_lookahead; ++delay)
				for (const bool enabled : {false, true})
					for (const bool automatic : {false, true})
					{
						auto set = record_set(p, side, delay);
						std::optional<pair_result> cold;
						std::string cold_metadata;
						for (u32 held = 0; held < 4; ++held)
						{
							std::array<session_state, 2> states;
							for (u32 role = 0; role < 2; ++role)
							{
								auto& state = states[role];
								const bool warm = (held & (1u << role)) != 0;
								bool rule = enabled;
								if (warm)
								{
									const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
									const std::string bind =
										"{\"schema\":\"pbd-match-bind-1\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" +
										pbd::json::quoted(identity.checkpoint) + ",\"emulatorSha256\":" + pbd::json::quoted(identity.emulator) +
										",\"recipeSha256\":" + pbd::json::quoted(identity.recipe) +
										",\"setId\":\"set-1\",\"seed\":1,\"spectatorFromStart\":false," + "\"peer\":{\"role\":" + std::to_string(role) +
										",\"session\":7,\"localPort\":5000,\"remotePort\":5001,\"address\":\"127.0.0.1\"," +
										"\"throwBreak\":{\"version\":2,\"enabled\":" + (enabled ? "true" : "false") + "}}}";
									const auto parsed = pbd::match_bind::parse(bind, identity);
									check(parsed.value && parsed.value->throw_break.has_value());
									rule = *parsed.value->throw_break;
								}
								state.configure_peer(rule ? setting::on : setting::off, setting::off, true,
									automatic ? std::nullopt : std::optional<u32>{delay});
								if (automatic)
								{
									check(!state.recorded().any());
									check((state.match_changed(true) != nullptr) == enabled);
									state.apply_delay(delay);
								}
								check(!state.match_changed(true));
								check(state.recorded() == (enabled ? lookahead_setting{{delay, delay}} : lookahead_setting{}));
							}
							check(states[0].options_digest(123) == states[1].options_digest(123));
							const auto recorded = states[0].recorded();
							const auto metadata = recorded.any() ? pbd::json::serialize(record_json(recorded)) : std::string{};
							set.setup.policies = states;
							const auto played = play_pair(set.setup);
							check(!played.fault, played.fault ? played.fault : "");
							if (!held)
							{
								cold = played;
								cold_metadata = metadata;
							}
							check(played.proofs == cold->proofs && played.digests == cold->digests && played.words == cold->words &&
								  played.commits == cold->commits);
							check(metadata == cold_metadata);
							for (u32 t = 0; t < played.rows.size(); ++t)
								for (u32 port = 0; port < 2; ++port)
									check(same_use(played.rows[t][port].use, cold->rows[t][port].use));
							lookahead_rounds rounds;
							check(rounds.add(0, recorded));
							const auto replay = play_back(set.setup.c, played.words, rounds, everything, nullptr, 0, ~0u, true);
							check(!replay.refusal && replay.proofs == played.proofs && replay.digests == played.digests && replay.commits == played.commits[0]);
							const auto frames = watcher_frames(static_cast<u32>(played.words.size()), 51, 7, 7, enabled ? delay : 0);
							const auto watched = play_back(set.setup.c, played.words, rounds, [&](u32 t)
								{
									return frames[t];
								},
								nullptr, 0, ~0u, true);
							check(!watched.refusal && watched.proofs == played.proofs && watched.digests == played.digests &&
								  watched.commits == played.commits[0]);
						}
					}
}

PBD_TEST(PbdThrowBreakPlayback, ARecordedSetPlaysBackBitIdentical)
{
	// A replay of a set with holds runs exactly as both PCs confirmed it: the game start's L, then each round's (here the
	// same again from a round that starts before the grab), reading the recorded words ahead. Every tick ends on the same
	// state with the same words read ahead, and every move lands on the same tick. Without the rule it parts.
	const world tackle = tackle_world(30), thrown = throw_world({{1, 15, 15, break_class::one}}), mount = mount_world(), jump = jump_world(),
				lift = lift_world(true), chain = mount_chain_world();
	u32 parted = 0;
	for (const pair_case& p : {tackle_case(tackle), break_case(thrown), mount_case(mount), jump_case(jump), lift_case(lift), mount_chain_case(chain)})
		for (u16 side = 0; side < 2; ++side)
			for (const u32 delay : {1u, 3u, 6u})
			{
				const recorded_set set = record_set(p, side, delay, delay % 2 ? 1 : 3);
				const pair_result& played = set.played;
				const playback replay = play_back(set.setup.c, played.words, rounds_of({{0, delay}, {20, delay}}), everything);
				const std::string where = " (side " + std::to_string(side) + ", D " + std::to_string(delay) + ")";
				check(!replay.refusal, (replay.refusal ? replay.refusal : "") + where);
				check(replay.digests == played.digests, "the replay matches the PCs at every tick" + where);
				for (u32 t = 0; t < played.rows.size(); ++t)
					check(same_use(replay.rows[t][side].use, played.rows[t][side].use), "the replay reads the same words ahead" + where);
				check(replay.commits == played.commits[0], "every move lands on its recorded tick" + where);
				parted += play_back(set.setup.c, played.words, lookahead_rounds{}, everything).digests != played.digests;
			}
	check(parted == 36, "a replay without the rule does not run the recorded game");
}

PBD_TEST(PbdThrowBreakPlayback, AnOldRecordingPlaysAsToday)
{
	// A recording from before the rule, or with it off, names no setting: the replay loads the stock word at every step and
	// runs as a replay of the same words ran before the rule.
	const world w = tackle_world(30);
	const recorded_set set = record_set(tackle_case(w), 0, 3);
	const auto& words = set.played.words;
	const playback old = play_back(set.setup.c, words, lookahead_rounds{}, everything);
	check(!old.refusal, "an old recording plays");
	scenario stock = set.setup.c;
	stock.hooks = hook::none;
	fighter f = start(stock);
	span_cache spans;
	std::vector<std::array<port_record, 2>> rows(words.size());
	const auto nothing = [](u16, u32) -> std::optional<u16>
	{
		return std::nullopt;
	};
	for (u32 t = 0; t < words.size(); ++t)
	{
		tick(stock, f, spans, rows[t], t, words[t][0], {}, nothing, words[t][1]);
		check(old.digests[t] == f.digest(), "the same state as a replay before the rule, at every tick");
		check(!old.rows[t][0].use.reads() && !old.rows[t][0].lookahead && !old.rows[t][1].lookahead, "nothing read ahead");
	}
}

PBD_TEST(PbdThrowBreakPlayback, ARoundJumpStartsOnlyWhereNothingIsTracked)
{
	// A round jump restores the round's start and plays on with nothing carried from the rows before. Where the rule tracks
	// no press, that is the recorded game; where it still tracks one it may not be, which is why the recording keeps no
	// round start there (settled_after, pbd::live_replay). A jump to a tick that reads ahead, which needs the step before it,
	// refuses.
	const world w = jump_world();
	u32 inexact = 0;
	for (u16 side = 0; side < 2; ++side)
		for (const u32 delay : {1u, 3u, 6u})
		{
			const recorded_set set = record_set(jump_case(w), side, delay);
			const auto& c = set.setup.c;
			const auto& words = set.played.words;
			const auto rounds = rounds_of({{0, delay}});
			const playback full = play_back(c, words, rounds, everything);
			check(!full.refusal && full.digests == set.played.digests, "the replay as recorded");
			const u32 last = last_read_ahead(full.rows, side);
			u32 exact = 0;
			for (u32 at = 20; at <= last + delay + 3; ++at)
			{
				const playback before = play_back(c, words, rounds, everything, nullptr, 0, at);
				check(before.kept.has_value(), "the state before the round's first tick");
				const playback jumped = play_back(c, words, rounds, everything, &*before.kept, at);
				bool settled_there = true;
				for (u32 port = 0; port < 2; ++port)
					settled_there = settled_there && settled_after(full.rows[at - 1][port], at - 1);
				const bool same = !jumped.refusal && std::equal(jumped.digests.begin() + at, jumped.digests.end(), full.digests.begin() + at);
				if (full.rows[at][side].use.reads())
				{
					check(!jumped.refusal && !jumped.rows[at][side].use.reads(), "a window without its previous step starts at stock timing");
					inexact += !same;
					continue;
				}
				check(same || !settled_there, "a round start where nothing is tracked plays as recorded");
				exact += settled_there;
				inexact += !same;
			}
			check(exact, "round starts where nothing is tracked");
			check(!settled_after(full.rows[last][side], last), "the press the window used is tracked until its copy has passed");
		}
	check(inexact, "a round start while a press is tracked is not the recorded game");
}

PBD_TEST(PbdThrowBreakPlayback, LookaheadChangesOnlyWhereNothingIsTracked)
{
	// A set's delay may change between rounds; the replay takes each round's L where it starts, and only where the rule
	// tracks no press, as the session applies it. Anywhere else the record is not the game, and playback stops.
	const world w = jump_world();
	const recorded_set set = record_set(jump_case(w), 1, 3);
	const auto& c = set.setup.c;
	const auto& words = set.played.words;
	const playback full = play_back(c, words, rounds_of({{0, 3}}), everything);
	const u32 last = last_read_ahead(full.rows, 1);
	u32 settled_from = last;
	while (!settled(full.rows[settled_from][1]))
		++settled_from;
	check(!play_back(c, words, rounds_of({{0, 3}, {20, 2}}), everything).refusal, "a change before the hold");
	check(!play_back(c, words, rounds_of({{0, 3}, {settled_from + 2, 5}}), everything).refusal, "a change once nothing is tracked");
	check(says(play_back(c, words, rounds_of({{0, 3}, {last + 1, 2}}), everything).refusal, "throw_break_lookahead_change_pending"),
		"while the press the window used is tracked");
	lookahead_rounds tech;
	check(tech.add(0, {{3, 3}}) && tech.add(last + 1, {{3, 3}, true}), "the tech-roll switch from a later round");
	check(says(play_back(c, words, tech, everything).refusal, "throw_break_lookahead_change_pending"), "the tech-roll switch changes there too");
	// Take Control: the taken side plays without the rule from the tick it is taken, wherever that is.
	std::array<port_record, 2> row = full.rows[last + 1], before = full.rows[last];
	check(!take_recorded(row, &before, {{3, 0}}, false) && row[1].lookahead == 0, "a taken side drops its L at once");
}

PBD_TEST(PbdThrowBreakPlayback, AWatcherJoiningMidHoldMatches)
{
	// A watcher plays the stream's frames, which arrive in packets. It joins while the players are inside the hold, catches
	// up to them, then waits at the live edge until it holds the frame L ticks past the one it runs. At every tick it ends on
	// the players' state. Running each tick as soon as its own frame is there, it would need frames not sent yet.
	const world tackle = tackle_world(30), mount = mount_world();
	u32 short_of_frames = 0;
	for (const pair_case& p : {tackle_case(tackle), mount_case(mount)})
		for (u16 side = 0; side < 2; ++side)
			for (const u32 delay : {1u, 3u, 6u})
			{
				const recorded_set set = record_set(p, side, delay);
				const auto& words = set.played.words;
				const u32 total = static_cast<u32>(words.size());
				const auto stream = rounds_of({{0, delay}});
				for (const auto& [joined, packet, every] : {std::array<u32, 3>{51, 7, 7}, {75, 1, 1}, {44, 16, 16}, {120, 120, 120}})
				{
					const auto held = watcher_frames(total, joined, packet, every, delay);
					const playback watched = play_back(set.setup.c, words, stream, [&](u32 t)
						{
							return held[t];
						});
					const std::string where = " (side " + std::to_string(side) + ", D " + std::to_string(delay) + ", joined " + std::to_string(joined) + ")";
					check(!watched.refusal, (watched.refusal ? watched.refusal : "") + where);
					check(watched.digests == set.played.digests, "the watcher matches the players at every tick" + where);
					const auto eager = watcher_frames(total, joined, packet, every, 0);
					short_of_frames += says(play_back(set.setup.c, words, stream, [&](u32 t)
												{
													return eager[t];
												})
												.refusal,
						"throw_break_source_missing");
				}
			}
	check(short_of_frames, "without holding L frames ahead a watcher runs short of frames at the live edge");
}
