#include "stdafx.h"
#include "pbd_first_run_report.h"
#include "pbd_scripted_pad.h"

#include "Emu/Cell/Modules/cellPad.h"
#include "Emu/Cell/Modules/pbd_input_script_runtime.h"
#include "Emu/Io/pad_types.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Input/pad_thread.h"
#include "Utilities/File.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace pbd::first_run_report
{
	namespace
	{
		struct observation
		{
			u64 poll = 0;
			usz event_index = 0, action = 0;
			bool fields_read = false;
			u32 scene = ~0u, subscene = ~0u, mode = ~0u;
			std::array<u8, 6> option_bytes{};
			u8 rounds_preference = 0xff, rounds_to_win = 0xff, mode_copy = 0xff;
		};

		std::vector<observation>& observations()
		{
			static std::vector<observation> rows;
			return rows;
		}

		std::string observations_json()
		{
			const auto& rows = observations();
			std::string text = "[";
			for (usz i = 0; i < rows.size(); ++i)
			{
				const auto& row = rows[i];
				if (i)
					text += ',';
				text += pbd::json::object_writer{}
				            .integer("action", row.action)
				            .integer("event_index", row.event_index)
				            .integer("poll", row.poll)
				            .boolean("fields_read", row.fields_read)
				            .integer("scene", row.scene)
				            .integer("subscene", row.subscene)
				            .integer("mode_word", row.mode)
				            .integer_array("options_10684964_10684969", row.option_bytes)
				            .integer("rounds_preference_index", row.rounds_preference)
				            .integer("rounds_to_win", row.rounds_to_win)
				            .integer("mode_copy", row.mode_copy)
				            .text();
			}
			text += ']';
			return text;
		}
	} // namespace

	void observe(const pbd::input_script_output& scripted)
	{
		observation row;
		row.poll = scripted.poll;
		row.event_index = scripted.event_index;
		row.action = scripted.completed_action;
		std::array<be_t<u32>, 2> scene{};
		be_t<u32> mode{};
		row.fields_read = pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene) &&
		                  pbd::guest_memory::access(pbd::supported_game::game_mode_address, &mode, sizeof(mode), false) &&
		                  pbd::guest_memory::access(game_address::save_preferences, row.option_bytes.data(), row.option_bytes.size(), false) &&
		                  pbd::guest_memory::access(game_address::rounds_option, &row.mode_copy, sizeof(row.mode_copy), false);
		if (row.fields_read)
		{
			row.scene = scene[0];
			row.subscene = scene[1];
			row.mode = mode;
			row.rounds_preference = row.option_bytes[1];
			row.rounds_to_win = row.rounds_preference < 0xff ? row.rounds_preference + 1 : 0xff;
		}
		observations().push_back(row);
		pbd_input_script_log.notice("First-run observation action %u/%u poll %u: scene %u/%u mode %u rounds raw %u decoded %u copy %u",
			row.action, scripted.completed_actions_total, row.poll, row.scene, row.subscene, row.mode,
			row.rounds_preference, row.rounds_to_win, row.mode_copy);
	}

	bool write(const pad_read::port_read& r, const pbd::input_script_output& scripted,
		const pbd::env::native_char* verification_path, const pbd::env::native_char* run_id_wide, const pbd::env::native_char* exe_sha_wide)
	{
		std::array<be_t<u32>, 2> scene{};
		be_t<u32> mode{};
		u8 rounds_preference = 0xff, rounds_source = 0xff;
		const bool fields_read = pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene) &&
		                         pbd::guest_memory::access(pbd::supported_game::game_mode_address, &mode, sizeof(mode), false) &&
		                         pbd::guest_memory::access(game_address::save_rounds, &rounds_preference, sizeof(rounds_preference), false) &&
		                         pbd::guest_memory::access(game_address::rounds_option, &rounds_source, sizeof(rounds_source), false);
		const bool final_neutral = scripted.sample.digital1 == 0 && scripted.sample.digital2 == 0 &&
		                           scripted.sample.sticks[0] == 128 && scripted.sample.sticks[1] == 128 &&
		                           scripted.sample.sticks[2] == 128 && scripted.sample.sticks[3] == 128;
		const bool virtual_ports = pad_read::virtual_pads(r);
		const auto neutral = [](const CellPadData& value)
		{
			return value.button[CELL_PAD_BTN_OFFSET_DIGITAL1] == 0 && value.button[CELL_PAD_BTN_OFFSET_DIGITAL2] == 0 &&
			       value.button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X] == 128 && value.button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y] == 128 &&
			       value.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X] == 128 && value.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y] == 128;
		};
		const bool pads_neutral = final_neutral && virtual_ports && neutral(r.handler.GetPads()[1]->ldd_data);
		const bool observations_complete = observations().size() == scripted.completed_actions_total;
		const bool capture_valid = fields_read && observations_complete && u32{scene[0]} == pbd::supported_game::scene::character_select &&
		                           u32{scene[1]} == pbd::supported_game::scene::nothing_pending && u32{mode} == 4 &&
		                           rounds_preference == 2 && rounds_source == 3 && pads_neutral;
		const pbd::env::native_string_view run_wide(run_id_wide), sha_wide(exe_sha_wide);
		const std::string run_id(run_wide.begin(), run_wide.end()), exe_sha(sha_wide.begin(), sha_wide.end());
		const std::string rows = observations_json();
		const auto options = pbd::json::object_writer{}
		                         .string("mode", fields_read && u32{mode} == pbd::supported_game::versus_mode ? "vs_battle" : "unknown")
		                         .integer("mode_word", fields_read ? u32{mode} : ~0u)
		                         .integer("rounds_preference_index", rounds_preference)
		                         .integer("rounds_to_win", rounds_source)
		                         .text();
		const auto pad_state = pbd::json::object_writer{}
		                           .integer_array("virtual_ports", std::array{0, 1})
		                           .boolean("connected", virtual_ports)
		                           .boolean("neutral", pads_neutral)
		                           .value("neutral_basis", R"(["final_input_tape_sample_port0","connected_ldd_port1"])")
		                           .text();
		const auto text = pbd::json::object_writer{}
		                      .string("schema", "dr2026-first-run-verification-v1")
		                      .string("emitter", "dr2026-first-run-native")
		                      .string("run_id", run_id)
		                      .string("producer_executable_sha256", exe_sha)
		                      .boolean("capture_valid", capture_valid)
		                      .integer("scene", fields_read ? u32{scene[0]} : ~0u)
		                      .integer("subscene", fields_read ? u32{scene[1]} : ~0u)
		                      .value("effective_options", options)
		                      .value("pads", pad_state)
		                      .boolean("observations_complete", observations_complete)
		                      .integer("expected_actions", scripted.completed_actions_total)
		                      .value("observations", rows)
		                      .integer("tape_final_poll", scripted.poll)
		                      .line();
		return publish(verification_path, text, scripted.poll, capture_valid);
	}

	bool publish(const pbd::env::native_char* path, std::string_view text, u64 poll, bool capture_valid)
	{
		bool committed = false;
		pbd::try_optional([&]
			{
				fs::pending_file out;
				committed = out.open(pbd::env::to_utf8(path)) && out.file.write_checked(text.data(), text.size()) == text.size() && out.commit(true, true);
			});
		if (!committed)
		{
			pbd_input_script_log.error("First-run native verification output could not be written; refusing capture");
			return false;
		}
		pbd_input_script_log.warning("First-run native verification at tape poll %u: %s", poll, capture_valid ? "PASS" : "REFUSED");
		return capture_valid;
	}
} // namespace pbd::first_run_report
