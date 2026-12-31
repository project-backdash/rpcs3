#include "pbd_test.h"

#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/match/pbd_match_settings.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <map>

namespace
{
	using namespace pbd::set_delay;
	using pbd::test::check;

	struct path
	{
		measurements samples;
		std::uint64_t time = 0;

		explicit path(auto_policy policy = {})
		{
			samples.policy = policy;
		}

		void feed(u32 us, u32 count, bool battle = true, bool seats = false)
		{
			while (count--)
			{
				time += 100'000;
				samples.observe(time, time - 1, us, battle, seats);
			}
		}
	};
} // namespace

PBD_TEST(PbdAutoDelay, OnlyCompletedCorrectionsMeasureTheLatestReplayCapacity)
{
	replay_cost cost;
	cost.completed(0, 1, 1);
	cost.completed(1, 100, 99);
	for (u32 i = 0; i < 29; ++i)
		cost.completed(2, 2'000'000, 14'000'000);
	check(!cost.depth());
	cost.completed(1, 1'000'000'000, 1'010'000'000);
	check(cost.depth() == 2u, "an isolated stall does not spoil the exact budget edge");
	for (u32 i = 0; i < 30; ++i)
		cost.completed(1, 2'000'000, 14'000'001);
	check(cost.depth() == 1u, "barely missing the last tick does not earn another delay frame");
	for (u32 i = 0; i < 30; ++i)
		cost.completed(1, 2'000'000, 15'000'001);
	check(cost.depth() == 0u, "measured zero is distinct from unmeasured");
	for (u32 i = 0; i < 16; ++i)
		cost.completed(4, 2'000'000, 8'000'000);
	check(cost.depth() == 8u, "recovery wins as soon as it has a majority");
	for (u32 i = 0; i < 30; ++i)
		cost.completed(3, 2'000'000, 38'000'000);
	check(cost.depth() == 1u, "a late deep replay can still fit one tick");
}

PBD_TEST(PbdAutoDelay, ExactEdgesAndReplayDepth)
{
	check(required(0, {}) == requirement{1, 1});
	check(required(58'668, {}).delay == 1 && required(58'669, {}).delay == 2);
	check(required(92'002, {}).delay == 2 && required(92'003, {}).delay == 3);
	check(required(1'999'999, {2, 0, true}) == requirement{3, 3});
	check(required(33'400, {0, 0, false}) == requirement{1, 1});
	check(required(33'401, {0, 0, true}) == requirement{2, 2});
	check(required(66'801, {0, 0, true}) == requirement{3, 3});
	check(required(49'999, {1, 2, true}) == requirement{2, 0});
	check(required(50'000, {1, 2, true}) == requirement{2, 1});
	check(required(20'000, {0, 2, false}) == requirement{1, 1});
	check(required(20'000, {2, 2, true}) == requirement{3, 0});
}

PBD_TEST(PbdAutoDelay, AHighOpeningIsOnlyAnOpening)
{
	path link({0, 2, true});
	link.feed(170'000, 8, false);
	link.feed(40'000, 60, false);
	check(link.samples.decide(3, true) == requirement{1, 0});
	link.feed(45'000, 10);
	check(!link.samples.decide(1, false));
	link.feed(45'000, 11);
	check(link.samples.decide(1, false) == requirement{1, 0});
	path accepted({1, 0, true});
	accepted.feed(40'000, 30, false);
	check(accepted.samples.decide(3, true) == requirement{2, 2}, "the extra step is on the band, not on the floor");
}

PBD_TEST(PbdAutoDelay, AHoldOrARepeatedEchoCannotOutvoteThePath)
{
	path link;
	link.feed(45'000, 21);
	for (u32 i = 1; i <= 500; ++i)
	{
		link.samples.observe(link.time + i, link.time + i - 1, 180'000, true);
		link.samples.observe(link.time + 100'000 * i, link.time - 1, 180'000, true);
	}
	check(link.samples.decide(3, false) == requirement{1, 1});
}

PBD_TEST(PbdAutoDelay, ASpikeAndAHighFinalRoundCannotRaiseTheNextGame)
{
	path link;
	link.feed(40'000, 51);
	link.feed(180'000, 30);
	link.feed(40'000, 51);
	check(link.samples.decide(3, false).value().delay == 1);
	link.feed(180'000, 150);
	check(link.samples.decide(1, false).value().delay == 1);
	link.feed(180'000, 120);
	link.samples.end_game();
	check(link.samples.decide(1, true).value().delay == 1);
	link.feed(180'000, 120);
	link.samples.end_game();
	check(link.samples.decide(1, true).value().delay == 3);
}

PBD_TEST(PbdAutoDelay, RaisingNeedsTheMarginAndAWholeGame)
{
	for (const auto edge : {58'668u, 92'002u})
	{
		const u32 low = required(edge, {}).delay;
		path link;
		link.feed(edge + 10'000, 100, false);
		check(link.samples.decide(low, true).value().delay == low);
		link.feed(edge + 3'000, 128);
		link.samples.end_game();
		check(link.samples.decide(low, true).value().delay == low);
		link.feed(edge + 3'001, 100);
		check(link.samples.decide(low, false).value().delay == low);
		link.feed(edge + 3'001, 100);
		link.samples.end_game();
		check(link.samples.decide(low, true).value().delay == low + 1);
		link.feed(edge, 90);
		check(link.samples.decide(low + 1, false).value().delay == low);
	}
}

PBD_TEST(PbdAutoDelay, OnlyACompleteBattleWindowCanRaiseOnce)
{
	path link;
	link.feed(180'000, 60);
	link.samples.end_game();
	check(link.samples.decide(1, true) == requirement{1, 1});
	link.feed(180'000, 61);
	link.samples.end_game();
	check(link.samples.decide(1, true) == requirement{3, 1});
	link.feed(180'000, 21, false);
	check(link.samples.decide(1, true) == requirement{1, 1}, "a fast load cannot reuse the previous battle");
	// A long single-band fight fills the rolling bin repeatedly. A final fast window vetoes the raise.
	link.feed(180'000, 512);
	link.feed(20'000, 31);
	link.samples.end_game();
	check(link.samples.decide(1, true) == requirement{1, 1});
}

PBD_TEST(PbdAutoDelay, AManualRequestOutlivesItsPendingStep)
{
	choice seat;
	u32 delay = 2;
	seat.step(delay, 1);
	check(seat.round(true, delay) && delay == 3 && seat.manual && !seat.pending);
	choice menu;
	menu.set(delay, 1);
	check(menu.manual);
	choice ranked;
	ranked.locked = true;
	ranked.step(delay, -1);
	ranked.set(delay, 1);
	check(!ranked.manual && !ranked.pending);
	measurements custom;
	custom.observe(100'000, 1, 20'000, true);
	check(!custom.decide(5, true));
}

PBD_TEST(PbdAutoDelay, OnlySelectableStepsBelowLookaheadCanNameASeatAtTheLoad)
{
	using namespace pbd::set_delay;
	for (u32 ahead = 0; ahead <= max_delay; ++ahead)
	{
		for (u32 floor = 0; floor <= ahead; ++floor)
		{
			check(selectable_floor(floor, false, ahead) == ahead);
			choice seat;
			seat.floor = selectable_floor(floor, true, ahead);
			check(seat.floor == (ahead == 0 || ahead == 5 ? ahead : std::max(floor, 1u)));
			for (u32 target = 0; target <= max_delay; ++target)
			{
				seat.set(ahead, target);
				const auto vote = manual_seat_offer(seat, ahead, ahead);
				const u32 selected = std::max(target, seat.floor);
				check(seat.target(ahead) == selected);
				if (selected >= ahead)
				{
					check(!vote.manual && vote.code == keep_seat);
					continue;
				}
				check(vote.manual && vote.code == selected && vote.code >= 1 && vote.code <= 3);
				check(agree(vote.code, keep_seat, ahead, true) == agreement{selected, 0});
				check(agree(vote.code, 0, ahead, true) == agreement{});
				check(agree(vote.code, keep_seat + 1, ahead, true) == agreement{});
			}
		}
	}
}

PBD_TEST(PbdAutoDelay, ANewHeldSetKeepsOnlyTheAcceptedSeatChoice)
{
	using namespace pbd::set_delay;
	reset();
	choice first;
	first.bind(2);
	request(1);
	check(first.take_menu(2) && first.pending == 2);
	request(4); // The previous set ended before this press was accepted.
	reset(true);
	check(!request_waiting() && !load().available);
	choice ranked;
	ranked.locked = true;
	ranked.bind(2);
	check(!ranked.manual && !ranked.pending);
	reset(true);
	choice higher;
	higher.floor = 2;
	higher.bind(3);
	check(higher.manual && higher.target(3) == 2, "the new floor applies to this set");
	reset(true);
	choice lower;
	lower.floor = 1;
	lower.bind(2);
	check(lower.manual && lower.target(2) == 1, "a temporary floor cannot replace the player's choice");
	lower.step(2, 1);
	check(!lower.pending && lower.manual);
	reset(true);
	choice same;
	same.bind(2);
	check(!same.pending && same.manual, "a matching opening cannot re-enable Auto");
	request(0);
	check(same.take_menu(2));
	reset(true);
	choice zero;
	zero.bind(1);
	check(zero.manual && zero.pending == 1, "zero is also a choice");
	reset();
	choice fresh;
	fresh.bind(3);
	check(!fresh.manual && !fresh.pending, "a fresh run starts with the launcher's agreement");
}

PBD_TEST(PbdAutoDelay, AHeldSharedSeatWaitsForTheOpeningAndTheRoundCall)
{
	using namespace pbd::set_delay;
	reset();
	choice first;
	first.bind(2);
	first.set(2, 3);
	reset(true);
	choice shared;
	shared.bind(std::nullopt);
	u32 delay = 2;
	shared.floor = selectable_floor(0, false, delay);
	check(shared.manual && shared.target(delay) == 3);
	check(!shared.round(false, delay) && delay == 2);
	check(shared.round(true, delay) && delay == 3);
	shared.set(delay, 2);
	reset(true);
	choice higher;
	higher.bind(std::nullopt);
	higher.floor = selectable_floor(0, false, 3);
	check(higher.target(3) == 3, "a shared choice cannot lower the new throw lookahead");
	reset(true);
	choice again;
	again.bind(3);
	check(again.target(3) == 2);
	reset();
}

PBD_TEST(PbdAutoDelay, OnlyAnExplicitPlanOptsInAndTheNextBindDoesNotInheritIt)
{
	using namespace pbd;
	const match_bind::identity id{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto bind = [&](int version, const std::string& policy)
	{
		const auto text = "{\"schema\":\"pbd-match-bind-" + std::to_string(version) + "\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" +
		                  json::quoted(id.checkpoint) + ",\"emulatorSha256\":" + json::quoted(id.emulator) + ",\"recipeSha256\":" +
		                  json::quoted(id.recipe) + R"(,"setId":"abc","seed":1,"spectatorFromStart":true,"peer":{"role":0,"session":5,)" +
		                  R"("localPort":5000,"remotePort":5001,"address":"127.0.0.1","inputDelay":2,"predictionBound":8)" +
		                  (policy.empty() ? "" : ",\"autoDelay\":" + policy) + "}}";
		return match_bind::parse(text, id).value;
	};
	const auto ready = json::json_parser(match_bind::ready_text(id)).parse();
	check(ready.value && ready.value->find("autoDelayAtBind") && ready.value->find("autoDelayAtBind")->text == "1");
	const std::string plan = R"({"extra":1,"bothMeasured":true,"depth":0})";
	const auto fixed = bind(1, ""), automatic = bind(2, plan);
	check(fixed && !fixed->auto_delay && automatic && automatic->auto_delay == auto_policy{1, 0, true});
	check(match_bind::bound_text(id, "abc", &*automatic).find("\"autoDelay\":" + plan) != std::string::npos);
	check(!bind(1, plan) && !bind(2, ""));
	check(bind(2, R"({"extra":0,"bothMeasured":false})"));
	for (const auto bad : {"null", "{}", R"({"extra":0,"bothMeasured":true})", R"({"extra":2,"bothMeasured":false})",
			 R"({"extra":1,"bothMeasured":1})", R"({"extra":0,"bothMeasured":false,"depth":9})", R"({"extra":1,"bothMeasured":false,"x":0})"})
		check(!bind(2, bad), bad);

	std::map<std::string, std::string, std::less<>> values{{"PBD_PEER_ROLE", "0"}, {"PBD_PEER_DELAY", "2"}, {"PBD_PEER_INPUT_DELAY", "2"},
		{"PBD_PEER_LOCAL_PORT", "5000"}, {"PBD_PEER_REMOTE_PORT", "5001"}, {"PBD_PEER_AUTO_EXTRA", "0"}, {"PBD_PEER_AUTO_BOTH", "0"}, {"PBD_PEER_AUTO_DEPTH", "8"}};
	const auto read = [&](const match_bind::configuration* bound)
	{
		const auto get = [&](std::string_view name) -> const char*
		{
			const auto found = values.find(name);
			return found == values.end() ? nullptr : found->second.c_str();
		};
#ifdef _WIN32
		std::wstring wide;
		configuration::environment env(configuration::names, get, [&](std::string_view name) -> const wchar_t*
			{
				const auto* value = get(name);
				if (!value)
					return nullptr;
				wide.assign(value, value + std::string_view(value).size());
				return wide.c_str();
			});
#else
		configuration::environment env(configuration::names, get);
#endif
		return match_settings::read(env, bound).value;
	};
	check(read(nullptr).value().auto_delay == auto_policy{0, 8, false});
	check(read(&*automatic).value().auto_delay == automatic->auto_delay && !read(&*fixed).value().auto_delay);
	values["PBD_PEER_AUTO_EXTRA"] = "3";
	check(!read(nullptr));
	values.erase("PBD_PEER_AUTO_EXTRA");
	check(!read(nullptr));
	values.erase("PBD_PEER_AUTO_DEPTH");
	values.erase("PBD_PEER_AUTO_BOTH");
	check(!read(nullptr).value().auto_delay);
}

namespace
{
	// Through the real input codec with the same role, session and confirmed-window checks as received play.
	pbd::peer_message::input_message deliver(pbd::peer_message::input_message sent)
	{
		using namespace pbd::peer_message;
		std::array<std::uint8_t, max_input_bytes> bytes{};
		sent.sync.session = 44;
		const auto size = encode_input(sent, bytes);
		input_message received;
		check(read_session_input(std::span(bytes).first(size), 1 - sent.role, 44, {0, 5000, 500, 48}, received) == input_check::valid);
		return received;
	}
} // namespace

PBD_TEST(PbdAutoDelay, CapacityReportsDoNotChangeTheOpeningVotesOrObservedRollback)
{
	for (u32 code = 0; code <= 15; ++code)
	{
		pbd::peer_message::input_message packet;
		packet.sync.delay_announce = with_offers(report(4, 6, 255) | (code << 12), 2, 6);
		const auto word = deliver(packet).sync.delay_announce;
		check(opening(word) == 4 && current(word) == 7 && rollback(word) == 255);
		check(offer_of(word) == 2 && offer_of(word, true) == 6);
		if (code && code <= 9)
			check(capacity(word) == code - 1 && with_capacity(word, code - 1) == word);
		else
			check(!capacity(word));
		check(!capacity(with_capacity(word, 9)) && !capacity(with_capacity(word, {})));
	}
	path link({0, 0, true});
	link.samples.observe_capacity(100, with_capacity(0, 3));
	link.samples.observe_capacity(99, with_capacity(0, 0));
	link.samples.observe_capacity(101, 0);
	check(link.samples.effective(true).depth == 3u);
	link.samples.observe_capacity(102, with_capacity(0, 0));
	check(link.samples.effective(true).depth == 0u);
	link.samples.observe_capacity(104, 15u << 12);
	check(link.samples.effective(true).depth == 0u, "a reserved code cannot retire a zero");
	link.samples.observe_capacity(103, with_capacity(0, {}));
	link.samples.observe_capacity(102, with_capacity(0, 0));
	check(!link.samples.effective(true).depth, "a newer withdrawal displaces both the measured zero and its launch seed");
}

PBD_TEST(PbdAutoDelay, EveryDepthPricesTheSamePingHistoryAtTheDecision)
{
	for (u32 us : {0u, 33'400u, 49'999u, 58'668u, 66'800u, 92'002u, 100'200u, 200'400u, 300'600u, 334'000u, 1'990'000u})
		for (u32 offset : {0u, 1u, 3'000u, 3'001u})
			for (u32 depth = 0; depth <= 8; ++depth)
			{
				const auto ping = us + offset;
				path fall({0, 8 - depth, true}), rise({0, 8 - depth, true});
				for (auto* seat : {&fall, &rise})
				{
					seat->feed(ping, 61);
					seat->samples.end_game();
					seat->samples.observe_capacity(1, with_capacity(0, depth));
				}
				check(fall.samples.decide(3, true, true) == required(ping, {0, depth, true}));
				check(rise.samples.decide(1, true, true)->delay == required(ping - std::min(ping, 3'000u), {0, depth, true}).delay);
			}
}

PBD_TEST(PbdAutoDelay, OnlyReplayCostAndTheLineCanRaiseTheAgreedDelay)
{
	using namespace pbd::peer_message;
	for (const bool seats : {false, true})
	{
		path a({0, 3, true}), b({0, 3, true});
		u32 left = 1, right = 1, stamp = 0;
		const auto decide = [&](bool game, u32 expected_a, u32 expected_b)
		{
			input_message first, second;
			second.role = 1;
			first.sync.delay_announce = with_capacity(report(2, left), a.samples.replays.depth());
			second.sync.delay_announce = with_capacity(report(0, right), b.samples.replays.depth());
			a.samples.observe_capacity(++stamp, deliver(second).sync.delay_announce);
			b.samples.observe_capacity(stamp, deliver(first).sync.delay_announce);
			const auto x = propose(a.samples, left, seats, false, game);
			const auto y = propose(b.samples, right, seats, false, game);
			first.sync.delay_announce = with_offers(first.sync.delay_announce, x.code, 0);
			second.sync.delay_announce = with_offers(second.sync.delay_announce, y.code, 0);
			const auto one = agree(x.code, offer_of(deliver(second).sync.delay_announce), left, seats);
			const auto two = agree(y.code, offer_of(deliver(first).sync.delay_announce), right, seats);
			check(one == agreement{expected_a, expected_b} && two == agreement{expected_b, expected_a});
			left = one.own;
			right = two.own;
		};
		const auto play = [&](u32 ping, u32 replay_ns, bool end)
		{
			a.feed(ping, 120, true, seats);
			b.feed(ping, 120, true, seats);
			for (u32 i = 0; i < 30; ++i)
			{
				a.samples.replays.completed(1, 1'000'000, 5'000'000);
				b.samples.replays.completed(1, 1'000'000, replay_ns);
			}
			if (end)
			{
				a.samples.end_game();
				b.samples.end_game();
			}
		};
		play(45'000, 17'000'000, false);
		decide(false, 1, 1); // worsening during a round
		play(45'000, 17'000'000, true);
		decide(true, 2, seats ? 1 : 2);
		play(45'000, 17'000'000, true);
		decide(true, 2, seats ? 1 : 2);
		play(45'000, 5'000'000, false);
		decide(false, 1, 1); // no extra game or round to forget the slow part
		play(45'000, 5'000'000, true);
		decide(true, 1, 1);
		play(105'000, 5'000'000, true);
		decide(true, 3, 3);
	}
}

namespace
{
	struct replay_pair
	{
		std::array<path, 2> pcs;
		std::array<u32, 2> delays{1, 1};
		bool seats;
		u32 stamp = 0;

		explicit replay_pair(bool per_seat)
			: seats(per_seat)
		{
			for (auto& pc : pcs)
				pc.samples.policy = auto_policy{0, 0, true};
		}

		u32 send(u32 role, u32 vote = 0) const
		{
			pbd::peer_message::input_message packet;
			packet.role = role;
			packet.sync.delay_announce = with_offers(with_capacity(report(0, delays[role]), pcs[role].samples.replays.depth()), vote, 0);
			return deliver(packet).sync.delay_announce;
		}

		void exchange()
		{
			++stamp;
			for (u32 role = 0; role < 2; ++role)
				pcs[1 - role].samples.observe_capacity(stamp, send(role));
		}

		void vote(bool game)
		{
			std::array<offer, 2> votes;
			for (u32 role = 0; role < 2; ++role)
				votes[role] = propose(pcs[role].samples, delays[role], seats, false, game);
			const auto left = agree(votes[0].code, offer_of(send(1, votes[1].code)), delays[0], seats);
			const auto right = agree(votes[1].code, offer_of(send(0, votes[0].code)), delays[1], seats);
			check(left == agreement{right.other, right.own});
			if (left.own)
				delays[0] = left.own;
			if (right.own)
				delays[1] = right.own;
		}

		void play(u32 ping, u32 slow, u32 count, u32 wall, bool round = false)
		{
			for (u32 i = 0; i < count; ++i)
			{
				pcs[slow].samples.replays.completed(1, 1'000'000, wall);
				pcs[1 - slow].samples.replays.completed(1, 1'000'000, 5'000'000);
			}
			exchange();
			const auto before = delays;
			for (auto& pc : pcs)
				pc.feed(ping, 100, true, seats);
			if (round)
			{
				vote(false);
				check(delays == before, "a round is not a completed game");
				for (auto& pc : pcs)
					pc.feed(ping, 40, true, seats);
			}
			for (auto& pc : pcs)
				pc.samples.end_game();
			exchange();
			vote(true);
		}
	};
} // namespace

PBD_TEST(PbdAutoDelay, ASparseGameReleasesOnlyTheSeatPayingForOldReplays)
{
	for (const bool seats : {false, true})
		for (u32 slow = 0; slow < 2; ++slow)
			for (const u32 ping : {40'000u, 80'000u})
			{
				replay_pair link(seats);
				const u32 base = required(ping, {}).delay;
				link.delays.fill(base);
				link.play(ping, slow, 30, 17'000'000);
				check(link.delays[1 - slow] == base + 1 && link.delays[slow] == (seats ? base : base + 1));
				const auto old = link.send(slow);
				link.play(ping, slow, 16, 17'000'000);
				check(link.delays[1 - slow] == base + 1, "sixteen fresh corrections still count");
				link.play(ping, slow, 15, 17'000'000, true);
				check(link.delays == std::array{base, base}, "a minority in a whole game cannot keep the extra frame");
				auto& cost = link.pcs[slow].samples.replays;
				check(!cost.depth());
				link.pcs[1 - slow].samples.observe_capacity(link.stamp - 1, old);
				check(link.pcs[1 - slow].samples.effective(seats).depth != 0u, "a late report cannot reinstate a retired zero");
				for (u32 i = 0; i < 29; ++i)
				{
					cost.completed(1, 1'000'000, 5'000'000);
					check(!cost.depth(), "only a full fresh window can measure again");
				}
				cost.completed(1, 1'000'000, 5'000'000);
				check(cost.depth() == 3u);
			}
}

PBD_TEST(PbdAutoDelay, AStillSlowPcGetsOnlyTwoSparseGameReductions)
{
	for (const bool seats : {false, true})
	{
		replay_pair link(seats);
		if (seats)
			link.pcs[1].samples.policy.reset(); // A Custom seat still reports its own corrections.
		for (u32 trial = 0; trial < 3; ++trial)
		{
			link.play(40'000, 1, 30, 17'000'000);
			check(link.delays[0] == 2 && link.delays[1] == (seats ? 1u : 2u));
			link.play(40'000, 1, 0, 0);
			check(link.delays[0] == (trial < 2 ? 1u : 2u));
		}
		link.play(40'000, 1, 30, 5'000'000);
		check(link.delays == std::array{1u, 1u}, "measured recovery remains available");
		link.play(40'000, 1, 30, 17'000'000);
		for (auto& pc : link.pcs)
			pc.samples.next_set();
		check(link.pcs[1].samples.replays.depth() == 0u && link.delays[0] == 2);
		link.play(40'000, 1, 0, 0);
		check(link.delays == std::array{1u, 1u}, "a new set on this connection gets its own allowance");
	}
}

PBD_TEST(PbdAutoDelay, SharedDelayCountsBothPcsAgainstTheSameTwoReductions)
{
	replay_pair link(false);
	for (u32 game = 0; game < 3; ++game)
	{
		const u32 slow = game % 2;
		link.play(40'000, slow, 30, 17'000'000);
		check(link.delays == std::array{2u, 2u});
		link.play(40'000, slow, 0, 0);
		const u32 expected = game < 2 ? 1 : 2;
		check(link.delays == std::array{expected, expected});
	}
}

PBD_TEST(PbdAutoDelay, TwoWithdrawalsAtTheSameBoundaryUseOneReduction)
{
	replay_pair link(false);
	for (u32 trial = 0; trial < 3; ++trial)
	{
		for (auto& pc : link.pcs)
			for (u32 i = 0; i < 30; ++i)
				pc.samples.replays.completed(1, 1'000'000, 17'000'000);
		link.play(40'000, 1, 0, 0);
		check(link.delays == std::array{2u, 2u});
		for (auto& pc : link.pcs)
			pc.feed(40'000, 100);
		for (auto& pc : link.pcs)
		{
			pc.samples.end_game();
			link.exchange(); // One PC sees the other's withdrawal before closing its own game.
		}
		link.vote(true);
		const u32 expected = trial < 2 ? 1 : 2;
		check(link.delays == std::array{expected, expected});
	}
}

PBD_TEST(PbdAutoDelay, ALateWithdrawalCannotRewriteTheAgreedDelay)
{
	for (const bool seats : {false, true})
	{
		replay_pair link(seats);
		link.play(40'000, 1, 30, 17'000'000);
		for (auto& pc : link.pcs)
		{
			pc.feed(40'000, 100, true, seats);
			pc.samples.end_game();
		}
		const auto before = link.delays;
		link.vote(true); // The new report did not arrive before these offers.
		link.exchange();
		check(link.delays == before);
		link.play(40'000, 1, 0, 0);
		check(link.delays == std::array{1u, 1u});
	}
}

PBD_TEST(PbdAutoDelay, FewCorrectionsOnALowPingPathLeaveTheWindowAlone)
{
	for (const bool seats : {false, true})
	{
		replay_pair link(seats);
		for (u32 game = 0; game < 8; ++game)
		{
			link.play(20'000, 1, 10, 17'000'000);
			check(link.delays == std::array{1u, 1u});
			if (game >= 2)
				check(link.pcs[1].samples.replays.depth() == 0u && link.pcs[0].samples.replays.depth() == 3u);
		}
		link.play(40'000, 1, 30, 17'000'000);
		link.play(40'000, 1, 0, 0);
		check(link.delays == std::array{1u, 1u}, "the low-ping games spent no reductions");
	}
}

PBD_TEST(PbdAutoDelay, AFirstWindowInsideTheReplayMarginKeepsMeasuring)
{
	replay_cost cost;
	for (u32 i = 0; i < 30; ++i)
		cost.completed(2, 1'000'000, 29'000'000);
	check(!cost.depth(), "a first tick costing 15 ms including restore cannot establish a zero");
	for (u32 i = 0; i < 16; ++i)
		cost.completed(2, 1'000'000, 27'000'000);
	check(cost.depth() == 1u, "the newest majority fits in exactly 14 ms");
}

PBD_TEST(PbdAutoDelay, ReplayPressureMustClearTheMarginOnlyOnTheWayUp)
{
	for (const bool seats : {false, true})
		for (u32 slow = 0; slow < 2; ++slow)
		{
			replay_pair link(seats);
			for (u32 game = 0; game < 10; ++game)
			{
				link.play(52'000, slow, 30, game % 2 ? 13'800'000 : 14'200'000);
				check(link.delays == std::array{1u, 1u}, "one replay tick either side of the budget must not make the delay swing");
			}
			link.play(52'000, slow, 30, 15'000'000);
			check(link.delays == std::array{1u, 1u});
			link.play(52'000, slow, 30, 15'000'001);
			check(link.delays[1 - slow] == 2 && link.delays[slow] == (seats ? 1u : 2u));
			link.play(52'000, slow, 30, 14'000'001);
			check(link.delays[1 - slow] == 2);
			link.play(52'000, slow, 30, 14'000'000);
			check(link.delays == std::array{1u, 1u}, "the ordinary budget suffices to recover");
		}
}

PBD_TEST(PbdAutoDelay, NoMissedReplaysCannotAddAHardwareFrameFromThePreviousSet)
{
	for (const bool seats : {false, true})
	{
		path link({0, 0, true});
		link.feed(45'000, 180, true, seats);
		link.samples.end_game();
		check(link.samples.decide(1, true, seats)->delay == 1);
		link.feed(80'000, 180, true, seats);
		link.samples.end_game();
		check(link.samples.decide(1, true, seats)->delay == 2, "the line alone still qualifies");
		link.samples.observe_capacity(1, with_capacity(0, 0));
		link.feed(80'000, 180, true, seats);
		link.samples.end_game();
		check(link.samples.decide(2, true, seats)->delay == 3);
	}
}

PBD_TEST(PbdAutoDelay, ASlowEndingAloneCannotEarnAReplayFrame)
{
	for (const bool seats : {false, true})
	{
		path link;
		for (u32 i = 0; i < 30; ++i)
			link.samples.replays.completed(1, 1'000'000, 4'000'000);
		link.samples.observe_capacity(1, with_capacity(0, 2));
		link.feed(45'000, 120, true, seats);
		link.samples.observe_capacity(2, with_capacity(0, 0));
		link.feed(45'000, 120, true, seats);
		link.samples.end_game();
		check(link.samples.decide(1, true, seats)->delay == 1);
		link.feed(45'000, 120, true, seats);
		link.samples.end_game();
		check(link.samples.decide(1, true, seats)->delay == 2);
		link.samples.observe_capacity(3, with_capacity(0, 3));
		link.feed(45'000, 30, true, seats);
		check(link.samples.decide(2, false, seats)->delay == 1);
	}
}

PBD_TEST(PbdAutoDelay, AStalledOrSlowFirstGameLeavesOnlyThePingForGameTwo)
{
	using namespace pbd::peer_message;
	for (const auto wait : {0u, 1'000'000u, 80'000u})
	{
		path a({0, 0, true}), b({0, 3, true});
		for (u32 i = 1; i <= 120; ++i)
		{
			const auto sent = i * 2'000'000ull;
			const auto hold = wait == 1'000'000 && i != 60 ? 0 : wait;
			input_message answer;
			answer.role = 1;
			answer.sync.echo_us = sent;
			answer.sync.echo_held_us = echo_age(sent, sent + 20'000, sent + 20'000 + hold);
			const auto arrival = sent + 40'000 + hold;
			if (const auto us = path_rtt(deliver(answer).sync, arrival))
				a.samples.observe(arrival, sent, *us, true);
			b.samples.replays.completed(1, 1'000'000, i == 60 ? 1'005'000'000 : 5'000'000);
		}
		a.samples.end_game();
		a.samples.observe_capacity(1, with_capacity(0, b.samples.replays.depth()));
		const auto recovered = propose(a.samples, 2, true, false, true);
		check(agree(recovered.code, keep_seat, 2, true) == agreement{1, 0});
	}
}

PBD_TEST(PbdAutoDelay, BothFrameQueuesAreOutsideTheMeasuredPath)
{
	using namespace pbd::peer_message;
	for (const auto hold : {0u, 45'000u, 999'999u, 1'000'000u})
	{
		path link;
		for (u32 i = 1; i <= 130; ++i)
		{
			input_message probe;
			probe.sync.send_us = i * 2'000'000ull;
			const auto sent = deliver(probe).sync.send_us;
			const auto received = sent + 19'000 + 7'000'000; // B's clock has a different origin
			input_message answer;
			answer.role = 1;
			answer.sync.send_us = received + hold;
			answer.sync.echo_us = sent;
			answer.sync.echo_held_us = echo_age(sent, received, answer.sync.send_us);
			const auto reply = deliver(answer).sync;
			const auto arrival = sent + 19'000 + hold + 21'000;
			const auto rtt = path_rtt(reply, arrival);
			check(rtt.has_value() == (hold < 1'000'000));
			// Even if A works off its whole queue at once, the stamp is the receiver's.
			if (rtt)
			{
				check(*rtt == 40'000);
				link.samples.observe(arrival, sent, *rtt, true);
			}
		}
		link.samples.end_game();
		check(link.samples.decide(1, true).value_or(requirement{1, 1}).delay == 1);
	}
	check(!path_rtt({.echo_us = UINT64_MAX, .echo_held_us = 2}, 40'000));
	check(!path_rtt({.echo_us = 100, .echo_held_us = 40}, 139));
	check(!path_rtt({.echo_us = 100}, 2'000'100));
	check(echo_age(1, 2, 1) == UINT32_MAX && echo_age(1, 1, 1ull << 34) == UINT32_MAX);
}

PBD_TEST(PbdAutoDelay, AReceiverPauseInvalidatesBothLegsUntilThatSocketDrains)
{
	using namespace pbd::peer_message;
	receive_clock direct{100}, relay{1'000'100};
	for (u32 i = 0; i < 256; ++i)
	{
		const auto arrival = 1'000'200 + i;
		check(direct.backlog(arrival, 20) && !relay.backlog(arrival, 20));
		input_message reply;
		reply.sync.echo_us = 100;
		reply.sync.echo_held_us = echo_age(100, arrival, arrival + 50, direct.backlog(arrival, 20));
		const auto peer = deliver(reply).sync;
		check(peer.echo_us == 100 && !path_rtt(peer, arrival + 20'050));
		reply.sync.echo_held_us = 50;
		check(!path_rtt(reply.sync, arrival, direct.backlog(arrival, 20)));
	}
	direct.empty_us = 1'000'500;
	check(!direct.backlog(1'020'500, 20));
	check(path_rtt({.echo_us = 980'500}, 1'020'500, direct.backlog(1'020'500, 20)) == 40'000);
}

PBD_TEST(PbdAutoDelay, ADelayedCopyOfASkippedProbeIsStillADuplicate)
{
	path link;
	link.feed(40'000, 1);
	for (u32 i = 0; i < 80; ++i)
	{
		link.samples.observe(link.time + 1, link.time, 40'000, true);
		link.samples.observe(link.time + 100'000, link.time, 140'000, true);
		link.time += 110'000;
		link.samples.observe(link.time, link.time - 1, 40'000, true);
	}
	link.samples.end_game();
	check(link.samples.decide(1, true) == requirement{1, 1});
}

PBD_TEST(PbdAutoDelay, AOneTickLoadRepeatsTheSameDecisionAfterLoss)
{
	using namespace pbd;
	const auto send = [](u32 role, u32 number, u32 now, u32 before)
	{
		peer_message::input_message m;
		m.role = role;
		m.segment.number = number;
		m.segment.first_index = 501 + role + number - 7;
		m.segment.prev_first_index = m.segment.first_index - 1;
		m.sync.delay_announce = with_offers(report(4, 3, 6), now, before);
		return deliver(m);
	};
	struct segment
	{
		u32 number = 0, first = 0, vote = 0;
	};
	std::array<peer_announcements::peer_ring<segment>, 2> peers;
	const auto receive = [&](const peer_message::input_message& m)
	{
		auto& ring = peers[1 - m.role];
		const auto& s = m.segment;
		const auto word = m.sync.delay_announce;
		check(opening(word) == 4 && current(word) == 4 && rollback(word) == 6);
		ring.keep({s.number, s.first_index, offer_of(word)});
		ring.keep({s.number - 1, s.prev_first_index, offer_of(word, true)});
	};
	path left, right;
	left.feed(37'000, 70, false);
	right.feed(63'000, 70, false);
	const auto a = propose(left.samples, 3, false, false, true);
	const auto b = propose(right.samples, 3, false, false, true);
	const auto late = send(0, 7, a.code, 0);
	receive(send(1, 7, b.code, 0));
	check(!peers[1].known(7));
	const auto first = peers[0].slot(7);
	check(agree(a.code, first.vote, 3, false) == agreement{2, 2});
	receive(send(0, 8, 0, a.code));
	const auto second = peers[1].slot(7);
	check(agree(b.code, second.vote, 3, false) == agreement{2, 2});
	check(std::max(501u, first.first) == std::max(502u, second.first));
	receive(late);
	receive(late);
	check(peers[1].slot(7).vote == a.code && peers[1].slot(8).vote == 0);
	check(agree(0, b.code, 3, false) == agreement{} && agree(a.code, 0, 3, false) == agreement{});
	check(agree(5, 7, 1, false) == agreement{1, 1}, "both must support a rise");
	for (u32 bad = 8; bad < 16; ++bad)
		check(agree(1, bad, 3, true) == agreement{} && agree(7, bad, 3, false) == agreement{});
}

PBD_TEST(PbdAutoDelay, EveryOfferPairAgreesByRoleOrAbstains)
{
	for (u32 left = 0; left < 16; ++left)
		for (u32 right = 0; right < 16; ++right)
			for (u32 current = 1; current <= auto_top; ++current)
			{
				const auto a = agree(left, right, current, true);
				const auto b = agree(right, left, 6 - current, true);
				check(a.own == b.other && a.other == b.own);
				if (left >= 1 && left <= 4 && right >= 1 && right <= 4)
					check(a == agreement{left == 4 ? 0 : left, right == 4 ? 0 : right});
				else
					check(a == agreement{});

				const auto shared = agree(left, right, current, false);
				check(shared == agree(right, left, current, false) && shared.own == shared.other);
				if (left >= 5 && left <= 7 && right >= 5 && right <= 7)
				{
					const u32 x = left - 4, y = right - 4;
					const u32 target = x < current && y < current ? std::max(x, y) :
					                   x > current && y > current ? std::min(x, y) :
					                                                current;
					check(shared.own == target);
				}
				else
					check(shared == agreement{});
			}
}

PBD_TEST(PbdAutoDelay, AFixedSeatKeepsItsLookaheadThroughAnAutomaticChange)
{
	using namespace pbd;
	path left({1, 2, true}), right;
	right.samples.policy.reset();
	left.feed(37'000, 50, false);
	const auto a = propose(left.samples, 3, true, false, true);
	const auto b = propose(right.samples, 4, true, false, true);
	check(b.code == keep_seat && propose(left.samples, 4, true, true, true).code == keep_seat);
	check(agree(a.code, b.code, 3, true) == agreement{2, 0});
	check(agree(b.code, a.code, 4, true) == agreement{0, 2});
	check(!propose(right.samples, 3, false, false, true).code);
	for (const auto enabled : {throw_break::setting::on, throw_break::setting::off})
	{
		throw_break::session_state one, two;
		for (auto* state : {&one, &two})
		{
			state->configure_peer(enabled, true, {});
			state->apply_delays(0, 3, 1);
		}
		const auto before = one.recorded();
		const auto opening_digest = one.options_digest(31);
		one.apply_delays(0, 2, one.peer_lookahead[1]);
		two.apply_delays(1, two.peer_lookahead[1], 2);
		check(one.recorded() == two.recorded() && one.options_digest(31) == two.options_digest(31));
		check((one.options_digest(31) != opening_digest) == (enabled == throw_break::setting::on));
		const auto after = one.recorded();
		const auto field = throw_break::record_json(after);
		const auto read = throw_break::read_record(after.any() ? &field : nullptr);
		check(read == after);
		throw_break::lookahead_rounds rounds;
		check(rounds.add(0, before) && rounds.add(500, *read));
		check(rounds.at(499) == before && rounds.at(500) == after && rounds.at(999) == after);
	}
}

PBD_TEST(PbdAutoDelay, NeitherAPredictedNorAnUnavailableCarrierCanCommit)
{
	using exchange = round_exchange;
	constexpr auto tick = exchange::carrier_at(414);
	check(exchange::mandatory(tick, tick + 2, true, 0, 2));
	check(!exchange::mandatory(tick, tick + 1, true, 0, 2));
	check(!exchange::mandatory(tick, tick + 2, false, 0, 2));
	check(!exchange::mandatory(tick, tick + 2, true, 0, exchange::lead));
	for (u32 prediction = tick - 10; prediction <= tick + 2; ++prediction)
		check(exchange::mandatory(tick, 5000, true, prediction, 2) == (prediction <= tick - 8));
}

PBD_TEST(PbdAutoDelay, ARequiredRoundInputCommitsBothOrNeither)
{
	using namespace pbd;
	constexpr u32 at = 414, carrier = round_exchange::carrier_at(at);
	static_assert(carrier % peer_message::max_inputs == 0);
	for (const bool seats : {false, true})
		for (const bool missed : {false, true})
			for (const bool late : {false, true})
			{
				path left, right;
				left.feed(35'000, 160);
				right.feed(82'000, 160);
				round_exchange a{1, carrier, propose(left.samples, 3, seats, false, false), {}};
				round_exchange b{1, carrier, propose(right.samples, 3, seats, false, false), {}};
				if (missed)
					b = {};
				const auto send = [&](const round_exchange& from, u32 role, u32 first)
				{
					peer_message::input_message m;
					m.role = role;
					m.count = peer_message::max_inputs;
					for (u32 i = 0; i < m.count; ++i)
						m.inputs[i] = {first + i, static_cast<u16>(first + i)};
					m.sync.delay_announce = with_offers(report(4, 3), from.sending(m), 6);
					return deliver(m);
				};
				const auto receive = [](round_exchange& to, const peer_message::input_message& m)
				{
					for (u32 i = 0; i < m.count; ++i)
						to.receive(m.inputs[i].tick, m.sync.delay_announce);
				};
				const auto old = send(a, 0, carrier - 15);
				// Lose the first copies in both directions. Newer packets overtake the one that
				// contains C. An unrelated window cannot name its vote.
				receive(b, send(a, 0, carrier + 1));
				receive(a, send(b, 1, carrier - 16));
				check(!a.remote && !b.remote);
				receive(a, send(b, 1, carrier - 5));
				check(!a.due(carrier));
				const auto one = a.due(carrier + 1) ? agree(a.local.code, a.remote.value_or(0), 3, seats) : agreement{};
				// The other PC can still need the input after this one stepped. The stall
				// window has to carry exactly the same vote. A late duplicate cannot apply twice.
				const auto resend = send(a, 0, carrier);
				check(offer_of(resend.sync.delay_announce) == offer_of(old.sync.delay_announce));
				receive(b, late ? resend : old);
				receive(b, old);
				const auto two = b.due(carrier + 1) ? agree(b.local.code, b.remote.value_or(0), 3, seats) : agreement{};
				check(!a.due(carrier + 1) && !b.due(carrier + 1));
				check(one.own == two.other && one.other == two.own);
				const agreement wanted = seats ? agreement{1, 2} : agreement{2, 2};
				check(one == (missed ? agreement{} : wanted));
				b = {2, carrier + 1'600, b.local, {}};
				receive(b, old);
				check(!b.remote && !b.due(carrier + 1));
			}
}

PBD_TEST(PbdAutoDelay, MissingOrLateAnswerCannotReplaceAnAbstention)
{
	round_exchange pending{2, 800, {5, 1}, {}};
	pending.receive(800, with_offers(0, 0, 5));
	pending.receive(800, with_offers(0, 5, 5));
	check(pending.due(801) && pending.remote == 0u && agree(pending.local.code, *pending.remote, 3, false) == agreement{});
	pending = {3, 2400, {5, 1}, {}};
	check(pending.due(2401) && agree(pending.local.code, pending.remote.value_or(0), 3, false) == agreement{});
	pending.receive(2400, with_offers(0, 5, 0));
	check(!pending.remote && !pending.due(2401));
	for (u32 tick = 0; tick < 200; ++tick)
	{
		const auto c = round_exchange::carrier_at(tick);
		check(c >= tick + 80 && c < tick + 96 && c % 16 == 0);
	}
}
