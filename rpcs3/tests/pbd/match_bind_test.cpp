#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "pbd_test.h"
#include <stdexcept>
#include "test_switches.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"
#include "Emu/PBD/core/session/pbd_fight_timing.h"
#include "Emu/PBD/core/session/pbd_match_return.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/core/input/pbd_match_pad.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <latch>
#include <memory>
#include <mutex>
#include <thread>
using pbd::test::check;

PBD_TEST(PbdMatchBind, ABindingNamesItsThrowBreakRule)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto make = [&](std::string rule, bool activation = true)
	{
		return "{\"schema\":\"pbd-match-bind-1\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" + pbd::json::quoted(identity.checkpoint) +
		       ",\"emulatorSha256\":" + pbd::json::quoted(identity.emulator) + ",\"recipeSha256\":" + pbd::json::quoted(identity.recipe) +
		       ",\"setId\":\"set-1\",\"seed\":1" + (activation ? ",\"spectatorFromStart\":false" : "") +
		       ",\"peer\":{\"role\":0,\"session\":7,\"localPort\":5000,\"remotePort\":5001,\"address\":\"127.0.0.1\"" + rule + "}}";
	};
	for (const bool enabled : {false, true})
	{
		const auto result =
			pbd::match_bind::parse(make(std::string(",\"throwBreak\":{\"version\":3,\"enabled\":") + (enabled ? "true" : "false") + "}"), identity);
		check(result.value && result.value->throw_break == enabled);
		const auto bound = pbd::json::json_parser(pbd::match_bind::bound_text(identity, "set-1", &*result.value)).parse();
		check(bound.value && bound.value->find("throwBreak"));
		const auto* rule = bound.value->find("throwBreak");
		check(rule->find("enabled")->truth == enabled);
		std::uint32_t version = 0;
		check(pbd::json::number32(rule->find("version"), 3, 3, version));
	}
	for (const auto rule : {"null", "true", "{}", "{\"version\":1,\"enabled\":true}", "{\"version\":2,\"enabled\":true}", "{\"version\":4,\"enabled\":true}",
			 "{\"version\":3,\"enabled\":1}", "{\"version\":3,\"enabled\":null}", "{\"version\":3}",
			 "{\"enabled\":true}", "{\"version\":3,\"enabled\":true,\"lookahead\":7}", "{\"version\":3,\"enabled\":true,\"enabled\":false}"})
		check(!pbd::match_bind::parse(make(std::string(",\"throwBreak\":") + rule), identity).value, rule);
	check(!pbd::match_bind::parse(make(",\"throwBreak\":{\"version\":3,\"enabled\":true}", false), identity).value);
	const auto legacy = pbd::match_bind::parse(make("", false), identity);
	check(legacy.value && !legacy.value->throw_break);
	check(pbd::match_bind::bound_text(identity, "set-1", &*legacy.value).find("throwBreak") == std::string::npos);
	const auto ready = pbd::json::json_parser(pbd::match_bind::ready_text(identity)).parse();
	std::uint32_t version = 0;
	check(ready.value && pbd::json::number32(ready.value->find("throwBreakAtBind"), 3, 3, version));
}

PBD_TEST(PbdMatchBind, SleepingControllerCanWakeAfterTenSeconds)
{
	using namespace pbd::match_pad;
	using namespace std::chrono_literals;
	auto elapsed = 0s;
	const auto connect = [&](auto wake)
	{
		elapsed = 0s;
		return await_connection([&]
			{
				return elapsed >= wake;
			},
			[]
			{
				return false;
			},
			[&]
			{
				elapsed += 1s;
			},
			[](bool) {}, reconnect_limit, [&]
			{
				return elapsed;
			});
	};
	check(connect(59s) == connection_result::ready && elapsed == 59s);
	check(connect(61s) == connection_result::expired && elapsed == 60s);
}

PBD_TEST(PbdMatchBind, ReportsOnlyTheTimeSpentWaitingForTheAssignedPad)
{
	using namespace pbd::match_pad;
	using namespace std::chrono_literals;
	const auto run = [](auto wake, auto cancel, connection_result expected, std::string_view events)
	{
		auto elapsed = 0s;
		std::string notices;
		const auto result = await_connection([&]
			{
				return elapsed >= wake;
			},
			[&]
			{
				return elapsed >= cancel;
			},
			[&]
			{
				elapsed += 1s;
			},
			[&](bool wanted)
			{
				notices += wanted ? '+' : '-';
			},
			reconnect_limit, [&]
			{
				return elapsed;
			});
		check(result == expected);
		check(notices == events);
	};
	run(0s, 61s, connection_result::ready, "");
	run(59s, 61s, connection_result::ready, "+-");
	run(59s, 59s, connection_result::cancelled, "+-");
	run(61s, 61s, connection_result::expired, "+-");
}

PBD_TEST(PbdMatchBind, AMatchWaitsBrieflyForASleepingPadAndThenStarts)
{
	using namespace pbd::match_pad;
	using namespace std::chrono_literals;
	const auto run = [](auto wake, auto cancel, connection_result expected, std::chrono::seconds waited, std::string_view events)
	{
		auto elapsed = 0s;
		std::string notices;
		const auto result = await_player([]
			{
				return true;
			},
			[&]
			{
				return elapsed < wake;
			},
			[&]
			{
				return elapsed >= cancel;
			},
			[&]
			{
				elapsed += 1s;
			},
			[&](bool wanted)
			{
				notices += wanted ? '+' : '-';
			},
			[&]
			{
				return elapsed;
			});
		check(result == expected && elapsed == waited && notices == events);
	};
	run(0s, 61s, connection_result::ready, 0s, "");
	run(4s, 61s, connection_result::ready, 4s, "+-");
	run(90s, 61s, connection_result::ready, 10s, "+-");
	run(90s, 3s, connection_result::cancelled, 3s, "+-");
}

PBD_TEST(PbdMatchBind, ControllerReconnectBeforeActivation)
{
	using namespace pbd::match_pad;
	unsigned polls = 0, waits = 0;
	check(await_connection([&]
			  {
				  return ++polls == 3;
			  },
			  []
			  {
				  return false;
			  },
			  [&]
			  {
				  ++waits;
			  },
			  [](bool) {}) == connection_result::ready);
	check(polls == 3 && waits == 2);
	polls = waits = 0;
	check(await_connection([&]
			  {
				  ++polls;
				  return true;
			  },
			  []
			  {
				  return true;
			  },
			  [&]
			  {
				  ++waits;
			  },
			  [](bool) {}) == connection_result::cancelled);
	check(!polls && !waits);
	check(await_connection([]
			  {
				  return false;
			  },
			  []
			  {
				  return false;
			  },
			  [&]
			  {
				  ++waits;
			  },
			  [](bool) {}, std::chrono::milliseconds(0)) == connection_result::expired);
	check(!waits);
}

PBD_TEST(PbdMatchBind, ABindingCarriesItsInputDelayAndPredictionBound)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto make = [&](std::string policy, bool activation = true)
	{
		return "{\"schema\":\"pbd-match-bind-1\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" + pbd::json::quoted(identity.checkpoint) +
		       ",\"emulatorSha256\":" + pbd::json::quoted(identity.emulator) + ",\"recipeSha256\":" + pbd::json::quoted(identity.recipe) +
		       ",\"setId\":\"set-1\",\"seed\":1" + (activation ? ",\"spectatorFromStart\":false" : "") +
		       ",\"peer\":{\"role\":0,\"session\":7,\"localPort\":5000,\"remotePort\":5001,\"address\":\"127.0.0.1\"" + policy + "}}";
	};
	for (const auto delay : {"0", "3", "5", "\"auto\""})
	{
		const auto result = pbd::match_bind::parse(make(std::string(",\"inputDelay\":") + delay + ",\"predictionBound\":8"), identity);
		check(result.value.has_value());
		check(result.value->prediction_bound == 8);
		check(result.value->input_delay.has_value() == (std::string_view(delay) != "\"auto\""));
		if (result.value->input_delay)
			check(std::to_string(*result.value->input_delay) == delay);
		const auto bound = pbd::json::json_parser(pbd::match_bind::bound_text(identity, "set-1", &*result.value)).parse();
		check(bound.value);
		const auto* written_delay = bound.value->find("inputDelay");
		std::uint32_t number = 0;
		if (result.value->input_delay)
			check(pbd::json::number32(written_delay, 0, 5, number) && number == *result.value->input_delay);
		else
			check(pbd::json::is(written_delay, "auto"));
		check(pbd::json::number32(bound.value->find("predictionBound"), 2, 8, number) && number == 8);
	}
	const auto legacy = pbd::match_bind::parse(make("", false), identity);
	check(legacy.value.has_value() && !legacy.value->prediction_bound && !legacy.value->input_delay);
	auto equal_ports = make("", false);
	const auto remote_port = equal_ports.find("\"remotePort\":5001");
	check(remote_port != std::string::npos);
	equal_ports.replace(remote_port, std::string("\"remotePort\":5001").size(), "\"remotePort\":5000");
	const auto accepted = pbd::match_bind::parse(equal_ports, identity);
	check(accepted.value && accepted.value->local_port == 5000 && accepted.value->remote_port == 5000);
	for (const auto policy : {
			 ",\"inputDelay\":-1,\"predictionBound\":8", ",\"inputDelay\":6,\"predictionBound\":8",
			 ",\"inputDelay\":1.5,\"predictionBound\":8", ",\"inputDelay\":\"3\",\"predictionBound\":8",
			 ",\"inputDelay\":null,\"predictionBound\":8", ",\"inputDelay\":3,\"predictionBound\":1",
			 ",\"inputDelay\":3,\"predictionBound\":9", ",\"inputDelay\":3,\"predictionBound\":7.5",
			 ",\"inputDelay\":3", ",\"predictionBound\":8"})
		check(!pbd::match_bind::parse(make(policy), identity).value, policy);
	check(!pbd::match_bind::parse(make(",\"inputDelay\":3,\"predictionBound\":8", false), identity).value);
	const auto ready = pbd::json::json_parser(pbd::match_bind::ready_text(identity)).parse();
	check(ready.value);
	const auto* delay_at_bind = ready.value->find("delayAtBind");
	check(delay_at_bind && delay_at_bind->kind == pbd::json::json_kind::boolean && delay_at_bind->truth);
}

PBD_TEST(PbdMatchBind, OnlyItsOwnSetActivatesAHeldMatch)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto activate = [&](std::string generation, std::string set, std::string checkpoint)
	{
		return "{\"schema\":\"pbd-match-activate-1\",\"nativeGeneration\":\"" + generation +
		       "\",\"setId\":\"" + set + "\",\"checkpointSha256\":\"" + checkpoint + "\"}";
	};
	check(pbd::match_bind::activates(activate("42", "set-1", identity.checkpoint), identity, "set-1"));
	check(!pbd::match_bind::activates(activate("41", "set-1", identity.checkpoint), identity, "set-1"));
	check(!pbd::match_bind::activates(activate("42", "set-2", identity.checkpoint), identity, "set-1"));
	check(!pbd::match_bind::activates(activate("42", "set-1", identity.recipe), identity, "set-1"));
	pbd::held_presentation::lifecycle output(pbd::held_presentation::purpose::match);
	output.park(true);
	check(output.parked() && !output.can_show() && output.hold_audio());
	check(output.bound(pbd::held_presentation::purpose::match));
	check(output.parked() && !output.can_show());
	output.park(false);
	output.play(0);
	check(!output.parked() && !output.can_show());
	output.rearm();
	check(!output.can_show() && output.hold_audio());
	check(output.bound(pbd::held_presentation::purpose::match));
	check(pbd::checkpoint_compatibility::accepts(pbd::checkpoint_compatibility::key));
	check(!pbd::checkpoint_compatibility::accepts("other-capture"));
}

PBD_TEST(PbdMatchBind, OnlyItsOwnCheckpointReturnsAHeldMatch)
{
#ifdef _WIN32
	const std::string checkpoint = "C:\\game\\clean.SAVESTAT";
#else
	const std::string checkpoint = "/game/clean.SAVESTAT";
#endif
	const auto make = [&](std::string generation, std::string digest, std::string source, std::string extra = "")
	{
		return "{\"schema\":\"pbd-match-return-1\",\"nativeGeneration\":" + pbd::json::quoted(generation) +
		       ",\"checkpointSha256\":" + pbd::json::quoted(digest) + ",\"checkpoint\":" + pbd::json::quoted(source) +
		       ",\"config\":" + pbd::json::quoted(checkpoint + ".yml") + ",\"channel\":" + pbd::json::quoted(checkpoint + ".channel") +
		       ",\"environment\":{\"PBD_MATCH_STANDBY_CHANNEL\":" + pbd::json::quoted(checkpoint + ".channel") + extra + "}}";
	};
	const auto parse = [&](const std::string& text)
	{
		return pbd::match_return::parse(text, "42", std::string(64, 'a'), checkpoint).value.has_value();
	};
	check(parse(make("42", std::string(64, 'a'), checkpoint)));
	check(!parse(make("41", std::string(64, 'a'), checkpoint)));
	check(!parse(make("42", std::string(64, 'b'), checkpoint)));
	check(!parse(make("42", std::string(64, 'a'), checkpoint + ".other")));
	check(!parse(make("42", std::string(64, 'a'), checkpoint, ",\"PBD_PEER_AUTH_NONCE\":\"secret\"")));
	check(!parse(make("42", std::string(64, 'a'), checkpoint, ",\"PBD_PEER_ROLE\":\"0\"")));
	check(!parse(make("42", std::string(64, 'a'), checkpoint, ",\"PATH\":\"other\"")));

	// The compiled code and the window keep the switches of the process's first start.
	const std::array<std::string_view, 1> keys{"PBD_DISPLAY_SHAPE"};
	const auto running = [](std::string_view)
	{
		return "4:3";
	};
#ifdef _WIN32
	const pbd::configuration::environment switches(keys, running, [](std::string_view)
		{
			return L"4:3";
		});
#else
	const pbd::configuration::environment switches(keys, running);
#endif
	const auto changed = [&](const std::string& extra)
	{
		const auto request = pbd::match_return::parse(make("42", std::string(64, 'a'), checkpoint, extra), "42", std::string(64, 'a'), checkpoint);
		check(request.value);
		return std::string(pbd::match_return::fixed_switch_changed(*request.value, switches));
	};
	check(changed(",\"PBD_DISPLAY_SHAPE\":\"16:9\"") == "PBD_DISPLAY_SHAPE");
	check(changed(",\"PBD_SESSION_POLICY\":\"direct-v1\"") == "PBD_SESSION_POLICY");
	check(changed(",\"PBD_BATTLE_CLOCK\":\"2\"") == "PBD_BATTLE_CLOCK");
	check(changed(",\"PBD_DISPLAY_SHAPE\":\"4:3\",\"PBD_NET_OVERLAY\":\"1\",\"PBD_SESSION_POLICY\":\"\"").empty());
}

// A held game takes its next set's switches in the same process, so nothing may keep the first set's answer.
PBD_TEST(PbdMatchBind, TheNextSetReadsItsOwnSwitches)
{
	pbd::test::test_switches switches;
	switches.set({{"PBD_SESSION", "1"}, {"PBD_SET_CHANNEL", "set"}, {"PBD_PEER_LIVE", "1"}, {"PBD_NET_OVERLAY", "1"}, {"PBD_PEER_NAME", "Ada"},
		{"PBD_RANK_NAMES", "First|Second"}, {"PBD_LAUNCHER_PID", "41"}, {"PBD_BATTLE_CLOCK", "2"}});
	check(pbd::settings_menu::available() && !pbd::controller_takeover::enabled() && pbd::session_mode::active());
	check(pbd::fight_timing::requested() && pbd::session_mode::gpu_timestamps_constant());
	check(!pbd::live_stats::net_decision().compact && pbd::live_stats::publishing(false));
	const std::string& first_name = pbd::session_wait::peer_name();
	check(first_name == "Ada" && &pbd::session_wait::peer_name() == &first_name, "one answer for one start");
	check(pbd::game_overlay::rank_name(1) == "Second" && pbd::settings_menu::launcher_process_id() == 41u);

	switches.set({{"PBD_SET_CHANNEL", std::nullopt}, {"PBD_SPECTATOR_CHANNEL", "spectate"}, {"PBD_NET_OVERLAY", "0"}, {"PBD_PEER_NAME", "Grace"},
		{"PBD_RANK_NAMES", "Other"}, {"PBD_LAUNCHER_PID", "42"}});
	check(pbd::controller_takeover::enabled(), "a spectator may pick the controller to use");
	check(!pbd::fight_timing::requested() && !pbd::live_stats::publishing(false));
	check(pbd::live_stats::publishing(true), "a replay viewer needs its leave countdown without the status line");
	check(pbd::session_wait::peer_name() == "Grace" && first_name == "Ada", "an earlier answer stays readable");
	check(pbd::game_overlay::rank_name(0) == "Other" && pbd::game_overlay::rank_name(1).empty());
	check(pbd::settings_menu::launcher_process_id() == 42u);

	switches.set({{"PBD_SESSION", std::nullopt}, {"PBD_SPECTATOR_CHANNEL", std::nullopt}, {"PBD_OFFLINE_PLAY", "1"}, {"PBD_BATTLE_CLOCK", std::nullopt}});
	check(pbd::session_mode::offline_versus() && !pbd::session_mode::active() && pbd::settings_menu::available());
	check(!pbd::controller_takeover::enabled() && !pbd::session_mode::gpu_timestamps_constant());

	switches.set({{"PBD_OFFLINE_PLAY", std::nullopt}, {"PBD_PEER_LIVE", std::nullopt}, {"PBD_NET_OVERLAY", std::nullopt}, {"PBD_PEER_NAME", std::nullopt},
		{"PBD_RANK_NAMES", std::nullopt}, {"PBD_LAUNCHER_PID", std::nullopt}});
	check(!pbd::settings_menu::available() && pbd::session_wait::peer_name().empty());
}

// A held game boots before it has a set. Its menu exists from the start and opens for the time a set runs.
PBD_TEST(PbdMatchBind, AHeldGameOffersTheMenuDuringASet)
{
	pbd::set_delay::reset();
	pbd::test::test_switches switches{{"PBD_MATCH_STANDBY_CHANNEL", "standby"}};
	check(pbd::settings_menu::available() && !pbd::settings_menu::offered(), "no set yet");
	check(pbd::settings_menu::this_run() == pbd::settings_menu::run_kind::online_set);
	switches.set("PBD_NAVIGATE_REQUEST", "navigate-request.json");
	check(!pbd::settings_menu::request_leave(pbd::settings_menu::entry::launcher), "a menu that cannot open takes no leave");
	pbd::set_delay::publish({2, 2, 0, true, false, true});
	check(pbd::settings_menu::offered(), "the set's delay board is up");
	check(pbd::settings_menu::request_leave(pbd::settings_menu::entry::launcher));
	check(pbd::settings_menu::take_leave_request() == pbd::settings_menu::entry::launcher);
	switches.set("PBD_NAVIGATE_REQUEST", std::nullopt);
	pbd::set_delay::reset();
	check(!pbd::settings_menu::offered(), "the set is over");
	switches.set({{"PBD_MATCH_STANDBY_CHANNEL", std::nullopt}, {"PBD_SET_CHANNEL", "set"}});
	check(pbd::settings_menu::offered(), "a game started for its set needs no board");
}

// peer.delayRules: a locked set, or per-seat delay with the other seat's opening delay and this seat's floor. Sent only with
// the bind's delay, and read back in the bound record the launcher compares.
PBD_TEST(PbdMatchBind, DelayRulesNeedTheReadyCapability)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto make = [&](std::string rules, bool delay = true)
	{
		return "{\"schema\":\"pbd-match-bind-1\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" + pbd::json::quoted(identity.checkpoint) +
		       ",\"emulatorSha256\":" + pbd::json::quoted(identity.emulator) + ",\"recipeSha256\":" + pbd::json::quoted(identity.recipe) +
		       ",\"setId\":\"set-1\",\"seed\":1,\"spectatorFromStart\":false" +
		       ",\"peer\":{\"role\":0,\"session\":7,\"localPort\":5000,\"remotePort\":5001,\"address\":\"127.0.0.1\"" +
		       (delay ? ",\"inputDelay\":1,\"predictionBound\":8" : "") + rules + "}}";
	};
	const auto ready = pbd::json::json_parser(pbd::match_bind::ready_text(identity)).parse();
	std::uint32_t capability = 0;
	check(ready.value && pbd::json::number32(ready.value->find("delayRulesAtBind"), 1, 1, capability));
	const auto locked = pbd::match_bind::parse(make(",\"delayRules\":{\"locked\":true}"), identity);
	check(locked.value && locked.value->delay_rules && locked.value->delay_rules->locked && !locked.value->delay_rules->opponent);
	const auto seat = pbd::match_bind::parse(make(",\"delayRules\":{\"locked\":false,\"opponentDelay\":3,\"floor\":1}"), identity);
	check(seat.value && seat.value->delay_rules && !seat.value->delay_rules->locked && seat.value->delay_rules->opponent == 3u &&
		  seat.value->delay_rules->floor == 1);
	for (const auto rules : {"null", "{}", "{\"locked\":1}", "{\"locked\":true,\"opponentDelay\":3}", "{\"locked\":false,\"opponentDelay\":6,\"floor\":1}",
			 "{\"locked\":false,\"opponentDelay\":3,\"floor\":6}", "{\"locked\":false,\"floor\":1}",
			 "{\"locked\":false,\"opponentDelay\":3,\"floor\":1,\"extra\":0}"})
		check(!pbd::match_bind::parse(make(std::string(",\"delayRules\":") + rules), identity).value, rules);
	check(!pbd::match_bind::parse(make(",\"delayRules\":{\"locked\":true}", false), identity).value, "the rules come with the bind's delay");
}

PBD_TEST(PbdMatchBind, BindsWithoutDelayRulesStillParse)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto text = "{\"schema\":\"pbd-match-bind-1\",\"nativeGeneration\":\"42\",\"checkpointSha256\":" + pbd::json::quoted(identity.checkpoint) +
	                  ",\"emulatorSha256\":" + pbd::json::quoted(identity.emulator) + ",\"recipeSha256\":" + pbd::json::quoted(identity.recipe) +
	                  ",\"setId\":\"set-1\",\"seed\":1,\"spectatorFromStart\":false,\"peer\":{\"role\":1,\"session\":7,\"localPort\":5000," +
	                  "\"remotePort\":5001,\"address\":\"127.0.0.1\",\"inputDelay\":2,\"predictionBound\":8}}";
	const auto result = pbd::match_bind::parse(text, identity);
	check(result.value && !result.value->delay_rules);
	check(pbd::match_bind::bound_text(identity, "set-1", &*result.value).find("delayRules") == std::string::npos);
}

PBD_TEST(PbdMatchBind, BoundTextNamesTheDelayRules)
{
	const pbd::match_bind::identity identity{42, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	pbd::match_bind::configuration seat;
	seat.prediction_bound = 8;
	seat.input_delay = 1;
	seat.delay_rules = pbd::match_bind::configuration::delay_rule_set{false, 3u, 1};
	auto bound = pbd::json::json_parser(pbd::match_bind::bound_text(identity, "set-1", &seat)).parse();
	check(bound.value);
	const auto* rules = bound.value->find("delayRules");
	std::uint32_t number = 0;
	check(rules && rules->fields.size() == 3 && !rules->find("locked")->truth && pbd::json::number32(rules->find("opponentDelay"), 3, 3, number) &&
		  pbd::json::number32(rules->find("floor"), 1, 1, number));
	seat.delay_rules = pbd::match_bind::configuration::delay_rule_set{true, std::nullopt, 0};
	bound = pbd::json::json_parser(pbd::match_bind::bound_text(identity, "set-1", &seat)).parse();
	rules = bound.value ? bound.value->find("delayRules") : nullptr;
	check(rules && rules->fields.size() == 1 && rules->find("locked")->truth);
}

PBD_TEST(PbdMatchBind, APausedScanKeepsOnePortOrderAcrossARightSideBind)
{
	using namespace pbd::match_pad;
	const auto device = std::make_shared<port>(port{true, false});
	const auto neutral = std::make_shared<port>(port{false, true});
	std::array ports{device, neutral};
	std::mutex mutex;
	std::latch scanning{1}, bound{1};
	bool consistent = false;
	std::thread scan([&]
		{
			const auto& view = snapshot(ports, mutex);
			const auto first = view[0];
			scanning.count_down();
			bound.wait();
			consistent = first == device && view[0] == first && view[1] == neutral;
		});
	scanning.wait();
	assignment held;
	{
		std::lock_guard lock(mutex);
		if (held.bind({{*ports[0], *ports[1]}}, 1) && held.swapped())
			std::swap(ports[0], ports[1]);
	}
	bound.count_down();
	scan.join();
	check(consistent && snapshot(ports, mutex)[1] == device);
}

PBD_TEST(PbdMatchBind, AssignedSideKeepsTheConfiguredPhysicalDeviceAndRejectsAmbiguousPorts)
{
	using namespace pbd::match_pad;
	for (unsigned bits = 0; bits < 16; ++bits)
		for (unsigned role = 0; role < 3; ++role)
		{
			const std::array<port, 2> ports{{{bool(bits & 1), bool(bits & 2)}, {bool(bits & 4), bool(bits & 8)}}};
			const bool left_real = bits == 9, right_real = bits == 6;
			assignment held;
			check(held.available(ports) == (left_real || right_real));
			const bool admitted = held.bind(ports, role);
			check(admitted == ((left_real || right_real) && role < 2));
			if (admitted)
			{
				check(held.swapped() == (role != (left_real ? 0u : 1u)));
				check(!held.available(ports), "one pristine generation accepts one assignment only");
				check(!held.bind(ports, 1 - role), "a later opponent cannot remap a running match");
			}
		}
	assignment unplugged;
	check(unplugged.available({{{true, false}, {false, true}}}));
	check(!unplugged.bind({{{false, false}, {false, true}}}, 1), "disconnect between readiness and admission refuses");
	const pbd::match_bind::identity identity{9, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto unassigned = pbd::json::json_parser(pbd::match_bind::ready_text(identity)).parse();
	const auto assigned = pbd::json::json_parser(pbd::match_bind::ready_text(identity, true)).parse();
	check(unassigned.value && assigned.value);
	const auto* unassigned_side = unassigned.value->find("assignedSideAtBind");
	const auto* assigned_side = assigned.value->find("assignedSideAtBind");
	check(unassigned_side && unassigned_side->kind == pbd::json::json_kind::boolean && !unassigned_side->truth);
	check(assigned_side && assigned_side->kind == pbd::json::json_kind::boolean && assigned_side->truth);
}

PBD_TEST(PbdMatchBind, ABindingNeedsTheHeldGamesOwnIdentity)
{
	using namespace pbd::json;
	const pbd::match_bind::identity expected{7, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')};
	const auto payload = json_value::object({{"schema", json_value::string("pbd-match-bind-1")}, {"nativeGeneration", json_value::string("7")},
		{"checkpointSha256", json_value::string(expected.checkpoint)}, {"emulatorSha256", json_value::string(expected.emulator)},
		{"recipeSha256", json_value::string(expected.recipe)}, {"setId", json_value::string("set-new")}, {"seed", json_value::number(7123)},
		{"peer", json_value::object({{"role", json_value::number(1)}, {"session", json_value::number(99)}, {"localPort", json_value::number(5000)},
					 {"remotePort", json_value::number(5001)}, {"address", json_value::string("127.0.0.1")}})}});
	const auto good = serialize(payload);
	const auto accepted = pbd::match_bind::parse(good, expected);
	check(accepted.value && accepted.value->seed == 7123 && accepted.value->role == 1 && accepted.value->set_id == "set-new");
	const auto field = [](json_value& object, std::string_view name) -> json_value&
	{
		for (auto& [key, value] : object.fields)
			if (key == name)
				return value;
		throw std::runtime_error(std::string(name));
	};
	auto equal_ports = payload;
	field(field(equal_ports, "peer"), "remotePort") = json_value::number(5000);
	field(field(equal_ports, "peer"), "address") = json_value::string("127.0.0.2");
	check(pbd::match_bind::parse(serialize(equal_ports), expected).value,
		"a distinct endpoint may have the same numeric port during held admission");
	const std::array<std::string, 10> refusals{"match_bind_identity_or_peer_invalid: nativeGeneration",
		"match_bind_identity_or_peer_invalid: checkpointSha256", "match_bind_identity_or_peer_invalid: seed",
		"match_bind_identity_or_peer_invalid: peer.role", "match_bind_identity_or_peer_invalid: peer.remotePort", "match_bind_address_invalid",
		"match_bind_identity_or_peer_invalid: number of fields", "match_bind_invalid_json",
		"match_bind_identity_or_peer_invalid: peer.session", "match_bind_identity_or_peer_invalid: setId"};
	for (unsigned variant = 0; variant < refusals.size(); ++variant)
	{
		auto bad = payload;
		if (variant == 0)
			field(bad, "nativeGeneration") = json_value::string("8");
		if (variant == 1)
			field(bad, "checkpointSha256") = json_value::string(std::string(64, 'd'));
		if (variant == 2)
			field(bad, "seed") = json_value::number(0);
		if (variant == 3)
			field(field(bad, "peer"), "role") = json_value::number(2);
		if (variant == 4)
			field(field(bad, "peer"), "remotePort") = json_value::number(65536);
		if (variant == 5)
			field(field(bad, "peer"), "address") = json_value::string("localhost");
		if (variant == 6)
			bad.fields.emplace_back("key", json_value::string("unexpected"));
		if (variant == 7)
			bad.fields.emplace_back("seed", json_value::number(7));
		if (variant == 8)
			field(field(bad, "peer"), "session") = json_value::number(0);
		if (variant == 9)
			field(bad, "setId") = json_value::string("set with spaces");
		const auto refused = pbd::match_bind::parse(serialize(bad), expected);
		check(!refused.value && refused.error == refusals[variant], refusals[variant]);
	}
	check(!pbd::match_bind::parse(std::string(8193, ' '), expected).value);
	check(!pbd::match_bind::parse("{", expected).value);

	// The optional route is "relay" or "direct"; anything else is refused. A bind without one says nothing of the way.
	using pbd::peer_endpoint::route;
	check(accepted.value->route == route::unstated, "a bind without a route was read as one");
	struct route_case
	{
		const char* value;
		route expected;
		bool valid;
	};
	for (const route_case& c : {route_case{"relay", route::relay, true}, route_case{"direct", route::direct, true}, route_case{"turn", route::unstated, false}})
	{
		auto routed = payload;
		field(routed, "peer").fields.emplace_back("route", json_value::string(c.value));
		const auto parsed = pbd::match_bind::parse(serialize(routed), expected);
		check(static_cast<bool>(parsed.value) == c.valid, "route value");
		if (parsed.value)
			check(parsed.value->route == c.expected, "route reaches the admission");
	}
	auto numbered = payload;
	field(numbered, "peer").fields.emplace_back("route", json_value::number(1));
	check(!pbd::match_bind::parse(serialize(numbered), expected).value, "a route that is no string is refused");
	auto extra = payload;
	field(extra, "peer").fields.emplace_back("hint", json_value::string("relay"));
	check(!pbd::match_bind::parse(serialize(extra), expected).value, "an unknown sixth peer field is refused");
	const auto ready = json_parser(pbd::match_bind::ready_text(expected)).parse();
	check(ready.value);
	const auto* bound = ready.value->find("routeAtBind");
	check(bound && bound->kind == json_kind::boolean && bound->truth);
}
