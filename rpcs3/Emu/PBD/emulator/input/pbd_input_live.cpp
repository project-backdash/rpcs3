#include "Emu/PBD/emulator/input/pbd_input_live.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_input_command_parser.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/System.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Utilities/File.h"
#include "Utilities/StrFmt.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace pbd
{
	namespace
	{
		// Where each side's cursor starts at the character select, and the saved last characters that go with a VS checkpoint.
		constexpr std::array<u32, 2> start_cursors{5, 6};
	} // namespace

	input_live& input_live::get()
	{
		static input_live instance;
		return instance;
	}

	std::pair<u16, u16> input_live::next(const pad_facts& pads)
	{
		m_poll++;
		if (const auto scene = read_field(field_ref{"scene", pbd::supported_game::scene_address, 4}); scene && *scene != m_scene_value)
		{
			m_scene_value = *scene;
			m_scene_since = m_poll;
		}
		if (m_finished)
			return {0, 0};
		if (!m_started)
		{
			m_started = true;
			m_last_command_poll = m_poll;
			write_observation(command{0, "ready"}, "ready", read_all(), {});
		}
		if (!m_active)
		{
			if (m_poll - m_last_command_poll > m_deadman_polls)
			{
				write_observation(command{m_seq, "deadman"}, "deadman", read_all(), {});
				finish(false);
				return {0, 0};
			}
			if (m_poll % 2 == 0)
				try_load_command();
			if (!m_active)
				return {0, 0};
		}
		return step(pads);
	}

	void input_live::note_intercepted()
	{
		m_intercepted++;
		if (m_active && m_phase != phase::ack && m_phase != phase::idle)
		{
			m_history_ok = false;
			write_observation(m_cmd, "intercepted", read_all(), {});
			end_command();
		}
	}

	input_live::input_live()
	{
#if defined(_WIN32) || defined(__linux__)
		const pbd::env::native_char* dir = pbd::configuration::current().find_native("PBD_INPUT_LIVE_DIR");
		if (!dir || !*dir)
			return;
		m_dir = std::filesystem::path(dir);
		const auto text = [](std::string_view name)
		{
			return pbd::configuration::current().read_utf8(name).value_or("");
		};
		const bool replay_session_gate = text("PBD_SESSION") == "1" && !text("PBD_REPLAY_V2_GAME").empty();
		for (const char* conflicting : {"PBD_INPUT_TAPE", "PBD_PEER_ROLE",
#ifdef PBD_DIAGNOSTIC_BUILD
				 "PBD_PAD_SYNTH",
#endif
				 "PBD_INPUT_TAPE_SAVESTATE"})
		{
			const pbd::env::native_char* v = pbd::configuration::current().find_native(conflicting);
			if (v && *v)
			{
				m_refusal = "conflicting environment variable set";
				return;
			}
		}
		if (!replay_session_gate)
		{
			const pbd::env::native_char* session = pbd::configuration::current().find_native("PBD_SESSION");
			if (session && *session)
			{
				m_refusal = "conflicting environment variable set";
				return;
			}
		}
		std::error_code ec;
		if (!m_dir.is_absolute() || !std::filesystem::is_directory(m_dir, ec))
		{
			m_refusal = "PBD_INPUT_LIVE_DIR must be an existing absolute directory";
			return;
		}
		m_run_id = text("PBD_INPUT_LIVE_RUN_ID");
		m_exe_sha = text("PBD_FIRST_RUN_EXE_SHA256");
		if (const auto kind = text("PBD_FIRST_RUN_CHECKPOINT_KIND"); !kind.empty())
			m_checkpoint_kind = kind;
		if (m_run_id.empty() || m_run_id.size() > 80)
		{
			m_refusal = "PBD_INPUT_LIVE_RUN_ID missing";
			return;
		}
		if (m_checkpoint_kind != "vs" && m_checkpoint_kind != "practice")
		{
			m_refusal = "PBD_FIRST_RUN_CHECKPOINT_KIND must be vs or practice";
			return;
		}
		if (const pbd::env::native_char* verify = pbd::configuration::current().find_native("PBD_FIRST_RUN_VERIFY_PATH"); verify && *verify)
			m_verify_path = verify;
		if (const auto deadman = text("PBD_INPUT_LIVE_DEADMAN_POLLS"); !deadman.empty())
			m_deadman_polls = std::clamp<u64>(std::strtoull(deadman.c_str(), nullptr, 10), 300, 36000);
		m_enabled = true;
#endif
	}

	std::optional<u64> input_live::read_field(const field_ref& f)
	{
		std::array<u8, 4> bytes{};
		if (!pbd::guest_memory::access(f.addr, bytes.data(), f.width, false))
			return std::nullopt;
		u64 value = 0;
		for (u32 i = 0; i < f.width; i++)
			value = (value << 8) | bytes[i]; // guest memory is big-endian
		return value;
	}

	std::vector<std::pair<std::string, std::optional<u64>>> input_live::read_all() const
	{
		std::vector<std::pair<std::string, std::optional<u64>>> out;
		for (const auto& f : known_fields)
			out.emplace_back(f.name, read_field(field_ref{f.name, f.addr, f.width}));
		for (const auto& p : m_cmd.ack)
		{
			if (std::none_of(out.begin(), out.end(), [&](const auto& field) { return field.first == p.field.name; }))
				out.emplace_back(p.field.name, read_field(p.field));
		}
		return out;
	}

	std::string input_live::to_json(const std::vector<std::pair<std::string, std::optional<u64>>>& values)
	{
		std::string s = "{";
		for (usz i = 0; i < values.size(); i++)
		{
			if (i)
				s += ',';
			if (values[i].second)
				fmt::append(s, "\"%s\":%u", values[i].first, *values[i].second);
			else
				fmt::append(s, "\"%s\":null", values[i].first);
		}
		return s + "}";
	}

	void input_live::try_load_command()
	{
		const auto path = m_dir / fmt::format("cmd-%06u.txt", m_seq);
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return;
		fs::file file(pbd::env::to_utf8(path));
		if (!file)
			return;
		const std::string text = file.to_string();
		file.close();
		m_cmd_poll = m_phase_poll = m_poll;
		m_last_command_poll = m_poll;
		m_stable = 0;
		m_press_poll = m_release_poll = 0;
		m_pressed_polls = m_released_polls = 0;
		m_pre.clear();
		command cmd;
		std::string error;
		input_command_parser reader{m_run_id, m_seq, cmd, error};
		if (!reader.parse(text))
		{
			m_cmd = command{m_seq, "refused"};
			write_observation(m_cmd, "refused:" + error, read_all(), {});
			m_history.push_back(pbd::json::object_writer{}
					.integer("seq", m_seq)
					.string("op", "refused")
					.string("status", "refused")
					.text());
			m_history_ok = false;
			m_seq++;
			return;
		}
		m_cmd = std::move(cmd);
		m_active = true;
		for (const auto& p : m_cmd.ack)
			if (const auto v = read_field(p.field))
				m_pre.emplace_back(p.field.name, *v);
		m_phase = m_cmd.op == "press" ? phase::pre : m_cmd.op == "wait" ? phase::ack :
		                                                                  phase::idle;
	}

	bool input_live::evaluate() const
	{
		if (m_cmd.ack.empty())
			return true;
		bool any = false, all = true;
		for (const auto& p : m_cmd.ack)
		{
			const auto v = read_field(p.field);
			bool ok = false;
			if (v)
			{
				switch (p.op)
				{
				case cmp::eq: ok = *v == p.value; break;
				case cmp::ne: ok = *v != p.value; break;
				case cmp::lt: ok = *v < p.value; break;
				case cmp::gt: ok = *v > p.value; break;
				case cmp::changed:
					for (const auto& [name, before] : m_pre)
						if (name == p.field.name)
							ok = *v != before;
					break;
				}
			}
			any |= ok;
			all &= ok;
		}
		return m_cmd.ack_any ? any : all;
	}

	std::pair<u16, u16> input_live::step(const pad_facts& pads)
	{
		const u64 in_phase = m_poll - m_phase_poll;
		switch (m_phase)
		{
		case phase::idle:
			// observe / checkpoint / stop act at once
			if (m_cmd.op == "observe")
			{
				complete("done");
			}
			else if (m_cmd.op == "stop")
			{
				complete("stopped");
				finish(false);
			}
			else if (m_cmd.op == "checkpoint")
			{
				checkpoint(pads);
			}
			return {0, 0};
		case phase::pre:
			// at least two neutral polls before the press
			if (in_phase >= 2)
			{
				m_phase = phase::press;
				m_phase_poll = m_poll;
				m_press_poll = static_cast<u32>(m_poll - m_cmd_poll);
				m_pressed_polls = 1;
				return {m_cmd.digital1, m_cmd.digital2};
			}
			return {0, 0};
		case phase::press:
			if (m_pressed_polls >= m_cmd.hold_polls)
			{
				m_phase = m_cmd.release_polls == 1 ? phase::ack : phase::release;
				m_phase_poll = m_poll;
				m_release_poll = static_cast<u32>(m_poll - m_cmd_poll);
				m_released_polls = 1;
				return {0, 0};
			}
			m_pressed_polls++;
			return {m_cmd.digital1, m_cmd.digital2};
		case phase::release:
			if (++m_released_polls >= m_cmd.release_polls)
			{
				m_phase = phase::ack;
				m_phase_poll = m_poll;
			}
			return {0, 0};
		case phase::ack:
			if (evaluate())
			{
				if (++m_stable >= m_cmd.stable_polls)
					complete(m_cmd.ack.empty() ? "done" : "acked");
			}
			else
				m_stable = 0;
			if (m_active && in_phase >= m_cmd.timeout_polls)
				complete("timeout");
			return {0, 0};
		}
		return {0, 0};
	}

	void input_live::complete(const std::string& status)
	{
		const auto values = read_all();
		std::vector<std::string> files;
		for (usz i = 0; i < m_cmd.dumps.size(); ++i)
		{
			const auto& d = m_cmd.dumps[i];
			std::vector<u8> buffer(d.size);
			const bool repeated = std::any_of(m_cmd.dumps.begin(), m_cmd.dumps.begin() + i, [&](const auto& prior) { return prior.addr == d.addr; });
			const auto name = repeated ? fmt::format("dump-%06u-%08x-%u.bin", m_cmd.seq, d.addr, i) :
			                             fmt::format("dump-%06u-%08x.bin", m_cmd.seq, d.addr);
			if (pbd::guest_memory::access(d.addr, buffer.data(), d.size, false))
			{
				fs::file out(pbd::env::to_utf8(m_dir / name), fs::rewrite);
				if (out && out.write_checked(buffer.data(), buffer.size()) == buffer.size())
					files.push_back(name);
			}
		}
		write_observation(m_cmd, status, values, files);
		m_history.push_back(pbd::json::object_writer{}
				.integer("seq", m_cmd.seq)
				.string("op", m_cmd.op)
				.string("status", status)
				.integer("poll", m_poll)
				.value("fields", to_json(values))
				.text());
		if (status == "timeout")
			m_history_ok = false;
		end_command();
	}

	void input_live::end_command()
	{
		m_active = false;
		m_phase = phase::idle;
		m_seq++;
		m_last_command_poll = m_poll;
	}

	void input_live::write_observation(const command& cmd, const std::string& status, const std::vector<std::pair<std::string, std::optional<u64>>>& values,
		const std::vector<std::string>& dumps) const
	{
		bool read = true;
		for (const auto& v : values)
			read &= v.second.has_value();
		std::string dump_list = "[";
		for (usz i = 0; i < dumps.size(); i++)
			fmt::append(dump_list, "%s\"%s\"", i ? "," : "", dumps[i]);
		dump_list += "]";
		const auto text = pbd::json::object_writer{}
		                      .string("schema", "dr2026-input-live-obs-v1")
		                      .string("run_id", m_run_id)
		                      .integer("seq", cmd.seq)
		                      .string("op", cmd.op)
		                      .string("status", status)
		                      .integer("poll", m_poll)
		                      .integer("command_poll", m_cmd_poll)
		                      .integer("press_offset", m_press_poll)
		                      .integer("release_offset", m_release_poll)
		                      .integer_array("buttons", std::array{cmd.digital1, cmd.digital2})
		                      .integer("intercepted_polls", m_intercepted)
		                      .integer("pressed_polls", m_pressed_polls)
		                      .integer("released_polls", m_released_polls)
		                      .boolean("fields_read", read)
		                      .value("fields", to_json(values))
		                      .value("dumps", dump_list)
		                      .line();
		const auto final_path = m_dir / fmt::format("obs-%06u.json", cmd.seq);
		const auto temp_path = m_dir / fmt::format("obs-%06u.json.tmp", cmd.seq);
		{
			fs::file out(pbd::env::to_utf8(temp_path), fs::rewrite);
			if (!out || out.write_checked(text.data(), text.size()) != text.size())
				return;
		}
		fs::rename(pbd::env::to_utf8(temp_path), pbd::env::to_utf8(final_path), true);
	}

	input_live::checkpoint_reading input_live::read_checkpoint(bool at_boundary)
	{
		checkpoint_reading capture;
		// Capture kinds share the scene-stability, mapping, neutral-pad and build-binding gates, but validate their native
		// gameplay modes separately. Practice keeps its one-human ownership and never overwrites the session save fields.
		const auto get = [](const char* name, u32 addr, u8 width)
		{
			return read_field(field_ref{name, addr, width});
		};
		capture.practice = m_checkpoint_kind == "practice";
		capture.prefs_read = pbd::guest_memory::access(game_address::save_preferences, capture.prefs.data(), capture.prefs.size(), false);
		capture.keys_read = pbd::guest_memory::access(game_address::save_keys, capture.keys.data(), capture.keys.size(), false);
		capture.scene = get("scene", pbd::supported_game::scene_address, 4);
		capture.subscene = get("subscene", pbd::supported_game::subscene_address, 4);
		capture.mode = get("mode", pbd::supported_game::game_mode_address, 4);
		capture.source = get("rounds_source", game_address::rounds_option, 1);
		capture.mode_req = get("mode_req", game_address::scene_request, 4);
		capture.cursor1 = get("cursor1", game_address::select_record(0), 4);
		capture.cursor2 = get("cursor2", game_address::select_record(1), 4);
		capture.hand1 = get("handicap_p1", game_address::handicaps[0], 2);
		capture.hand2 = get("handicap_p2", game_address::handicaps[1], 2);
		capture.hand3 = get("handicap_s1", game_address::select_record(0) + game_address::select_handicap, 2);
		capture.hand4 = get("handicap_s2", game_address::select_record(1) + game_address::select_handicap, 2);
		capture.human = get("human_mask", game_address::human_mask, 4);
		capture.pad1 = get("select_pad_p1", game_address::select_record(0) + game_address::select_pad, 1);
		capture.pad2 = get("select_pad_p2", game_address::select_record(1) + game_address::select_pad, 1);
		// The VS options digest requires these saved characters before capture; Practice preserves the save's character fields.
		capture.found1 = get("saved_last_p1", game_address::save_last_characters[0], 4);
		capture.found2 = get("saved_last_p2", game_address::save_last_characters[1], 4);
		if (at_boundary && !capture.practice && capture.found1 && capture.found2 &&
			(*capture.found1 != start_cursors[0] || *capture.found2 != start_cursors[1]))
		{
			be_t<u32> agreed1{start_cursors[0]}, agreed2{start_cursors[1]};
			// The verification record keeps the values found (saved_last_characters_found); a failed write fails the check below.
			pbd::guest_memory::access(game_address::save_last_characters[0], &agreed1, sizeof(agreed1), true);
			pbd::guest_memory::access(game_address::save_last_characters[1], &agreed2, sizeof(agreed2), true);
		}
		capture.last1 = get("saved_last_p1", game_address::save_last_characters[0], 4);
		capture.last2 = get("saved_last_p2", game_address::save_last_characters[1], 4);
		constexpr std::array<u8, 6> agreed_vs_prefs{1, 2, 2, 0, 0, 0};
		constexpr std::array<u8, 6> agreed_practice_prefs{1, 1, 2, 0, 0, 0};
		constexpr std::array<u8, 16> default_keys{0, 0, 0, 0, 2, 4, 3, 1, 0, 0, 0, 0, 2, 4, 3, 1};
		const auto& agreed_prefs = capture.practice ? agreed_practice_prefs : agreed_vs_prefs;
		capture.prefs_ok = capture.prefs_read && std::equal(agreed_prefs.begin(), agreed_prefs.end(), capture.prefs.begin());
		capture.keys_ok = capture.keys_read && capture.keys == default_keys;
		capture.fields_read = capture.prefs_read && capture.keys_read && capture.scene && capture.subscene && capture.mode && capture.source &&
		                      capture.mode_req && capture.cursor1 && capture.cursor2 && capture.hand1 && capture.hand2 && capture.hand3 && capture.hand4 &&
		                      capture.human && capture.pad1 && capture.pad2 && capture.last1 && capture.last2;
		return capture;
	}

	std::vector<input_live::check> input_live::checkpoint_checks(const checkpoint_reading& capture, const pad_facts& pads, bool at_boundary) const
	{
		const bool read = capture.fields_read;
		const bool at_select = read && *capture.scene == pbd::supported_game::scene::character_select &&
		                       *capture.subscene == pbd::supported_game::scene::nothing_pending;
		const bool cursors = read && *capture.cursor1 == start_cursors[0] && *capture.cursor2 == start_cursors[1];
		const bool no_request = read && *capture.mode_req == game_address::no_mode_request;
		const bool stable = capture.stable_polls >= 120;
		const bool neutral = pads.virtual_pads && pads.port1_neutral;
		const bool bound = !m_verify_path.empty() && !m_exe_sha.empty();
		std::vector<check> checks;
		if (capture.practice)
			checks = {
				{"fields_read", read},
				{"history", m_history_ok},
				{"practice_char_select", at_select && *capture.mode == pbd::supported_game::practice_mode},
				{"practice_mode_source", read && *capture.source == 1},
				{"practice_options", capture.prefs_ok},
				{"default_mappings", capture.keys_ok},
				{"initial_cursors", cursors},
				{"pad_ownership", read && *capture.human == 1 && *capture.pad1 == 0 && *capture.pad2 == 1},
				{"handicaps", read && *capture.hand1 == 0 && *capture.hand2 == 0},
				{"no_pending_request", no_request},
				{"scene_stable_120_polls_asset_proxy", stable},
				{"pads", neutral},
				{"binding", bound},
				// Practice has no peer options digest: the saved fighters stay as they were found, not the VS defaults.
				{"saved_last_characters", read && capture.found1 && capture.found2 && capture.last1 == capture.found1 && capture.last2 == capture.found2},
			};
		else
			checks = {
				{"fields_read", read},
				{"history", m_history_ok},
				{"vs_char_select", at_select && *capture.mode == pbd::supported_game::versus_mode},
				{"first_to_3", read && capture.prefs[1] == 2 && *capture.source == 3},
				{"agreed_options", capture.prefs_ok},
				{"default_mappings", capture.keys_ok},
				{"initial_cursors", cursors},
				// Two other select-screen words read 0 at character-select entry: recorded, not required.
				{"handicaps", read && *capture.hand1 == 100 && *capture.hand2 == 100},
				{"no_pending_request", no_request},
				{"scene_stable_120_polls_asset_proxy", stable},
				{"pads", neutral},
				{"binding", bound},
				{"saved_last_characters", read && *capture.last1 == start_cursors[0] && *capture.last2 == start_cursors[1]},
			};
		// The saved characters are agreed by the boundary's own write, so they are judged there.
		if (!at_boundary)
			std::erase_if(checks, [](const check& c)
				{
					return std::string_view(c.name) == "saved_last_characters";
				});
		return checks;
	}

	setup_capture::boundary_result input_live::make_verification(
		const checkpoint_reading& capture, const std::vector<check>& checks, const pad_facts& pads, u64 poll, u32 cia, u32 lr) const
	{
		bool valid = true;
		pbd::json::object_writer check_results;
		for (const auto& c : checks)
		{
			valid &= c.ok;
			check_results.boolean(c.name, c.ok);
		}
		if (!m_verify_path.empty())
		{
			std::string observations = "[";
			for (usz i = 0; i < m_history.size(); i++)
				observations += (i ? "," : "") + m_history[i];
			observations += "]";
			const char* mode = capture.mode == pbd::supported_game::versus_mode   ? "vs_battle" :
			                   capture.mode == pbd::supported_game::practice_mode ? "practice" :
			                                                                        "unknown";
			const auto options = pbd::json::object_writer{}
			                         .string("mode", mode)
			                         .integer("mode_word", capture.mode.value_or(~0u))
			                         .integer("rounds_preference_index", capture.prefs[1])
			                         .integer("rounds_to_win", capture.source.value_or(0xff))
			                         .text();
			const auto pad_state = pbd::json::object_writer{}
			                           .integer_array("virtual_ports", std::array{0, 1})
			                           .boolean("connected", pads.virtual_pads)
			                           .boolean("neutral", pads.port1_neutral)
			                           .value("neutral_basis", R"(["live_channel_neutral_port0","connected_ldd_port1"])")
			                           .text();
			auto text = pbd::json::object_writer{}
			                      .string("schema", "dr2026-first-run-verification-v2")
			                      .string("emitter", "dr2026-first-run-native")
			                      .string("input_source", "live-v1")
			                      .string("checkpoint_kind", m_checkpoint_kind)
			                      .string("run_id", m_run_id)
			                      .string("producer_executable_sha256", m_exe_sha)
			                      .string("checkpoint_compatibility_key", pbd::checkpoint_compatibility::key)
			                      .boolean("capture_valid", valid)
			                      .value("checks", check_results.text())
			                      .integer("scene", capture.scene.value_or(~0u))
			                      .integer("subscene", capture.subscene.value_or(~0u))
			                      .value("effective_options", options)
			                      .integer_array("options_10684964_1068496e", capture.prefs)
			                      .string("keys_10684971_10684980", pbd::json::lower_hex(capture.keys))
			                      .integer_array("initial_cursors", std::array{capture.cursor1.value_or(~0u), capture.cursor2.value_or(~0u)})
			                      .integer_array("handicaps", std::array{capture.hand1.value_or(~0u), capture.hand2.value_or(~0u), capture.hand3.value_or(~0u),
																  capture.hand4.value_or(~0u)})
			                      .integer("human_mask", capture.human.value_or(~0u))
			                      .integer_array("saved_last_characters", std::array{capture.last1.value_or(~0u), capture.last2.value_or(~0u)})
			                      .integer_array("saved_last_characters_found", std::array{capture.found1.value_or(~0u), capture.found2.value_or(~0u)})
			                      .integer("mode_request", capture.mode_req.value_or(~0u))
			                      .integer("scene_stable_polls", capture.stable_polls)
			                      .value("pads", pad_state)
			                      .integer("commands_completed", static_cast<u32>(m_history.size()))
			                      .value("observations", observations)
			                      .integer("checkpoint_poll", poll)
			                      .integer("main_thread_cia", cia)
			                      .integer("main_thread_lr", lr)
			                      .line();
			return {valid, std::move(text)};
		}
		return {false, std::string{}};
	}

	void input_live::checkpoint(const pad_facts& pads)
	{
		auto capture = read_checkpoint(false);
		capture.stable_polls = m_scene_value == capture.scene.value_or(~u64{0}) ? m_poll - m_scene_since : 0;
		auto checks = checkpoint_checks(capture, pads, false);
		checks.push_back({"boundary_served", pbd::setup_capture::served().load(std::memory_order_acquire)});
		if (!std::all_of(checks.begin(), checks.end(), [](const check& c)
				{
					return c.ok;
				}))
		{
			const auto result = make_verification(capture, checks, pads, m_poll, 0, 0);
			if (!result.verification->empty())
			{
				const auto& text = *result.verification;
				fs::file out(pbd::env::to_utf8(m_verify_path), fs::rewrite);
				if (!out || out.write_checked(text.data(), text.size()) != text.size())
					m_refusal = "could not write the verification record";
			}
			complete("checkpoint_refused");
			finish(false);
			return;
		}
		m_capture_pads = pads;
		m_capture_scene = *capture.scene;
		m_capture_stable = capture.stable_polls;
		m_capture_poll = m_poll;
		complete("checkpoint_requested");
		finish(true);
	}

	setup_capture::boundary_result input_live::capture_at_boundary(u32 cia, u32 lr)
	{
		auto capture = read_checkpoint(true);
		// The scene was stable for this long when the command came; a scene that changed since has not been.
		capture.stable_polls = capture.scene.value_or(~u64{0}) == m_capture_scene ? m_capture_stable : 0;
		auto checks = checkpoint_checks(capture, m_capture_pads, true);
		checks.push_back({"main_thread_at_boundary", pbd::setup_capture::held_at_boundary(cia, lr)});
		auto result = make_verification(capture, checks, m_capture_pads, m_capture_poll, cia, lr);
		if (result.valid && !capture.practice)
			custom_catalogue::write_at_setup();
		return result;
	}

	void input_live::finish(bool save)
	{
		m_finished = true;
		// This runs in a pad poll, in the middle of a frame. A checkpoint is saved by the game's main thread at
		// the next frame boundary (pbd_setup_capture.h); a stop has no state to keep and ends now.
		if (save)
		{
			pbd::setup_capture::request(static_cast<u64>(Emu.GetEmulationIdentifier()), [](std::uint32_t cia, std::uint32_t lr)
				{
					return get().capture_at_boundary(cia, lr);
				});
			return;
		}
		Emu.CallFromMainThread([]()
			{
				Emu.Kill(true, false);
			});
	}
} // namespace pbd
