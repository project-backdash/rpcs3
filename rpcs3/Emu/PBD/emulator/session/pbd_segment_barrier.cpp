#include "stdafx.h"
#include "Emu/PBD/core/peer/pbd_peer_inputs.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"
#include "Emu/PBD/core/session/pbd_stage_sync.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Utilities/JIT.h"
#include "Emu/system_config.h"
#include "util/sysinfo.hpp"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"

bool pbd::session_runtime::segment_agreement::barrier(const match_pass& view)
{
	if (!engine.session.enabled)
		return false;
	std::array<be_t<u32>, 2> scene_at{};
	// The live pass takes both selectors once, before assigning inputs. Only a correction samples its restored scene.
	if (!pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene_at))
	{
		end_at_guard("entry_scene_mismatch");
		return true;
	}
	const std::array<u32, 2> now_scene{u32{scene_at[0]}, u32{scene_at[1]}};

	const bool change = engine.session.segments.last_scene_valid && now_scene[0] != engine.session.segments.last_scene[0] &&
	                    !(pbd::supported_game::battle_scene(now_scene[0]) && pbd::supported_game::battle_scene(engine.session.segments.last_scene[0]));
	engine.session.segments.last_scene = now_scene;
	engine.session.segments.last_scene_valid = true;
	if (change && !match.peer.enabled && !profiles().write_custom_looks(engine.next_index, now_scene[0]))
	{
		end_at_guard("custom_catalogue_rejected");
		return true;
	}
	// A saved replay's players in the game's records, so names, ranks and PLAYER DATA show as recorded. Display
	// only; rewritten after a scrub.
	if (!match.lobby.channel && engine.direct_match.enabled() && !engine.direct_match.live_inputs())
	{
		const auto& recorded = engine.direct_match.player_names();
		const auto ranks = engine.direct_match.player_ranks();
		profiles().store_game_profiles({recorded[0], recorded[1]}, profiles().with_kept_promotions(ranks));
		profiles().store_game_records(engine.direct_match.player_records());
		if (pbd::rank_screens::enabled() && pbd::rank_stakes::values_may_change(now_scene[0]))
			pbd::rank_screens::arm(engine.direct_match.rank_screens().value_or(pbd::rank_stakes::game_values{}), ranks);
	}
	if (change && !match.peer.enabled && (!engine.direct_match.enabled() || engine.direct_match.live_inputs()) && replay_segment_change(now_scene))
		return true;
	if (change && match.peer.enabled && peer_segment_change(now_scene))
		return true;
	// Publish after the shared barrier resolved the actual picks, so the first VS frame already has their plates.
	lobby().publish_set_notices(now_scene[0], view);
	lobby().publish_vs_cards(now_scene[0]);
	return false;
}

bool pbd::session_runtime::segment_agreement::replay_segment_change(const std::array<u32, 2>& now_scene)
{
	// Single-instance session replay: the segment starts here, no alignment; the same menu sync as the barrier.
	const u32 k = engine.next_index;
	engine.session.segments.prev_index = engine.session.segments.index;
	engine.session.segments.prev_scene = engine.session.segments.scene;
	engine.session.segments.number++;
	engine.session.segments.index = k;
	engine.session.segments.scene = now_scene[0];
	const u32 n = engine.session.segments.number;
	const auto counter = replay_counters.find(n);
	if (counter != replay_counters.end())
	{
		be_t<u32> word = counter->second;
		if (!pbd::guest_memory::access(pbd::supported_game::frame_counter, &word, sizeof(word), true))
			pbd_session_log.error("Session: the frame counter could not be set at segment %u.", n);
	}
	// With no other PC to compare the segment digest, a scene that could not be set ends the replay here.
	if (!reseed_menu_scene(n, now_scene[0]))
	{
		if (!match.peer.fault)
			match.peer.fault = "character_rule_panel_sync";
		end_at_guard(match.peer.fault);
		engine.release_callback();
		return true;
	}
	if (engine.session.seed_set)
		take_segment_digest(n);
	pbd::fn_hook::current_segment.store(n);
	if (engine.session.gate.enabled && (now_scene[0] == pbd::supported_game::scene::pre_battle_load || now_scene[0] == pbd::supported_game::scene::pre_vs_load))
		pbd::fn_hook::gate_ready_tick.store(0);
	pbd_session_log.notice("Session (one PC): segment %u starts at boundary %u in scene %u (counter %s)", n, k, now_scene[0],
		counter != replay_counters.end() ? "synced from the replay file" : "not synced");
	confirmed().replay_segment(k);
	return false;
}

bool pbd::session_runtime::segment_agreement::peer_segment_change(const std::array<u32, 2>& now_scene)
{
	const u32 k = engine.next_index;
	const u32 n = engine.session.segments.number + 1;
	const bool announced = prepare_peer_segment(k, now_scene[0]);
	const auto start = wait_peer_segment(n, k, session_clock::now(), announced ? std::nullopt : std::optional{now_scene[0]});
	if (!start)
		return true;
	const u32 target = start->boundary;
	// A battle is gated at each round's result screen. Arming it tells the other PC, which may need this PC's ready
	// index for the load before until it too has announced this segment.
	if (engine.session.gate.enabled && pbd::supported_game::battle_scene(now_scene[0]))
		engine.session.gate.arm(n, true);
	// A longer frame would trigger the game's CPU overload monitor and prune active effects on this peer.
	engine.align_boundary(target);
	if (sync_segment_state(n, k, now_scene))
		return true;
	// Writes names, ranks and PLAYER DATA here, where both peers are aligned and nothing earlier can be re-executed,
	// and settles the Ranked stakes.
	match.lobby.look_slots[match.peer.role] = engine.session.segments.look_slot;
	match.lobby.look_slots[1 - match.peer.role] = engine.session.segments.peer.slot(n).look_slot;
	if (!profiles().write_game_profiles(target, now_scene[0], n))
	{
		end_at_guard("custom_catalogue_rejected");
		return true;
	}
	profiles().settle_rank_stakes(n);
	// Nothing before the segment's first boundary can be re-executed, awaited or hash-checked any more, on either peer.
	confirmed().publish_through(target);
	// Both segment announcements are immutable, including an abstention. The match initializer
	// runs during this load, so its recording and the subsequent options digest see the same L.
	if (now_scene[0] == pbd::supported_game::scene::pre_battle_load)
		peer().apply_delay_offer(target, engine.session.segments.delay_offer, engine.session.segments.peer.slot(n).delay_offer);
	const auto states = peer().states().end_segment(k);
	if (states.missing && !states.compared)
		pbd_session_log.warning(
			"Session: segment %u ended at boundary %u and none of its %u states was compared with the other PC's.", n - 1, k, states.missing);
	match.peer.confirmation.segment_first = target;
	match.peer.confirmation.scan_from = std::max(match.peer.confirmation.scan_from, target);
	match.peer.confirmation.confirmed = std::max<s32>(match.peer.confirmation.confirmed, static_cast<s32>(target) - 1);
	match.peer.confirmation.hash_checked = std::max(match.peer.confirmation.hash_checked, match.peer.confirmation.confirmed);
	match.peer.file.write_line([&]
		{
			return pbd::json::object_writer{}
		        .string("type", "session_barrier")
		        .integer("segment", n)
		        .integer_array("scene", now_scene)
		        .integer("local_first", k)
		        .integer("remote_first", engine.session.segments.peer.slot(n).index)
		        .integer("aligned", target)
		        .integer("jump", target - k)
		        .integer("wait_ns", start->waited_ns)
		        .integer("ended_compared", states.compared)
		        .integer("ended_missing", states.missing)
		        .line();
		});
	confirmed().replay_segment(target);
	return false;
}

bool pbd::session_runtime::segment_agreement::prepare_peer_segment(u32 k, u32 scene)
{
	// Read before the wait, because the other PC needs it to agree on the counter that both games start the segment with.
	u32 counter_now = 0;
	if (!pbd::guest_memory::read_word(pbd::supported_game::frame_counter, counter_now))
		return false;
	engine.session.segments.prev_index = engine.session.segments.index;
	engine.session.segments.prev_scene = engine.session.segments.scene;
	engine.session.segments.prev_counter = engine.session.segments.counter;
	engine.session.segments.prev_rank_stakes = engine.session.segments.rank_stakes;
	engine.session.segments.number++;
	engine.session.segments.index = k;
	engine.session.segments.scene = scene;
	engine.session.segments.counter = counter_now;
	engine.session.segments.rank_stakes = pbd::rank_screens::enabled() && match.lobby.rank_stakes ?
	                                          pbd::rank_stakes::stakes_word(*match.lobby.rank_stakes) :
	                                          0u;
	// The PLAYER DATA numbers this PC would write at this barrier, fixed here with the word it announces: a record that reaches
	// the set during the wait shows from the next barrier on (write_game_profiles).
	engine.session.segments.prev_records = engine.session.segments.records;
	match.lobby.records_plan = profiles().shown_game_records();
	match.lobby.ranks_plan = profiles().shown_game_ranks();
	engine.session.segments.records = pbd::game_profile::profiles_word(match.lobby.records_plan, match.lobby.ranks_plan);
	if (!match.lobby.channel && match.lobby.friend_plates)
	{
		match.lobby.friend_plan = profiles().shown_friend_plates();
		engine.session.segments.records = pbd::player_plates::word(match.lobby.friend_plan);
	}
	engine.session.segments.prev_look_slot = engine.session.segments.look_slot;
	engine.session.segments.look_slot = match.lobby.look_slot_own;
	auto& segments = engine.session.segments;
	segments.prev_delay_offer = segments.delay_offer;
	match.peer.delay.round = {};
	segments.delay_offer = scene == pbd::supported_game::scene::pre_battle_load ? peer().delay_offer(true) : pbd::set_delay::offer{};
	const u32 n = engine.session.segments.number;
	pbd::fn_hook::current_segment.store(n);
	// A repick's VS loader runs after its select, as in any in-game continuation: only a straight load is gated.
	if (engine.session.gate.enabled &&
		(scene == pbd::supported_game::scene::pre_battle_load || scene == pbd::supported_game::scene::pre_vs_load ||
			(scene == pbd::supported_game::scene::mode_init && match.lobby.rematch.straight_to_vs())))
	{
		// A gated screen starts: nothing of it has been tested yet (the function callback reports its first ready index from now on).
		engine.session.gate.arm(n, false);
		pbd::fn_hook::gate_ready_tick.store(0);
	}

	return true;
}

void pbd::session_runtime::segment_agreement::report_arrived_rows(u32 end, u32 k)
{
	const u32 arrived = std::min(end, k > 0 ? k - 1 : 0);
	if (arrived <= match.peer.confirmation.scan_from)
		return;
	match.peer.confirmation.scan_from = arrived;
	match.peer.confirmation.confirmed = static_cast<s32>(arrived) - 1;
	peer().states().take_waiting(k, match.peer.confirmation.confirmed);
}

std::optional<u32> pbd::session_runtime::segment_agreement::peer_segment_ready(u32 n, u32 k)
{
	const u32 confirmed = readiness().first_unconfirmed(k);
	const auto first_mispredicted = [&](u32 end)
	{
		return readiness().first_mispredicted(end, k, [this](u32 t)
			{
				return keep_neutral_word(engine.rows, engine.session, match.peer.role, t);
			},
			confirmed);
	};
	if (!engine.session.segments.peer.known(n))
	{
		report_arrived_rows(std::min(first_mispredicted(k), confirmed), k);
		return std::nullopt;
	}
	const auto& other = engine.session.segments.peer.slot(n);
	if (other.scene != engine.session.segments.scene)
	{
		match.peer.fault = "session_segment_mismatch";
		return std::nullopt;
	}
	// Both PCs ran the boundary that the segment before started at, so the other one starts this segment after it. A jump to
	// its start must fit in half the history ring. Anything else is refused here, never clamped.
	const u32 started_before = std::max(engine.session.segments.prev_index, engine.session.segments.peer.slot(n - 1).index);
	if (other.index <= started_before || std::uint64_t{other.index} > std::uint64_t{k} + max_updates / 2)
	{
		match.peer.fault = "session_segment_index_invalid";
		return std::nullopt;
	}
	// Both frame counters move one a boundary, so they are no further apart than that. The larger one goes into both games.
	if (std::uint64_t{other.counter} > std::uint64_t{engine.session.segments.counter} + max_updates / 2)
	{
		match.peer.fault = "session_segment_counter_invalid";
		return std::nullopt;
	}
	// A segment edge is announced from confirmed execution only, comparing only frames before the other peer's exit
	// from the previous segment.
	const u32 check_end = std::min(k, other.index);
	const auto start = peer_inputs::barrier(k, other.index, confirmed, first_mispredicted(check_end), match.peer.fault);
	if (match.peer.fault)
		return std::nullopt;
	if (!start)
	{
		report_arrived_rows(confirmed, k);
		return std::nullopt;
	}
	// The other PC's reports of the ended segment that wait here have their last chance: nothing before the new one is
	// compared any more. Ticks from `check_end` on ran on one PC only.
	peer().states().take_waiting(k, static_cast<s32>(check_end) - 1);
	return start;
}

std::optional<pbd::session_runtime::segment_start> pbd::session_runtime::segment_agreement::wait_peer_segment(u32 n, u32 k, session_clock::time_point from,
	std::optional<u32> pending_scene, agreement_clock now)
{
	std::optional<u32> boundary;
	agreement_wait waiting{*this, k > 0 ? k - 1 : 0, from, now};
	const auto ready = [&]
	{
		if (pending_scene)
		{
			// Wait on the previous segment while the counter is unavailable. No part of the new
			// announcement, including delay proposals, can escape with an invented counter.
			waiting.away.reset();
			const bool prepared = prepare_peer_segment(k, *pending_scene);
			waiting.away.emplace(ppu);
			if (!prepared)
				return false;
			pending_scene.reset();
			waiting.send();
		}
		boundary = peer_segment_ready(n, k);
		return boundary.has_value();
	};
	const auto final_check = [&]
	{
		const bool settled = ready();
		if (pending_scene)
			match.peer.fault = "sync_frame_counter_read_failed";
		return settled;
	};
	for (;;)
	{
		waiting.poll();
		if (match.peer.fault)
			break;
		if (ready() || match.peer.fault)
			break;
		// The other PC may have gone on while its words for a loading scene here are still missing: it resends those.
		if (engine.session.segments.peer_newest > n && !engine.session.segments.peer.known(n))
		{
			match.peer.fault = "session_segment_lost";
			break;
		}
		if (waiting.emulation_stopping() || waiting.left())
			break;
		waiting.resend();
		if (waiting.expired(peer_recovery::scene_barrier, "session_barrier_timeout", final_check) || waiting.stop_seen())
			break;
		// An end asked for in game (the Start + Select hold) just before this wait ends it the same way.
		if (engine.session.pending_end != collecting)
		{
			waiting.end(agreement_wait::ending::stopped);
			break;
		}
		// The lobby may end the set meanwhile, as when the other PC refused its game: that PC never reaches this barrier, and
		// without the ending this wait would last until the stop file or the barrier's timeout.
		if (waiting.lobby_ended())
		{
			pbd_session_log.warning("Lobby set ended at session barrier %u (lobby_set_ended): the other PC is no longer awaited.", n);
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	// The scene that ended is over, so whatever differed in it, read at once or after a wait, keeps no one from going on.
	peer().states().let_pass();
	waiting.send(); // the other peer may be the one waiting
	const u64 waited = std::chrono::duration_cast<std::chrono::nanoseconds>(now() - waiting.from).count();
	if (waiting.close("session barrier", n, k))
		return std::nullopt;
	if (match.peer.fault)
	{
		pbd_session_log.error("Guard '%s' failed at session barrier %u (boundary %u).", match.peer.fault, n, k);
		end_at_guard(match.peer.fault);
		return std::nullopt;
	}
	if (*boundary >= engine.rows.extent())
	{
		finish(update_limit);
		return std::nullopt;
	}
	return segment_start{*boundary, waited};
}

// Sets both random-panel characters in the select from the session seed and segment. True when both words were written.
bool pbd::session_runtime::segment_agreement::sync_random_panel(u32 segment_n)
{
	// The value is a character index 0..0x22; the roulette skips locked or unavailable characters at its next step, exactly
	// as it does for the stock rand() % N draw, so no availability test is needed here.
	u32 scene_word = 0;
	if (!pbd::guest_memory::read_word(pbd::supported_game::scene_address, scene_word) || scene_word != pbd::supported_game::scene::character_select)
		return false;
	const u32 base = engine.session.seed ^ (segment_n * 0x9e3779b1u) ^ 0x52414e44u;
	const u32 chosen0 = base % 0x23u, chosen1 = (base >> 7) % 0x23u;
	be_t<u32> w0 = chosen0, w1 = chosen1;
	constexpr u32 left_random_panel = game_address::select_record(0) + game_address::select_random_panel;
	constexpr u32 right_random_panel = game_address::select_record(1) + game_address::select_random_panel;
	const bool ok = pbd::guest_memory::access(left_random_panel, &w0, sizeof(w0), true) && pbd::guest_memory::access(right_random_panel, &w1, sizeof(w1), true);
	if (ok && !pbd::character_rule::normalize(ppu, engine.generation))
	{
		match.peer.fault = "character_rule_unverified";
		return false;
	}
	if (ok)
		engine.session.random_panel_syncs++;
	if (ok)
		pbd_session_log.notice("Session: random-panel sync at segment %u: characters %u / %u (ok)", segment_n, chosen0, chosen1);
	else
		pbd_session_log.warning("Session: random-panel sync at segment %u: characters %u / %u (FAILED)", segment_n, chosen0, chosen1);
	return ok;
}

// Adds the words of the select, the stage, the frame counter and the generator, which both games must share. False when
// one could not be read.
static bool add_segment_words(pbd::fnv1a32& digest, u32 r13)
{
	namespace game_address = pbd::game_address;
	for (const u32 address : {
			 game_address::selected_rows[0],
			 game_address::selected_rows[1],
			 game_address::select_record(0),
			 game_address::select_record(0) + game_address::select_random_panel,
			 game_address::select_record(1),
			 game_address::select_record(1) + game_address::select_random_panel,
			 pbd::supported_game::stage_address,
			 pbd::supported_game::frame_counter,
			 game_address::character_unlocks,
			 r13 - pbd::supported_game::random_tls::seed_before_r13,
		 })
	{
		u32 word = 0;
		if (!pbd::guest_memory::read_word(address, word))
			return false;
		digest.add_word(word);
	}
	return true;
}

// Compare what each checkpoint took from its PC's save and the CPU target used by both translators.
// jit_compiler::cpu honors an explicit setting ahead of the supported title's AVX2/FMA3 baseline.
static std::optional<u32> read_start_state(u32 segment)
{
	const auto setup = pbd::setup_digest::digest([](u32 address, std::span<u8> bytes)
		{
			return pbd::guest_memory::access(address, bytes.data(), static_cast<u32>(bytes.size()), false);
		});
#ifdef LLVM_AVAILABLE
	const std::string target = jit_compiler::cpu(g_cfg.core.llvm_cpu.to_string());
#else
	const std::string target = "none";
#endif
	pbd_session_log.notice("Session: setup digest at the start: segment %08x, save %08x, records %08x / %08x, code target %s%s", segment, setup.save,
		setup.record0, setup.record1, target, setup.complete ? "" : " (incomplete: guest memory unreadable)");
	return pbd::setup_digest::start_state(segment, setup, target);
}

// The segment state digest, taken after a segment's syncs and sent in every datagram. If the other peer's for the same
// segment is already here, the two are compared at once; otherwise its message does that when it arrives. A state that
// could not be read in full says nothing about the two games, so no digest of it is taken and the result is false.
bool pbd::session_runtime::segment_agreement::take_segment_digest(u32 segment_n)
{
	pbd::fnv1a32 digest;
	if (!add_segment_words(digest, static_cast<u32>(ppu.gpr[13])))
		return false;
	if (pbd::character_rule::banned(engine.generation))
		digest.add_word(pbd::character_rule::ban_word);
	u32 state = digest.value();
	if (segment_n == 0)
	{
		const auto start = read_start_state(state);
		if (!start)
		{
			// No peer should compare the placeholders from an incomplete read, even in a last send.
			if (match.peer.enabled)
			{
				pbd_session_log.error("Session: this PC's setup could not be read in full, so the session cannot start.");
				match.peer.fault = pbd::setup_digest::setup_unreadable_guard;
			}
			return false;
		}
		state = *start;
	}
	auto& digests = engine.session.digests;
	digests.segment.take(segment_n + 1, state);
	if (!match.peer.enabled)
		return true;
	match.peer.file.write_line([&]
		{
			return pbd::transport_rows::segment_digest(segment_n, engine.next_index, state, match.peer.session, match.peer.role,
				segment_n == 0 ? utils::get_cpu_brand() : std::string());
		});
	if (digests.segment.differs())
	{
		pbd_session_log.error("Session: segment %u state digest %08x differs from the other peer's %08x (their message came first).", segment_n, state,
			digests.segment.peer_value());
		match.peer.fault = digests.mismatch();
	}
	return true;
}

bool pbd::session_runtime::segment_agreement::seed_generator(u32 seed, bool required)
{
	const u32 r13 = static_cast<u32>(ppu.gpr[13]);
	const u32 word_at = r13 - pbd::supported_game::random_tls::seed_before_r13;
	const u32 flag_at = r13 + pbd::supported_game::random_tls::flag_after_r13;
	be_t<u32> word = seed;
	u8 flag = 0;
	// The two stores can fail independently. Give a pending mapping change a turn, then repeat
	// both stores before the guest can draw from the old table. The digest covers only the seed.
	for (unsigned attempt = 0; attempt < 2; ++attempt)
	{
		if (attempt)
			pbd::yield_unlocked(ppu);
		if (pbd::guest_memory::access(word_at, &word, sizeof(word), true) && pbd::guest_memory::access(flag_at, &flag, 1, true))
			return true;
	}
	if (pbd::guest_memory::read<u32>(word_at) == seed && pbd::guest_memory::byte(flag_at) == 0)
		return true;
	if (required)
		match.peer.fault = "session_generator_sync";
	return false;
}

bool pbd::session_runtime::segment_agreement::reseed_menu_scene(u32 segment_n, u32 scene)
{
	if (pbd::supported_game::battle_scene(scene) || !engine.session.seed_set)
		return true;
	if (!seed_generator(pbd::stage_sync::menu_seed(engine.session.seed, segment_n), true))
	{
		pbd_session_log.error("Session: the generator could not be set at segment %u.", segment_n);
		return false;
	}
	engine.session.generator_syncs++;
	// Into character select the random-panel characters are set too (see session_state::random_panel_syncs).
	return scene != pbd::supported_game::scene::character_select || sync_random_panel(segment_n);
}

bool pbd::session_runtime::segment_agreement::sync_segment_state(u32 n, u32 k, const std::array<u32, 2>& now_scene)
{
	// Menu sync: both peers take the larger announced counter and, entering a menu scene, the same generator state.
	const u32 remote_counter = engine.session.segments.peer.slot(n).counter;
	const u32 synced = std::max(engine.session.segments.counter, remote_counter);
	be_t<u32> word = synced;
	const bool counter_set =
		synced == engine.session.segments.counter || pbd::guest_memory::access(pbd::supported_game::frame_counter, &word, sizeof(word), true);
	if (!counter_set)
		pbd_session_log.error("Session: the frame counter could not be set at segment %u.", n);
	// The digest compares the counter and panel words. A generator or rule fault ends the session
	// after recording the sync, without advertising an incomplete state.
	const auto generator_syncs = engine.session.generator_syncs;
	const bool scene_set = reseed_menu_scene(n, now_scene[0]);
	match.peer.file.write_line([&]
		{
			return pbd::json::object_writer{}
		        .string("type", "session_sync")
		        .integer("segment", n)
		        .integer("counter_local", engine.session.segments.counter)
		        .integer("counter_remote", remote_counter)
		        .integer("counter", synced)
		        .boolean("generator", engine.session.generator_syncs != generator_syncs)
		        .boolean("complete", counter_set && scene_set)
		        .line();
		});
	// The segment's state digest is taken after the syncs, so both PCs record the same one when they agree.
	if (!match.peer.fault && engine.session.seed_set && !take_segment_digest(n))
		pbd_session_log.warning("Session: segment %u state could not be read, so it is not compared.", n);
	if (match.peer.fault)
	{
		pbd_session_log.error("Guard '%s' failed at session barrier %u (boundary %u).", match.peer.fault, n, k);
		end_at_guard(match.peer.fault);
		return true;
	}
	return false;
}
