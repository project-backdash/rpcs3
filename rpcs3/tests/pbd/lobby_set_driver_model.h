#pragma once

// The lobby set driver tests' set: a manifest, its channel in a fresh temporary directory and the driver writing to it, with
// helpers that record, publish and play out whole games.
#include "pbd_test_directory.h"

#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace lobby_test_state
{
	using pbd::test::check;
	using namespace pbd::set_channel;
	using namespace pbd::match_recording;
	// What a game applied, read with both life bars full unless a test says otherwise.
	inline pbd::lobby_set::context applied(std::uint32_t stage, std::uint32_t left, std::uint32_t right, std::uint32_t rounds = 3,
		bool verified = true)
	{
		pbd::lobby_set::context out{stage, left, right, rounds, verified};
		out.handicap = {pbd::lobby_set::full_handicap, pbd::lobby_set::full_handicap};
		return out;
	}
	inline manifest identity(std::uint32_t first_to = 1, bool chosen = false, bool allow_jinpachi = true)
	{
		manifest m;
		m.session_id = "session-test";
		m.set_id = "set-test";
		m.match_id = "match-test";
		m.local_side = side::left;
		m.left.member_id = "left-test";
		m.left.name = "Left";
		m.left.character_id = "left";
		m.left.row = 12;
		m.right.member_id = "right-test";
		m.right.name = "Right";
		m.right.character_id = "right";
		m.right.row = 32;
		m.game_number = 1;
		m.stage_id = 17;
		m.first_to_games = first_to;
		m.rounds_per_game = 3;
		m.publish_confirmed_inputs = true;
		m.allow_jinpachi = allow_jinpachi;
		if (chosen)
		{
			// Contract 2, in-game selection: no characters and no stage in the manifest; the stock select decides them.
			m.contract = 2;
			m.selection.mode = selection_mode::in_game;
			m.selection.character_seconds = 30;
			m.selection.stage_seconds = 15;
			for (auto* player : {&m.left, &m.right})
			{
				player->character_id.clear();
				player->row = 0;
			}
			m.stage_id = 0;
		}
		return m;
	}
	// The manifest with a test's own changes.
	inline manifest edited(manifest m, const std::function<void(manifest&)>& edit)
	{
		if (edit)
			edit(m);
		return m;
	}
	inline bool add_observation(pbd::lobby_set::driver& driver, std::uint32_t boundary, phase value, std::uint32_t left = 0,
		std::uint32_t right = 0, winner result = winner::none, pbd::lobby_set::context picks = applied(17, 12, 32))
	{
		observation o;
		o.boundary = boundary;
		o.native_phase = value;
		o.phase_verified = true;
		o.result_verified = true;
		o.score_left = left;
		o.score_right = right;
		o.outcome = result;
		return driver.record(o, picks);
	}
	inline bool publish_rows(pbd::lobby_set::driver& driver, std::uint32_t through)
	{
		return driver.publish_through(through, [](std::uint32_t)
			{
				return true;
			},
			[](std::uint32_t)
			{
				return pbd::lobby_set::input_records{{0x0040, 0x0020}, {0x0040, 0x0020}, true};
			},
			[](std::uint32_t boundary)
			{
				return pbd::lobby_set::sync_facts{boundary, 0, 0x8000007b + boundary, 17, 7, 0, {11, 22, 33}, true};
			});
	}
	// Left wins three straight rounds; the match end is 11.
	inline void win_rounds(pbd::lobby_set::driver& driver)
	{
		check(add_observation(driver, 0, phase::vs));
		check(add_observation(driver, 1, phase::character_intro));
		for (std::uint32_t won = 1, boundary = 2; won <= 3; ++won)
		{
			check(add_observation(driver, boundary++, phase::round_intro));
			check(add_observation(driver, boundary++, phase::fight));
			check(add_observation(driver, boundary++, phase::round_result, won));
		}
	}
	inline void win_game(pbd::lobby_set::driver& driver)
	{
		win_rounds(driver);
		check(add_observation(driver, 11, phase::match_end, 3, 0, winner::left));
		check(publish_rows(driver, 11));
		check(driver.complete());
	}
	struct sample_document
	{
		const pbd::test::temporary_directory scratch;
		const std::filesystem::path& directory = scratch.path;
		channel events;
		std::string record_lost, stream_ended;
		// The digest of a chunk of inputs cannot be made.
		bool digest_fails = false;
		pbd::lobby_set::driver driver;
		explicit sample_document(std::uint32_t first_to = 1, bool chosen = false, bool ban_jinpachi = false,
			std::function<std::shared_ptr<const std::string>()> start_record = {}, const std::function<void(manifest&)>& edit = {})
			: events(directory, edited(identity(first_to, chosen, !ban_jinpachi), edit)), driver(
																							  events,
																							  [this](const std::vector<std::uint8_t>&)
																							  {
																								  if (digest_fails)
																									  throw std::bad_alloc();
																								  return std::string(64, 'a');
																							  },
																							  std::move(start_record), std::string(64, 'e'), {},
																							  [this](const char* why)
																							  {
																								  record_lost = why;
																							  },
																							  [this](const char* why)
																							  {
																								  stream_ended += why;
																							  })
		{
		}
		bool begin(bool clean = true, bool round_state = false, bool from_start = false, bool ban_jinpachi = false)
		{
			pbd::lobby_set::clean_start start{123, 7, std::string(64, 'b'), "NPUB30009", clean};
			using pbd::lobby_set::stream_start;
			start.stream = from_start ? stream_start::from_selection : round_state ? stream_start::round_call :
			                                                                         stream_start::any_intro;
			start.ban_jinpachi = ban_jinpachi;
			return driver.begin(0, 0x8000007b, std::move(start));
		}
		json_value read(std::uint64_t serial)
		{
			const auto source = read_text(directory / ("set-event-" + std::to_string(serial) + ".json"));
			check(source.value);
			const auto parsed = json_parser(*source.value).parse();
			check(parsed.value);
			return *parsed.value;
		}
		bool record(std::uint32_t boundary, phase value, std::uint32_t left = 0, std::uint32_t right = 0, winner result = winner::none,
			pbd::lobby_set::context picks = applied(17, 12, 32))
		{
			return add_observation(driver, boundary, value, left, right, result, picks);
		}
		bool publish(std::uint32_t through)
		{
			return publish_rows(driver, through);
		}
		// Rounds trade to 2-2, then a double K.O. gives both fighters their third round in one update: the game is drawn at 3-3.
		// Boundaries 0..17; the match end is 17. Two input packets preserve every boundary before its result.
		void drawn_game()
		{
			check(record(0, phase::vs));
			check(record(1, phase::character_intro));
			const std::array<std::pair<std::uint32_t, std::uint32_t>, 4> traded{{{1, 0}, {1, 1}, {2, 1}, {2, 2}}};
			std::uint32_t boundary = 2;
			for (const auto& [left, right] : traded)
			{
				check(record(boundary++, phase::round_intro));
				check(record(boundary++, phase::fight));
				check(record(boundary++, phase::round_result, left, right));
			}
			check(record(boundary++, phase::round_intro));
			check(record(boundary++, phase::fight));
			check(record(boundary++, phase::round_result, 3, 3));
			check(boundary == 17 && record(17, phase::match_end, 3, 3, winner::draw));
			check(publish(17));
			check(driver.complete());
			check(events.last_event() == 5);
			check(read(2).find("firstFrame")->text == "0" && read(2).find("frameCount")->text == "15");
			check(read(3).find("firstFrame")->text == "15" && read(3).find("frameCount")->text == "2");
		}
		// win_game's events: game_started, confirmed_inputs, game_result, then set_ended in a first-to-one set or
		// between_games_ready in a longer one.
		void won_game()
		{
			win_game(driver);
			check(events.last_event() == 4);
		}
	};
} // namespace lobby_test_state
