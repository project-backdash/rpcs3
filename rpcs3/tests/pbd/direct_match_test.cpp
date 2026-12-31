#include "custom_catalogue_fixture.h"
#include "local_fight_fixture.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>
#include <utility>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::custom_catalogue_scope;
using pbd::test::first_fixture_row;
using pbd::test::local_fight_fixture;
using pbd::test::second_fixture_row;

// The stock game starts every match of a set through its match initializer. A spectator's loader starts only the
// first from a recording; a saved replay is one game, so a second start there is wrong.
PBD_TEST(PbdDirectMatch, TheSetsNextGameStartsAfterARecordedStart)
{
	for (const bool spectating : {true, false})
	{
		local_fight_fixture session;
		auto& direct = session.engine().direct_match;
		auto& start = session.start_recorded_game();
		start.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		start.external_inputs = spectating;
		start.started = start.handoff_seen = true;
		direct_match_detail::active.store(&direct);
		check(direct.owns_game(), "The loader starts the first game");
		start.initializer_calls = 1;
		start.anchor = 231;
		start.redirected = true;
		session.owner->gpr[2] = supported_game::toc;
		session.owner->gpr[3] = 2;
		check(direct.owns_game() == !spectating);
		check(direct_match::function_event(*session.owner, replay_memory::match_initialize) == spectating,
			spectating ? "The set's next game stopped its spectator" : "A replay went on into a second game");
		check(direct.start_boundary() == (spectating ? 231u : ~0u));
	}
}

PBD_TEST(PbdDirectMatch, AnUnreadableInputCounterCannotPreemptTheNativeEntryCheck)
{
	local_fight_fixture session;
	auto& game = session.start_recorded_game();
	check(vm::dealloc(game_address::input_counter & ~0xffffu) == 0x10000);
	// No handoff took place. The native guard must run and mark the game failed even without the log counter.
	check(!game.enter_match(*session.owner) && game.failed);
}

PBD_TEST(PbdDirectMatch, AMissingObservationDoesNotHideTheNextWrongCoordinate)
{
	for (const bool exact : {false, true})
	{
		local_fight_fixture session;
		auto& direct = session.engine().direct_match;
		auto& game = session.start_recorded_game();
		game.anchor = 31;
		game.inputs.resize(3);
		game.sync.resize(3);
		game.sync[1].counter = 72;
		game.sync[2].counter = 73;
		game.exact_hashes = exact;
		unsigned refused = 0;
		const auto stop = [&]
		{
			++refused;
		};
		check(direct.verify_sync(31, 0, 0, 0, 0, {}, false, stop) == !exact);
		check(game.failed == exact && refused == unsigned(exact));
		if (!exact)
		{
			check(direct.verify_sync(32, 0, 0, 72, 0, {}, true, stop));
			check(!direct.verify_sync(33, 0, 0, 72, 0, {}, true, stop));
			check(game.failed && refused == 1);
		}
	}
}

PBD_TEST(PbdDirectMatch, OptionalDifferenceDetailsCannotRefusePlayback)
{
	for (const bool exact : {false, true})
	{
		local_fight_fixture session;
		auto& direct = session.engine().direct_match;
		auto& game = session.start_recorded_game();
		game.anchor = 31;
		game.inputs.resize(2);
		game.sync.resize(2);
		game.sync[0].mask = 2;
		game.sync[0].combat[1] = 17;
		game.exact_hashes = exact;
		unsigned built = 0, refused = 0;
		const auto unavailable = [&]() -> direct_match_detail::event_fields
		{
			++built;
			throw std::bad_alloc{};
		};
		const auto original = pbd_replay_log.enabled.exchange(logs::level::error);
		game.event("sync_hash_differs", "", unavailable);
		pbd_replay_log.enabled.store(logs::level::notice);
		game.event("sync_hash_differs", "", unavailable);
		pbd_replay_log.enabled.store(original);
		check(built == 1 && !game.failed);
		const auto stop = [&]
		{
			++refused;
		};
		check(direct.verify_sync(31, 0, 0, 0, 2, {0, 18, 0}, true, stop) == !exact);
		check(game.failed == exact && refused == unsigned(exact));
		if (!exact)
		{
			check(game.hash_difference_noted);
			check(!direct.verify_sync(32, 0, 0, 1, 0, {}, true, stop));
			check(game.failed && refused == 1);
		}
	}
}

PBD_TEST(PbdDirectMatch, ACallThatCannotSupplyARoundMarkerLeavesTheGameRunning)
{
	local_fight_fixture session;
	auto& direct = session.engine().direct_match;
	auto& game = session.start_recorded_game();
	game.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	game.started = game.redirected = true;
	game.anchor = 231;
	direct_match_detail::active.store(&direct);
	session.owner->gpr[2] = 0;
	session.owner->gpr[3] = replay_memory::match_kind::later_round;
	for (const auto address : {replay_memory::match_initialize, replay_memory::style_producer, replay_memory::resource_handoff})
		check(direct_match::function_event(*session.owner, address));
	check(!game.failed && !game.captured_round_mask.load() && direct.start_boundary() == 231);
	// A new match entry would change guest state and still requires the native context.
	session.owner->gpr[3] = replay_memory::match_kind::versus_game;
	check(!direct_match::function_event(*session.owner, replay_memory::match_initialize));
}

// A spectator's first game wears the costumes its recording names, a later one those picked in its own select.
PBD_TEST(PbdDirectMatch, TheSetsNextGameWearsItsOwnCostumes)
{
	local_fight_fixture session;
	using namespace pbd::custom_wire;
	std::optional<custom_catalogue_scope> catalogue{std::in_place};
	auto& game = session.start_recorded_game();
	auto& match = session.match();
	auto& spectator = session.spectator();
	game.external_inputs = true;
	game.player_looks[0] = resolve({3, pbd::test::custom_table()}, first_fixture_row);
	check(game.player_looks[0]);
	pbd::spectator::manifest set;
	set.in_game = set.custom_fields = true;
	set.look_tables[0].assign(block_bytes, 0xff);
	const auto costume = pack(look{second_fixture_row});
	std::copy(costume.begin(), costume.end(), set.look_tables[0].begin() + look_bytes);
	set.look_tables[0][9 * look_bytes] = first_fixture_row;
	const auto plain = resolve({10, set.look_tables[0]}, first_fixture_row);
	check(plain && plain->value == pack(look{77}));
	const auto picked = resolve({2, set.look_tables[0]}, second_fixture_row);
	check(picked);
	spectator.channel = std::make_unique<pbd::spectator::local_channel>(session.directory.path, std::move(set));
	match.lobby.look_slots = {2, 0};
	static std::array<std::array<u8, blocks_size>, 2> records{};
	static bool deny_readback = false, deny_save = false;
	static u32 selected;
	selected = second_fixture_row;
	profile_steps steps{session.engine().session, session.engine().direct_match, match.lobby, match.peer.enabled, spectator.channel,
		{[](u32 address, u32& row)
			{
				row = selected;
				return address == game_address::selected_rows[0] || address == game_address::selected_rows[1];
			},
			[](u32 address, void* data, std::size_t size, bool write)
			{
				const bool record_block = address == record_address(0) || address == record_address(1);
				if (!write && (record_block ? deny_readback : deny_save))
					return false;
				auto* bytes = static_cast<u8*>(data);
				auto& record = records[address == record_address(0) ? 0 : 1];
				if (write)
					std::copy_n(bytes, size, record.begin());
				else if (address == record_address(0) || address == record_address(1))
					std::copy_n(record.begin(), size, bytes);
				else
					std::fill_n(bytes, size, u8{0});
				return true;
			},
			pbd_session_log}};
	steps.write_custom_looks(1, supported_game::scene::resource_load);
	check(match.lobby.looks_shown[0] == game.player_looks[0]);
	check(read_record(records[0], first_fixture_row) == shown(*unpack(game.player_looks[0]->value)));
	steps.write_custom_looks(2, supported_game::scene::vs_screen);
	deny_save = true;
	steps.write_custom_looks(3, supported_game::scene::pre_battle_load);
	deny_save = false;
	check(match.lobby.looks_shown == game.player_looks);
	const auto capsule = pbd::json::json_value::object({{"players", pbd::json::json_value::array(
																		{pbd::json::json_value::object({{"look", drawn_json(*match.lobby.looks_shown[0])}}), pbd::json::json_value::object({})})}});
	check(capsule_matches(capsule, {first_fixture_row, second_fixture_row}, game.player_looks));
	deny_save = true;
	steps.write_custom_looks(4, supported_game::scene::resource_load);
	deny_save = false;
	check(!match.lobby.looks_shown[0]);
	game.redirected = true;
	steps.write_custom_looks(7500, supported_game::scene::resource_load);
	check(match.lobby.looks_shown[0] == picked, "The next game wore the first game's costume");
	deny_readback = true;
	steps.write_custom_looks(9000, supported_game::scene::resource_load);
	deny_readback = false;
	check(match.lobby.looks_shown[0] == picked, "A missed readback dropped a costume that the game wears");
	deny_save = true;
	steps.write_custom_looks(10500, supported_game::scene::resource_load);
	deny_save = false;
	check(!match.lobby.looks_shown[0], "The replay names a costume that never reached the game");

	selected = first_fixture_row;
	match.lobby.look_slots = {10, 0};
	records = {};
	steps.write_custom_looks(11000, supported_game::scene::resource_load);
	const auto stock = records;
	catalogue.reset();
	check(!pbd::custom_catalogue::current());
	records = {};
	check(steps.write_custom_looks(12000, supported_game::scene::resource_load));
	check(records == stock && records[0] == records[1]);
	check(match.lobby.looks_shown[0] == plain && !match.lobby.looks_shown[1]);
	game.redirected = false;
	check(!steps.write_game_profiles(13000, supported_game::scene::resource_load));
	check(records == stock, "An unavailable custom costume must refuse the game before a replacement is written");
}

// The no-Jinpachi rule keeps him out of every select the set goes through. A spectator's first game has no select,
// so the rule starts with the next game. Here it shows by refusing a thread that is not the game's.
PBD_TEST(PbdDirectMatch, TheSetsNextSelectKeepsTheCharacterRule)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& match = session.match();
	struct rule
	{
		rule()
		{
			character_rule::configure(1, true);
		}
		~rule()
		{
			character_rule::configure(0, false);
		}
	} no_jinpachi;
	engine.generation = 1;
	auto& game = session.start_recorded_game();
	game.external_inputs = true;
	auto call = session.make_boundary();
	check(!call.prepare_live_boundary());
	game.redirected = true;
	check(call.prepare_live_boundary(), "The next game's select went without the rule");
	check(std::string_view(match.peer.fault) == "character_rule_unverified");
}

PBD_TEST(PbdDirectMatch, RetryBridgeKeepsTheRecordedPressFromTheTakenFighter)
{
	for (const u32 side : {1u, 2u})
	{
		local_fight_fixture session;
		auto& playback = session.playback();
		auto& practice = session.practice();
		practice.enabled = false;
		playback.replay.controls = true;
		playback.replay.takeover = true;
		playback.takeover.ignore_pad_until_release = true;
		playback.takeover.bridge.active = true;
		playback.takeover.bridge.next = static_cast<replay_takeover::owner>(side);
		auto& game = session.start_recorded_game();
		game.anchor = 30;
		game.continuation = static_cast<replay_continuation>(side);
		const std::array<u16, 2> recorded{0x0080, 0x0010};
		game.inputs.push_back({1, 0, recorded});
		session.engine().session.segments.last_scene[0] = supported_game::scene::round_play;
		vm::write32(0x104cce40, 0);
		auto call = session.make_boundary();
		update_sample row{};
		check(!call.choose_direct_input(30, row));
		check(row.raw[side - 1] == 0, "the first try never had the recording's press on this frame");
		check(row.raw[2 - side] == recorded[2 - side], "the other fighter keeps playing the recording");
		// At T+1, even a word restored from the old host slot belongs to Retry until release.
		playback.takeover.bridge.active = false;
		playback.replay.control_port = side;
		playback.replay.pad = 0x0040;
		check(!call.choose_direct_input(30, row));
		check(row.raw[side - 1] == 0, "The held retry Cross reached the restarted fighter");
		check(row.raw[2 - side] == recorded[2 - side]);
	}
}

PBD_TEST(PbdDirectMatch, ReplayBootPublishesTheFailedStartCheck)
{
	for (const bool held : {false, true})
	{
		local_fight_fixture session;
		auto& engine = session.engine();
		session.start_recorded_game();
		engine.status_directory = session.directory.path;
		engine.active.store(true);
		engine.callback.enter();
		auto call = session.make_boundary();
		vm::write32(supported_game::scene_address, supported_game::scene::round_play);
		check(held ? call.refuse_replay_boot("initial_mapping_table_mismatch") : call.wait_for_replay_boot());
		check(engine.reason.load() == guard_failed && !engine.callback.inside());
		session.make_record_writer().publish_end(engine.reason.load());
		const auto status = json::read_text(session.directory.path / "session-ended.json");
		check(status.value && status.value->find(held ? "initial_mapping_table_mismatch" : "replay_start_in_battle") != std::string::npos);
	}
}

// A recorded game ends with its match, or by a refusal: it may only start at boundary zero.
PBD_TEST(PbdDirectMatch, TheLastRowIsKeptUntilItsDispatchFinishes)
{
	for (const bool match_over : {true, false})
	{
		local_fight_fixture session;
		auto& engine = session.engine();
		engine.active.store(true);
		engine.callback.enter();
		engine.rows.inputs.resize(2);
		engine.rows.extend(false);
		session.start_recorded_game();
		engine.direct_match_end_pending = match_over;
		auto call = session.make_boundary();
		constexpr u32 index = 1;
		tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
		check(dispatch.advance_native_match());
		check(engine.reason.load() == (match_over ? match_ended : guard_failed));
		check(engine.callback.inside(), "the writer can finish before the last row has its timing");
		engine.end_callback();
		check(!engine.callback.inside() && engine.boundary_slot.read().sequence == 1);
	}
}

PBD_TEST(PbdDirectMatch, SyncFailureKeepsReasonWhenHostStopsFromItsNotice)
{
	local_fight_fixture session;
	struct stop_on_notice final : logs::listener
	{
		std::atomic<local_fight_fixture*> session{nullptr};
		bool observed = false;
		bool inside_callback = false;
		void log(u64, const logs::message& message, std::string_view, std::string_view text) override
		{
			auto* fight = session.load(std::memory_order_acquire);
			if (fight && std::string_view(message->name) == "PBD_REPLAY" && text.starts_with("sync_hash_mismatch:"))
			{
				observed = true;
				inside_callback = fight->engine().callback.inside();
				fight->runtime.finish(emulation_stopped);
			}
		}
	};
	static stop_on_notice notice;
	static const bool installed = (logs::listener::add(&notice), logs::set_init({}), true);
	(void)installed;
	struct restore_notice
	{
		stop_on_notice& notice;
		logs::level level = logs::get_level("PBD_REPLAY");
		~restore_notice()
		{
			notice.session = nullptr;
			logs::set_level("PBD_REPLAY", level);
		}
	} restore{notice};
	logs::set_level("PBD_REPLAY", logs::level::error);
	notice.session = &session;
	notice.observed = false;
	auto& engine = session.engine();
	auto& playback = session.playback();
	engine.active.store(true);
	engine.callback.enter();
	engine.rows.inputs.resize(64);
	engine.rows.extend(playback.match_replay.requested);
	engine.session.segments.number = 1;
	auto& game = session.start_recorded_game();
	game.anchor = 30;
	game.exact_hashes = true;
	game.inputs.push_back({1, 0, {}});
	game.sync.push_back({});
	auto& expected = game.sync.back();
	expected.segment = 1;
	expected.scene = 17;
	expected.mask = 7;
	expected.combat = {1, 2, 3};
	const u32 index = 30;
	engine.rows.claim_match(index) = 1;
	auto& tick = engine.rows.claim_tick(index);
	tick.read = tick.combat_read = tick.generator_read = true;
	tick.frame_counter = 0;
	tick.scene[0] = 17;
	tick.combat = {1, 9, 3};
	auto call = session.make_boundary();
	tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
	const bool refused = dispatch.verify_direct_replay();
	engine.end_callback();
	check(refused);
	check(notice.observed, "the host must observe the mismatch and request teardown");
	check(notice.inside_callback, "the callback must still own its boundary while publishing the refusal");
	check(engine.reason.load() == guard_failed,
		"the replay must record its refusal before its notice can stop emulation");
	check(std::string_view(engine.guard_failure.load()) == "direct_replay_peer_sync_mismatch");
}

// The game counts its drawn games beside each side's wins, in the block the per-frame check hashes. A recorded start
// names the completed games and the wins, so the rest were drawn.
PBD_TEST(PbdDirectMatch, AStartAfterADrawnGameCountsTheDraw)
{
	local_fight_fixture session;
	const auto count = [](u32 completed, u16 left, u16 right)
	{
		vm::write16(replay_memory::drawn_games, 7);
		check(replay_carry::write_vs_match_history({completed, {left, right}}));
		check(vm::read32(replay_memory::completed_games) == completed &&
			  vm::read16(replay_memory::left_wins) == left && vm::read16(replay_memory::right_wins) == right);
		return u32{vm::read16(replay_memory::drawn_games)};
	};
	check(count(4, 1, 2) == 1, "The game after a drawn one started without the draw");
	check(count(5, 3, 0) == 2);
	check(count(3, 1, 2) == 0 && count(0, 0, 0) == 0);
	// A start comes from another PC: counts that contradict each other must not wrap round.
	check(count(1, 2, 2) == 0 && count(0xffffffff, 0, 0) == 0xffff);
}

PBD_TEST(PbdDirectMatch, AStateRegionThatWasNotReadDoesNotEndAReplay)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	engine.active.store(true);
	engine.rows.inputs.resize(64);
	engine.rows.extend(playback.match_replay.requested);
	engine.session.segments.number = 1;
	auto& game = session.start_recorded_game();
	game.anchor = 30;
	game.inputs.push_back({1, 0, {}});
	game.sync.push_back({});
	auto& expected = game.sync.back();
	expected.segment = 1;
	expected.scene = 17;
	expected.mask = 7;
	expected.combat = {1, 2, 3};
	const u32 index = 30;
	engine.rows.claim_match(index) = 1;
	auto& tick = engine.rows.claim_tick(index);
	tick.read = true;
	tick.frame_counter = 0;
	tick.scene[0] = 17;
	tick.combat = {pbd::confirmed_hash::unread_region, 2, 3};
	auto call = session.make_boundary();
	tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
	check(!dispatch.verify_direct_replay() && !engine.guard_failure.load());
}

PBD_TEST(PbdDirectMatch, TheViewerAlreadySampledTheTakenSide)
{
	u32 reads = 0;
	const auto read = [&]() -> u16
	{
		++reads;
		return 4;
	};
	check(direct_match::continuation_word(0, read) == 0);
	check(direct_match::continuation_word(8, read) == 8 && reads == 0);
	check(direct_match::continuation_word({}, read) == 4 && reads == 1);
}

PBD_TEST(PbdDirectMatch, RetryReplaysAnArmedOpeningAttackAndReturnKeepsTheRecording)
{
	for (const u32 side : {1u, 2u})
	{
		local_fight_fixture session;
		auto& playback = session.playback();
		session.practice().enabled = false;
		playback.replay.controls = playback.replay.takeover = true;
		playback.takeover.phase = replay_takeover::phase::controlling;
		playback.takeover.start = 30;
		playback.replay.control_port = side;
		playback.replay.pad = 0x0040;
		auto& game = session.start_recorded_game();
		game.anchor = 30;
		game.continuation = static_cast<replay_continuation>(side);
		const std::array<u16, 2> recorded{0x0080, 0x0010};
		game.inputs.push_back({1, 0, recorded});
		session.engine().session.segments.last_scene[0] = supported_game::scene::round_play;
		vm::write32(0x104cce40, 0);
		auto call = session.make_boundary();
		update_sample row{};
		check(!call.choose_direct_input(30, row));
		const auto first = row.raw;
		check(first[side - 1] == 0x0040 && first[2 - side] == recorded[2 - side]);
		playback.takeover.bridge.active = true;
		playback.takeover.ignore_pad_until_release = true;
		playback.takeover.bridge.next = static_cast<replay_takeover::owner>(side);
		check(!call.choose_direct_input(30, row) && row.raw == first);
		playback.takeover.bridge.next = replay_takeover::owner::recording;
		check(!call.choose_direct_input(30, row) && row.raw == recorded);
	}
}

PBD_TEST(PbdDirectMatch, ARefusedHandicapPreflightLeavesSelectIntact)
{
	local_fight_fixture session;
	bool started = false;
	check(!replay_native::apply_handicap_options(*session.owner, session.engine().generation, 100, 100, &started));
	check(!started);
}
