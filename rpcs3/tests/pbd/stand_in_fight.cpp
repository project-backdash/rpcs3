// The stand-in's frame loop and its other PC. As test_rsx_mm_queue.cpp does with MM.cpp, this file compiles a product
// source in place of its library object. It substitutes one thing, only while a stand-in fight lives: whether the original
// stages are open. They are opened in the game's own save, which this game does not have.
#include "stdafx.h"
#include "stand_in_fight.h"

// Before the substitution: every header of that source.
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/rollback/pbd_rewind_ranges.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/match/pbd_stage_rule_native.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/PBD/emulator/rollback/pbd_undo_capture.h"
#include "Emu/Cell/PPUThread.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

namespace
{
	std::atomic<u32> fights{0};
} // namespace

#define applied product_applied
#define apply product_apply
#include "Emu/PBD/emulator/match/pbd_stage_rule_native.cpp"
#undef applied
#undef apply

bool pbd::stage_rule::applied(u64 generation) noexcept
{
	return fights.load() || product_applied(generation);
}

const char* pbd::stage_rule::apply(ppu_thread& owner, u64 generation) noexcept
{
	return product_apply(owner, generation);
}

namespace pbd::test
{
	using namespace session_runtime;

	namespace
	{
		// The main thread's stack and storage pointers in the frame loop.
		constexpr u32 stack = 0xd0010000, input_stack = stack - 0x110;
		constexpr u32 storage = stand_in_fight::random_seed + supported_game::random_tls::seed_before_r13;
		constexpr u32 first_input = 100, first_battle_input = 100;
	} // namespace

	stand_in_fight::stand_in_fight(setup settings)
		: m_settings(std::move(settings)), m_sent(m_settings.words[0].size()), m_saved_undo(g_pbd_tick_undo_enabled.load()), session(m_document.directory)
	{
		prepare_game();
		prepare_session();
		fights++;
	}

	stand_in_fight::~stand_in_fight()
	{
		engine().writes.release();
		g_pbd_tick_undo_enabled.store(m_saved_undo);
		fights--;
	}

	bool same_row(const trace_snapshot& a, const trace_snapshot& b)
	{
		const auto same_port = [&](u32 port)
		{
			const auto &left = a.row.ports[port], &right = b.row.ports[port];
			return a.row.raw[port] == b.row.raw[port] && left.injected_r3 == right.injected_r3 && left.latched == right.latched;
		};
		return a.index == b.index && a.in_match == b.in_match && a.row.completed && b.row.completed && same_port(0) && same_port(1) &&
		       a.row.before_counter == b.row.before_counter && a.row.after_counter == b.row.after_counter &&
		       a.tick.combat == b.tick.combat && a.tick.generator_digest == b.tick.generator_digest && a.tick.battle_counters == b.tick.battle_counters &&
		       a.tick.fight == b.tick.fight && a.tick.fight_count == b.tick.fight_count && a.tick.lockstep == b.tick.lockstep &&
		       a.tick.round_reset == b.tick.round_reset && a.tick.battle_time == b.tick.battle_time && a.tick.frame_start == b.tick.frame_start;
	}

	void stand_in_fight::prepare_game()
	{
		vm::write32(supported_game::scene_address, supported_game::scene::round_play);
		vm::write32(supported_game::subscene_address, supported_game::scene::nothing_pending);
		vm::write32(game_address::input_counter, first_input);
		vm::write32(game_address::battle_consumer_counter, first_battle_input);
		vm::write32(game_address::round_timer, m_settings.fight_ticks);
		for (u32 port = 0; port < 2; ++port)
			for (u32 bit = 4; bit < 16; ++bit)
				vm::write16(game_address::controller_mappings + 32 * port + 2 * bit, static_cast<u16>(1u << bit));
		thread().gpr[13] = storage;
	}

	void stand_in_fight::prepare_session()
	{
		auto& engine = this->engine();
		auto& match = session.match();
		// Each callback enters by itself, and the set's own start is over.
		engine.callback.release();
		match.lobby.set.reset();
		match.lobby.channel.reset();
		engine.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		engine.session.start_synced = true;
		engine.round_lifecycle = true;
		engine.start.input_counter = first_input;
		engine.start.battle_counter = first_battle_input;
		engine.trace = std::make_unique<trace_buffer>();
		// The clock's place in the game's code is checked in the real game only.
		engine.battle_clock.enable(2, 79'800'000);
		engine.battle_clock.start_at(1'000'000);
		engine.battle_clock.code_checked();

		auto& peer = match.peer;
		peer.role = m_settings.role;
		peer.prediction.use_arrived = true;
		peer.prediction.arrival_delay = predicted_after_fight;
		peer.delay.input_delay = m_settings.delay;
		peer.window_begin = first_predicted;
		peer.prediction.max_prediction = max_prediction;
		const auto& own = m_settings.words[peer.role];
		engine.rows.inputs.assign(own.size(), {});
		for (u32 t = 0; t < own.size(); ++t)
			(peer.role ? engine.rows.inputs[t].p2 : engine.rows.inputs[t].p1) = own[t];
		engine.rows.extend(false);

		engine.correction.enabled = true;
		auto& checkpoint = engine.checkpoint;
		checkpoint.tick = true;
		checkpoint.pages.start({0x1008e000, 0x1008f000, 0x10090000, 0x10091000, 0x10099000, 0x104cc000, 0x1074f000}, 0);
		const auto& exclusions = game_address::checkpoint_exclusions;
		checkpoint.memory.build(checkpoint.pages.addresses(), {exclusions.begin(), exclusions.end()});
		checkpoint.ring.resize(max_prediction + 1);
		for (auto& entry : checkpoint.ring)
			entry.pages.resize(checkpoint.pages.bytes());
		session.prepare_undo_capture();
	}

	void stand_in_fight::check_alive() const
	{
		const char* const refusal = engine().guard_failure.load();
		const std::string where = "port " + std::to_string(m_settings.role) + ", tick " + std::to_string(tick());
		check(!refusal, where + ": the session refused the fight: " + (refusal ? refusal : ""));
		check(engine().active.load(), where + ": the session ended");
	}

	void stand_in_fight::store_bytes(u32 address, std::span<const u8> bytes)
	{
		for (u32 page = address >> 12; page <= (address + bytes.size() - 1) >> 12; ++page)
			if (pbd_fault_page_armed(page))
				undo_capture{engine().writes, engine().checkpoint.ring, session.playback()}.write_fault(page, &thread());
		std::memcpy(vm::base(address), bytes.data(), bytes.size());
	}

	std::vector<u8> stand_in_fight::memory() const
	{
		std::vector<u8> bytes;
		for (const u32 block : fight_memory::blocks)
			bytes.insert(bytes.end(), vm::g_sudo_addr + block, vm::g_sudo_addr + block + 0x10000);
		return bytes;
	}

	u32 stand_in_fight::tick() const
	{
		return load<u32>(supported_game::frame_counter);
	}

	// Without the battle clock the game would read the host's time, which no two runs share.
	u64 stand_in_fight::timebase(u32 pc)
	{
		return session.runtime.tick_timebase(thread(), pc, static_cast<u64>(session_clock::now().time_since_epoch().count()));
	}

	u64 stand_in_fight::time()
	{
		return timebase(supported_game::gpu_load_probe);
	}

	void stand_in_fight::play(u32 through, const battle& update)
	{
		const auto limit = session.deadline();
		while (tick() <= through)
			frame(update);
		check(!engine().correction.window.open(), "the last correction has not ended");
		if (!m_settings.write_trace)
			check(!engine().trace->dropped(), "a published row was lost");
	}

	// One pass of the frame loop. A correction at the first call puts back the memory and the registers of an earlier tick, and
	// the pass goes on from there without knowing.
	void stand_in_fight::frame(const battle& update)
	{
		auto& ppu = thread();
		const auto& window = engine().correction.window;
		if (!window.open())
		{
			fix_own_words(tick());
			deliver(tick(), false);
		}
		ppu.gpr[1] = stack;
		ppu.lr = supported_game::boundary_lr;
		call(supported_game::boundary_pc);
		if (window.open())
			deliver(window.at(), true);

		std::array<u32, 2> held{}, pressed{};
		// The pad thread never rewinds. Join at the chosen point so neither order depends on timing.
		static_assert((pad_write::address >> 12) == (game_address::held_masks >> 12));
		const auto read_pad = [&](bool first)
		{
			const auto& reader = m_settings.reader;
			if (reader && !window.open() && reader->tick == tick() && reader->first == first)
			{
				const u32 port = m_settings.role;
				u32 seen = 0;
				std::jthread writer([&]
					{
						seen = vm::read32(game_address::held_masks + 4 * port);
						vm::write32(pad_write::address, reader->value);
					});
				writer.join();
				const u32 expected = first && !tick() ? 0 : pad_bits::mapped_mask(m_settings.words[port][tick() - (first ? 1 : 0)]);
				check(seen == expected, "the pad reader ran on the wrong side of the game's store");
			}
		};
		read_pad(true);
		ppu.gpr[1] = input_stack;
		ppu.gpr[21] = game_address::controller_mappings;
		for (u32 port = 0; port < 2; ++port)
		{
			const u32 held_mask = game_address::held_masks + 4 * port, pressed_mask = game_address::input_masks + 4 * port;
			ppu.gpr[26] = ppu.gpr[30] = ppu.gpr[31] = port;
			ppu.gpr[27] = pressed_mask;
			ppu.gpr[28] = held_mask;
			// The pad's own word, which the session replaces.
			ppu.gpr[3] = 0xffff;
			ppu.lr = supported_game::input_load;
			call(supported_game::input_load);
			const u32 word = static_cast<u32>(ppu.gpr[3]);
			held[port] = pad_bits::mapped_mask(word);
			pressed[port] = held[port] & ~load<u32>(held_mask);
			store(held_mask, held[port]);
			store(pressed_mask, pressed[port]);
			ppu.gpr[25] = ppu.gpr[29] = word;
			ppu.gpr[0] = held[port];
			ppu.gpr[9] = pressed[port];
			call(supported_game::input_return);
		}
		read_pad(false);
		store(game_address::input_counter, load<u32>(game_address::input_counter) + 1);
		ppu.gpr[26] = 2;
		call(supported_game::tick_complete);
		played.push_back({tick(), window.open()});

		update(held, pressed);
		count_battle_update();
		store(supported_game::frame_counter, tick() + 1);
		store(game_address::frame_start_time, timebase(supported_game::frame_start_clock));
	}

	void stand_in_fight::call(u32 pc)
	{
		session.runtime.observe(thread(), pc);
		check_alive();
		check(engine().rows.published.load() <= m_words_through, "a row was published before the other PC's word for it had come");
		if (m_settings.write_trace)
		{
			// Read confirmed game history independently of the optional queue, even after the sink stops.
			auto& rows = engine().rows;
			for (u32 i = static_cast<u32>(published.size()); i < rows.published.load(); ++i)
				published.push_back({i, rows.sample_at(i), rows.tick_at(i), rows.match_at(i) != 0});
			engine().trace->consume(m_settings.write_trace);
			return;
		}
		engine().trace->consume([this](const trace_snapshot& row)
			{
				published.push_back(row);
				return true;
			});
	}

	// The counters that only a battle update moves. When the round's time is up the updates end, and the game starts its input
	// counter again as at every change of phase.
	void stand_in_fight::count_battle_update()
	{
		const u32 left = load<u32>(game_address::round_timer);
		if (!left)
			return;
		store(game_address::round_timer, left - 1);
		for (const u32 counter : {game_address::battle_counter, game_address::battle_consumer_counter, game_address::round_call_counter})
			store(counter, load<u32>(counter) + 1);
		if (left == 1)
			store(game_address::input_counter, u32{0});
	}

	// This PC's words are fixed by its input delay: the word of the pad read at a boundary runs `delay` ticks later.
	void stand_in_fight::fix_own_words(u32 boundary)
	{
		const auto& own = m_settings.words[m_settings.role];
		for (u32 t = boundary ? boundary + m_settings.delay : 0; t <= boundary + m_settings.delay && t < own.size(); ++t)
		{
			engine().rows.live_inputs.claim(t) = own[t];
			engine().rows.live_fixed.claim(t) = 1;
		}
	}

	void stand_in_fight::deliver(u32 boundary, bool in_correction)
	{
		peer_message::input_message message;
		message.sync.boundary = boundary;
		for (const arrival& word : m_settings.arrivals)
		{
			if (m_sent[word.tick] || word.boundary != boundary || word.in_correction != in_correction)
				continue;
			check(message.count < message.inputs.size(), "too many words for one datagram");
			message.inputs[message.count++] = {word.tick, m_settings.words[1 - m_settings.role][word.tick]};
			m_sent[word.tick] = true;
		}
		while (m_words_through < m_sent.size() && m_sent[m_words_through])
			++m_words_through;
		if (in_correction && !message.count)
			return;
		if (m_settings.reported && boundary && boundary <= m_settings.reported->size())
		{
			message.confirmed = static_cast<s32>(boundary) - 1;
			message.combat = (*m_settings.reported)[boundary - 1].tick.combat;
		}
		session.queue_message(message, boundary);
	}
} // namespace pbd::test
