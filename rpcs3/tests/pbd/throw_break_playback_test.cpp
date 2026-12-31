// Replays and watched games of recorded holds: they run the ticks the two PCs ran, bit for bit.
#include "throw_break_playback.h"

#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/peer/pbd_auto_delay.h"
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
										"\"throwBreak\":{\"version\":3,\"enabled\":" + (enabled ? "true" : "false") + "}}}";
									const auto parsed = pbd::match_bind::parse(bind, identity);
									check(parsed.value && parsed.value->throw_break.has_value());
									rule = *parsed.value->throw_break;
								}
								state.configure_peer(rule ? setting::on : setting::off, true,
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

PBD_TEST(PbdThrowBreakPlayback, AManualSeatLowerKeepsBothGamesAndTheRecordingInStep)
{
	namespace delay = pbd::set_delay;
	const world w = tackle_world(30);
	const auto tackle = tackle_case(w);
	for (const u16 side : {u16{0}, u16{1}})
	{
		std::array<session_state, 2> states;
		std::array<delay::offer, 2> votes;
		for (u32 role = 0; role < 2; ++role)
		{
			const u32 own = role == side ? 2 : 1;
			states[role].configure_peer(setting::on, true, {});
			states[role].apply_delays(role, own, 3 - own);
			delay::choice seat;
			seat.floor = delay::selectable_floor(1, true, own);
			if (role == side)
				seat.set(own, 1);
			votes[role] = delay::manual_seat_offer(seat, own, states[role].peer_lookahead[role]);
		}
		check(votes[side].manual && votes[side].code == 1 && votes[1 - side].code == delay::keep_seat);
		check(states[0].recorded() == states[1].recorded() && states[0].peer_lookahead[side] == 2);
		for (u32 role = 0; role < 2; ++role)
		{
			const auto before = states[role].peer_lookahead;
			// One PC gets the original segment, the other gets its repeat in the following segment.
			const u32 other = votes[1 - role].code;
			const u32 word = role ? delay::with_offers(0, 0, other) : delay::with_offers(0, other, 0);
			const auto plan = delay::agree(votes[role].code, delay::offer_of(word, role == 1), before[role], true);
			states[role].apply_delays(role, plan.own ? plan.own : before[role], plan.other ? plan.other : before[1 - role]);
		}
		check(states[0].recorded() == states[1].recorded() && states[0].recorded().lookahead == std::array<u32, 2>{1, 1});
		check(states[0].options_digest(123) == states[1].options_digest(123));
		auto set = record_set(tackle, side, 1, 2);
		set.setup.policies = states;
		const auto played = play_pair(set.setup);
		check(!played.fault && played.proofs.size() == tackle.ticks && last_read_ahead(played.rows, side));
		auto delayed = tackle.held_words;
		delayed.insert(delayed.begin(), 0);
		const auto expected = offline_commits(set.setup.c, delayed, tackle.thrower_words);
		check(played.commits[0] == expected && played.commits[1] == expected);
		lookahead_rounds rounds;
		check(rounds.add(0, states[0].recorded()));
		const auto saved = play_back(set.setup.c, played.words, rounds, everything, nullptr, 0, ~0u, true);
		check(!saved.refusal && saved.proofs == played.proofs && saved.digests == played.digests && saved.commits == expected);
	}
}

PBD_TEST(PbdThrowBreakPlayback, TwoGamesKeepTheirOwnAgreedLookaheadOnReplayAndWatch)
{
	const world w = tackle_world(30);
	std::array<session_state, 2> states;
	std::array<pbd::set_delay::measurements, 2> samples;
	for (u32 role = 0; role < 2; ++role)
	{
		states[role].configure_peer(setting::on, true, 3);
		samples[role].policy = pbd::set_delay::auto_policy{};
	}
	u32 delay = 3;
	watch_start watch;
	for (u32 game = 0; game < 2; ++game)
	{
		std::array<pbd::set_delay::offer, 2> votes;
		for (u32 role = 0; role < 2; ++role)
		{
			for (u32 i = 1; i <= 100; ++i)
			{
				const auto now = (100 * game + i) * 100'000;
				const u32 rtt = game ? 36'000 : role ? 73'000 :
				                                       51'000;
				samples[role].observe(now, now - rtt, rtt, game != 0);
			}
			if (game)
				samples[role].end_game();
			votes[role] = pbd::set_delay::propose(samples[role], delay, false, false, true);
		}
		const u32 next = game ? 1 : 2;
		for (u32 role = 0; role < 2; ++role)
		{
			const auto plan = pbd::set_delay::agree(votes[role].code, votes[1 - role].code, delay, false);
			check(plan.own == next && plan.other == next);
			states[role].apply_delays(role, plan.own, plan.other);
		}
		delay = next;
		check(states[0].options_digest(123) == states[1].options_digest(123));
		auto tackle = tackle_case(w);
		if (!game)
			// Keep 2 down from the fourth and final frame of the opening escape through the results.
			tackle.held_words = words_with(240, {{44, two, 186}}, 30, 60, 4);
		auto set = record_set(tackle, 1, delay);
		set.setup.policies = states;
		const auto played = play_pair(set.setup);
		check(!played.fault);
		const auto field = record_json(states[0].recorded());
		const auto record = read_record(&field);
		check(record && record->lookahead == std::array<u32, 2>{delay, delay});
		lookahead_rounds replay, stream;
		check(replay.add(0, *record) && stream.add(0, states[1].recorded()));
		const auto frames = watcher_frames(static_cast<u32>(played.words.size()), 51, 7, 7, delay);
		const auto saved = play_back(set.setup.c, played.words, replay, everything, nullptr, 0, ~0u, true);
		const auto watched = play_back(set.setup.c, played.words, stream, [&](u32 t)
			{
				return frames[t];
			},
			nullptr, 0, ~0u, true, game ? &watch : nullptr);
		for (const auto* run : {&saved, &watched})
			check(!run->refusal && run->proofs == played.proofs && run->digests == played.digests && run->commits == played.commits[0]);
		if (!game)
		{
			check(watched.rows[44][1].use.word == held_mask(two), "the held player used 2 on frame four");
			watch.tick = tackle.ticks;
			watch.before = watched.rows[watch.tick - 1];
			check(!settled_after(watch.before[1], watch.tick - 1), "the break button is still tracked at the last battle tick");
			// Results keep game one's setting. The next game_preparing names no lookahead yet.
			for (const auto& setting : {*record, lookahead_setting{}})
			{
				std::array<port_record, 2> row{};
				for (u32 port = 0; port < 2; ++port)
					carry(row[port], &watch.before[port], watch.tick, history_start(true, false, watch.tick, 0));
				const auto* refusal = take_recorded(row, &watch.before, setting, true);
				check(!refusal, refusal ? refusal : "");
				watch.before = row;
				++watch.tick;
			}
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
				const bool changed = play_back(set.setup.c, played.words, lookahead_rounds{}, everything).digests != played.digests;
				check(changed == (p.w == &thrown || p.w == &jump), "only the two single-press breaks change these tapes");
				parted += changed;
			}
	check(parted == 12, "the break tapes need their recorded settings");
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
	// round start there (settled_after, pbd::live_replay). Without the preceding step a read-ahead window starts at stock timing.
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
			check(std::uint64_t{last} + delay + 3 < full.rows.size(), "the jump range fits the recording");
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
	while (settled_from < full.rows.size() && !settled(full.rows[settled_from][1]))
		++settled_from;
	check(std::uint64_t{settled_from} + 2 < full.rows.size(), "the press settles before the later round");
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
	const world tackle = tackle_world(30), mount = mount_world(), late = throw_world({{78, 93, 98, break_class::both}});
	u32 short_of_frames = 0;
	for (const pair_case& p : {tackle_case(tackle), mount_case(mount), break_case(late)})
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
