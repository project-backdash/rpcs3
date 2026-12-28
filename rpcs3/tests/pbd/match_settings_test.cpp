#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/match/pbd_match_settings.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check_bytes;
using pbd::test::peer_match_fixture;

namespace
{
	using switch_values = std::map<std::string, std::string, std::less<>>;

	configuration::environment snapshot_of(const switch_values& values)
	{
		const auto find = [&values](std::string_view key) -> const char*
		{
			const auto it = values.find(key);
			return it == values.end() ? nullptr : it->second.c_str();
		};
#ifdef _WIN32
		std::map<std::string, std::wstring, std::less<>> wide;
		for (const auto& [key, value] : values)
			wide.emplace(key, std::wstring(value.begin(), value.end()));
		return configuration::environment(configuration::names, find, [&wide](std::string_view key) -> const wchar_t*
			{
				const auto it = wide.find(key);
				return it == wide.end() ? nullptr : it->second.c_str();
			});
#else
		return configuration::environment(configuration::names, find);
#endif
	}

	// The match switches of a game that the launcher starts for its match.
	const switch_values started_for_a_match{
		{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_PEER_ROLE", "1"}, {"PBD_PEER_SESSION", "77"}, {"PBD_PEER_ADDRESS", "127.0.0.1"},
		{"PBD_PEER_LOCAL_PORT", "5000"}, {"PBD_PEER_REMOTE_PORT", "5001"}, {"PBD_PEER_DELAY", "2"}, {"PBD_PEER_MAX_PREDICTION", "8"},
		{"PBD_PEER_INPUT_DELAY", "auto"}, {"PBD_PEER_ALLOW_AUTO_ZERO", "0"}, {"PBD_PEER_LIVE", "1"},
		{"PBD_THROW_BREAK", "0"}};

	switch_values with(switch_values values, const switch_values& changes)
	{
		for (const auto& [name, value] : changes)
			values[name] = value;
		return values;
	}

	// Reads the settings of a match and puts them in force, without its socket. The refusal, or nothing.
	std::string configure_match(peer_match_fixture& session, const match_bind::configuration* bound)
	{
		auto& engine = session.engine();
		// As configure() makes the match; the fixture's own is at its first boundary.
		auto& match = session.new_match();
		engine.checkpoint.ring.resize(session_policy::ring_size);
		const auto settings = match_settings::read(engine.configuration, bound);
		if (!settings.value)
			return settings.error;
		try
		{
			session_runtime::apply_match_settings(engine, match.peer, session.playback(), session.practice(), *settings.value);
		}
		catch (const session_runtime::session_error& error)
		{
			return error.message;
		}
		return {};
	}

	// What the match named, as the game runs it.
	std::string match_in_force(const peer_match_fixture& session)
	{
		const auto& peer = session.match().peer;
		const auto& rule = session.engine().throw_break;
		using peer_endpoint::route;
		std::string text = "role " + std::to_string(peer.role) + ", session " + std::to_string(peer.session) + ", " + peer.link.address.data() +
		                   " " + std::to_string(peer.link.local_port) + ">" + std::to_string(peer.link.remote_port) +
		                   (peer.link.route == route::relay ? " relay" : peer.link.route == route::direct ? " direct" :
																											"") +
		                   ", ahead " +
		                   std::to_string(peer.prediction.max_prediction) + ", delay " +
		                   (peer.delay.forced >= 0 ? std::to_string(peer.delay.forced) : peer.delay.automatic ? "auto" :
																										   std::to_string(peer.delay.input_delay)) +
		                   " from " + std::to_string(peer.delay.input_delay);
		if (peer.delay.locked && peer.delay.choice.locked)
			text += ", locked";
		if (peer.delay.per_seat)
			text += ", other seat " + std::to_string(peer.delay.opponent_delay) + ", floor " + std::to_string(peer.delay.floor);
		if (rule.on)
			text += ", throw break " + std::to_string(rule.peer_lookahead[0]) + "/" + std::to_string(rule.peer_lookahead[1]);
		return text;
	}

	// What the process named for every match it plays.
	std::string process_in_force(const peer_match_fixture& session)
	{
		const auto& peer = session.match().peer;
		std::string text = "input used after " + std::to_string(peer.prediction.arrival_delay) + ", wait " + std::to_string(peer.prediction.wait_ns) +
		                   " ns, first fight tick " + std::to_string(peer.phase.fight_start);
		for (const auto& [on, name] : {std::pair{peer.live.enabled, ", live"}, std::pair{peer.phase.delay_on, ", phase delay"},
				 std::pair{peer.live.bootstrap_sample, ", first sample"}, std::pair{peer.prediction.use_arrived, ", as it arrives"},
				 std::pair{peer.delay.allow_auto_zero, ", zero allowed"},
				 std::pair{peer.phase.predict_fight_start, ", predicted start"},
				 std::pair{session.engine().correction.check == restore_check::first_four, ", restores read back"}})
			if (on)
				text += name;
		return text;
	}

	std::string configured_match(const switch_values& values, const match_bind::configuration* bound, bool process = false)
	{
		lobby_test_state::sample_document test;
		const auto environment = snapshot_of(values);
		peer_match_fixture session(test.directory, environment);
		const auto refusal = configure_match(session, bound);
		return !refusal.empty() ? refusal : process ? process_in_force(session) :
		                                              match_in_force(session);
	}
} // namespace

PBD_TEST(PbdMatchSettings, AGameStartedForItsMatchReadsItsSwitches)
{
	const auto read = [](const switch_values& changes)
	{
		return configured_match(with(started_for_a_match, changes), nullptr);
	};
	const std::string link = "role 1, session 77, 127.0.0.1 5000>5001, ahead 8, ";
	check_bytes(read({}), link + "delay auto from 4");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "0"}}), link + "delay 0 from 4");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "3"}, {"PBD_THROW_BREAK", "1"}}), link + "delay 3 from 4, throw break 0/0");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "4"}, {"PBD_THROW_BREAK", "1"}}), link + "delay 4 from 4, throw break 4/4");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "6"}}), link + "delay 6 from 6");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "2"}, {"PBD_PEER_DELAY_LOCKED", "1"}}), link + "delay 2 from 4, locked");
	check_bytes(read({{"PBD_PEER_INPUT_DELAY", "1"}, {"PBD_PEER_OPPONENT_DELAY", "3"}, {"PBD_PEER_DELAY_FLOOR", "1"}, {"PBD_THROW_BREAK", "1"}}),
		link + "delay 1 from 4, other seat 3, floor 1, throw break 3/1");
	check_bytes(read({{"PBD_PEER_ROLE", "0"}, {"PBD_PEER_ADDRESS", "2001:db8::7"}, {"PBD_PEER_ROUTE", "relay"}, {"PBD_PEER_MAX_PREDICTION", "5"}}),
		"role 0, session 77, 2001:db8::7 5000>5001 relay, ahead 5, delay auto from 4");
	check_bytes(read({{"PBD_PEER_MAX_PREDICTION", ""}, {"PBD_PEER_ADDRESS", ""}, {"PBD_PEER_ROUTE", "direct"}}),
		"role 1, session 77, 127.0.0.1 5000>5001 direct, ahead 8, delay auto from 4");
}

PBD_TEST(PbdMatchSettings, AWrongSwitchIsRefusedByName)
{
	struct wrong
	{
		switch_values changes;
		std::string_view refusal;
	};
	for (const auto& [changes, refusal] : std::initializer_list<wrong>{
			 {{{"PBD_PEER_ROLE", "2"}}, "peer_parameters_invalid"},
			 {{{"PBD_PEER_DELAY", "0"}}, "peer_parameters_invalid"},
			 {{{"PBD_PEER_LOCAL_PORT", "80"}}, "peer_parameters_invalid"},
			 {{{"PBD_PEER_REMOTE_PORT", "65536"}}, "peer_parameters_invalid"},
			 {{{"PBD_PEER_REMOTE_PORT", ""}}, "peer_parameter_missing"},
			 {{{"PBD_PEER_LOCAL_PORT", "port"}}, "peer_parameter_invalid"},
			 {{{"PBD_PEER_MAX_PREDICTION", "9"}}, "peer_max_prediction_invalid"},
			 {{{"PBD_PEER_MAX_PREDICTION", "1"}}, "peer_max_prediction_invalid"},
			 {{{"PBD_PEER_SESSION", "x"}}, "peer_session_invalid"},
			 {{{"PBD_PEER_ADDRESS", std::string(63, '1')}}, "peer_address_too_long"},
			 {{{"PBD_PEER_WAIT_MS", "101"}}, "peer_wait_ms_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "7"}}, "peer_input_delay_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "three"}}, "peer_input_delay_invalid"},
			 {{{"PBD_PEER_DELAY_LOCKED", "yes"}}, "peer_delay_locked_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "2"}, {"PBD_PEER_OPPONENT_DELAY", "6"}}, "peer_opponent_delay_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "2"}, {"PBD_PEER_DELAY_FLOOR", "1"}}, "peer_delay_floor_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "2"}, {"PBD_PEER_OPPONENT_DELAY", "2"}, {"PBD_PEER_DELAY_FLOOR", "3"}}, "peer_seat_delay_invalid"},
			 {{{"PBD_PEER_INPUT_DELAY", "2"}, {"PBD_PEER_OPPONENT_DELAY", "2"}, {"PBD_PEER_DELAY_LOCKED", "1"}}, "peer_seat_delay_invalid"},
			 {{{"PBD_PEER_OPPONENT_DELAY", "2"}}, "peer_seat_delay_invalid"},
			 {{{"PBD_PEER_FIGHT_START", "x"}}, "peer_fight_start_invalid"},
			 {{{"PBD_RESTORE_READBACK", "all"}}, "restore_readback_invalid"},
			 {{{"PBD_THROW_BREAK", "2"}}, "throw_break_switch_invalid"},
		 })
		check_bytes(configured_match(with(started_for_a_match, changes), nullptr), refusal);
}

// A held game's switches were written for its boot, before it had a match. Each match brings its own settings in its bind,
// so nothing the switches name for a match may reach one.
PBD_TEST(PbdMatchSettings, AHeldGameTakesEachMatchFromItsBind)
{
	using rules = match_bind::configuration::delay_rule_set;
	const auto held = with(started_for_a_match, {{"PBD_PEER_MAX_PREDICTION", "5"}, {"PBD_PEER_ROUTE", "relay"}, {"PBD_THROW_BREAK", "1"},
													{"PBD_PEER_DELAY_LOCKED", "1"}, {"PBD_PEER_OPPONENT_DELAY", "2"}, {"PBD_PEER_DELAY_FLOOR", "2"}});
	const auto play = [&](std::optional<u32> delay, std::optional<bool> rule = {}, std::optional<rules> seats = {}, bool names_delay = true)
	{
		match_bind::configuration bind;
		bind.set_id = "set-1";
		bind.address = "127.0.0.1";
		bind.session = 9;
		bind.local_port = 6000;
		bind.remote_port = 6001;
		bind.route = peer_endpoint::route::direct;
		if (names_delay)
			bind.prediction_bound = 8;
		bind.input_delay = delay;
		bind.throw_break = rule;
		bind.delay_rules = seats;
		return configured_match(held, &bind);
	};
	const std::string link = "role 0, session 9, 127.0.0.1 6000>6001 direct, ahead 8, ";
	check_bytes(play(2, true, rules{true, {}, 0}), link + "delay 2 from 4, locked, throw break 0/0");
	check_bytes(play(1, true, rules{false, 3, 1}), link + "delay 1 from 4, other seat 3, floor 1, throw break 1/3");
	check_bytes(play(5, true, rules{}), link + "delay 5 from 5, throw break 5/5");
	check_bytes(play(std::nullopt, false, rules{}), link + "delay auto from 4");
	check_bytes(play(0), link + "delay 0 from 4");
	check_bytes(play(1, false, rules{false, 3, 2}), "peer_seat_delay_invalid");
	// A bind from before it named the delay: the switches of the boot still do.
	check_bytes(play(std::nullopt, {}, {}, false), "role 0, session 9, 127.0.0.1 6000>6001 direct, ahead 5, delay auto from 4");
}

PBD_TEST(PbdMatchSettings, EveryMatchOfAProcessKeepsItsOwnSwitches)
{
	match_bind::configuration bind;
	bind.address = "127.0.0.1";
	bind.session = 9;
	bind.local_port = 6000;
	bind.remote_port = 6001;
	bind.prediction_bound = 8;
	const auto measured = with(started_for_a_match, {{"PBD_PEER_FIGHT_START", "126"}, {"PBD_PEER_ALLOW_AUTO_ZERO", "1"}, {"PBD_RESTORE_READBACK", "first4"}});
	const auto scripted = with(started_for_a_match, {{"PBD_PEER_LIVE", ""}, {"PBD_PEER_USE_ARRIVED", "0"}, {"PBD_PEER_WAIT_MS", "0"},
														{"PBD_PEER_FIGHT_START", "126"}, {"PBD_RESTORE_READBACK", "off"}});
	for (const auto* bound : {static_cast<const match_bind::configuration*>(nullptr), static_cast<const match_bind::configuration*>(&bind)})
	{
		check_bytes(configured_match(started_for_a_match, bound, true),
			"input used after 2, wait 10000000 ns, first fight tick 0, live, phase delay, first sample, as it arrives");
		check_bytes(configured_match(measured, bound, true),
			"input used after 2, wait 10000000 ns, first fight tick 126, live, phase delay, first sample, as it arrives, zero allowed, "
			"predicted start, restores read back");
		check_bytes(configured_match(scripted, bound, true), "input used after 2, wait 0 ns, first fight tick 126");
	}
}
