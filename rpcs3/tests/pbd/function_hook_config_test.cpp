#include "pbd_test_directory.h"
#include "failing_allocations.h"
#include "test_ppu.h"
#include "session_fixture.h"
#include "Emu/PBD/emulator/game/pbd_hle_slots.h"
#include "Emu/PBD/emulator/session/pbd_boot_request_state.h"
#include "test_switches.h"

#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/game/pbd_function_hook_config.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_state.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_event.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <future>
#include <map>
#include <optional>
#include <thread>

using pbd::test::check;

#if defined(_WIN32) && GTEST_HAS_DEATH_TEST && defined(PBD_DIAGNOSTIC_BUILD)
PBD_TEST(PbdHookConfigurationDeathTest, MalformedSettingsUseControlledLaunchRefusal)
{
	// Windows exit tests restart this test in a fresh process, before the cached configuration has been read.
	// The inherited directory lets each child publish its refusal where the parent can inspect it.
	const auto inherited = pbd::env::path("PBD_TEST_HOOK_REFUSAL");
	const auto directory = inherited.empty() ? std::filesystem::temp_directory_path() /
	                                               ("pbd-probe-refusal-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())) :
	                                           inherited;
	struct restore
	{
		std::filesystem::path directory, inherited;
		~restore()
		{
			pbd::env::set_wide("PBD_TEST_HOOK_REFUSAL", inherited.c_str());
			if (inherited.empty())
				std::filesystem::remove_all(directory);
		}
	} saved{directory, inherited};
	std::filesystem::create_directories(directory);
	check(pbd::env::set_wide("PBD_TEST_HOOK_REFUSAL", directory.c_str()));
	struct setting
	{
		const wchar_t* gates;
		int exit_code;
		const wchar_t* slots = L"";
	};
	for (const auto& value : {setting{L"", 0}, setting{L"unknown", 78}, setting{L"player_draw,effects_draw,stage_camera", 0},
			 setting{L"", 0, L"0,0x8; fffc"}, setting{L"", 78, L"0,2,8"}, setting{L"", 78, L"10000"}, setting{L"", 78, L"8junk"}})
	{
		if (inherited.empty())
			std::filesystem::remove(directory / "boot-refusal.json");
		EXPECT_EXIT(
			{
				if (!pbd::env::set_wide("PBD_FN_SKIP_GATE", value.gates) || !pbd::env::set_wide("PBD_FN_DISPATCH_SLOTS", value.slots) ||
					!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", directory.c_str()))
					std::_Exit(1);
				if (!pbd::fn_hook::validate_configuration({{0x10000, 0x400000}}))
					pbd::fn_hook::reject_configuration_launch();
				std::_Exit(0);
			},
			::testing::ExitedWithCode(value.exit_code), "");
		if (!inherited.empty())
			continue;
		if (!value.exit_code)
		{
			check(!std::filesystem::exists(directory / "boot-refusal.json"));
			continue;
		}
		std::ifstream refusal(directory / "boot-refusal.json");
		const std::string text{std::istreambuf_iterator<char>(refusal), {}};
		const auto decoded = pbd::json::json_parser(text).parse();
		check(decoded.value);
		std::uint32_t exit_code = 0;
		check(pbd::json::number32(decoded.value->find("exit_code"), 0, 0xffffffffu, exit_code) && exit_code == 78);
		const auto* reason = decoded.value->find("reason");
		check(reason && reason->text == "probe_configuration_rejected");
	}
}
#endif

#ifdef _WIN32
namespace
{
	// A test's switches, and the configuration errors and supplied addresses that constructing a probe configuration adds to.
	struct hook_environment : pbd::test::test_switches
	{
		std::vector<std::string> errors = pbd::fn_hook::detail::configuration_errors;
		std::vector<std::pair<std::string, std::vector<u32>>> addresses = pbd::fn_hook::detail::supplied_addresses;
		~hook_environment()
		{
			pbd::fn_hook::detail::configuration_errors = std::move(errors);
			pbd::fn_hook::detail::supplied_addresses = std::move(addresses);
		}
	};
} // namespace

PBD_TEST(PbdHookConfiguration, DirectReplayRetainsRequiredCameraUpdates)
{
	using namespace pbd::fn_hook::detail;
	hook_environment environment;
	environment.set("PBD_SESSION_POLICY", "direct-v1");
	for (const char* name : {"PBD_FN_SKIP", "PBD_FN_SKIPPABLE", "PBD_FN_SKIP_GATE", "PBD_SET_CHANNEL", "PBD_MATCH_STANDBY_CHANNEL", "PBD_PREPARE_FOR"})
		environment.set(name, "");

	Emu.SetTestMode();
	vm::init();
	struct close_memory
	{
		~close_memory()
		{
			vm::close();
		}
	} memory;
	constexpr u32 base = 0x10050000, size = 0x10000, camera_mode = 0x10053694, stage_draw = 0x260d44;
	constexpr u32 stage_base = 0x10080000, stage = 0x1008f088;
	check(vm::map(base, size, vm::block_size_64k));
	check(vm::map(stage_base, size, vm::block_size_64k));
	const auto thread = pbd::test::make_ppu("camera-gate-test");
	auto& owner = *thread;

	// Cold, held and preparation launches use the real configuration without diagnostic skip or gate switches.
	for (const auto& [name, value] : {std::pair{"PBD_SET_CHANNEL", ""}, {"PBD_SET_CHANNEL", "set"},
			 {"PBD_MATCH_STANDBY_CHANNEL", "standby"}, {"PBD_PREPARE_FOR", "lobby"}})
	{
		environment.set(name, value);
		config configured;
		const auto allowed = [&]
		{
			hook_event event{configured, owner, stage_draw, true,
				std::binary_search(configured.skip.begin(), configured.skip.end(), stage_draw)};
			event.camera_gate();
			return event.skip;
		};
		check(!vm::check_addr(camera_mode, vm::page_readable, 4));
		check(!allowed());
		check(vm::falloc(base, size));
		vm::write32(camera_mode, 0);
		check(!allowed(), "An unreadable stage cannot authorize a render-state skip");
		check(vm::falloc(stage_base, size));
		for (const u32 mode : {0u, 1u, 2u, 3u})
		{
			vm::write32(camera_mode, mode);
			for (const u32 selected_stage : {0u, 18u, 32u, 34u})
			{
				vm::write32(stage, selected_stage);
				check(allowed() == (mode != 2 && selected_stage != 34), "Corrections must retain stage 34's fog updates");
			}
		}
		// Live execution always runs the stock stage layer.
		vm::write32(stage, 34);
		hook_event live{configured, owner, stage_draw, false, false};
		live.camera_gate();
		check(!live.skip);
		check(vm::dealloc(stage_base) == size);
		check(vm::dealloc(base) == size);
		environment.set(name, "");
	}
}

PBD_TEST(PbdHookConfiguration, MidSetWatchPreparationEmitsTheWatchersHooks)
{
	using namespace pbd::fn_hook::detail;
	hook_environment environment;
	// A replay's saved game or its held watcher would request a direct match in every run below.
	for (const char* name : {"PBD_REPLAY_V2_GAME", "PBD_TEST_REPLAY_V2_DIRECT_GAME", "PBD_REPLAY_STANDBY"})
		environment.set(name, "");
	struct emitted
	{
		std::vector<u32> observed_sites, skippable;
		std::string tag;
		bool direct_match = false;
	};
	const auto channel = std::filesystem::temp_directory_path() / L"pbd-watch-channel";
	// A watcher with its channel, or the hidden preparation of its code (PBD_PREPARE_FOR=watch) without one. A watcher that
	// joins a set after its first game starts with PBD_SPECTATOR_NATIVE_2=1, any other with 0.
	const auto run = [&](bool mid_set, bool preparation)
	{
		environment.set("PBD_SPECTATOR_NATIVE_2", mid_set ? "1" : "0");
		environment.set("PBD_SPECTATOR_CHANNEL", preparation ? std::string() : pbd::env::to_utf8(channel));
		environment.set("PBD_PREPARE_FOR", preparation ? "watch" : "");
		const config configured;
		return emitted{configured.observed_sites, configured.skippable, configured.tag, pbd::direct_match::requested()};
	};
	const auto watcher = run(true, false), from_start = run(false, false);
	check(watcher.direct_match && watcher.observed_sites != from_start.observed_sites,
		"A watcher that joins mid-set starts a direct match, whose probes are code of their own");
	const auto prepared = run(true, true), prepared_from_start = run(false, true);
	check(!prepared.direct_match, "A preparation starts no direct match");
	check(prepared.observed_sites == watcher.observed_sites, "The preparation must emit the probes a mid-set watcher emits");
	check(prepared.skippable == watcher.skippable && prepared.tag == watcher.tag);
	check(prepared_from_start.observed_sites == from_start.observed_sites);
	check(prepared_from_start.skippable == from_start.skippable);
}

#endif

#if GTEST_HAS_DEATH_TEST
PBD_TEST(PbdHookConfiguration, ReportsOnlyAfterAllThreadsHaveJoined)
{
	// The process owns a single probe capture. Give this test a fresh one and inspect the files a player gets.
	::testing::GTEST_FLAG(death_test_style) = "threadsafe";
	const auto verify = []
	{
		const pbd::test::temporary_directory scratch;
		const auto& directory = scratch.path;
		const auto path = directory / "fn-probe-summary.json";
		check(pbd::env::set_utf8("PBD_ORDINARY_OUTPUT", pbd::env::to_utf8(directory)));
		pbd::supported_title::note_boot(&pbd::executables::retail);
		// The loader selected the game but stopped before configuring its probes. Ending it must neither
		// parse the hook lists nor use up the next game's one report.
		{
			pbd::rollback_session early;
			const pbd::test::failing_allocations fail(256);
			early = thread_state::destroying_context;
		}
		check(pbd::fn_hook::detail::supplied_addresses.empty() && !std::filesystem::exists(path));
		pbd::fn_hook::detail::cfg().observed_sites = {0x15a88};
		auto& probe = pbd::fn_hook::detail::recorded.probe;
		pbd::rollback_session session;
		std::thread invalidation([&]
			{
				session.invalidate();
			});
		invalidation.join();
		check(!std::filesystem::exists(path));
		std::thread stopping([&]
			{
				session = thread_state::aborting;
			});
		stopping.join();
		check(!std::filesystem::exists(path));
		session = thread_state::finished;
		check(!std::filesystem::exists(path));

		// A foreign PPU can still call a probe between the session join and the final CPU join.
		std::thread late_calls([&]
			{
				for (int i = 0; i < 123; ++i)
					probe.note_foreign();
			});
		late_calls.join();
		check(probe.foreign_calls() == 123);
		check(!std::filesystem::exists(path));
		session = thread_state::destroying_context;
		const auto read_summary = [&]
		{
			std::ifstream summary(path);
			check(summary.is_open());
			return std::string{std::istreambuf_iterator<char>(summary), {}};
		};
		const auto text = read_summary();
		const auto decoded = pbd::json::json_parser(text).parse();
		check(decoded.value);
		std::uint32_t calls = 0, foreign = 0;
		check(pbd::json::number32(decoded.value->find("calls"), 0, 0xffffffffu, calls) && calls == probe.calls());
		check(pbd::json::number32(decoded.value->find("foreign"), 0, 0xffffffffu, foreign) && foreign == 123);
		for (int i = 123; i < 456; ++i)
			probe.note_foreign();
		check(probe.foreign_calls() == 456);
		session = thread_state::destroying_context;
		check(read_summary() == text);

		// The configured game's report owns even a failed copy of its directory. It gets one attempt.
		probe.allow_next_report();
		pbd::test::session_fixture next("report-end", pbd::configuration::current());
		next.engine().checkpoint.capture_directory = directory / std::string(512, 'x');
		next.engine().pacing.credits.store(5);
		{
			const pbd::test::failing_allocations fail(256);
			next.runtime = thread_state::destroying_context;
		}
		check(next.finalized() && !next.engine().pacing.credits.load() && !probe.begin_report());
		check(read_summary() == text);
	};
	EXPECT_EXIT(
		{
			verify();
			std::_Exit(0);
		},
		::testing::ExitedWithCode(0), "");
}

#endif

PBD_TEST(PbdHookConfiguration, AHeldWatcherMayWaitForItsStageSeed)
{
	using pbd::fn_hook::stage_sync_seed_missing;
	const auto channel = pbd::env::to_utf8(std::filesystem::temp_directory_path() / u8"pbd-spectator-start-日本");
	std::map<std::string_view, std::string_view> request{
		{"PBD_SESSION", "1"}, {"PBD_SPECTATOR_STANDBY", "1"}, {"PBD_SPECTATOR_CHANNEL", channel}};
	const auto missing = [&](bool seeded)
	{
		const auto read = [&](const char* key)
		{
			const auto found = request.find(key);
			return found == request.end() ? std::string_view{} : found->second;
		};
		return stage_sync_seed_missing(seeded, read, [&](const char* key)
			{
				return pbd::env::from_utf8(read(key));
			});
	};
	check(!missing(false));
	for (const auto marker : {"", "0", "2", "true", "01", " 1"})
	{
		request["PBD_SESSION"] = marker;
		check(missing(false));
		request["PBD_SESSION"] = "1";
		request["PBD_SPECTATOR_STANDBY"] = marker;
		check(missing(false));
		request["PBD_SPECTATOR_STANDBY"] = "1";
	}
	for (const auto relative : {"", "channel", "./channel", "../channel"})
	{
		request["PBD_SPECTATOR_CHANNEL"] = relative;
		check(missing(false));
	}
	request.clear();
	check(missing(false));
	check(!missing(true));
}

PBD_TEST(PbdHookConfiguration, AHeldMatchMayWaitForItsStageSeed)
{
	const auto channel = pbd::env::to_utf8(std::filesystem::temp_directory_path() / u8"pbd-match-start-日本");
	std::map<std::string_view, std::string_view> request{
		{"PBD_SESSION", "1"}, {"PBD_PREPARE_FOR", "lobby"}, {"PBD_MATCH_STANDBY_CHANNEL", channel}};
	const auto missing = [&](bool seeded = false)
	{
		const auto read = [&](const char* key)
		{
			const auto found = request.find(key);
			return found == request.end() ? std::string_view{} : found->second;
		};
		return pbd::fn_hook::stage_sync_seed_missing(seeded, read, [&](const char* key)
			{
				return pbd::env::from_utf8(read(key));
			});
	};
	check(!missing());
	for (const auto marker : {"", "0", "2", "true", "01", " 1", "1 "})
	{
		request["PBD_SESSION"] = marker;
		check(missing());
	}
	request["PBD_SESSION"] = "1";
	for (const auto marker : {"", "Lobby", "practice", "replay", " lobby", "lobby "})
	{
		request["PBD_PREPARE_FOR"] = marker;
		check(missing());
	}
	request["PBD_PREPARE_FOR"] = "lobby";
	for (const auto relative : {"", "channel", "./channel", "../channel", "C:channel"})
	{
		request["PBD_MATCH_STANDBY_CHANNEL"] = relative;
		check(missing());
	}
	request.clear();
	check(missing());
	check(!missing(true));
}

#ifdef _WIN32
PBD_TEST(PbdHookConfiguration, UnboundStandbyPathsRetainNativeText)
{
	const auto channel = std::filesystem::temp_directory_path() / L"pbd-\u00dcbung-\u65e5\u672c";
	const auto native = pbd::env::to_utf8(channel);
	pbd::test::test_switches environment{{"PBD_SESSION", "1"}, {"PBD_PREPARE_FOR", "lobby"}, {"PBD_SPECTATOR_STANDBY", "0"},
		{"PBD_MATCH_STANDBY_CHANNEL", native}, {"PBD_SPECTATOR_CHANNEL", native}};
	const auto read_switch = [](const char* name)
	{
		check(std::string_view(name) != "PBD_MATCH_STANDBY_CHANNEL" && std::string_view(name) != "PBD_SPECTATOR_CHANNEL");
		const auto value = pbd::env::find(name);
		return std::string_view(value ? value : "");
	};
	const auto missing = [&]
	{
		return pbd::fn_hook::stage_sync_seed_missing(false, read_switch, pbd::env::path);
	};
	check(pbd::env::path("PBD_MATCH_STANDBY_CHANNEL") == channel && !missing());
	environment.set({{"PBD_PREPARE_FOR", ""}, {"PBD_SPECTATOR_STANDBY", "1"}});
	check(pbd::env::path("PBD_SPECTATOR_CHANNEL") == channel && !missing());
	environment.set("PBD_SPECTATOR_CHANNEL", pbd::env::to_utf8(L"relative-\u00dcbung"));
	check(missing());
}
#endif

PBD_TEST(PbdHookConfiguration, HookAddressesAreReadStrictly)
{
	using namespace pbd::fn_hook;
	const auto valid = parse_hook_addresses("probes", "0x15a88,0x52298; 0xcb96c\n0x3afc3c 0x15a88");
	check(valid.errors.empty() && valid.values.size() == 5 && valid.values.back() == 0x15a88);
	for (const auto token : {"336536", "0X52298", "0x", "0x52299", "0x52298junk", "0x100000000", "-0x4", "0x-4", "0x+4"})
	{
		const auto bad = parse_hook_addresses("probes", std::string("0x15a88,") + token + ",0xcb96c");
		check(bad.errors.size() == 1 && bad.values.size() == 2);
	}
	const auto original =
		parse_hook_addresses("probes", "0x15a88,336536,833900,3865660,951708,420176,1187300,951752,951924,420628,420664,420796,420928,421076,1450500");
	check(original.errors.size() == 14 && original.values.size() == 1);
	check(parse_hook_addresses("probes", "").errors.empty());
}

PBD_TEST(PbdHookConfiguration, AHookAddressIsAnInstructionInsideACodeRange)
{
	using namespace pbd::fn_hook;
	const std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges{{0x10000, 0x400000}, {0x500000, 0x501000}};
	check(address_in_code(0x10000, ranges) && address_in_code(0x3ffffc, ranges));
	check(!address_in_code(0, ranges) && !address_in_code(0x400000, ranges));
	check(!address_in_code(0x10001, ranges) && !address_in_code(0xfffffffc, ranges));
	check(!address_in_code(0x4ffffc, ranges) && address_in_code(0x500ffc, ranges));
}

PBD_TEST(PbdHookConfiguration, NamedSessionPolicyRejectsUnknownModes)
{
	using namespace pbd::session_policy;
	check(parse("") == mode::diagnostic);
	check(parse("direct-v1") == mode::direct);
	for (const auto name : {"direct", "direct-v2", "Direct-v1", " direct-v1", "direct-v1 "})
		check(parse(name) == mode::invalid, name);
}

PBD_TEST(PbdHookConfiguration, HeldMatchBindsTheSameSeedAsAColdPeerBeforeStageLoading)
{
	using namespace pbd::fn_hook;
	auto& state = detail::random_runtime();
	struct restore
	{
		detail::random_state& target;
		detail::random_state saved = target;
		u32 tick = current_tick.load(), pass = current_pass.load();
		std::vector<u32> controllers = stage_controllers;
		~restore()
		{
			target = std::move(saved);
			current_tick = tick;
			current_pass = pass;
			stage_controllers = std::move(controllers);
		}
	} saved{state};
	state = {};
	current_tick = current_pass = 0;
	stage_controllers.clear();
	check(!bind_match_seed(0) && !state.match_seed_set);
	constexpr u32 seed = 3034615787u;
	check(bind_match_seed(seed) && state.match_seed_set && state.match_seed_base == seed);
	check(bind_match_seed(seed));
	check(!bind_match_seed(seed + 1) && state.match_seed_base == seed);
	check(pbd::stage_sync::screen_seed(state.match_seed_base, state.epoch.match_seeds) ==
		  pbd::stage_sync::screen_seed(seed, 0));
	check(pbd::stage_sync::mob_batch_seed(state.match_seed_base, state.epoch.match_seeds, state.epoch.mobs.open(20)) ==
		  pbd::stage_sync::mob_batch_seed(seed, 0, 1));
	check(!bind_match_seed(seed));
	state.epoch = {};
	state.epoch.match_seeds = 1;
	check(!bind_match_seed(seed));
	state.epoch = {};
	current_tick = 1;
	check(!bind_match_seed(seed));
	current_tick = 0;
	current_pass = 1;
	check(!bind_match_seed(seed));
	current_pass = 0;
	stage_controllers = {0x10000000};
	check(!bind_match_seed(seed));
}

PBD_TEST(PbdHookConfiguration, ReturnedGameBindsItsNextSetLikeAFreshGame)
{
	using namespace pbd::fn_hook;
	auto& state = detail::random_runtime();
	auto& voice = detail::voice_runtime();
	struct restore
	{
		detail::random_state& target;
		detail::voice_state& voice;
		detail::random_state saved = target;
		u32 tick = current_tick.load(), pass = current_pass.load(), ready = gate_ready_tick.load(), hold = gate_hold.load();
		u32 spectator = spectator_vs_init_gate.load(), segment = current_segment.load();
		u32 detaches = thread_detaches.load();
		bool rematch = rematch_vs_init_gate.load();
		std::vector<u32> controllers = stage_controllers;
		u32 activity = voice.activity.load(), owner = voice.owner.load(), foreign = voice.foreign_active;
		u64 sequence = voice.foreign_sequence;
		detail::voice_state::claim_event last = voice.foreign_last;
		pbd::voice_health::monitor health = voice.health;
		pbd::rank_stakes::game_values armed = pbd::rank_screens::armed();
		u32 gate_node = running.gate_node;
		~restore()
		{
			target = std::move(saved);
			current_tick = tick;
			current_pass = pass;
			gate_ready_tick = ready;
			gate_hold = hold;
			spectator_vs_init_gate = spectator;
			current_segment = segment;
			thread_detaches = detaches;
			rematch_vs_init_gate = rematch;
			stage_controllers = std::move(controllers);
			voice.activity = activity;
			voice.owner = owner;
			voice.foreign_active = foreign;
			voice.foreign_sequence = sequence;
			voice.foreign_last = last;
			voice.health = health;
			pbd::rank_screens::arm(armed, {0u, 0u});
			running.gate_node = gate_node;
		}
	} saved{state, voice};
	// Settings read at process start.
	state = {};
	state.stage_sync = true;
	// Populate per-game state, including an outstanding voice claim, before the resident reset.
	current_tick = current_pass = 0;
	stage_controllers.clear();
	constexpr u32 first = 1060522137u, next = 4155720893u;
	check(bind_match_seed(first));
	state.epoch.match_seeds = 1;
	state.epoch.mobs.open(20);
	current_tick = 12936;
	current_pass = 1;
	stage_controllers = {0x10000000};
	gate_ready_tick = 12000;
	gate_hold = 1;
	spectator_vs_init_gate = 2;
	rematch_vs_init_gate = true;
	current_segment = 12;
	thread_detaches = 4;
	voice.activity = 1;
	voice.owner = 0x01000003;
	voice.foreign_active = 1;
	voice.foreign_sequence = 9;
	voice.foreign_last = {0x01000003, 12936, 0, 2, true};
	voice.health.observe(false, 0);
	// Armed rank screens and an exit-gate node belong to the stopped guest.
	pbd::rank_screens::arm({{2, 1}, {-1, 6}}, {5u, 7u});
	running.gate_node = 0x10a00000;
	check(!bind_match_seed(next));
	// The stopped game has left its probe report.
	auto& probe = detail::recorded.probe;
	static_cast<void>(probe.begin_report());
	check(!probe.begin_report());

	check(reset_for_next_game());
	check(probe.begin_report(), "the next game of the process leaves no probe report");
	check(state.stage_sync);
	check(!state.match_seed_set && !state.direct_match_epoch_applied && !state.epoch.match_seeds && !state.epoch.mobs.count());
	check(!current_tick && !current_pass && !gate_ready_tick && !gate_hold && !spectator_vs_init_gate && !rematch_vs_init_gate);
	check(stage_controllers.empty());
	check(!current_segment && !thread_detaches);
	check(!voice.activity && !voice.owner && !voice.foreign_active && !voice.foreign_sequence && !voice.foreign_last.thread);
	check(!voice.health.failures && !voice.health.streak);
	// Reset leaves rank screens unarmed and drops the old guest's exit-gate node.
	check(pbd::rank_screens::armed() == pbd::rank_stakes::game_values{} && !running.gate_node);
	// The next seed starts from the same epoch as a fresh peer.
	check(bind_match_seed(next) && state.match_seed_base == next);
	check(pbd::stage_sync::screen_seed(state.match_seed_base, state.epoch.match_seeds) == pbd::stage_sync::screen_seed(next, 0));
}

PBD_TEST(PbdHookConfiguration, VoiceHistoryIsCheckedBeforeTheFirstUndoWrite)
{
	using namespace pbd::fn_hook;
	using namespace pbd::session_runtime;
	pbd::test::session_fixture session("voice-restore", pbd::configuration::current());
	const auto other = pbd::test::make_ppu("foreign-voice", pbd::supported_game::main_ppu_id + 1);
	auto& voice = detail::voice_runtime();
	struct restore
	{
		detail::voice_state& voice;
		detail::voice_leases leases;
		bool locked = voice.lock;
		u64 claims = voice.claims.load(), restores = voice.restores.load(), refusals = voice.foreign_claim_rewound.load();
		~restore()
		{
			static_cast<detail::voice_leases&>(voice) = leases;
			voice.lock = locked;
			voice.claims = claims;
			voice.restores = restores;
			voice.foreign_claim_rewound = refusals;
		}
	} saved{voice, {}};
	saved.leases = voice;
	static_cast<detail::voice_leases&>(voice) = {};
	voice.lock = true;
	const u64 before = voice_checkpoint_token();
	detail::voice_enter(*other);
	const u64 during = voice_checkpoint_token();
	detail::voice_leave(*other);
	const u64 after = voice_checkpoint_token();
	check(before == 0 && during == ((u64{1} << 63) | 1) && after == 2);
	check(!voice.activity.load() && !voice.foreign_active && !voice.owner.load());
	check(voice.foreign_last.thread == other->id && voice.foreign_last.leave);
	const auto attempt = [&](u64 token, bool refused)
	{
		ring_entry entry;
		entry.voice_checkpoint_token = token;
		checkpoint_restore_result result;
		bool undo_called = false;
		auto target = session.engine().restore_target();
		target.suspend = [](ppu_thread&, const std::function<void()>& rewind, checkpoint_restore_result& restored)
		{
			restored.suspend_ns = 1;
			rewind();
			return true;
		};
		check(!restore_checkpoint_memory(target, *session.owner, entry, 1, [&]
			{
				undo_called = true;
				return false; // stop at the first write
			},
			{}, result));
		check(result.voice_history_refused == refused && !result.voice_refused);
		check(result.suspend_ns == (refused ? 0u : 1u));
		check(undo_called == !refused && result.started == undo_called && !voice.activity.load());
	};
	attempt(before, true);
	attempt(during, true);
	attempt(after, false);
	voice.lock = false;
	attempt(before, false);
	check(voice.foreign_claim_rewound.load() == saved.refusals + 2);
}

PBD_TEST(PbdHookConfiguration, TraceDeliveryDoesNotOwnAVoiceClaim)
{
	using namespace pbd::fn_hook;
	Emu.SetTestMode();
	const pbd::test::temporary_directory folder;
	const auto path = folder.path / "voices.jsonl";
	const auto owner = pbd::test::make_ppu("voice-trace-test");
	static_cast<void>(detail::cfg()); // The first diagnostic probe reads the configured lock setting.
	auto& voice = detail::voice_runtime();
	check(!voice.trace);
	struct restore
	{
		detail::voice_state& voice;
		detail::voice_leases leases;
		bool lock = voice.lock;
		u64 claims = voice.claims.load(), restores = voice.restores.load();
		~restore()
		{
			voice.trace.reset();
			static_cast<detail::voice_leases&>(voice) = leases;
			voice.lock = lock;
			voice.claims = claims;
			voice.restores = restores;
		}
	} saved{voice, {}};
	saved.leases = voice;
	static_cast<detail::voice_leases&>(voice) = {};
	voice.lock = true;
	auto& output = voice.trace.emplace().file;
	check(output.open(pbd::env::to_utf8(path)));
	std::promise<void> release;
	check(output.start({}, [&](auto work)
		{
			return std::thread([ready = release.get_future(), work = std::move(work)]() mutable
				{
					ready.wait();
					work();
				});
		}));
	bool ran = true;
	for (unsigned i = 0; i < 2; ++i)
	{
		ran &= detail::voice_actions(*owner, game_code::voice_claim);
		ran &= detail::voice_actions(*owner, game_code::voice_chosen);
		ran &= detail::voice_actions(*owner, game_code::voice_claim_returns[0]);
	}
	const bool idle = !voice.activity.load() && !voice.owner.load();
	const bool restored = idle && voice_restore_begin(*owner);
	if (restored)
		voice_restore_end();
	const auto pending = std::filesystem::file_size(path);
	release.set_value();
	output.stop();
	check(ran && restored && !pending && output && std::filesystem::file_size(path) != 0);
}

PBD_TEST(PbdHookConfiguration, VoiceWaitRequiresOwnershipAfterResumptionAndStopsWithoutEntering)
{
	using namespace pbd::fn_hook;
	Emu.SetTestMode();
	const auto thread = pbd::test::make_ppu("voice-stop-test");
	auto& owner = *thread;
	detail::config configured; // Before the lock below: it reads the launch settings, which leave the lock off.
	auto& voice = detail::voice_runtime();
	struct restore
	{
		detail::voice_state& voice;
		bool lock = voice.lock;
		u32 activity = voice.activity.load(), claimer = voice.owner.load();
		~restore()
		{
			voice.lock = lock;
			voice.activity = activity;
			voice.owner = claimer;
		}
	} saved{voice};
	voice.lock = true;
	voice.activity = 1;
	voice.owner = owner.id + 1;
	// The waiter runs first after a scheduling gap. Only the other PPU's release
	// can give it ownership. No host clock advances the claim.
	const auto release_owner = [](ppu_thread& waiter) noexcept
	{
		auto& state = detail::voice_runtime();
		if (state.owner.load() != waiter.id + 1 || state.activity.load() != 2)
			return false;
		state.owner.store(0);
		state.activity.fetch_sub(1);
		return true;
	};
	check(detail::voice_enter(owner, release_owner));
	check(voice.owner.load() == owner.id && voice.activity.load() == 1);
	detail::voice_leave(owner);
	check(!voice.owner.load() && !voice.activity.load());

	voice.activity = 1;
	voice.owner = owner.id + 1;
	owner.state += cpu_flag::exit;
	const auto faults = voice.faults.load();
	check(!voice_restore_begin(owner) && voice.activity.load() == 1, "a restore goes on during a stop");
	detail::hook_event event{configured, owner, game_code::voice_claim};
	check(event.run() == hook_action::fatal, "the stopped waiter entered the allocator");
	check(voice.faults.load() == faults, "a stop is reported as a voice fault");
	check(voice.activity.load() == 1 && voice.owner.load() == owner.id + 1, "the claim of the other thread changed");
}

PBD_TEST(PbdHookConfiguration, AReseedInAReexecutedFrameIsLeftOutAndCounted)
{
	using namespace pbd::fn_hook::detail;
	namespace game = pbd::supported_game;
	Emu.SetTestMode();
	vm::init();
	struct close_memory
	{
		~close_memory()
		{
			vm::close();
		}
	} memory;
	constexpr u32 scene_page = 0x10080000, thread_data = 0x10060000, r13 = thread_data + 0x8000;
	constexpr u32 seed_at = r13 - game::random_tls::seed_before_r13;
	check(vm::map(scene_page, 0x10000, vm::block_size_64k) && vm::map(thread_data, 0x20000, vm::block_size_64k));
	check(vm::falloc(scene_page, 0x10000) && vm::falloc(thread_data, 0x20000));
	struct restore
	{
		bool incomplete = std::exchange(pbd::fn_hook::running.controllers_incomplete, false);
		std::vector<u32> controllers = std::exchange(pbd::fn_hook::stage_controllers, {});
		~restore()
		{
			pbd::fn_hook::running.controllers_incomplete = incomplete;
			pbd::fn_hook::stage_controllers = std::move(controllers);
		}
	} saved;
	const auto thread = pbd::test::make_ppu("reseed-test");
	auto& owner = *thread;
	owner.gpr[13] = r13;
	random_state state;
	state.stage_sync = state.match_seed_set = true;
	state.match_seed_base = 1060522137u;
	constexpr std::array<u32, 3> reseeds{pbd::supported_game::session_sites.stage_check_end, pbd::supported_game::session_sites.stage_check_start, pbd::supported_game::session_sites.reseed};
	const auto probe = [&](u32 address, bool replay)
	{
		random_event event{state, owner, address, replay};
		event.seed_mobs();
		event.seed_stage();
		event.reseed_match();
	};
	const auto counts = [&]
	{
		return std::array{state.replayed_mob_seeds, state.replayed_stage_seeds, state.replayed_match_seeds};
	};
	vm::write32(seed_at, 0x1234u);
	vm::write32(game::frame_counter, 77u);

	// A fight creates controllers and starts rounds in re-executed frames too; none of that is a reseed.
	vm::write32(game::scene_address, game::scene::round_play);
	owner.gpr[26] = 5;
	for (const u32 address : reseeds)
		probe(address, true);
	check(counts() == std::array{0u, 0u, 0u});

	vm::write32(game::scene_address, game::scene::pre_battle_load);
	owner.gpr[26] = 2;
	for (const u32 address : reseeds)
		probe(address, true);
	check(counts() == std::array{1u, 1u, 1u}, "Each reseed a re-executed frame comes to is counted by its kind");
	check(vm::read32(seed_at) == 0x1234u && vm::read32(game::frame_counter) == 77u);
	check(!state.epoch.match_seeds && !state.epoch.mobs.count() && pbd::fn_hook::stage_controllers.empty());

	{
		const pbd::test::failing_allocations fail;
		probe(reseeds[0], false);
		vm::write32(game::scene_address, game::scene::round_play);
		random_event{state, owner, game::random_core::twister, false}.inspect_mt();
	}
	vm::write32(game::scene_address, game::scene::pre_battle_load);
	check(pbd::fn_hook::running.controllers_incomplete && state.mt_in_fight.empty());
	check(vm::read32(seed_at) == pbd::stage_sync::mob_batch_seed(state.match_seed_base, 0, 1));
	probe(reseeds[1], false);
	check(vm::read32(seed_at) == pbd::stage_sync::screen_seed(state.match_seed_base, 0));
	probe(reseeds[2], false);
	check(vm::read32(game::frame_counter) != 77u && state.epoch.match_seeds == 1);
	check(counts() == std::array{1u, 1u, 1u}, "A live reseed is not counted");
}

PBD_TEST(PbdHookConfiguration, DirectModeSnapshotsTheLaunchPolicy)
{
	using namespace pbd::session_policy;
	std::map<std::string, std::string> fields{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_SET_CHANNEL", "set"}};
	const auto load = [&]
	{
		return read([&](const char* key) -> const char*
			{
				const auto found = fields.find(key);
				return found == fields.end() ? nullptr : found->second.c_str();
			});
	};
	const auto admitted = load();
	check(admitted.direct() && admitted.stage_sync && admitted.exit_gate);
	fields["PBD_SESSION_STAGE_SYNC"] = fields["PBD_SESSION_EXIT_GATE"] = "0";
	const auto next = load();
	check(next.direct() && !next.stage_sync && !next.exit_gate);
	check(admitted.stage_sync && admitted.exit_gate);
	fields.clear();
	check(!load().direct());
}

PBD_TEST(PbdHookConfiguration, EffectiveDirectRecipeIgnoresDiagnosticOverrides)
{
	using namespace pbd::session_policy;
	for (const auto* text : {L"1", L"16", L"0", L"-1", L"9junk", L"4294967296"})
	{
		check(recipe_number(true, text, ring_size, 1, 16) == ring_size);
		check(recipe_number(true, text, gate_lag, 1, 60) == gate_lag);
	}
	check(recipe_number(false, L"4", ring_size, 1, 16) == 4);
	check(!recipe_number(false, L"4junk", ring_size, 1, 16));
	check(!recipe_number(false, L"17", ring_size, 1, 16));
}

PBD_TEST(PbdHiddenGame, IsAStandbyThatHasBeenGivenNothing)
{
	using namespace pbd::held_presentation;
	constexpr const char* standbys[] = {"PBD_MATCH_STANDBY_CHANNEL", "PBD_LOCAL_STANDBY_CHANNEL", "PBD_REPLAY_STANDBY", "PBD_SPECTATOR_STANDBY"};
	pbd::test::test_switches switches{{standbys[0], std::nullopt}, {standbys[1], std::nullopt}, {standbys[2], std::nullopt},
		{standbys[3], std::nullopt}};
	lifecycle held(purpose::match);
	check(!standing_by(held));
	for (const char* name : standbys)
	{
		switches.set(name, "1");
		check(standing_by(held), name);
		switches.set(name, std::nullopt);
	}
	switches.set(standbys[0], "standby");
	check(held.bound(purpose::match) && !standing_by(held));
	held.end();
	check(!standing_by(held));
	held.rearm();
	check(standing_by(held));
	// A standby watcher's output is never held.
	lifecycle watcher(purpose::none);
	watcher.give();
	check(!standing_by(watcher));
}

#if defined(_WIN32) && GTEST_HAS_DEATH_TEST
PBD_TEST(PbdHiddenGameDeathTest, RecordsItsReasonAndExits)
{
	const auto inherited = pbd::env::path("PBD_TEST_HIDDEN_RECORD");
	std::optional<pbd::test::temporary_directory> own;
	const auto directory = inherited.empty() ? own.emplace().path : inherited;
	pbd::test::test_switches switches{{"PBD_TEST_HIDDEN_RECORD", pbd::env::to_utf8(directory)}};
	EXPECT_EXIT(
		{
			if (!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", directory.c_str()) || !pbd::env::set_wide("PBD_MATCH_STANDBY_CHANNEL", L"standby"))
				std::_Exit(1);
			pbd::fn_hook::end_hidden_game("fatal_error", "first line\nsecond line");
			std::_Exit(0);
		},
		::testing::ExitedWithCode(81), "");
	if (!inherited.empty())
		return;
	std::ifstream record(directory / "boot-refusal.json");
	const std::string text{std::istreambuf_iterator<char>(record), {}};
	const auto decoded = pbd::json::json_parser(text).parse();
	check(decoded.value);
	const auto* reason = decoded.value->find("reason");
	const auto* detail = decoded.value->find("detail");
	check(reason && reason->text == "fatal_error" && detail && detail->text == "first line");
}
#endif

PBD_TEST(PbdHookConfiguration, ANewImageGetsItsOwnTripToTheTitle)
{
	const pbd::test::test_switches settings{{"PBD_BOOT_TARGET", "vs"}, {"PBD_BOOT_WITNESS", {}}};
	pbd::boot_request::detail::boot_instances boots;
	auto first = boots.get(7);
	first->attempted = first->applied = true;
	first->title = 17;
	first->media_allocations.emplace(19, 23);
	pbd::test::check(boots.get(7) == first);
	auto next = boots.get(8);
	pbd::test::check(next != first && next->enabled && !next->attempted && !next->applied);
	pbd::test::check(!next->title && next->media_allocations.empty() && first->applied);
}

#if GTEST_HAS_DEATH_TEST
PBD_TEST(PbdHookConfigurationDeathTest, AnUnwritableCheckpointRefusalStillExitsWith79)
{
	// On Windows EXPECT_EXIT restarts the test. The parent owns and checks the same file the child tried to replace.
	const auto inherited = pbd::env::path("PBD_TEST_HLE_REFUSAL");
	std::optional<pbd::test::temporary_directory> own;
	const auto directory = inherited.empty() ? own.emplace().path : inherited;
	const auto path = directory / "boot-refusal.json";
	if (own)
	{
		std::ofstream(path) << "previous";
		const auto staging = directory / "boot-refusal.json.tmp";
		std::filesystem::create_directory(staging);
		std::ofstream(staging / "occupied") << "keep";
	}
	pbd::test::test_switches settings{{"PBD_TEST_HLE_REFUSAL", pbd::env::to_utf8(directory)}};
	EXPECT_EXIT(
		{
			settings.set("PBD_HLE_ORDER_EXPECT", "1");
			settings.set("PBD_ORDINARY_OUTPUT", pbd::env::to_utf8(directory));
			pbd::hle_slots::refuse_other_table(2);
		},
		::testing::ExitedWithCode(79), "could not publish");
	std::string kept;
	std::getline(std::ifstream(path), kept);
	pbd::test::check(kept == "previous");
}
#endif
