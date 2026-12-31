// A held match game through its real first-boundary gate, wait and binds, each test in a process of its own. While it is
// held it has not returned from that boundary, so a poll of its wait is not a tick.
// As test_rsx_mm_queue.cpp does with MM.cpp, this file compiles two product sources in place of their library objects. It
// substitutes the first competing file status and the readers of the game's code and tables, whose pinned hashes need
// the game's bytes, and the length of each poll's 50 ms sleep, so that the hold can outlast a lap of the history.
#include "pbd_test.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"

PBD_TEST(PbdHeldMatch, AnUnknownStatusKeepsBothBindsAndStopInTheDecision)
{
	using namespace std::chrono_literals;
	using pbd::launcher_files::held_choice;
	using pbd::test::check;
	for (const auto expected : {held_choice::player, held_choice::watch, held_choice::conflict, held_choice::cancelled})
	{
		std::chrono::steady_clock::time_point now{};
		bool watching = false;
		unsigned polls = 0;
		const auto cancel = [&](std::error_code& error)
		{
			if (!polls && expected == held_choice::cancelled)
				error = std::make_error_code(std::errc::io_error);
			return polls && expected == held_choice::cancelled;
		};
		const bool watch_published = expected == held_choice::watch || expected == held_choice::conflict;
		const auto exists = [&](std::string_view file, std::error_code& error)
		{
			const bool checking_match = file == "match-bind.json";
			if (!polls && checking_match == watch_published)
			{
				error = std::make_error_code(std::errc::permission_denied);
				return false;
			}
			return checking_match ? expected == held_choice::conflict : watch_published;
		};
		const auto wait = [&]
		{
			++polls;
			now += 25ms;
		};
		const auto clock = [&]
		{
			return now;
		};
		check(pbd::launcher_files::choose_bind(watching, cancel, exists, wait, clock) == expected);
		check(polls == 1);
	}
}

PBD_TEST(PbdHeldMatch, TheSharedMenuNeedsAKnownDirectory)
{
	using namespace std::chrono_literals;
	for (const unsigned errors : {0u, 1u, 41u})
	{
		std::chrono::steady_clock::time_point now{};
		unsigned calls = 0;
		const auto query = [&](std::error_code& error)
		{
			error = calls++ < errors ? std::make_error_code(std::errc::io_error) : std::error_code{};
			return !error && errors != 0;
		};
		const bool enabled = pbd::launcher_files::menu_directory(query, [&] { now += 25ms; return true; }, [&] { return now; });
		pbd::test::check(enabled == (errors == 1) && calls == (errors == 41 ? 41 : errors + 1));
	}
}

PBD_TEST(PbdHeldMatch, ALastingStatusErrorNeverProvesAbsence)
{
	using namespace std::chrono_literals;
	std::chrono::steady_clock::time_point now{};
	const auto denied = [](std::error_code& error)
	{
		error = std::make_error_code(std::errc::io_error);
		return false;
	};
	const auto wait = [&]
	{
		now += 25ms;
	};
	const auto clock = [&]
	{
		return now;
	};
	bool failed = false;
	try
	{
		pbd::launcher_files::known_status(denied, wait, clock);
	}
	catch (const std::system_error& error)
	{
		failed = error.code() == std::errc::io_error;
	}
	pbd::test::check(failed && now.time_since_epoch() == 1s);
}

#if (defined(_WIN32) || defined(__linux__)) && GTEST_HAS_DEATH_TEST
#ifdef _WIN32
#include <winsock2.h>
#else
#include <unistd.h>
#endif

#include "stdafx.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
// Before the substitutions: every header of the two sources that itself sleeps or declares those readers comes with it.
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "Emu/emu_callbacks.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"
#include "Input/pad_thread.h"
#include "select_tables_fixture.h"
#include "test_ppu.h"

#include <algorithm>
#include <functional>
#include <thread>

namespace
{
	bool game_data_stands_in = false;
	thread_local std::function<void()> on_poll;
	thread_local std::string_view denied_status;

	std::chrono::milliseconds poll_delay(std::chrono::milliseconds delay)
	{
		if (!on_poll)
			return delay;
		on_poll();
		return std::chrono::milliseconds(0);
	}
} // namespace

#define pinned_binary product_pinned_binary
#define read_native_tables product_native_tables
#include "Emu/PBD/emulator/match/pbd_hidden_selection.cpp"
#undef pinned_binary
#undef read_native_tables

bool pbd::hidden_selection::pinned_binary()
{
	return game_data_stands_in || product_pinned_binary();
}

std::optional<pbd::hidden_selection::tables> pbd::hidden_selection::read_native_tables(std::string* refusal)
{
	return game_data_stands_in ? std::optional{pbd::test::select_tables()} : product_native_tables(refusal);
}

// The valid bind is already on disk. Deny the first status check of its competitor on the real boundary path.
namespace pbd::launcher_files
{
	template <typename Cancel, typename Exists, typename Wait>
	held_choice choose_after_denial(bool& watching, Cancel cancel, Exists exists, Wait wait)
	{
		const auto probe = [&](const char* file, std::error_code& error)
		{
			if (denied_status == file)
			{
				denied_status = {};
				error = std::make_error_code(std::errc::io_error);
				return false;
			}
			return exists(file, error);
		};
		return choose_bind(watching, cancel, probe, wait);
	}
} // namespace pbd::launcher_files

#include "Emu/PBD/core/display/pbd_shader_build.h"

namespace pbd::shader_build
{
	static bool summary_attempted = false;

	static std::string failed_summary(const facts&)
	{
		summary_attempted = true;
		throw std::bad_alloc{};
	}
} // namespace pbd::shader_build

#include "Emu/PBD/core/input/pbd_match_pad.h"

namespace
{
	thread_local std::chrono::steady_clock::time_point controller_time;
} // namespace

#define await_player(...) await_player(__VA_ARGS__, [] { return ::controller_time; })
#define prebuild_text failed_summary
#define choose_bind choose_after_denial
#define sleep_for(delay) sleep_for(::poll_delay(delay))
#include "Emu/PBD/emulator/session/pbd_held_game.cpp"
#undef sleep_for
#undef choose_bind
#undef prebuild_text
#undef await_player

namespace pbd::test
{
	// Lives in a test's own process, which ends without destroying it.
	struct held_match_fixture
	{
		// Not 0, which an exit from inside the product could give as well.
		static constexpr int held_exit = 77;

		std::filesystem::path root;
#ifdef _WIN32
		std::wstring pipe;
#endif
		replay_pacing::channel pacing;
		rollback_session runtime;
		std::unique_ptr<ppu_thread> owner;
		u32 pc = rollback_session::boundary_pc;

		// The parent shows this process's stderr with the failed test.
		static void need(condition tested, std::string_view what, std::source_location where = std::source_location::current())
		{
			if (tested.passed)
				return;
			std::fprintf(stderr, "held_match_test.cpp:%u: %.*s\n", static_cast<u32>(where.line()), static_cast<int>(what.size()), what.data());
			std::fflush(stderr);
			std::_Exit(1);
		}

		[[noreturn]] static void child(const std::filesystem::path& directory, void (held_match_fixture::*body)())
		{
			auto* const held = new held_match_fixture(directory);
			try
			{
				held->start();
				(held->*body)();
				std::_Exit(held_exit);
			}
			catch (const session_runtime::session_error& error)
			{
				need(false, error.message ? error.message : "a session step refused");
			}
			catch (const std::exception& error)
			{
				need(false, error.what());
			}
			std::_Exit(1);
		}

		explicit held_match_fixture(const std::filesystem::path& directory) : root(directory) {}

		void start()
		{
			clear_switches();
			launch_environment();
			booted_checkpoint();
			character_select();
			connected_controller();
			runtime.m_engine = std::make_unique<session_runtime::rollback_engine>(pacing, configuration::current()); // it reads the launch policy as it is made
			runtime.m_match = std::make_unique<session_runtime::peer_match>();
			runtime.m_spectator = std::make_unique<session_runtime::spectator_state>();
			runtime.m_playback = std::make_unique<session_runtime::replay_playback>();
			runtime.m_practice = std::make_unique<session_runtime::practice_state>();
			configure();
		}

		// The process inherits its environment, with whatever the shell or an earlier test left there.
		static void clear_switches()
		{
#ifdef _WIN32
			auto* const block = ::GetEnvironmentStringsW();
			need(block, "the environment could not be read");
			std::vector<std::wstring> names;
			for (const wchar_t* entry = block; *entry; entry += std::wcslen(entry) + 1)
				if (const std::wstring_view text(entry); text.starts_with(L"PBD_"))
					names.emplace_back(text.substr(0, text.find(L'=')));
			::FreeEnvironmentStringsW(block);
			for (const auto& name : names)
				need(!_wputenv_s(name.c_str(), L""), "an inherited switch could not be cleared");
#else
			std::vector<std::string> names;
			for (auto entry = ::environ; *entry; ++entry)
				if (const std::string_view text(*entry); text.starts_with("PBD_"))
					names.emplace_back(text.substr(0, text.find('=')));
			for (const auto& name : names)
				need(!::unsetenv(name.c_str()), "an inherited switch could not be cleared");
#endif
		}

		// The launcher's switches that the gate and both binds read.
		void launch_environment()
		{
			const auto set = [](const char* name, const std::string& value)
			{
				need(pbd::env::set_utf8(name, value), name);
			};
#ifdef _WIN32
			auto id = std::to_wstring(::GetCurrentProcessId());
			id.resize(36, L'0');
			pipe = LR"(\\.\pipe\pbd-peer-key-)" + id;
			set("PBD_PEER_AUTH_PIPE", pbd::env::to_utf8(pipe));
#else
			// Standby checks the descriptor. Only the Windows pairing cases open a connection.
			set("PBD_PEER_AUTH_PIPE", "/tmp/pbd-peer-key-00000000-0000-4000-8000-000000000000.sock");
#endif
			set("PBD_SESSION_POLICY", "direct-v1");
			set("PBD_SESSION_MENU_HASH", "0");
			set("PBD_MATCH_STANDBY_CHANNEL", pbd::env::to_utf8(root));
			set("PBD_MENU_CHANNEL", pbd::env::to_utf8(root));
			set("PBD_TICK_TRACE", pbd::env::to_utf8(root / "tick.jsonl"));
			set("PBD_MATCH_REPLAY_RECORD", "1");
			set("PBD_MATCH_REPLAY_RECIPE_SHA256", std::string(64, 'c'));
			set("PBD_MATCH_REPLAY_STATE_SHA256", std::string(64, 'b'));
			set("PBD_MATCH_REPLAY_CLEAN_STATE", pbd::env::to_utf8(root / "clean.SAVESTAT"));
			set("PBD_STOP_FILE", pbd::env::to_utf8(root / "STOP.flag"));
			set("PBD_PEER_AUTH_REQUIRED", "1");
			set("PBD_PEER_AUTH_NONCE", std::string(64, 'a'));
			set("PBD_PEER_AUTH_SET_ID", "held-set");
			set("PBD_PEER_DELAY", "2");
			set("PBD_PEER_LIVE", "1");
			set("PBD_SET_BUILD", "test-build");
			set("PBD_SET_COMPAT", "test-compat");
			const auto& hash = pbd::emulator_identity::executable_sha256();
			set("PBD_SET_EMULATOR_SHA256", hash);
		}

		// As much of a booted checkpoint as the gate, Pause, Resume and the page set read.
		void booted_checkpoint()
		{
			Emu.SetTestMode();
			owner = make_ppu("held-match-test");
			Emu.m_title_id = pbd::supported_game::title_id;
			pbd::supported_title::note_boot(&pbd::executables::retail);
			Emu.m_pbd_checkpoint_boot_identity = pbd_checkpoint_boot_identity{"clean.SAVESTAT", std::string(64, 'b'), 1,
				static_cast<u64>(Emu.GetEmulationIdentifier())};
			g_emu_callbacks.call_from_main_thread = [](std::function<void()> call, atomic_t<u32>* done)
			{
				call();
				if (done)
					*done = 1;
			};
			g_emu_callbacks.on_pause = g_emu_callbacks.on_resume = [] {};
			g_emu_callbacks.enable_display_sleep = [](bool) {};
			g_fxo->reset();
			g_fxo->init<id_manager::id_map<named_thread<ppu_thread>>>();
			g_fxo->init<id_manager::id_map<named_thread<spu_thread>>>();
			g_fxo->init<id_manager::id_map<lv2_obj>>();
			const auto gcm = idm::make_ptr<lv2_obj, lv2_prx>();
			pbd::replay_capture::undo_deny_module.copy(gcm->module_info_name, sizeof(gcm->module_info_name) - 1);
			gcm->segs.push_back({0x50300000, 0x1000, 1, 2, 0x1000}); // a writable load segment
		}

		// The clean character select: its scene, rounds and both stock button maps.
		static void character_select()
		{
			vm::init();
			for (const u32 base : {0x10050000u, 0x10080000u})
				need(vm::map(base, 0x10000, vm::block_size_64k) && vm::falloc(base, 0x10000), "the guest pages could not be made");
			vm::write32(pbd::supported_game::scene_address, 3u);
			vm::write32(pbd::supported_game::subscene_address, 44u);
			vm::write8(0x1008ebd4, 3);
			for (u32 port = 0; port < 2; ++port)
				for (u32 bit = 0; bit < 16; ++bit)
					vm::write16(session_runtime::mapping_base + port * 32 + bit * 2, static_cast<u16>(bit < 4 ? 0 : 1u << bit));
		}

		// A live pairing waits for the player's connected controller. Its thread is never started, so no device is opened.
		static void connected_controller()
		{
			auto* const pads = new pad_thread(nullptr, nullptr, pbd::supported_game::title_id);
			pads->GetPads()[0] = std::make_shared<Pad>(pad_handler::keyboard, 0, CELL_PAD_STATUS_CONNECTED, 0, 0);
		}

		void configure()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			// configure_output and read_input_history leave these; their inputs are private to pbd_session_setup.cpp.
			engine.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			engine.origin = session_runtime::session_clock::now();
			engine.rows.inputs.resize(rollback_session::max_updates);
			engine.rows.samples.resize(rollback_session::max_updates);
			engine.rows.ticks.resize(rollback_session::max_updates);
			runtime.configure_input_options();
			runtime.configure_tick_session();
			need(match.lobby.match_standby && engine.correction.enabled && playback.replay.vblank, "the standby was not configured");
			need(engine.game_overlay.enabled && playback.match_replay.requested && playback.match_replay.setup_error, "the held game lost its menu or record");
			check_unplayed();
		}

		void capture_page_size()
		{
			// A write to one guest page must leave its neighbours protected.
			try
			{
				runtime.prepare_undo_capture(16384);
				need(false, "undo capture accepted a host page spanning four guest pages");
			}
			catch (const session_runtime::session_error& error)
			{
				need(error.message && std::string_view(error.message) == "undo_host_page_size",
					"page size refusal lost its cause");
			}
			need(!g_pbd_tick_undo_enabled.load(), "the refused session enabled undo capture");
			runtime.prepare_undo_capture(4096);
			need(g_pbd_tick_undo_enabled.load(), "capture did not start with matching page sizes");
		}

		void start_records()
		{
			const auto record = [&](const char* counter)
			{
				need(pbd::env::set_utf8("PBD_FIXTURE_BATTLE_COUNTER", counter), "could not set the start counter");
				auto boot = std::make_unique<session_runtime::rollback_engine>(pacing, configuration::current());
				runtime.m_engine.swap(boot);
				runtime.configure_initial_state();
				auto text = runtime.initial_state_record();
				runtime.m_engine.swap(boot);
				return text;
			};
			const auto defaults = record("");
			need(record("73") != defaults, "the override did not reach the start record");
			need(record("") == defaults, "a fresh boot inherited the last battle counter");
		}

		void check_unplayed()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			need(!match.peer.enabled, "a held game has a peer before its bind");
			need(engine.rows.session_history_rolling && engine.trace, "a held game lost its rolling history");
			need(!engine.next_index && !engine.session.matches, "a held game left boundary 0");
			need(!engine.rows.published.load() && !engine.written_through.load() && !engine.rows.samples.contains(0), "a held game has a row");
			need(match.peer.confirmation.hash_checked == -1 && !history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer),
				"a held game retired history");
		}

		std::string ending() const
		{
			const auto text = pbd::json::read_text(root / "match-standby-end.json");
			return text.value ? *text.value : std::string("no reason was reported");
		}

		// The real gate parks, waits, reads the bind written at poll `bind_after` and activates it.
		void hold_until_bound(const char* file, const std::string& text, u32 bind_after)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			u32 polls = 0;
			game_data_stands_in = true;
			on_poll = [&]
			{
				if (++polls < bind_after)
					return;
				if (polls == bind_after)
				{
					check_unplayed();
					need(Emu.IsPaused() && std::filesystem::exists(root / "match-standby.json"), "the held game did not park");
					need(pbd::launcher_files::publish(root / file, text), "the bind could not be written");
					denied_status = std::string_view(file) == "match-bind.json" ? "spectator-session.json" : "match-bind.json";
				}
				// Windows can deny a new file for a moment, and the wait then polls again.
				need(polls < bind_after + 2000, "the wait missed its bind");
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			};
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			const bool ended = call.match_standby();
			on_poll = nullptr;
			need(denied_status.empty() && polls > bind_after, "the held game skipped the competing bind after a status error");
			need(!ended, "the held game ended: " + ending());
			need(polls >= bind_after && !match.lobby.match_standby && Emu.IsRunning(), "the held game did not go on from its bind");
			need(vm::g_tls_locked && *vm::g_tls_locked == owner.get(), "the game went on without its share of the memory lock");
		}

#ifdef _WIN32
		// Pairing takes the set's key over the launcher's private pipe.
		void serve_key() const
		{
			const HANDLE server =
				::CreateNamedPipeW(pipe.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 256, 256, 0, nullptr);
			need(server != INVALID_HANDLE_VALUE, "the key pipe could not be made");
			std::thread worker([server]
				{
					namespace key_pipe = pbd::peer_key_pipe;
					key_pipe::request_bytes request{};
					key_pipe::response_bytes response{};
					key_pipe::ack_bytes ack{};
					std::copy(key_pipe::magic.begin(), key_pipe::magic.end(), response.begin());
					pbd::peer_auth::detail::store(std::span(response), 8, std::uint32_t{1});
					pbd::peer_auth::detail::store(std::span(response), 12, std::uint32_t{1});
					std::fill(response.begin() + 16, response.end(), static_cast<std::uint8_t>(0x5a));
					DWORD done = 0;
					if ((::ConnectNamedPipe(server, nullptr) || ::GetLastError() == ERROR_PIPE_CONNECTED) &&
						::ReadFile(server, request.data(), static_cast<DWORD>(request.size()), &done, nullptr) &&
						::WriteFile(server, response.data(), static_cast<DWORD>(response.size()), &done, nullptr))
						::ReadFile(server, ack.data(), static_cast<DWORD>(ack.size()), &done, nullptr);
				});
			worker.detach();
		}

		static u32 free_port()
		{
			WSADATA wsa{};
			need(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "Winsock did not start");
			const SOCKET probe = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			int size = static_cast<int>(sizeof(address));
			need(::bind(probe, reinterpret_cast<const sockaddr*>(&address), size) == 0 &&
					 ::getsockname(probe, reinterpret_cast<sockaddr*>(&address), &size) == 0,
				"no loopback port was free");
			::closesocket(probe);
			return ntohs(address.sin_port);
		}
#endif

		static std::string bind_identity()
		{
			return R"("checkpointSha256":")" + std::string(64, 'b') + R"(","recipeSha256":")" + std::string(64, 'c') +
			       R"(","emulatorSha256":")" + pbd::emulator_identity::executable_sha256() + '"';
		}

		std::string bind_text(u32 port) const
		{
			return R"({"schema":"pbd-match-bind-1","nativeGeneration":")" + std::to_string(runtime.m_engine->generation) + R"(",)" + bind_identity() +
			       R"(,"setId":"held-set","seed":77,"spectatorFromStart":true,"peer":{"role":0,"session":7,"localPort":)" + std::to_string(port) +
			       R"(,"remotePort":)" + std::to_string(port ^ 1u) +
			       R"(,"address":"127.0.0.1","inputDelay":"auto","predictionBound":8}})";
		}

		void unproved_start()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			need(call.match_standby(), "the first boundary was handed back without a proved start and a bind");
			need(!match.lobby.match_standby && engine.reason.load() == session_runtime::guard_failed, "the gate did not end the session");
			need(ending().find("clean_start_unverified") != std::string::npos, "the gate did not report its refusal");
			check_unplayed();
		}

		// The bind itself is good, and the set-up of its match refuses. The launcher and the session's end both learn why.
		void refused_pairing()
		{
			auto& engine = *runtime.m_engine;
			auto& practice = *runtime.m_practice;
			practice.enabled = true;
			game_data_stands_in = true;
			// Practice is refused before a socket is opened. The bind only needs two valid port numbers.
			need(pbd::launcher_files::publish(root / "match-bind.json", bind_text(51000)), "the bind could not be written");
			session_runtime::boundary call{engine, *runtime.m_match, *runtime.m_playback, practice, *runtime.m_spectator, *owner, pc};
			need(call.match_standby(), "a game whose match was refused went on");
			need(engine.reason.load() == session_runtime::guard_failed, "the refusal did not end the session");
			need(ending().find("\"peer_forbids_practice\"") != std::string::npos, "the report lost the refusal: " + ending());
			need(std::string_view(engine.guard_failure.load()) == "peer_forbids_practice", "the session's end lost the refusal");
		}

#ifdef _WIN32
		void controller_timeout()
		{
			auto& engine = *runtime.m_engine;
			session_runtime::boundary call{engine, *runtime.m_match, *runtime.m_playback, *runtime.m_practice, *runtime.m_spectator, *owner, pc};
			game_data_stands_in = true;
			prepare_pairing();
			pad::get_pad_thread(true)->GetPads()[0] = std::make_shared<Pad>(pad_handler::keyboard, 0, CELL_PAD_STATUS_DISCONNECTED, 0, 0);
			need(pbd::launcher_files::publish(root / "match-bind.json", bind_text(free_port())), "the bind could not be written");
			on_poll = []
			{
				controller_time += pbd::match_pad::reconnect_limit;
			};
			need(call.match_standby(), "a failed controller wait went on");
			on_poll = nullptr;
			need(engine.reason.load() == session_runtime::setup_failed && !std::filesystem::exists(root / "match-bound.json"),
				"the disconnected pad did not block activation");
			constexpr const char* timeout = "match_controller_wait_timeout";
			need(ending().find(timeout) != std::string::npos, "the standby lost the controller timeout");
			const auto code = session_runtime::end_code(engine.reason.load(), engine.setup_failure, engine.guard_failure.load());
			need(std::string_view(code) == timeout && !engine.guard_failure.load(), "the session lost the controller timeout");
		}

		void long_hold_then_pairing()
		{
			pairing(R"("auto")", false, false);
		}

		void shared_delay()
		{
			pairing("4", false, false);
		}

		void locked_delay()
		{
			pairing(R"(5,"delayRules":{"locked":true})", true, false);
		}

		void seat_delay()
		{
			pairing(R"(4,"delayRules":{"locked":false,"opponentDelay":3,"floor":1})", false, true);
		}

		void prepare_pairing()
		{
			const std::string generation = std::to_string(runtime.m_engine->generation);
			const std::string set = R"({"schema":"pbd-set-contract-1","sessionId":"held-session","setId":"held-set","matchId":"held-match",)"
									R"("localMemberId":"left-test","localSide":"left",)"
									R"("left":{"memberId":"left-test","name":"Left","character":{"id":"left","row":12}},)"
									R"("right":{"memberId":"right-test","name":"Right","character":{"id":"right","row":32}},)"
									R"("stage":{"rule":"fixed","id":17},"rules":{"firstToGames":1,"roundsPerGame":3},)"
									R"("score":{"left":0,"right":0},"gameNumber":1,"build":"test-build","compat":"test-compat",)"
									R"("spectator":{"publishConfirmedInputs":true,"encoding":"pbd-pad-v1"}})";
			const std::string activation = R"({"schema":"pbd-match-activate-1","setId":"held-set","nativeGeneration":")" + generation +
			                               R"(","checkpointSha256":")" + std::string(64, 'b') + R"("})";
			need(pbd::launcher_files::publish(root / "set-session.json", set), "the set could not be written");
			need(pbd::launcher_files::publish(root / "match-activate.json", activation), "the activation could not be written");
			serve_key();
		}

		void pairing(const std::string& delay, bool locked, bool seat)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			prepare_pairing();
			const auto* trace = engine.trace.get();
			const u32 before = history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer);
			// More polls than the history has rows. None is a tick, and none may end the hold.
			auto bind = bind_text(free_port());
			bind.replace(bind.find("\"auto\""), 6, delay);
			hold_until_bound("match-bind.json", bind, rollback_session::max_updates + 64);
			need(pbd::shader_build::summary_attempted && !std::filesystem::exists(root / "match-standby-end.json"),
				"an unavailable shader summary reported a failed activation");
			const auto board = pbd::set_delay::load();
			need(board.available == (delay != "\"auto\"") && board.locked == locked && board.seat == seat, "wrong delay menu after bind");
			need(match.peer.enabled && match.lobby.channel && std::filesystem::exists(root / "match-bound.json"), "the bind did not pair the game");
			need(match.peer.live.enabled, "pairing lost the live controller");
			need(engine.session.seed_set && engine.session.seed == 77 && !playback.match_replay.setup_error, "pairing left the set's seed unbound");
			need(engine.rows.session_history_rolling && engine.trace.get() == trace, "pairing replaced the held game's history");
			need(!engine.next_index && !engine.rows.published.load() &&
					 history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer) == before,
				"pairing moved the retired history");
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			need(!call.reclaim_session_history(engine.next_index), "the first boundary after pairing could not reclaim its history");
			// Tick 0 is published as it completes, and cannot have been hash-checked before that.
			auto& row = engine.rows.claim_sample(0);
			row.completed = true;
			call.complete_live_row(0, row);
			need(engine.rows.published.load() == 1 && match.peer.confirmation.hash_checked == -1, "the first row after pairing was not published unchecked");
			need(!history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer), "a peer's history was retired before its hash check");
			pbd::frame_presentation::frame_tag_queue::record token;
			token.session_epoch = engine.generation;
			token.scene = pbd::supported_game::scene::vs_screen;
			token.live = token.accepted = token.flip_head_verified = pbd::frame_presentation::queue_tags_enabled();
			token.command = pbd::frame_presentation::command_state::exact;
			auto& output = pbd::held_presentation::output();
			need(!output.can_show() && output.play_image(token, engine.generation, true), "fixed pairing never showed VS");
			output.picture(true);
			need(!output.hold_audio(), "fixed pairing never released audio");
		}

#endif

		void adoption()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			const auto policy = session_runtime::watcher_policy(engine.session, engine.battle_clock);
			const auto flag = [](bool value)
			{
				return std::string(value ? "true" : "false");
			};
			const std::string watch = R"({"schema":"pbd-spectator-session-1","generation":"123","bindingDigest":")" + std::string(64, 'd') +
			                          R"(","build":"test-build","compat":"test-compat","titleId":"NPUB30009",)" + bind_identity() +
			                          R"(,"seed":77,"stageId":17,"leftCharacterRow":12,"rightCharacterRow":32,"roundsPerGame":3)" +
			                          R"(,"syncEncoding":"pbd-sync-facts-v1","syncDefinition":"pbd-peer-sync-v3","appliedEncoding":"pbd-applied-pad-v1")" +
			                          R"(,"inputPolicy":{"sessionStartSkip":)" + flag(policy.start_skip) + R"(,"exitGate":)" + flag(policy.exit_gate) +
			                          R"(,"phaseDelay":false,"keyedDraws":false,"battleClockVersion":)" + std::to_string(policy.battle_clock_version) +
			                          R"(,"menuHashMask":)" + std::to_string(policy.menu_hash_mask) + "}}";
			hold_until_bound("spectator-session.json", watch, 3);
			need(spectator.channel && !engine.correction.enabled && !engine.game_overlay.enabled, "the held game did not become a watcher");
			check_unplayed();
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			constexpr u32 lap = rollback_session::max_updates, last = 3 * lap;
			for (u32 index = 0; index <= last; ++index)
			{
				if (call.reclaim_session_history(index))
					need(false, "a watcher's history waited for a peer's hash check at boundary " + std::to_string(index));
				auto& row = engine.rows.claim_sample(index);
				row.completed = true;
				call.complete_live_row(index, row);
			}
			need(!match.peer.enabled && match.peer.confirmation.hash_checked == -1, "a watcher gained a peer");
			need(engine.reason.load() == session_runtime::collecting && engine.rows.published.load() == last + 1, "the watch ended early");
			need(history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer) == engine.rows.published.load(),
				"a watcher's published history was not retired");
			// The boundary that would need the slot of the first row it has not published.
			need(call.reclaim_session_history(engine.next_index + lap - 64), "a watcher reused the slot of an unpublished row");
		}
	};
} // namespace pbd::test

namespace
{
	// Run the exit test in a fresh process so a previous test's emulator cannot survive a fork.
	// The child finds its parent's directory in the environment.
	void in_own_process(void (pbd::test::held_match_fixture::*body)())
	{
		::testing::GTEST_FLAG(death_test_style) = "threadsafe";
		const auto inherited = pbd::env::path("PBD_TEST_HELD_MATCH");
		struct test_directory
		{
			std::filesystem::path path;
			bool owned;
			~test_directory()
			{
				if (!owned)
					return;
				pbd::env::set_utf8("PBD_TEST_HELD_MATCH", "");
				std::error_code error;
				std::filesystem::remove_all(path, error);
			}
		} directory{inherited, inherited.empty()};
		if (directory.owned)
		{
			directory.path = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
			                 ("pbd-held-match-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			pbd::test::check(std::filesystem::create_directory(directory.path));
			pbd::test::check(pbd::env::set_utf8("PBD_TEST_HELD_MATCH", pbd::env::to_utf8(directory.path)));
		}
		EXPECT_EXIT(pbd::test::held_match_fixture::child(directory.path, body),
			::testing::ExitedWithCode(pbd::test::held_match_fixture::held_exit), "");
	}
} // namespace

PBD_TEST(PbdHeldMatchDeathTest, UndoCaptureNeedsIndependentGuestPages)
{
	in_own_process(&pbd::test::held_match_fixture::capture_page_size);
}

PBD_TEST(PbdHeldMatchDeathTest, ASecondBootStartsWithItsOwnCounters)
{
	in_own_process(&pbd::test::held_match_fixture::start_records);
}

PBD_TEST(PbdHeldMatchDeathTest, AnUnprovedStartNeverHandsTheFirstBoundaryBack)
{
	in_own_process(&pbd::test::held_match_fixture::unproved_start);
}

PBD_TEST(PbdHeldMatchDeathTest, ARefusedMatchSaysWhy)
{
	in_own_process(&pbd::test::held_match_fixture::refused_pairing);
}

#ifdef _WIN32
PBD_TEST(PbdHeldMatchDeathTest, AControllerTimeoutKeepsItsSetupCause)
{
	in_own_process(&pbd::test::held_match_fixture::controller_timeout);
}

PBD_TEST(PbdHeldMatchDeathTest, ALongHoldPairsAtBoundaryZeroAndRetiresOnlyByHashChecks)
{
	in_own_process(&pbd::test::held_match_fixture::long_hold_then_pairing);
}

PBD_TEST(PbdHeldMatchDeathTest, SharedDelayOpensTheHeldMenu)
{
	in_own_process(&pbd::test::held_match_fixture::shared_delay);
}

PBD_TEST(PbdHeldMatchDeathTest, LockedDelayKeepsTheHeldMenu)
{
	in_own_process(&pbd::test::held_match_fixture::locked_delay);
}

PBD_TEST(PbdHeldMatchDeathTest, SeatDelayKeepsTheHeldMenu)
{
	in_own_process(&pbd::test::held_match_fixture::seat_delay);
}

#endif

PBD_TEST(PbdHeldMatchDeathTest, AnAdoptedWatchReusesOnlyPublishedHistoryPastEachLap)
{
	in_own_process(&pbd::test::held_match_fixture::adoption);
}
#endif
