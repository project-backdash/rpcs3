#include "pbd_test.h"
#include "failing_allocations.h"
#include "Emu/PBD/core/display/pbd_match_indicator_layout.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

#include <map>
#include <vector>
#include "Emu/PBD/core/match/pbd_match_indicators.h"
#include "Emu/PBD/core/match/pbd_match_readings.h"

namespace
{
	namespace hud = pbd::match_indicators;
	using hud::u32;
	using hud::frames::contact;
	using hud::frames::readiness_reading;
	using pbd::test::check;

	// A fighter who is free again on `frame`, without an escape before it.
	readiness_reading ready_on(u32 frame)
	{
		readiness_reading reading;
		reading.free = frame;
		return reading;
	}

	struct fight
	{
		hud::feed rows;
		hud::sample state{99, {200u << 16, 200u << 16}, pbd::supported_game::scene::round_play, pbd::supported_game::battle_phase::fight};
		u32 index = 0;
		fight()
		{
			rows.boundary(0, 0, state);
		}
		hud::picture advance(u32 published = ~0u)
		{
			++state.now;
			return rows.boundary(++index, published, state);
		}
		void until(u32 frame)
		{
			while (state.now < frame)
				advance();
		}
		void commit(unsigned side, u32 move, u32 free = 40, bool holding = false)
		{
			rows.events()->apply({side, state.now + 1, hud::move{move, 1, 1, holding, 0, 0, true, false, 15, 16, 40, ready_on(free)}});
		}
		void hit(unsigned side, u32 damage, bool counter = false, bool guard = false, bool juggle = false)
		{
			hud::strike strike;
			strike.kind = contact::hit;
			strike.attack = 130;
			strike.level = 0x217;
			strike.before = {120, 37, 16, 0};
			strike.counter = counter;
			strike.blockable = guard;
			if (juggle)
				strike.label = hud::frames::outcome_label::juggle;
			rows.events()->apply({side, state.now + 1, strike});
			state.life[1 - side] -= damage << 16;
		}
		// Both halves of a throw, parry or reversal start on the next frame. It caught its victim on this one.
		void hold(unsigned side, u32 held_free = 47, bool holder_first = false)
		{
			const hud::combat_event held{1 - side, state.now + 1, hud::move{305, 1, 1, 0, 0x6084, 0, false, false, 0, 0, 3, ready_on(held_free)}};
			const hud::combat_event holds{side, state.now + 1, hud::move{304, 1, 1, true, 0x842, 0, true, false, 0, 0, 3, ready_on(29)}};
			rows.events()->apply(holder_first ? holds : held);
			rows.events()->apply(holder_first ? held : holds);
		}
		// Life the held fighter loses without a strike.
		void take(unsigned side, u32 damage)
		{
			state.life[1 - side] -= damage << 16;
		}
		// Runs through the word's hidden frames after an impact on the last frame, then returns the picture it is first due in.
		hud::picture word()
		{
			for (u32 age = 1; age < hud::punishment::word_delay; ++age)
			{
				const auto words = advance();
				check(!words[0].punish && !words[0].counter && !words[1].punish && !words[1].counter, "hidden through the tenth frame");
			}
			return advance();
		}

		void knockdown()
		{
			state.now = 5976;
			advance();
			commit(0, 130);
			for (u32 n = 0; n < 8; ++n)
			{
				until(5978 + n * 2);
				hit(0, 6, !n, false, n != 0);
				advance();
			}
			check(state.now == 5993 && rows.events()->view(state.now)[0] == hud::indicator{8, 48, false, true});
		}

		// Counter hit at 114. The reaction begins at 115, can take forward on 20..22 and guard on 23 (tick 137).
		void crumple(unsigned attacker, bool breakable = true)
		{
			commit(attacker, 130);
			until(113);
			hit(attacker, 10, true);
			advance();
			auto reaction = ready_on(breakable ? 51 : 91);
			reaction.state = breakable ? hud::frames::ready_state::stun : hud::frames::ready_state::down;
			if (breakable)
			{
				reaction.escape = 23;
				reaction.escape_target = 221;
				reaction.routes[0] = {221, 1, 23};
				reaction.route_count = 1;
			}
			rows.events()->apply({1 - attacker, 115, hud::move{220, 1, 1, 0, 0, 0, false, false, 0, 0, 90, reaction}});
			until(120);
			commit(attacker, 130);
			until(124);
			check(advance()[attacker].counter);
		}
	};
} // namespace

PBD_TEST(PbdMatchIndicators, PracticeOnlyReplacesTheStockIndicatorCallsWithUsableArtInALiveHud)
{
	namespace practice = pbd::practice;
	namespace text = practice::punish;
	practice::snapshot view;
	view.active = view.hud_visible = view.fight_live = true;
	text::font_ready.store(false);
	practice::publish(view);
	check(!text::replacing.load());
	text::font_ready.store(true);
	practice::publish(view);
	check(text::replacing.load());
	for (std::uint64_t site : {0x2fa94u, 0x2faa8u, 0x2fc78u, 0x2fcc4u, 0x2fd6cu, 0x3006cu, 0x30090u, 0x300a0u, 0x300b0u, 0x3010cu, 0x3017cu})
		check(text::stock_indicator(site));
	for (std::uint64_t site : {0x2e8fcu, 0x2e944u, 0x2e958u, 0x2fa54u, 0x2fa68u, 0x2fd7cu, 0x30120u, 0x3018cu})
		check(!text::stock_indicator(site));
	for (auto member : {&practice::snapshot::active, &practice::snapshot::hud_visible, &practice::snapshot::fight_live})
	{
		view.*member = false;
		practice::publish(view);
		check(!text::replacing.load());
		view.*member = true;
	}
	view.displays.training_overlay = false;
	practice::publish(view);
	check(!text::replacing.load());
	view.displays.training_overlay = true;
	view.displays.frame_data = false;
	practice::publish(view);
	check(!text::replacing.load());
	text::font_ready.store(false);
	practice::publish({});
}

PBD_TEST(PbdMatchIndicators, OnlyACompleteLocalSheetCanSupplyTheLettering)
{
	namespace font = hud::font3;
	check(!font::measure({}));
	std::vector<std::uint8_t> pixels(font::width * font::height * 4);
	check(!font::measure(pixels));
	for (u32 id = 0; id < font::count; ++id)
	{
		const auto at = font::cell(id);
		if (id + 1 == font::count)
			check(!font::measure(pixels));
		for (u32 y = at.y + 2; y < at.y + 42; ++y)
			for (u32 x = at.x + 3; x < at.x + 23; ++x)
				pixels[(y * font::width + x) * 4 + 3] = 255;
	}
	const auto sheet = font::measure(pixels);
	check(sheet && sheet->back().w == 20 && sheet->back().h == 40);
	pixels[3] = 255;
	check(!font::measure(pixels), "reject bleed at the cell edge");
}

PBD_TEST(PbdMatchIndicators, SharedLayoutUsesInkBaselinesMirroredEdgesAndThePracticeHistoryInset)
{
	namespace font = hud::font3;
	using pbd::display_shape::shape;
	font::sheet sheet{};
	for (u32 id = 0; id < font::count; ++id)
		sheet[id] = {id, 0, id < 10 ? 22u : 100u, 44};
	const auto close = [](float a, float b)
	{
		return std::abs(a - b) < 0.001f;
	};
	for (auto mode : {shape::wide, shape::standard})
	{
		std::vector<font::quad> pieces;
		const auto add = [&](font::quad q)
		{
			pieces.push_back(q);
		};
		const auto fit = pbd::overlay_canvas::across(mode, pbd::overlay_canvas::history_line);
		const auto bounds = pbd::overlay_canvas::shown(mode);
		const hud::block view{{{{10, 72, true, false}, {4, 48, false, true}}}};
		font::draw_match_font3(sheet, view, mode, add);
		check(pieces.size() == 15);
		for (const auto& q : pieces)
			check(q.x >= bounds.left && q.x + q.w <= bounds.left + bounds.width && q.y > 0 && q.y + q.h <= 720);
		check(close(pieces[0].x, fit.x(86.f * font::unit)) && close(pieces[0].h, fit.scale * 44.f * font::unit));
		check(pieces[0].source.x == 1 && pieces[1].source.x == 0 && pieces[2].source.x == font::hit && pieces[3].source.x == font::combo);
		check(close(pieces[2].x - pieces[1].x - pieces[1].w, 14.f * fit.scale * font::unit));
		check(close(pieces[0].y + pieces[0].h, fit.y(358.f * font::unit)) && close(pieces[2].y + pieces[2].h, pieces[0].y + pieces[0].h));
		check(close(pieces[4].y + pieces[4].h, fit.y(409.f * font::unit)));
		check(close(pieces[7].y + pieces[7].h, fit.y(460.f * font::unit)) && close(pieces.back().y + pieces.back().h, fit.y(562.f * font::unit)));
		check(pieces[2].rgb == 0xf6ff00 && pieces[6].rgb == 0xfe8000 && pieces[7].rgb == 0x22d0a6 && pieces.back().rgb == 0xfe0000);
		for (std::size_t i : {10u, 13u, 14u})
			check(close(pieces[i].x + pieces[i].w, fit.x((1920.f - 86.f) * font::unit)));
		pieces.clear();
		using pbd::practice::punish::label;
		font::draw_match_font3(sheet, hud::training({label::punish, 3, 41}, {true, false}), mode, add);
		check(!pieces.empty() && close(pieces[0].x, fit.x(307.f * font::unit)));
		check(pieces.back().x + pieces.back().w < fit.x(960.f * font::unit), "Practice's player has the left life bar on either side of the dummy");
		pieces.clear();
		font::draw_match_font3(sheet, {{{{}, {0, 0, false, true}}}, {false, true}}, mode, add);
		check(pieces.size() == 1 && close(pieces[0].x + pieces[0].w, fit.x((1920.f - 307.f) * font::unit)));
	}
}

PBD_TEST(PbdMatchIndicators, BothSidesPublishTogetherAndDisablingAllInvalidatesAnOlderPicture)
{
	hud::display display;
	const auto first = display.token();
	const hud::picture trade{{{4, 35, true, false}, {3, 22, false, true}}};
	display.publish(first, trade);
	check(display.read() == trade);
	display.choose({false, false, true});
	check(display.read() == hud::shown(trade, {false, false, true}));
	display.choose({false, false, false});
	check(!hud::display::enabled(display.token()));
	display.choose({});
	display.publish(first, trade);
	check(display.read() == hud::picture{});
	display.publish(display.token(), trade);
	check(display.read() == trade);
	display.clear();
	check(display.read() == hud::picture{});
}

namespace
{
	namespace actor = pbd::actor_field;
	namespace field = pbd::move_field;
	constexpr u32 set = 0x20000000, moves = 0x20100000, before = moves + field::bytes;

	struct fight_memory
	{
		pbd::executables::profile image = pbd::executables::retail;
		std::map<u32, u32> words;
		bool valid = true;

		explicit fight_memory(u32 offset)
		{
			image.ppu_hash = offset ? "PPU-second" : "PPU-first";
			auto& sites = image.sites;
			sites.actors += offset;
			sites.battle_counter += offset;
			sites.pending_phase += offset;
			sites.scene_address += offset;
			sites.game_mode_address += offset;
			// Both images use invented words and go through the real digest checks.
			const auto relocate = [&]<std::size_t N>(pbd::code_digest::site<N>& code)
			{
				std::array<std::uint8_t, 4 * N> bytes{};
				for (u32 i = 0; i < N; ++i)
				{
					code.addresses[i] += offset;
					words[code.addresses[i]] = i + 1;
					pbd::bytes::put_be32(bytes.data() + i * 4, i + 1);
				}
				code.sha256 = pbd::code_digest::of(bytes);
			};
			relocate(image.match.code);
			relocate(image.match.punish_code);
			const auto left = sites.actor(0), right = sites.actor(1);
			words[sites.scene_address] = pbd::supported_game::scene::round_play;
			words[sites.pending_phase] = pbd::supported_game::battle_phase::fight;
			words[sites.game_mode_address] = pbd::supported_game::versus_mode;
			words[sites.battle_counter] = 99;
			words[left + actor::life] = words[right + actor::life] = 200u << 16;
			words[left + actor::opponent] = right;
			words[right + actor::opponent] = left;
			words[left + actor::input_side] = 0;
			words[right + actor::input_side] = 1;
			words[left + actor::moveset] = words[right + actor::moveset] = words[right + actor::move_moveset] = set;
			words[set + pbd::moveset_field::moves] = moves;
			words[set + pbd::moveset_field::move_count] = 3;
			words[right + actor::move] = before;
			words[right + actor::queued_move] = before + field::bytes;
			words[left + actor::move] = moves;
			words[left + actor::frame] = words[left + actor::frame_direction] = 1;
			words[moves + field::attack_first] = 1;
			words[moves + field::attack_last] = 2;
			words[moves + field::length] = 30;
			words[moves + field::hit_level] = words[left + actor::contact_level] = 0x217;
			words[right + actor::hit_contacts] = left;
			words[right + actor::frame] = 26;
			words[before + field::attack_last] = 16;
			words[right + actor::frame_direction] = 1;
		}
		u32 word(u32 at) const
		{
			const auto found = words.find(at);
			return found == words.end() ? 0 : found->second;
		}
		u32 half(u32 at) const
		{
			return word(at);
		}
		u32 byte(u32 at) const
		{
			return word(at);
		}
	};
} // namespace

PBD_TEST(PbdMatchIndicators, AnAppliedContactUsesTheVictimsGuardAndTheMarksFromTheGame)
{
	fight_memory source{0};
	const auto right = source.image.sites.actor(1);
	source.words[right + actor::reaction_guard] = 1;
	const hud::readings read{source, source.image.sites, 1};
	const hud::frames::calculator data;
	check(!read.applied(right + actor::hit_contacts + 1, 0x98000000, data));
	const auto hit = read.applied(right + actor::hit_contacts, 0x98000000, data);
	check(hit && hit->kind == contact::hit && hit->counter && hit->blockable && !hit->before.move);
	const auto ordinary = read.applied(right + actor::hit_contacts, 0x94000000, data);
	check(ordinary && !ordinary->counter);
	const auto guard = read.applied(right + actor::hit_contacts, 0xc0000000, data);
	check(guard && guard->kind == contact::block && !guard->blockable);
	check(!read.committed(moves, false) && read.committed(before, false)->last == 16);
}

PBD_TEST(PbdMatchIndicators, DamagingAirborneContactsStayInTheLaunchersCombo)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	const auto right = sites.actor(1);
	memory.words[right + actor::state] = 1;
	memory.words[before + field::flags] = 0x7402;
	const hud::readings read{memory, sites, 1};
	fight f;
	f.commit(0, 130);
	f.hit(0, 12, true);
	f.until(115);
	const auto prefix = f.index;
	const auto saved = f.state;
	for (u32 hits = 2; hits <= 4; ++hits)
	{
		const auto air = read.applied(right + actor::hit_contacts, 0x90000000, f.rows.events()->calculated());
		check(air && air->kind == contact::unavailable && air->label == hud::frames::outcome_label::juggle);
		f.rows.events()->apply({0, f.state.now + 1, *air});
		f.state.life[1] -= 4u << 16;
		check(f.advance()[0] == hud::indicator{hits, 12 + 4 * (hits - 1), false, true});
		f.until(f.state.now + 10);
	}
	f.rows.restore(prefix);
	f.index = prefix;
	f.state = saved;
	memory.words[before + field::flags] = 0;
	const auto unknown = read.applied(right + actor::hit_contacts, 0x90000000, f.rows.events()->calculated());
	check(unknown && unknown->kind == contact::unavailable && unknown->label == hud::frames::outcome_label::none);
	f.rows.events()->apply({0, f.state.now + 1, *unknown});
	f.state.life[1] -= 4u << 16;
	check(f.advance()[0] == hud::indicator{});
}

PBD_TEST(PbdMatchIndicators, AHitOnAFighterLyingDownIsNoPartOfTheCombo)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	const auto right = sites.actor(1);
	const hud::readings read{memory, sites, 1};
	for (u32 state : {0u, 1u})
	{
		memory.words[right + actor::state] = state;
		fight f;
		const auto stomp = [&](u32 flags, u32 damage)
		{
			memory.words[before + field::flags] = flags;
			const auto low = read.applied(right + actor::hit_contacts, 0x90000000, f.rows.events()->calculated());
			check(low && low->grounded == (flags == 0x6a84));
			f.rows.events()->apply({0, f.state.now + 1, *low});
			f.state.life[1] -= damage << 16;
			return f.advance()[0];
		};
		f.knockdown();
		f.until(6022);
		const hud::indicator combo{8, 48, false, true};
		check(stomp(0x6a84, 14) == combo, "the floor hit adds neither a hit nor damage");
		f.until(f.state.now + 20);
		check(stomp(0x6a84, 9) == combo, "a second one leaves the numbers alone too");
		f.until(5993 + hud::punishment::combo_frames);
		check(f.rows.events()->view(f.state.now)[0] == hud::indicator{}, "and they leave at the combo's own time");
		check(stomp(0x6a84, 9) == hud::indicator{});
		// A slump against the wall is still upright. Once the fighter has slid down it, only its live pose says that it lies.
		memory.words[before + field::flags] = 0x01007402;
		for (u32 live : {0x01007406u, 0x9a84u, 0x9084u})
		{
			memory.words[right + actor::live_flags] = live;
			const auto low = read.applied(right + actor::hit_contacts, 0x90000000, f.rows.events()->calculated());
			check(low && low->grounded == (live != 0x01007406));
		}
		memory.words[right + actor::live_flags] = 0;
		f.until(6400);
		f.commit(0, 130);
		f.until(6414);
		f.hit(0, 10);
		f.advance();
		if (state)
			check(stomp(0x7402, 6).hits == 2, "a falling fighter is still in the combo");
	}
}

PBD_TEST(PbdMatchIndicators, AGuardBetweenTheKnockdownAndTheDashSurvivesTheNextStartup)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	hud::match_reader source{&memory.image};
	source.verify(memory);
	std::array<std::uint8_t, pbd::replay_memory::actor_records_bytes> actors{};
	hud::checkpoint saved{pbd::supported_game::scene::round_play, 0, true, &actors, pbd::supported_game::versus_mode};
	for (unsigned side = 0; side < 2; ++side)
	{
		auto* row = actors.data() + side * sites.actor_stride;
		pbd::bytes::put_be32(row + actor::opponent, sites.actor(1 - side));
	}
	for (bool kept : {false, true})
	{
		fight f;
		f.knockdown();
		const auto step = [&](u32 guard)
		{
			saved.now = memory.words[sites.battle_counter] = ++f.state.now;
			for (unsigned side = 0; side < 2; ++side)
			{
				pbd::bytes::put_be32(actors.data() + side * sites.actor_stride + actor::life, f.state.life[side]);
				memory.words[sites.actor(side) + actor::life] = f.state.life[side];
			}
			pbd::bytes::put_be32(actors.data() + sites.actor_stride + 0x198, kept ? guard : 0);
			memory.words[sites.actor(1) + actor::reaction_guard] = kept ? 0 : guard >> 16;
			return f.rows.boundary(++f.index, ~0u, source.boundary(memory, kept ? &saved : nullptr));
		};
		f.until(6043);
		f.rows.events()->apply({1, 6044, hud::move{0x216f70a0, 1, 1, 0, 0x6084, 0, true}});
		step(0);
		f.rows.events()->apply({1, 6045, hud::move{0x216f76dc, 1, 1, 0, 0x7402, 0, true}});
		f.until(6054);
		const auto prefix = f.index;
		const auto prior = f.state;
		step(0x00100000);
		f.until(6083);
		f.hit(0, 7);
		check(!step(0)[0].hits, "one free tick suffices");
		f.rows.restore(prefix);
		f.index = prefix;
		f.state = prior;
		f.until(6083);
		f.hit(0, 7);
		check(step(0)[0].hits == 9, "rollback removed the only guard");
		f.rows.restore(prefix);
		f.index = prefix;
		f.state = prior;
		for (u32 tick = 6055; tick <= 6068; ++tick)
			check(step(0x00100000)[0].hits == 8);
		f.commit(0, 130);
		f.until(6083);
		f.hit(0, 7);
		check(step(0)[0] == hud::indicator{}, "6084 has no guard left after the dash");
		f.until(6131);
		for (u32 tick = 6132; tick <= 6145; ++tick)
			step(0x00100000);
		f.hit(0, 9);
		check(!step(0x00100000)[0].hits, "6146 is a new opener even if the application read zero");
		f.hit(0, 3);
		check(step(0)[0] == hud::indicator{2, 12}, "the impact boundary cannot split the next forced hit");
	}
}

PBD_TEST(PbdMatchIndicators, ARollThatEndsInAGuardEndsTheComboBeforeIt)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	hud::match_reader source{&memory.image};
	source.verify(memory);
	fight f;
	f.knockdown();
	const auto step = [&](u32 flags)
	{
		memory.words[sites.battle_counter] = ++f.state.now;
		memory.words[sites.actor(1) + actor::live_flags] = flags;
		for (unsigned side = 0; side < 2; ++side)
			memory.words[sites.actor(side) + actor::life] = f.state.life[side];
		return f.rows.boundary(++f.index, ~0u, source.boundary(memory));
	};
	// A recorded tech roll stands up on its 20th frame, can guard from the 22nd to the 28th and is hit on the 32nd. No
	// property of the reaction says so, and the roll's own move only ends with the hit.
	f.until(6043);
	f.rows.events()->apply({1, 6044, hud::move{0x217075b4, 1, 1, 0, 0x40a000, 0, false}});
	for (u32 frame = 1; frame < 32; ++frame)
	{
		u32 flags = frame < 20 ? 0x40a000 : 0x842;
		if (frame >= 22 && frame <= 28)
			flags = 0x1952;
		step(flags);
	}
	f.hit(0, 10);
	check(!step(0x842)[0].hits, "the hit after the roll is a new opener");
	f.hit(0, 15);
	check(step(0x842)[0] == hud::indicator{2, 25}, "and the next one counts from there");

	// The same roll hit before it can guard still belongs to the combo.
	fight early;
	early.knockdown();
	const auto hits = early.advance()[0].hits;
	early.hit(0, 10);
	check(early.advance()[0].hits == hits + 1);
}

PBD_TEST(PbdMatchIndicators, ALowAgainstStandingGuardCanStartAgainWithoutAReactionProperty)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	const auto right = sites.actor(1);
	memory.words[sites.actor(0) + actor::contact_level] = 0x010f;
	memory.words[right + actor::live_flags] = 0x21052;
	memory.words[right + actor::contact_guard] = 0x10;
	const hud::readings facts{memory, sites, 1};
	for (u32 guard : {0x10u, 0u})
	{
		fight f;
		f.state.now = 6082;
		f.advance();
		f.hit(0, 7, true);
		f.until(6145);
		memory.words[right + actor::reaction_guard] = guard;
		const auto hit = facts.applied(right + actor::hit_contacts, 0x90000000, f.rows.events()->calculated());
		check(hit && hit->blockable);
		f.rows.events()->apply({0, 6146, *hit});
		f.state.life[1] -= 9u << 16;
		check(f.advance()[0] == hud::indicator{});
	}
}

PBD_TEST(PbdMatchIndicators, OnlyAFreeCommitBreaksTheRunAndRollbackCanRemoveIt)
{
	for (u32 flags : {0x842u, 0x1052u, hud::frames::airborne_flag})
	{
		fight f;
		f.knockdown();
		f.until(6068);
		const auto saved = f.state;
		const u32 prefix = f.index;
		f.rows.events()->apply({1, 6069, hud::move{0x21708b40, 1, 1, 0, flags, 0, true}});
		f.until(6083);
		f.hit(0, 7);
		check(f.advance()[0] == hud::indicator{}, "movement out of recovery ends the old count and its word");
		f.rows.restore(prefix);
		f.index = prefix;
		f.state = saved;
		f.rows.events()->apply({1, 6069, hud::move{220, 1, 1, 0, 0x7406, 0, true}});
		f.until(6083);
		f.hit(0, 7);
		check(f.advance()[0] == hud::indicator{9, 55, false, true}, "a corrected floor hit still joins");
	}
}

PBD_TEST(PbdMatchIndicators, TheFirstPunishCannotFollowANewPairAfterAStep)
{
	fight f;
	f.commit(1, 120);
	f.until(126);
	f.commit(0, 130);
	f.until(135);
	f.hit(0, 10);
	f.advance();
	f.hit(0, 5);
	f.until(146);
	check(f.advance()[0] == hud::indicator{2, 15, true, false});
	f.rows.events()->apply({1, 148, hud::move{230, 1, 1, 0, 0x842, 0, true}});
	f.hit(0, 8);
	check(f.advance()[0] == hud::indicator{});
	f.hit(0, 4);
	check(f.advance()[0] == hud::indicator{2, 12});
}

PBD_TEST(PbdMatchIndicators, AForcedHandoverOrLandingTechIsNotAFreeStep)
{
	for (u32 chosen : {222u, 221u, 220u})
	{
		fight f;
		f.knockdown();
		auto reaction = ready_on(50);
		reaction.state = hud::frames::ready_state::down;
		reaction.path[0] = 220;
		reaction.path_count = 1;
		reaction.escape = 70;
		reaction.routes[0] = {221, 20, 51};
		reaction.route_count = 1;
		f.rows.events()->apply({1, 5994, hud::move{219, 1, 1, 0, 0, 0, true, false, 0, 0, 50, reaction}});
		f.until(6043);
		f.rows.events()->apply({1, 6044, hud::move{chosen, 1, 1, 0, 0x842, 0, true}});
		f.hit(0, 4);
		check(f.advance()[0].hits == (chosen == 222 ? 0u : 9u));
	}
}

PBD_TEST(PbdMatchIndicators, TheRunningBankAndTargetCanConfirmAWakeUpCommit)
{
	fight_memory memory{0};
	const auto& sites = memory.image.sites;
	const auto right = sites.actor(1);
	memory.words[right + actor::frame] = 1;
	memory.words[before + field::length] = 35;
	memory.words[before + field::attack_first] = 14;
	memory.words[before + field::hit_level] = 0x010f;
	memory.words[set + pbd::moveset_field::aliases + 4 * 4] = 1;
	const hud::readings facts{memory, sites, 1};
	for (u32 target : {1u, 0x8004u})
	{
		memory.words[right + actor::move_target] = target;
		const auto wake = facts.committed(moves, false);
		check(wake && wake->address == before && wake->first == 14 && wake->last == 16 && !wake->readiness);
		fight f;
		f.knockdown();
		f.until(6012);
		f.rows.events()->apply({1, 6013, *wake});
		check(f.advance()[0] == hud::indicator{8, 48, false, true});
		f.hit(0, 7);
		check(f.advance()[0] == hud::indicator{}, "interrupting the wake-up attack is a new opener");
	}
	memory.words[right + actor::move_moveset] = set + 4;
	check(!facts.committed(moves, false), "a matching index from a different bank proves nothing");
	memory.words[right + actor::move_moveset] = set;
	memory.words[right + actor::move_target] = 2;
	check(!facts.committed(moves, false), "the active target must resolve to the running record");
}

PBD_TEST(PbdMatchIndicators, OnlyAMoveThatHoldsTheOtherFighterEndsTheComboBeforeIt)
{
	// The class a move is queued with, the class of the move before it and the class of the other fighter's move.
	struct entry
	{
		u32 queued, running, partner;
		bool holds;
	};
	for (const auto& at : {entry{0x1ad6, 0x80, 0x1f57, true}, entry{0x80, 0x1ad6, 0x1f57, true}, entry{0x213, 0x80, 0x80, false},
			 entry{0x80, 0x80, 0x1f57, false}, entry{0x80, 0x1ad6, 0x182, false}})
	{
		fight_memory memory{0};
		const auto& sites = memory.image.sites;
		const u32 left = sites.actor(0), right = sites.actor(1), step = before + field::bytes;
		memory.words[left + actor::move] = step;
		memory.words[left + actor::move_moveset] = set;
		memory.words[left + actor::queued_class] = at.queued;
		memory.words[left + actor::move_class] = at.running;
		memory.words[right + actor::move_class] = at.partner;
		memory.words[step + field::hit_level] = 0xa00;
		memory.words[step + field::length] = 9;
		const auto entered = hud::readings{memory, sites, 0}.committed(step, false);
		check(entered && entered->holding == at.holds);
		fight f;
		f.knockdown();
		f.until(6000);
		check(f.advance()[0].counter);
		f.rows.events()->apply({0, 6002, *entered});
		const auto after = f.advance();
		check(after[0].hits == (at.holds ? 0u : 8u) && after[0].counter == !at.holds && after[1] == hud::indicator{});
		f.commit(0, 130);
		f.hit(0, 7, false, false, true);
		check(f.advance()[0].hits == (at.holds ? 0u : 9u), "the combo goes on after a step the fighter makes alone");
	}
}

PBD_TEST(PbdMatchIndicators, AnUnreadWakeUpCannotEraseEightHitsOrExtendThem)
{
	for (unsigned failure = 0; failure < 4; ++failure)
	{
		fight_memory memory{0};
		const auto& sites = memory.image.sites;
		const auto& match = memory.image.match;
		hud::match_reader source{&memory.image};
		source.verify(memory);
		fight f;
		f.knockdown();
		f.until(6012);
		const auto prefix = f.index;
		const auto saved = f.state;
		const hud::indicator eight{8, 48, false, true};
		memory.words[sites.battle_counter] = 6013;
		std::uint64_t gpr[32]{};
		gpr[31] = gpr[3] = sites.actor(1);
		gpr[7] = failure == 0 ? moves : before;
		if (failure == 1)
			memory.words[sites.actor(1) + actor::move] = before + 1;
		if (failure == 2)
			memory.valid = false;
		// A mismatched selection, a non-record, an unavailable VM share or a bad application record.
		auto* judge = f.rows.events();
		const auto event = source.event(memory, failure == 3 ? match.contact() : match.commit(), match.contact_applied(), gpr, judge->calculated());
		check(!event);
		judge->missed();
		check(f.advance(prefix)[0] == eight, "the missed callback must not hide the confirmed prefix");
		check(f.advance()[0] == eight);
		f.hit(0, 7);
		check(f.advance()[0] == hud::indicator{});
		f.hit(0, 3);
		check(f.advance()[0] == hud::indicator{2, 10});
		f.rows.restore(prefix);
		f.index = prefix;
		f.state = saved;
		f.hit(0, 7);
		check(f.advance()[0].hits == 9, "correction before the unread event restores the unfinished run");
		f.rows.events()->missed();
		check(f.advance()[0].hits == 9);
		const u32 through = f.index;
		f.state.phase = pbd::supported_game::battle_phase::first_knockout;
		check(f.advance(through) == hud::picture{});
		f.state.phase = pbd::supported_game::battle_phase::fight;
		check(f.advance(through) == hud::picture{}, "a late confirmation cannot restore a previous round");
	}
}

PBD_TEST(PbdMatchIndicators, AGapTwentyTicksAfterTheLastHitKeepsTheOriginalExpiry)
{
	fight f;
	f.knockdown();
	f.until(6012);
	f.rows.events()->missed();
	for (u32 tick = 6013; tick < 6173; ++tick)
		check(f.advance()[0] == hud::indicator{8, 48, false, true});
	check(f.advance() == hud::picture{}, "three seconds from 5993, without restarting at 6013");
}

PBD_TEST(PbdMatchIndicators, RelocatedVerifiedSitesPublishTheSameConfirmedFight)
{
	fight_memory first{0}, second{0x40000};
	const std::array known{&first.image, &second.image};
	const auto play = [&](fight_memory& memory)
	{
		const auto& image = memory.image;
		const auto& sites = image.sites;
		const auto& match = image.match;
		hud::match_reader source{pbd::executables::select(image.title, image.ppu_hash, known)};
		hud::feed rows;
		hud::display output;
		std::uint64_t gpr[32]{};
		gpr[31] = sites.actor(0);
		gpr[7] = moves;
		gpr[3] = sites.actor(1);
		gpr[4] = gpr[3] + actor::hit_contacts;
		gpr[9] = 0x98000000;
		auto& clock = memory.words.at(sites.battle_counter);
		auto& life = memory.words.at(sites.actor(1) + actor::life);
		pbd::test::counted_allocations = 0;
		pbd::test::counting_allocations = true;
		source.verify(memory);
		rows.boundary(0, 0, source.boundary(memory));
		for (unsigned i = 1; i <= 2; ++i)
		{
			++clock;
			// The fighters change sides on the second hit. The game keeps each one's life bar where it was.
			for (unsigned side : {0u, 1u})
				memory.words.at(sites.actor(side) + actor::input_side) = i == 2 ? 1 - side : side;
			auto* judge = rows.events();
			check(judge);
			if (i == 1)
			{
				const auto start = source.event(memory, match.commit(), 0, gpr, judge->calculated());
				check(start && std::holds_alternative<hud::move>(start->action));
				judge->apply(*start);
				check(judge->calculated().latest[0].move == moves);
			}
			const auto hit = source.event(memory, match.contact(), match.contact_applied(), gpr, judge->calculated());
			check(hit && hit->now == clock && std::holds_alternative<hud::strike>(hit->action));
			judge->apply(*hit);
			life -= (6 + i) << 16;
			output.publish(output.token(), rows.boundary(i, 1, source.boundary(memory)));
			check(output.read() == hud::picture{});
		}
		++clock;
		output.publish(output.token(), rows.boundary(3, 2, source.boundary(memory)));
		pbd::test::counting_allocations = false;
		check(!pbd::test::counted_allocations);
		return output.read();
	};
	const auto shown = play(first);
	check(shown[0] == hud::indicator{2, 15} && shown[1] == hud::indicator{});
	check(play(second) == shown);
}

PBD_TEST(PbdMatchIndicators, ACheckpointUsesItsOwnClockAndRetainedActorsButTheLivePhase)
{
	fight_memory memory{0x40000};
	hud::match_reader source{&memory.image};
	const auto& sites = memory.image.sites;
	source.verify(memory);
	memory.words[sites.scene_address] = pbd::supported_game::scene::round_load;
	check(!source.boundary(memory));
	hud::checkpoint saved{pbd::supported_game::scene::round_play, 123, true};
	const auto live = source.boundary(memory, &saved);
	check(live && live->fighting() && live->now == 123 && live->life[1] == 200u << 16);
	memory.words[sites.game_mode_address] = pbd::supported_game::practice_mode;
	check(!source.boundary(memory, &saved));
	std::array<std::uint8_t, pbd::replay_memory::actor_records_bytes> kept{};
	saved.actors = &kept;
	saved.mode = pbd::supported_game::versus_mode;
	for (unsigned side = 0; side < 2; ++side)
	{
		auto* record = kept.data() + side * sites.actor_stride;
		pbd::bytes::put_be32(record + actor::life, (100 + side) << 16);
		pbd::bytes::put_be32(record + actor::opponent, sites.actor(1 - side));
	}
	const auto retained = source.boundary(memory, &saved);
	check(retained && retained->fighting() && retained->life[1] == 101u << 16);
	saved.usable = false;
	check(!source.boundary(memory, &saved));
	saved.usable = true;
	memory.words[sites.pending_phase] = pbd::supported_game::battle_phase::first_knockout;
	check(!source.boundary(memory, &saved));
	memory.words[sites.pending_phase] = pbd::supported_game::battle_phase::fight;
	pbd::bytes::put_be32(kept.data() + actor::opponent, pbd::game_address::actor(1));
	check(!source.boundary(memory, &saved), "a stale actor from a different profile");
}

PBD_TEST(PbdMatchIndicators, OnlyAnUnreadSignatureCanBeCheckedAgain)
{
	fight_memory memory{0x40000};
	hud::match_reader unknown{pbd::executables::select(memory.image.title, memory.image.ppu_hash)};
	unknown.verify(memory);
	check(!unknown.boundary(memory));
	for (auto address : {memory.image.match.commit(), memory.image.match.contact_applied()})
	{
		hud::match_reader rejected{&memory.image};
		++memory.words[address];
		rejected.verify(memory);
		--memory.words[address];
		rejected.verify(memory);
		check(!rejected.boundary(memory));
	}
	hud::match_reader source{&memory.image};
	memory.valid = false;
	source.verify(memory);
	memory.valid = true;
	check(!source.boundary(memory));
	source.verify(memory);
	check(source.boundary(memory));
	const hud::frames::calculator data;
	const auto& match = memory.image.match;
	std::uint64_t gpr[32]{};
	gpr[3] = memory.image.sites.actor(1);
	const auto ignored = source.event(memory, match.contact(), match.contact_applied() + 4, gpr, data);
	check(ignored && std::holds_alternative<std::monostate>(ignored->action));
	check(!source.event(memory, match.contact(), match.contact_applied(), gpr, data), "bad contact record");
}

PBD_TEST(PbdMatchIndicators, TheFightingThreadDoesNotAllocateForObservationOrCorrection)
{
	fight f;
	hud::display display;
	pbd::test::counted_allocations = 0;
	pbd::test::counting_allocations = true;
	f.commit(0, 130);
	f.commit(1, 120);
	f.advance();
	const auto before = f.state;
	f.hit(1, 9);
	f.advance(1);
	f.rows.restore(1);
	f.index = 1;
	f.state = before;
	f.hit(0, 10, true);
	f.advance();
	f.hit(0, 5);
	f.until(112);
	display.publish(display.token(), f.advance());
	pbd::test::counting_allocations = false;
	check(!pbd::test::counted_allocations);
	check(display.read()[0] == hud::indicator{2, 15, false, true});
}

PBD_TEST(PbdMatchIndicators, ALaggingPrefixCannotResurrectResultsAcrossABreakInObservation)
{
	fight f;
	f.hit(0, 9, true);
	f.until(110);
	check(f.advance()[0].counter);
	const auto before = f.state;
	const u32 prefix = f.index;
	check(f.rows.boundary(++f.index, prefix, {}) == hud::picture{});
	check(f.advance(prefix) == hud::picture{}, "the previous result cannot return after a missing sample");
	f.rows.restore(prefix);
	f.index = prefix;
	f.state = before;
	check(f.advance(prefix)[0].counter, "a corrected pass can replace the missed sample");
	f.state.now += 5;
	check(f.advance(prefix) == hud::picture{}, "a new clock starts with no results");
}

PBD_TEST(PbdMatchIndicators, AStrikeWithoutDamageCannotRevealARecoveryWord)
{
	fight f;
	f.commit(1, 120);
	f.until(126);
	f.commit(0, 130);
	f.until(135);
	f.hit(0, 0, true);
	f.until(146);
	check(f.advance() == hud::picture{});
}

PBD_TEST(PbdMatchIndicators, OnlyTheCorrectedPrefixCanReachThePicture)
{
	fight f;
	f.hit(0, 10);
	f.advance();
	const auto before = f.state;
	f.hit(0, 13, true);
	check(f.advance(1) == hud::picture{});
	check(f.advance(1) == hud::picture{}, "even a completed predicted hit stays private");
	f.rows.restore(1);
	f.state = before;
	f.index = 1;
	check(f.advance(3) == hud::picture{}, "a corrected input may be published before its battle runs");
	f.hit(1, 9, true);
	const auto corrected = f.advance(3);
	check(corrected == hud::picture{});
	f.hit(0, 5);
	check(f.advance()[0] == hud::indicator{2, 15}, "no damage survives from the discarded prediction");
	f.until(112);
	const auto delayed = f.advance();
	check(!delayed[0].counter && delayed[1].counter);
}

PBD_TEST(PbdMatchIndicators, AGuardableStaggerSplitsEitherSidesComboAndSwitchesOnlyHideReadings)
{
	for (unsigned side : {0u, 1u})
	{
		fight f;
		f.hit(side, 10, true);
		check(!f.advance()[side].counter);
		f.hit(side, 11, true, false, true);
		const auto second = f.advance();
		check(second[side] == hud::indicator{2, 21});
		check(hud::shown(second, {false, true, false}) == hud::picture{});
		f.hit(side, 4, false, false, true);
		check(hud::shown(f.advance(), {true, false, false})[side] == hud::indicator{3, 25});
		f.until(110);
		check(f.advance()[side].counter);
		f.hit(side, 6, false, true);
		check(f.advance()[side] == hud::indicator{});
		f.hit(side, 3);
		check(f.advance()[side].damage == 9);
		f.rows.clear();
		check(f.advance() == hud::picture{}, "turning everything off loses the old combo");
	}
}

PBD_TEST(PbdMatchIndicators, OnlyAnAvailableStunBreakRestartsHitsAndDamage)
{
	for (unsigned side : {0u, 1u})
		for (bool breakable : {false, true})
			for (u32 impact : {136u, 137u, 149u})
			{
				fight f;
				f.crumple(side, breakable);
				f.until(impact - 1);
				f.hit(side, 12);
				const bool split = breakable && impact >= 137;
				check(f.advance()[side].hits == (split ? 0u : 2u), "the first guard cursor counts even without input");
				f.hit(side, 4, false, false, true);
				const auto next = f.advance()[side];
				check(next.hits == (split ? 2u : 3u) && next.damage == (split ? 16u : 26u));
			}
}

PBD_TEST(PbdMatchIndicators, AnEarlierGuardSplitsTheCountButAFloorEscapeDoesNot)
{
	for (bool floor : {false, true})
		for (bool live_guard : {false, true})
		{
			fight f;
			f.commit(0, 130);
			f.until(113);
			f.hit(0, 10, true);
			f.advance();
			auto reaction = ready_on(50);
			if (floor)
			{
				reaction.state = hud::frames::ready_state::down;
				reaction.escape = 20;
			}
			else
				reaction.guard = 20;
			f.rows.events()->apply({1, 115, hud::move{220, 1, 1, 0, 0, 0, false, false, 0, 0, 50, reaction}});
			f.until(120);
			f.commit(0, 130);
			f.until(140);
			f.hit(0, 5, false, live_guard);
			const auto result = f.advance()[0];
			check(result.hits == (floor && !live_guard ? 2u : 0u));
			if (live_guard)
				check(!result.counter, "the ordinary guard byte still clears the old word immediately");
		}
}

PBD_TEST(PbdMatchIndicators, AStringsNextHitCanStartBeforeTheReactionToTheLastOne)
{
	for (unsigned side : {0u, 1u})
		for (bool string_first : {true, false})
			for (u32 impact : {126u, 140u})
			{
				fight f;
				f.commit(side, 130);
				f.until(113);
				f.hit(side, 6);
				f.advance();
				auto reaction = ready_on(40);
				reaction.guard = 20;
				if (string_first)
					f.commit(side, 130);
				f.rows.events()->apply({1 - side, 115, hud::move{220, 1, 1, false, 0, 0, true, false, 0, 0, 40, reaction}});
				if (!string_first)
					f.commit(side, 130);
				check(!f.rows.events()->calculated().latest[side].contacted, "the new hit has no result yet");
				f.until(impact - 1);
				f.hit(side, 10);
				const auto result = f.advance()[side];
				check(result.hits == (impact < 135 ? 2u : 0u), "the reaction decides when the string stops being a combo");
				check(result.damage == (impact < 135 ? 16u : 0u));
			}
}

PBD_TEST(PbdMatchIndicators, BreakingIntoGuardCanBlockOrTakeAFreshHit)
{
	for (bool blocked : {true, false})
	{
		fight f;
		f.crumple(0);
		f.until(136);
		f.rows.events()->apply({1, 137, hud::move{221, 1, 1, 0, 0x1052, 0, false, false, 0, 0, 10, ready_on(11)}});
		if (blocked)
		{
			hud::strike block;
			block.kind = contact::block;
			block.attack = 130;
			f.rows.events()->apply({0, 137, block});
			check(!f.advance()[0].hits);
		}
		f.hit(0, 12);
		check(!f.advance()[0].hits);
		f.hit(0, 4);
		check(f.advance()[0].damage == 16);
	}
}

PBD_TEST(PbdMatchIndicators, AWallCanInterruptAStunBeforeTheBreakButCannotUndoAnEarlierOpening)
{
	for (u32 wall : {136u, 138u})
	{
		fight f;
		f.crumple(0);
		f.until(wall - 1);
		f.rows.events()->apply({1, wall, hud::move{230, 1, 1, 0, hud::frames::wall_flag, 0, false, false, 0, 0, 30, ready_on(30)}});
		f.until(145);
		f.hit(0, 5);
		check(f.advance()[0].hits == (wall < 137 ? 2u : 0u));
	}
}

PBD_TEST(PbdMatchIndicators, WallDamageJoinsTheComboWithoutCountingAsAHit)
{
	const auto wall = [](fight& f, bool reaction)
	{
		if (reaction)
			f.rows.events()->apply({1, f.state.now + 1, hud::move{230, 1, 1, 0, hud::frames::wall_flag, 0, false, false, 0, 0, 60, ready_on(60)}});
		f.state.life[1] -= 1u << 16;
	};
	fight f;
	f.commit(0, 130);
	f.hit(0, 20, true);
	f.advance();
	f.until(110);
	f.hit(0, 5, false, false, true);
	check(f.advance()[0] == hud::indicator{2, 25, false, true});
	f.until(120);
	wall(f, true);
	check(f.advance()[0] == hud::indicator{2, 26, false, true}, "the wall keeps the count and COUNTER");
	f.until(140);
	f.hit(0, 7, false, false, true);
	check(f.advance()[0] == hud::indicator{3, 33, false, true});
	f.advance();
	wall(f, true);
	check(f.advance()[0] == hud::indicator{3, 34, false, true}, "a bounce against the wall after a hit");
	f.advance();
	f.hit(0, 6, false, false, true);
	f.advance();
	f.advance();
	wall(f, false);
	check(!f.advance()[0].hits, "life lost to neither a hit nor the wall still ends the reading");
}

PBD_TEST(PbdMatchIndicators, AStunOpenersCounterCannotLabelTheNextCombo)
{
	for (bool fresh_counter : {false, true})
	{
		fight f;
		f.crumple(0);
		f.until(146);
		f.hit(0, 12, fresh_counter);
		check(!f.advance()[0].counter, "only a new counter starts a new delay");
		f.hit(0, 4);
		check(f.advance()[0] == hud::indicator{2, 16});
		f.until(157);
		check(f.advance()[0].counter == fresh_counter);
		f.until(220);
		check(f.advance()[0] == hud::indicator{2, 16, false, fresh_counter});
	}
}

PBD_TEST(PbdMatchIndicators, CorrectingAnEarlyFollowUpRestoresTheUnusedBreak)
{
	fight f;
	f.crumple(1);
	f.until(135);
	const auto saved = f.state;
	const u32 prefix = f.index;
	f.hit(1, 8);
	check(!f.advance(prefix)[1].hits, "the predicted combo is private");
	f.rows.restore(prefix);
	f.state = saved;
	f.index = prefix;
	f.advance(prefix);
	f.hit(1, 12);
	check(!f.advance(prefix)[1].hits);
	f.hit(1, 4);
	check(!f.advance(prefix + 2)[1].hits, "only the new opener has been confirmed");
	check(f.advance()[1].damage == 16, "neither the counter hit nor the discarded hit belongs to the new combo");
}

PBD_TEST(PbdMatchIndicators, TradesCountSeparatelyButNeverPunishAndThrowsDoNotChain)
{
	fight f;
	f.commit(0, 130);
	f.commit(1, 120);
	f.until(135);
	f.hit(0, 7, true);
	f.hit(1, 12);
	const auto trade = f.advance();
	check(trade == hud::picture{});
	f.until(146);
	check(f.advance()[0] == hud::indicator{0, 0, false, true});
	f.hit(0, 1);
	f.hit(1, 2);
	auto both = f.advance();
	check(both[0].hits == 2 && both[0].damage == 8 && both[1].damage == 14);
	f.commit(0, 300, 30, true);
	f.state.life[1] -= 5u << 16;
	check(!f.advance()[0].hits && !f.advance()[1].hits);
	f.hit(0, 10);
	check(!f.advance()[0].hits);
}

PBD_TEST(PbdMatchIndicators, TheSharedBlockAndWhiffVerdictsWorkInBothDirections)
{
	for (unsigned side : {0u, 1u})
		for (bool blocked : {true, false})
		{
			fight f;
			f.commit(1 - side, 120);
			f.until(113);
			if (blocked)
			{
				hud::strike block;
				block.attack = 120;
				block.kind = contact::block;
				block.recovery = ready_on(40);
				f.rows.events()->apply({1 - side, 114, block});
				f.advance();
				f.rows.events()->apply({side, 115, hud::move{220, 1, 1, 0, 0, 0, false, false, 0, 0, 20, ready_on(12)}});
			}
			f.until(126);
			f.commit(side, 130);
			f.until(135);
			f.hit(side, 10, true);
			f.until(145);
			check(f.advance() == hud::picture{});
			const auto words = f.advance();
			check(words[side].punish && !words[side].counter && !words[1 - side].punish);
			check(!hud::shown(words, {true, false, true})[side].punish);
			check(f.rows.boundary(++f.index, ~0u, f.state)[side].punish, "paused");
			f.until(203);
			check(f.advance()[side].punish);
			check(f.advance()[side] == hud::indicator{0, 0, true, false});
			check(f.advance() == hud::picture{});
		}
}

PBD_TEST(PbdMatchIndicators, AHitBeforeAParriedFighterCanActIsAPunish)
{
	enum class follow
	{
		in_time,
		late,
		guard,
		acted
	};
	for (unsigned side : {0u, 1u})
		for (bool holder_first : {true, false})
			for (auto way : {follow::in_time, follow::late, follow::guard, follow::acted})
			{
				fight f;
				f.commit(1 - side, 120);
				f.until(113);
				// The parry starts on 114. Its victim's first free frame is 160.
				f.hold(side, 47, holder_first);
				check(f.advance() == hud::picture{});
				f.rows.events()->apply({1 - side, 117, hud::move{307, 1, 1, 0, 0x2821, 0, false, false, 0, 0, 52, ready_on(44)}});
				f.until(147);
				check(f.advance() == hud::picture{}, "a parry alone has no word");
				f.commit(side, 130);
				if (way == follow::acted)
					f.rows.events()->apply({1 - side, 149, hud::move{248, 1, 1, 0, 0x2821, 0, true, false, 0, 0, 20, ready_on(20)}});
				f.until(way == follow::late ? 160 : 159);
				f.hit(side, 10, false, way == follow::guard);
				check(f.advance() == hud::picture{});
				const auto words = f.word();
				check(words[side] == hud::indicator{0, 0, way == follow::in_time, false});
				check(words[1 - side] == hud::indicator{});
			}
}

PBD_TEST(PbdMatchIndicators, AParriedAttackNeedsNoReadableActiveFramesToLeaveItsFighterOpen)
{
	enum class caught
	{
		unread,
		second_hit,
		unread_second_hit
	};
	for (unsigned side : {0u, 1u})
		for (bool holder_first : {true, false})
			for (auto attack : {caught::unread, caught::second_hit, caught::unread_second_hit})
				for (u32 at : {159u, 160u, 161u})
				{
					fight f;
					const auto part = [&](u32 cursor, u32 first, u32 last)
					{
						f.rows.events()->apply({1 - side, f.state.now + 1, hud::move{120 + cursor, cursor, 1, false, 0, 0, true, false, first, last, 40, ready_on(40)}});
					};
					if (attack == caught::unread)
						part(1, 0, 0);
					else
					{
						// The first hit is blocked and the string goes on part way into its next move.
						f.commit(1 - side, 120);
						f.until(113);
						hud::strike block;
						block.attack = 120;
						block.kind = contact::block;
						block.recovery = ready_on(40);
						f.rows.events()->apply({1 - side, 114, block});
						f.until(117);
						part(4, attack == caught::second_hit ? 10 : 0, attack == caught::second_hit ? 11 : 0);
					}
					f.until(123);
					f.hold(side, 37, holder_first);
					f.until(147);
					f.commit(side, 130);
					f.until(at - 1);
					f.hit(side, 10);
					check(f.advance() == hud::picture{});
					const auto words = f.word();
					check(words[side] == hud::indicator{0, 0, at <= 160, false} && words[1 - side] == hud::indicator{});
				}
}

PBD_TEST(PbdMatchIndicators, OnlyAParryOpensAFighterWhoseAttackHasNoName)
{
	enum class way
	{
		throw_attempt,
		damage,
		escape,
		after_a_hit
	};
	for (unsigned side : {0u, 1u})
		for (bool holder_first : {true, false})
			for (auto how : {way::throw_attempt, way::damage, way::escape, way::after_a_hit})
			{
				fight f;
				const auto motion = [&](unsigned who, bool own)
				{
					f.rows.events()->apply({who, f.state.now + 1, hud::move{own ? 240u : 241u, 1, 1, 0, 0, 0, own, false, 0, 0, 60, ready_on(60)}});
				};
				motion(1 - side, true);
				if (how == way::throw_attempt)
					f.commit(side, 130);
				if (how == way::after_a_hit)
				{
					f.commit(side, 130);
					f.until(113);
					f.hit(side, 5);
					f.advance();
					motion(1 - side, false);
					motion(side, true);
				}
				f.until(115);
				f.hold(side, 60, holder_first);
				f.until(130);
				if (how == way::damage)
					f.take(side, 5);
				if (how == way::escape)
					f.hold(1 - side, 60, holder_first);
				f.until(144);
				f.commit(side, 130);
				f.until(159);
				f.hit(side, 10);
				f.advance();
				check(f.word() == hud::picture{});
			}
}

PBD_TEST(PbdMatchIndicators, AThrowsWordNamesWhatItCaughtAndStartsWithItsDamage)
{
	struct attempt
	{
		u32 caught;
		bool blocked, punish, counter;
	};
	// The victim's attack is active on 114 and 115 and free on 139.
	for (const auto& [caught, blocked, punish, counter] : {attempt{110, false, false, true}, {115, false, false, true}, {116, false, true, false},
			 {139, false, true, false}, {130, true, true, false}, {140, false, false, false}})
		for (unsigned side : {0u, 1u})
			for (bool holder_first : {true, false})
			{
				fight f;
				f.commit(1 - side, 120);
				if (blocked)
				{
					f.until(113);
					hud::strike block;
					block.attack = 120;
					block.kind = contact::block;
					block.recovery = ready_on(40);
					f.rows.events()->apply({1 - side, 114, block});
				}
				f.until(caught);
				f.hold(side, 121, holder_first);
				const auto damage = caught + 40;
				while (f.state.now + 1 < damage)
					check(f.advance() == hud::picture{}, "nothing tells the fighters whether it was escaped");
				f.take(side, 4);
				check(f.advance() == hud::picture{});
				const auto words = f.word();
				check(words[side] == hud::indicator{0, 0, punish, counter} && words[1 - side] == hud::indicator{});
				f.take(side, 8);
				f.until(damage + hud::punishment::single_end - 2);
				check(f.advance()[side] == hud::indicator{0, 0, punish, counter});
				check(f.advance() == hud::picture{}, "later damage of the same throw does not start the word again");
			}
}

PBD_TEST(PbdMatchIndicators, AHeldFighterWhoTurnsItAroundTakesTheWordAndAnEscapeShowsNone)
{
	for (unsigned side : {0u, 1u})
		for (bool damages : {true, false})
		{
			fight f;
			f.commit(1 - side, 120);
			f.until(113);
			f.hold(side, 121);
			f.until(127);
			// The fighter whose attack was caught answers. A chicken takes life, a broken throw does not.
			f.hold(1 - side, 37);
			f.until(147);
			if (damages)
				f.take(1 - side, 25);
			check(f.advance() == hud::picture{});
			const auto words = f.word();
			check(words[side] == hud::indicator{} && words[1 - side] == hud::indicator{0, 0, false, damages});
		}
	// After an escape a hit on the other fighter is a new exchange, not the answer to a parry.
	fight f;
	f.commit(1, 120);
	f.until(113);
	f.hold(0, 121);
	f.until(127);
	f.hold(1, 60);
	f.until(140);
	f.commit(1, 130);
	f.until(155);
	f.hit(1, 10);
	f.advance();
	check(f.word() == hud::picture{});
}

PBD_TEST(PbdMatchIndicators, CorrectingAThrowOrAParryReplacesItsWord)
{
	fight f;
	f.commit(1, 120);
	f.until(130);
	f.hold(0, 121);
	f.until(149);
	const auto prefix = f.index;
	const auto saved = f.state;
	const auto rewind = [&]
	{
		f.rows.restore(prefix);
		f.index = prefix;
		f.state = saved;
	};
	f.take(0, 10);
	f.advance();
	check(f.word()[0].punish);
	rewind();
	f.advance();
	check(f.word() == hud::picture{}, "the corrected throw was escaped");
	rewind();
	f.take(0, 10);
	f.advance();
	check(f.word()[0].punish);

	fight parry;
	parry.commit(1, 120);
	parry.until(113);
	const auto before = parry.index;
	const auto start = parry.state;
	for (bool parried : {true, false, true})
	{
		parry.rows.restore(before);
		parry.index = before;
		parry.state = start;
		if (parried)
			parry.hold(0);
		parry.until(140);
		parry.commit(0, 130);
		parry.until(154);
		parry.hit(0, 10);
		parry.advance();
		check(parry.word()[0].punish == parried);
	}
}

PBD_TEST(PbdMatchIndicators, OnlyTheOpenerOwnsTheEventAndTheComboExtendsItsLife)
{
	fight f;
	f.hit(0, 4, true);
	f.until(109);
	check(!f.advance()[0].counter);
	check(f.advance()[0].counter);
	f.until(168);
	check(f.advance()[0].counter);
	check(!f.advance()[0].counter);
	f.hit(0, 4, true, true);
	check(!f.advance()[0].counter);
	f.hit(0, 3);
	check(f.advance()[0] == hud::indicator{2, 7});
	f.until(350);
	check(f.advance()[0] == hud::indicator{2, 7, false, true});
	check(f.advance() == hud::picture{});
	f.hit(0, 1, false, true);
	f.advance();
	f.hit(0, 8, true);
	check(f.advance()[0] == hud::indicator{2, 9}, "a later hit cannot change the opener");
}

PBD_TEST(PbdMatchIndicators, CorrectionBeforeElevenErasesTheWordAndLateConfirmationDoesNotDelayItTwice)
{
	fight f;
	const auto original = f.state;
	f.hit(0, 10, true);
	for (unsigned age = 0; age <= 10; ++age)
		check(f.advance(0) == hud::picture{});
	f.rows.restore(0);
	f.state = original;
	f.index = 0;
	for (unsigned age = 0; age <= 15; ++age)
		check(f.advance() == hud::picture{});
	const auto prefix = f.index;
	f.hit(1, 10, true);
	for (unsigned age = 0; age <= 15; ++age)
		check(f.advance(prefix) == hud::picture{});
	check(f.advance(prefix + 1)[1].counter);
}

PBD_TEST(PbdMatchIndicators, MissingReadingsRoundEndRewindAndHistoryLossDiscardStaleWords)
{
	fight f;
	f.hit(0, 0, true);
	check(f.advance() == hud::picture{});
	f.hit(0, 1, true);
	f.until(111);
	check(f.advance()[0].counter);
	check(f.rows.boundary(f.index + 1, f.index + 1, {}) == hud::picture{} && !f.rows.events());
	check(f.rows.boundary(4, 4, f.state) == hud::picture{});
	f.hit(1, 2, true);
	check(f.rows.boundary(0, 0, f.state) == hud::picture{});
	f.index = 0;
	f.hit(0, 1, true);
	f.until(190);
	check(f.advance(1) == hud::picture{}, "never return another tick from a reused slot");
	f.rows.restore(1);
	check(!f.rows.events());
}

PBD_TEST(PbdMatchIndicators, TheFirstHitAfterExpiryCannotBringBackTheOldTotal)
{
	fight f;
	f.hit(0, 7);
	f.advance();
	f.hit(0, 4);
	check(f.advance()[0] == hud::indicator{2, 11});
	f.until(101 + hud::punishment::combo_frames - 2);
	check(f.advance()[0] == hud::indicator{2, 11});
	check(f.advance()[0] == hud::indicator{});
	f.hit(0, 9);
	check(f.advance()[0] == hud::indicator{});
	f.hit(0, 3);
	check(f.advance()[0] == hud::indicator{2, 12});
}

PBD_TEST(PbdMatchIndicators, AnEndedComboCannotStayOnScreenAndFractionalDamageRoundsUp)
{
	fight f;
	check(pbd::practice::damage_dealt(0x20001, 0x10000) == 2);
	f.hit(0, 3);
	f.advance();
	f.hit(0, 2);
	check(f.advance()[0].hits == 2);
	f.rows.events()->apply({1, 102, hud::move{20, 1, 1, 0, 0, 0, true, true, 0, 0, 30, {}}});
	f.until(280);
	check(!f.advance()[0].hits);
}
