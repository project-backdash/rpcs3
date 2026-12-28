#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <atomic>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::no_kernel_objects;
using pbd::test::peer_match_fixture;
using pbd::test::round_call_memory;
using pbd::test::running_ppu;

namespace
{
	// The hashes that this PC has of its state at `tick` of the fight below.
	std::array<u64, 3> state_of(u32 tick)
	{
		return {u64{tick} + 1, u64{tick} << 32, ~u64{tick}};
	}

	// A fight under rollback, in which the other PC's words for ticks 0..through have arrived and each row ran with its
	// own. Boundary b confirms tick b - 2.
	void open_fight(peer_match_fixture& session, u32 through, u32 rows = 256)
	{
		auto& engine = session.engine();
		auto& match = session.match();
		engine.rows.inputs.resize(rows);
		engine.rows.extend(false);
		match.lobby.set.reset();
		match.peer.prediction.arrival_delay = 2;
		match.peer.prediction.max_prediction = 8;
		for (u32 t = 0; t < engine.rows.extent(); ++t)
		{
			engine.rows.claim_match(t) = 1;
			engine.rows.claim_tick(t).combat = state_of(t);
		}
		for (u32 t = 0; t <= through; ++t)
		{
			engine.rows.claim_sample(t).entry_seen = true;
			engine.rows.peer_remote_value.claim(t) = 0;
			engine.rows.peer_remote_arrival.claim(t) = static_cast<s32>(t);
		}
	}

	// The peer link's part of one boundary of the fight; true when the session ended at it.
	bool fight_boundary(peer_match_fixture& session, u32 index)
	{
		auto& engine = session.engine();
		auto call = session.make_boundary();
		engine.next_index = index;
		session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
		bool correction = false;
		const bool ended = tick.peer_boundary(correction);
		check(!correction, "a row that ran with the right words was corrected");
		return ended;
	}

	// The other PC reports the newest tick it confirmed and the hashes of its state there, for this PC's boundary `at`.
	void report_state(peer_match_fixture& session, u32 tick, const std::array<u64, 3>& hashes, u32 at)
	{
		peer_message::input_message m;
		m.confirmed = static_cast<s32>(tick);
		m.combat = hashes;
		m.sync.boundary = at;
		session.queue_message(m, at);
	}
	// Reports that differ for every tick from `first` to `last`, all for this PC's boundary `at`.
	void report_parted(peer_match_fixture& session, u32 first, u32 last, u32 at)
	{
		for (u32 tick = first; tick <= last; ++tick)
			report_state(session, tick, {}, at);
	}
} // namespace

PBD_TEST(PbdPeerState, EqualHashesKeepTheSet)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	open_fight(session, 60);
	check(!fight_boundary(session, 20) && peer.confirmation.confirmed == 18 && peer.confirmation.hash_checked == -1);
	report_state(session, 10, state_of(10), 21);
	check(!fight_boundary(session, 21) && peer.confirmation.hash_checked == 10 && peer.confirmation.hash_deferred == 0);
	// Lost datagrams leave ticks without a report.
	report_state(session, 15, state_of(15), 22);
	check(!fight_boundary(session, 22) && peer.confirmation.hash_checked == 15);
	// The other PC is ahead: its report waits until this PC has confirmed the tick too.
	report_state(session, 23, state_of(23), 23);
	check(!fight_boundary(session, 23) && !fight_boundary(session, 24) && peer.confirmation.confirmed == 22 && peer.confirmation.hash_checked == 15);
	check(!fight_boundary(session, 25) && peer.confirmation.hash_checked == 23 && peer.confirmation.hash_deferred == 1);
	check(peer.confirmation.segment_states.compared == 3 && peer.confirmation.segment_states.missing == 21);
	// A report overtaken by newer ones is still compared, once.
	for (u32 index : {26u, 27u})
	{
		report_state(session, 17, state_of(17), index);
		check(!fight_boundary(session, index) && peer.confirmation.hash_checked == 23);
		check(peer.confirmation.segment_states.compared == 4 && peer.confirmation.segment_states.missing == 20);
	}
	check(session.engine().active.load() && !peer.fault);
}

// The games differed for a moment, which no player sees: the set goes on.
PBD_TEST(PbdPeerState, ADifferenceThatHasPassedKeepsTheSet)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	open_fight(session, 200);
	check(!fight_boundary(session, 20));
	report_state(session, 15, state_of(15), 21);
	check(!fight_boundary(session, 21) && peer.confirmation.hash_checked == 15 && !peer.fault);
	report_state(session, 14, {}, 22);
	check(!fight_boundary(session, 22) && !peer.fault && peer.confirmation.segment_states.compared == 2);
	report_state(session, 20, {}, 23);
	check(!fight_boundary(session, 23) && !fight_boundary(session, 82) && !peer.fault, "a new difference ended the set at once");
	// A difference 60 ticks later says nothing about the ticks between until most of them have their report.
	report_state(session, 80, {}, 83);
	check(!fight_boundary(session, 83) && !peer.fault, "two differing ticks far apart ended the set");
	report_parted(session, 21, 79, 84);
	check(!fight_boundary(session, 84) && !fight_boundary(session, 146) && !peer.fault, "the set ended while an older report could still come");
	report_state(session, 144, {}, 147);
	check(fight_boundary(session, 147) && std::string_view(peer.fault) == "peer_confirmed_state_mismatch", "a lasting difference in a fight still ends the set");
}

// The reports of one poll are read in the order the datagrams came, which must not change what they decide.
PBD_TEST(PbdPeerState, TheOrderOfTheReportsInAPollDecidesNothing)
{
	for (const bool newest_first : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& peer = session.match().peer;
		const auto path = test.directory / "transport.jsonl";
		check(peer.file.open(pbd::env::to_utf8(path)));
		open_fight(session, 200);
		check(!fight_boundary(session, 20) && peer.confirmation.confirmed == 18);
		const auto report_pair = [&](u32 older, u32 newer, bool newer_equal, u32 at)
		{
			for (const bool is_newer : {newest_first, !newest_first})
				report_state(session, is_newer ? newer : older, is_newer && newer_equal ? state_of(newer) : std::array<u64, 3>{}, at);
		};
		// The older tick differs and the newer one does not: the games agree again.
		report_pair(12, 13, true, 21);
		check(!fight_boundary(session, 21) && !peer.fault, "an overtaken difference ended the set");
		check(peer.confirmation.segment_states.compared == 2 && peer.confirmation.segment_states.missing == 12);
		check(peer.confirmation.hash_checked == 13 && peer.confirmation.differences.empty());
		// Every tick from here on differs: the games have parted, from the older tick on.
		check(!fight_boundary(session, 76) && peer.confirmation.confirmed == 74);
		for (u32 i = 0; i <= 60; ++i)
			report_state(session, newest_first ? 74 - i : 14 + i, {}, 77);
		check(!fight_boundary(session, 77) && !peer.fault);
		check(peer.confirmation.segment_states.compared == 63 && peer.confirmation.segment_states.missing == 12);
		check(!fight_boundary(session, 140) && peer.confirmation.confirmed == 138);
		report_state(session, 138, {}, 141);
		check(fight_boundary(session, 141) && std::string_view(peer.fault) == "peer_confirmed_state_mismatch", "a lasting difference went on");
		check(std::string_view(engine.guard_failure.load()) == "peer_confirmed_state_mismatch");
		check(peer.confirmation.segment_states.compared == 64 && peer.confirmation.segment_states.missing == 12 + 63);
		check(peer.confirmation.hash_checked == 138);
		peer.file.drain();
		std::ifstream input(path, std::ios::binary);
		const std::string rows{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
		check(rows.find(R"("tick":14,"equal":false)") != std::string::npos, "the record names another tick");
		check(rows.find(R"("tick":12,"equal":false)") == std::string::npos && rows.find(R"("tick":74,"equal":false)") == std::string::npos);
		check(rows.find("passing_state_difference") != std::string::npos);
	}
}

// One report is compared at once and another, which waits, at the same boundary.
PBD_TEST(PbdPeerState, AWaitingReportCountsWithOneComparedAtOnce)
{
	for (const bool waiting_equal : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		open_fight(session, 60);
		check(!fight_boundary(session, 20) && peer.confirmation.confirmed == 18);
		report_state(session, 18, waiting_equal ? std::array<u64, 3>{} : state_of(18), 21);
		report_state(session, 19, waiting_equal ? state_of(19) : std::array<u64, 3>{}, 21);
		check(!fight_boundary(session, 21) && !peer.fault);
		check(peer.confirmation.differences.empty() == waiting_equal, "only a difference with no agreement after it stays open");
		check(peer.confirmation.hash_checked == 19 && peer.confirmation.hash_deferred == 1);
		check(peer.confirmation.segment_states.compared == 2 && peer.confirmation.segment_states.missing == 18);
	}
	// Two reports wait and are confirmed together.
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	open_fight(session, 60);
	check(!fight_boundary(session, 20));
	report_state(session, 19, {}, 22);
	report_state(session, 20, state_of(20), 22);
	check(!fight_boundary(session, 22) && !peer.fault && peer.confirmation.hash_deferred == 2);
	check(peer.confirmation.segment_states.compared == 2 && peer.confirmation.segment_states.missing == 19);
}

// A scene both games begin afresh leaves nothing before it to compare.
PBD_TEST(PbdPeerState, ALateReportOfAnEarlierSceneIsLeftOut)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	open_fight(session, 60);
	check(!fight_boundary(session, 20));
	peer.confirmation.segment_first = 15;
	report_state(session, 16, state_of(16), 21);
	check(!fight_boundary(session, 21));
	report_state(session, 14, {}, 22);
	check(!fight_boundary(session, 22) && !peer.fault);
}

// Character select fixes inputs up to 36 ticks ahead, and the other PC may report its state at any of them.
PBD_TEST(PbdPeerState, StatesFarAheadWaitForThisPc)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	open_fight(session, 60);
	peer.live.assigned_any = true;
	peer.live.assigned_through = 56;
	for (const u32 tick : {23u, 39u, 55u})
		report_state(session, tick, state_of(tick), 20);
	for (u32 index = 20; index <= 57; ++index)
		check(!fight_boundary(session, index));
	check(peer.confirmation.hash_checked == 55 && peer.confirmation.segment_states.compared == 3, "a later state took the place of one that still waited");
}

// The history reuses a row only once its state is settled. A PC that sends inputs and never a hash must not hold it up.
PBD_TEST(PbdPeerState, StatesThatNeverComeAreNotAwaitedForever)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	constexpr u32 wait = session_runtime::state_comparison::longest_wait;
	open_fight(session, wait + 60, wait + 100);
	check(!fight_boundary(session, wait + 1) && peer.confirmation.hash_checked == -1, "a state was given up too early");
	check(!fight_boundary(session, wait + 12) && peer.confirmation.confirmed == static_cast<s32>(wait) + 10);
	check(peer.confirmation.hash_checked == 10 && peer.confirmation.segment_states.missing == 11 && !peer.confirmation.segment_states.compared);
	check(history_retired(engine.rows, engine.written_through, true, peer) == 11, "the rows stayed held");
	// The states that do come are still compared.
	report_state(session, wait, state_of(wait), wait + 13);
	check(!fight_boundary(session, wait + 13) && peer.confirmation.hash_checked == static_cast<s32>(wait) && !peer.fault);
}

// Every confirmed tick with something to compare is counted: as compared, or as gone by without the other PC's report.
PBD_TEST(PbdPeerState, MissingStatesAreCounted)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	open_fight(session, 60);
	// Ticks 0..9 are menu ticks, whose state differs between two installs and is not compared.
	for (u32 t = 0; t < 10; ++t)
		engine.rows.claim_match(t) = 0;
	check(!fight_boundary(session, 20) && peer.confirmation.confirmed == 18);
	report_state(session, 5, state_of(5), 21);
	check(!fight_boundary(session, 21) && peer.confirmation.hash_checked == 5);
	check(!peer.confirmation.segment_states.compared && !peer.confirmation.segment_states.missing, "a menu tick counts");
	report_state(session, 12, state_of(12), 22);
	report_state(session, 13, state_of(13), 22);
	check(!fight_boundary(session, 22) && peer.confirmation.segment_states.compared == 2 && peer.confirmation.segment_states.missing == 2);
	// A report that waited for this PC counts like any other.
	report_state(session, 24, state_of(24), 23);
	for (u32 index = 23; index <= 26; ++index)
		check(!fight_boundary(session, index));
	check(peer.confirmation.hash_checked == 24 && peer.confirmation.segment_states.compared == 3 && peer.confirmation.segment_states.missing == 2 + 10);
	auto call = session.make_boundary();
	auto ended = call.peer().states().end_segment(30);
	check(ended.compared == 3 && ended.missing == 12 + 5, "the segment's last ticks were left out");
	// The barrier takes everything before the next segment as settled.
	peer.confirmation.hash_checked = 29;
	for (u32 index = 32; index <= 40; ++index)
		check(!fight_boundary(session, index));
	ended = call.peer().states().end_segment(41);
	check(ended.compared == 0 && ended.missing == 11, "a segment without one report looks compared");
	check(peer.confirmation.session_states.compared == 3 && peer.confirmation.session_states.missing == 28);
}

// One bit of one region differs and goes on differing, first in a report for a tick this PC has confirmed or for one it
// confirms two boundaries later.
PBD_TEST(PbdPeerState, DifferingHashesEndTheSet)
{
	for (const bool ahead : {false, true})
		for (const u32 region : {0u, 1u, 2u})
		{
			lobby_test_state::sample_document test;
			peer_match_fixture session(test.directory);
			auto& engine = session.engine();
			auto& peer = session.match().peer;
			open_fight(session, 200);
			check(!fight_boundary(session, 20) && peer.confirmation.confirmed == 18);
			const u32 tick = ahead ? 21 : 18;
			auto hashes = state_of(tick);
			hashes[region] ^= 1;
			report_state(session, tick, hashes, 21);
			if (ahead)
				check(!fight_boundary(session, 21) && !fight_boundary(session, 22), "a report ended the set before its tick was confirmed here");
			check(engine.active.load() && !peer.fault);
			check(!fight_boundary(session, ahead ? 23 : 21) && !peer.fault, "one differing tick ended the set");
			const u32 later = tick + 60, decided = later + 64, last = decided + 3;
			const auto still_differs = [&](u32 at_tick, u32 at)
			{
				auto held = state_of(at_tick);
				held[region] ^= 1;
				report_state(session, at_tick, held, at);
			};
			check(!fight_boundary(session, later + 2));
			for (u32 between = tick + 1; between <= later; ++between)
				still_differs(between, later + 3);
			check(!fight_boundary(session, later + 3) && !fight_boundary(session, decided + 2) && !peer.fault);
			still_differs(decided, last);
			check(fight_boundary(session, last), "the games differ and the set went on");
			check(!engine.active.load() && engine.reason.load() == session_runtime::guard_failed);
			check(std::string_view(engine.guard_failure.load()) == "peer_confirmed_state_mismatch");
			check(std::string_view(engine.rows.sample_at(last).failure) == "peer_confirmed_state_mismatch");
			check(peer.confirmation.hash_checked == static_cast<s32>(decided));
		}
}

// The other PC stalls and then takes a catch-up frame while this PC runs on. The ticks it has not sent yet keep
// the prediction from its last word however far this PC runs past them, and the word it then sends is the one run.
PBD_TEST(PbdPeerState, AWordTheOtherPcHasNotSentIsPredictedUntilItArrives)
{
	// A press held across the other PC's stall, and a press that begins while it is behind.
	for (const auto& [before, after] : {std::pair<u16, u16>{0x2000, 0x2000}, std::pair<u16, u16>{0, 0x2000}})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& playback = session.playback();
		engine.rows.inputs.resize(256);
		engine.rows.extend(playback.match_replay.requested);
		match.peer.role = 1;
		match.peer.prediction.arrival_delay = 2;
		for (u32 t = 0; t < 64; ++t)
			engine.rows.claim_match(t) = 1;
		constexpr u32 sent_through = 40, now = 46;
		const u32 confirmable = now + 1 - match.peer.prediction.arrival_delay;
		// Each word is stored as the receive path stores its first arrival.
		const auto arrive = [&](u32 t, u16 word, u32 boundary)
		{
			check(engine.rows.peer_remote_arrival[t] < 0, "a word arrived twice");
			engine.rows.peer_remote_value.claim(t) = word;
			engine.rows.peer_remote_arrival.claim(t) = static_cast<s32>(boundary);
		};
		for (u32 t = 0; t <= sent_through; ++t)
			arrive(t, before, t);
		auto call = session.make_boundary();
		check(call.readiness().first_unconfirmed(now) == sent_through + 1, "a row was confirmed without the other PC's word");
		for (u32 t = sent_through + 1; t < now; ++t)
		{
			check(!call.readiness().usable(t, now), "a word the other PC has not sent counted as received");
			check(call.readiness().remote_word(t, now) == before, "an unsent word ran as neutral instead of the prediction");
		}
		for (u32 t = sent_through + 1; t < now; ++t)
			arrive(t, after, now);
		check(call.readiness().first_unconfirmed(now) == confirmable, "the words that arrived were not confirmed");
		for (u32 t = sent_through + 1; t < now; ++t)
			check(call.readiness().remote_word(t, now) == after, "this PC ran a different word from the one the other PC sent");
	}
}

// Another thread of the game is at an exclusive store, as the holder of a guest lock may be. The store waits for the main
// thread's share of the memory lock, and the correction's wait for the guest's locks lets it through.
PBD_TEST(PbdPeerState, TheWaitForGuestLocksLetsAStoreThrough)
{
	no_kernel_objects objects;
	lobby_test_state::sample_document test;
	round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	constexpr u32 index = 20;
	std::atomic<bool> stored{false};
	std::jthread other;
	const running_ppu guest{*session.owner};
	other = std::jthread([&stored]
		{
			const auto range = vm::alloc_range_lock();
			{
				const vm::writer_lock store(0x10081000, range);
				stored = true;
			}
			vm::free_range_lock(range);
		});
	const auto until = session_clock::now() + std::chrono::seconds(2);
	while (!vm::g_range_lock_bits[1] && session_clock::now() < until)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	check(vm::g_range_lock_bits[1] && !stored, "the store did not wait for the main thread");
	engine.rows.inputs.resize(64);
	engine.rows.extend(false);
	auto call = session.make_boundary();
	session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
	session_runtime::correction_steps{tick.this_tick(), false}.wait_locks();
	check(stored.load(), "the wait for the guest's locks held up the thread that could free them");
	check(guest.has_share(), "the restore would run without the game's share of the memory lock");
	// The game's kernel mutex is missing here, so the wait ran out.
	check(!engine.correction.locks.free && engine.correction.locks.forced);
}

// The other PC's word for a tick comes after three rows ran with the word before it. The boundary that learns it takes
// the game back to the first of them: the pages every checkpoint copies, the pages a tick saved before its first
// store there, and the registers. Guest locks that stay busy do not stop it, and their words are left alone.
PBD_TEST(PbdPeerState, ALateWordTakesTheGameBack)
{
	no_kernel_objects objects;
	lobby_test_state::sample_document test;
	round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	constexpr u32 index = 20, wrong = 17;
	constexpr u32 fighter = 0x10081000, lock_word = fighter + 0x100, reaction = 0x10091000, effect = 0x10092000;
	open_fight(session, wrong - 1);
	engine.correction.enabled = true;
	auto& checkpoint = engine.checkpoint;
	checkpoint.pages.start({fighter}, 0);
	const auto& pages = checkpoint.pages.addresses();
	checkpoint.memory.build(pages, {{lock_word, lock_word + 4}});
	checkpoint.ring.resize(8);
	engine.writes.prepare(checkpoint.ring, pages, 4);
	for (const u32 address : {fighter, lock_word, reaction, effect})
		vm::write32(address, 100);
	for (u32 t = wrong; t < index; ++t)
	{
		engine.rows.claim_sample(t).entry_seen = true;
		auto& entry = checkpoint.ring[t % checkpoint.ring.size()];
		entry.valid = true;
		entry.index = t;
		entry.counter = 1000 + t;
		entry.carried.previous_held = {t, t + 1};
		check(session_runtime::read_pages(pages, entry.pages));
		session.owner->gpr[3] = t;
		entry.context = session_runtime::read_context(*session.owner);
		// The tick's own stores, each page saved before the first of them.
		engine.writes.save_page(entry, session.owner.get(), reaction);
		vm::write32(fighter, t);
		vm::write32(lock_word, t);
		vm::write32(reaction, t);
		if (t == wrong + 1)
		{
			engine.writes.save_page(entry, session.owner.get(), effect);
			vm::write32(effect, t);
		}
	}
	session.owner->gpr[3] = index;

	constexpr u16 punch = 0x0010;
	peer_message::input_message late;
	late.sync.boundary = index;
	for (u32 t = wrong; t <= index; ++t)
		late.inputs[late.count++] = {t, punch};
	session.queue_message(late, index);
	auto call = session.make_boundary();
	engine.next_index = index;
	check(engine.correction.open_journal(test.directory));
	session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
	check(tick.correction(), "the boundary ran on with a wrong word behind it");
	check(engine.active.load() && !match.peer.fault);
	const auto unread = engine.correction.locks.busy.items();
	check(!unread.empty() && unread.back() == std::array<u32, 3>{session_runtime::draw_signal_mutex_id, 0, 0},
		"the correction does not say that the game's kernel mutex is missing");
	check(match.peer.prediction.corrections == 1 && engine.correction.window.at() == index && engine.correction.window.depth() == index - wrong);
	check(vm::read32(fighter) == 100u && vm::read32(reaction) == 100u && vm::read32(effect) == 100u, "a page kept the wrong rows' stores");
	check(vm::read32(lock_word) == index - 1, "the restore wrote a guest lock");
	engine.correction.file.close();
	const auto journal = json::read_text(test.directory / "tick-correction.jsonl").value.value_or("");
	check(journal.find(R"("undo_pages_applied":2,)") != journal.npos && journal.find(R"("readback_ok":true,"readback_differing_bytes":0,)") != journal.npos &&
			  journal.find(R"("readback_checked":true,)") != journal.npos,
		"the correction's row does not say what the restore did");
	check(session.owner->gpr[3] == wrong && engine.carried.previous_held == std::array<u32, 2>{wrong, wrong + 1});
	// The first wrong row runs again from its start, now with the word the other PC sent. The rows before it are final.
	check(engine.reexecution.active() && engine.reexecution.index() == wrong && engine.stage == 1);
	const auto& again = engine.rows.sample_at(wrong);
	check(again.entry_seen && again.before_read && again.before_counter == 1000 + wrong && !again.completed);
	check(call.readiness().remote_word(wrong, index) == punch && engine.rows.published.load() == wrong);
}
