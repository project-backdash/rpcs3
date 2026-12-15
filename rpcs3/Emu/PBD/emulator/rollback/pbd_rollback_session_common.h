#pragma once

// Shared by the rollback session's source files only; everything here is inline.

#include "pbd_rollback_session.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/match/pbd_search_badge.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/practice/pbd_practice_controls.h"
#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/core/practice/pbd_practice_streak.h"
#include "Emu/PBD/core/practice/pbd_practice_precision.h"
#include "Emu/PBD/core/practice/pbd_practice_rolling.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/practice/pbd_practice_commands.h"
#include "Emu/PBD/core/practice/pbd_practice_menu.h"
#include "Emu/PBD/core/practice/pbd_practice_pad.h"
#include "Emu/PBD/core/session/pbd_session_start.h"
#include "Emu/PBD/emulator/match/pbd_rematch_native.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/replay/pbd_match_recording.h"
#include "Emu/PBD/emulator/session/pbd_sound_options.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/emulator/replay/pbd_live_replay.h"
#include "Emu/PBD/emulator/match/pbd_direct_match.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/session/pbd_session_history.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/match/pbd_stage_rule_native.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/Modules/cellGcmSys.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Input/pad_thread.h"
namespace rsx
{
	void set_native_ui_flip();
}
#include "Emu/CPU/CPUThread.h"
#include "Emu/Io/pad_config.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/match/pbd_select_band.h"
#include "Emu/PBD/core/match/pbd_vs_cards.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/match/pbd_spectator_channel_input.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/core/display/pbd_settings_runtime.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"

#include "Emu/Cell/PPUThread.h"
#include "Crypto/sha256.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
extern std::string_view ppu_syscall_name_view(u64 code) noexcept;
extern std::atomic<u32> g_pbd_flip_double_done, g_pbd_flip_redelivered, g_pbd_flip_dropped, g_pbd_flip_resets; // sys_rsx.cpp
extern std::atomic<u64> g_pbd_audio_callbacks, g_pbd_audio_underruns, g_pbd_audio_underrun_bytes;              // cellAudio.cpp
extern std::atomic<u64> g_pbd_audio_time_advances, g_pbd_audio_silence_blocks;
#include "Emu/System.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/Memory/vm.h"
#include "Emu/Memory/vm_locking.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "util/vm.hpp"
#include <bit>
#include "Utilities/File.h"
#include "Utilities/Thread.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <shared_mutex>
#include <mutex>
#include <random>
#include <deque>
#include <unordered_map>
#include <map>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>
#include "Emu/system_config.h"
#include "Utilities/JIT.h"

// Write-fault capture helpers, used at each boundary and by the capture functions.
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_capture.h" // namespace pbd::session_runtime

u64 sys_time_get_timebase_frequency();

LOG_CHANNEL(pbd_session_log, "PBD update latch");

#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"

namespace pbd::session_runtime
{
	// The input slots the session hooks and its history capacity, for every mode's code.
	inline constexpr const std::array<u32, 4>& pcs = rollback_session::pcs;
	inline constexpr u32 max_updates = rollback_session::max_updates;

	inline void require(bool condition, const char* message)
	{
		if (!condition)
			throw session_error{message};
	}

	inline bool read_dword(u32 address, u64& value) noexcept
	{
		be_t<u64> word{};
		if (!vm::try_access(address, &word, sizeof(word), false))
			return false;
		value = word;
		return true;
	}

	inline bool write_dword(u32 address, u64 value) noexcept
	{
		be_t<u64> word = value;
		return vm::try_access(address, &word, sizeof(word), true);
	}

	// Whether a switch is present with exactly this ASCII value.
	template <typename Char>
	bool switch_is(const Char* value, std::string_view expected) noexcept
	{
		if (!value)
			return false;
		const std::basic_string_view<Char> text(value);
		return std::equal(text.begin(), text.end(), expected.begin(), expected.end(), [](Char a, char b)
			{
				return a == static_cast<Char>(static_cast<unsigned char>(b));
			});
	}

	inline bool read_word(u32 address, u32& value) noexcept
	{
		be_t<u32> word{};
		if (!vm::try_access(address, &word, sizeof(word), false))
			return false;
		value = word;
		return true;
	}

	// One port's word from the game's input ring, with taps written since the previous read held for this one; nothing
	// when unreadable.
	inline std::optional<u16> read_input_ring(pbd::input_taps::ring_reader& ring, u32 port, std::optional<u16> newest = {}, u32* written = nullptr) noexcept
	{
		be_t<u32> count{};
		std::array<be_t<u16>, 16> stored{};
		if (!vm::try_access(input_ring_written_address, &count, sizeof(count), false) ||
			!vm::try_access(input_ring_address + 0x20 * port, stored.data(), sizeof(stored), false))
			return std::nullopt;
		std::array<u16, 16> slots{};
		for (usz i = 0; i < slots.size(); i++)
			slots[i] = stored[i];
		if (written)
			*written = count;
		return ring.read(slots, count, newest.value_or(slots[(count - 1) & 15]));
	}

	inline bool write_diagnostic_file(const std::filesystem::path& path, std::string_view text) noexcept
	{
		try
		{
			const auto utf8 = path.u8string();
			pbd::diagnostic_output out(std::string(utf8.begin(), utf8.end()), fs::rewrite);
			return out && out.write(text.data(), text.size()) == text.size();
		}
		catch (...)
		{
			return false;
		}
	}

	struct practice_pause_observation
	{
		bool valid = false, paused = true, counter_read = false;
		u32 blocked = 0, request = 0, menu = 0, mode = 0, counter = 0;
	};

	inline practice_pause_observation read_practice_pause() noexcept
	{
		practice_pause_observation result;
		const bool mode_read = read_word(pbd::supported_game::game_mode_address, result.mode);
		result.counter_read = read_word(game_address::battle_counter, result.counter);
		// The native pause predicate reads two words of the pause manager. Guard its code and storage instead of the cached
		// inverse flag.
		constexpr code_digest::site<11> code{{0x1ca6c, 0x1ca74, 0x1ca80, 0x1cad4, 0x154a8, 0x154c4, 0x154d8, 0x154e4, 0x154f0,
			0x15584, 0x1583c}, code_digest::parse("b1b4e5014a7bbc7606185b93b39ecedd72d15e6d9abe127c51169dba67b4c5de")};
		if (!pbd::guest_code::matches(code))
			return result;
		u32 pointer = 0, pointer_after = 0;
		std::array<be_t<u32>, 4> manager{}, manager_after{};
		if (!read_word(0x4687bc, pointer) || pointer != game_address::input_blocked ||
			!vm::try_access(pointer, manager.data(), sizeof(manager), false) ||
			!vm::try_access(pointer, manager_after.data(), sizeof(manager_after), false) ||
			manager != manager_after || !read_word(0x4687bc, pointer_after) || pointer_after != pointer)
			return result;
		result.blocked = manager[0];
		result.request = manager[2];
		result.menu = manager[3];
		result.valid = mode_read && result.mode == 10 && result.counter_read;
		result.paused = !result.valid || result.blocked != 0 || result.menu != 0;
		return result;
	}

	inline bool scene_matches() noexcept
	{
		std::array<be_t<u32>, 2> selectors{};
		const auto& start = initial_state().scenes.front();
		return vm::try_access(pbd::supported_game::scene_address, selectors.data(), sizeof(selectors), false) &&
		       selectors[0] == start.first && selectors[1] == start.second;
	}
	// A scene pair accepted at a boundary: the start state's battle scene always, the later declared pairs under the lifecycle.
	inline bool scene_allowed(u32 a, u32 b, bool lifecycle) noexcept
	{
		const auto& scenes = initial_state().scenes;
		for (usz i = 0; i < scenes.size(); i++)
			if (scenes[i].first == a && scenes[i].second == b)
				return i == 0 || lifecycle;
		return false;
	}

	inline bool mapping_matches(u32 port) noexcept
	{
		std::array<be_t<u16>, 16> words{};
		if (!vm::try_access(mapping_base + port * 32, words.data(), sizeof(words), false))
			return false;
		for (u32 bit = 0; bit < 16; bit++)
		{
			if (u16{words[bit]} != (bit < 4 ? 0 : 1u << bit))
				return false;
		}
		return true;
	}

	inline u32 mapped_mask(u32 raw) noexcept
	{
		u32 value = raw & 0xfff0;
		if ((value & 0x5000) == 0x5000)
			value &= ~0x5000;
		if ((value & 0xa000) == 0xa000)
			value &= ~0xa000;
		return value;
	}

	inline std::string hash_hex(const void* bytes, usz size)
	{
		std::array<u8, 32> hash{};
		require(mbedtls_sha256_ret(static_cast<const u8*>(bytes), size, hash.data(), 0) == 0, "sha256_failed");
		constexpr char hex[] = "0123456789abcdef";
		std::string result;
		result.reserve(64);
		for (u8 value : hash)
		{
			result += hex[value >> 4];
			result += hex[value & 15];
		}
		return result;
	}

	using pbd::emulator_identity::executable_sha256;

	inline bool lobby_executable_matches(std::string_view expected)
	{
		return expected.size() == 64 && !executable_sha256().empty() && executable_sha256() == expected;
	}

	using pbd::json::nullable_quoted;

	inline const char* json_bool(bool value) noexcept
	{
		return value ? "true" : "false";
	}

	// The "waiting for the other game" modal: after show_after it publishes elapsed time; after leave_after a
	// two-second Circle hold ends the session without reaching a sample.
	struct session_wait_modal
	{
		session_clock::time_point from = session_clock::now(), next_flip{}, next_read{};
		pbd::session_wait::leave_kind kind = pbd::session_wait::leave_kind::none;
		u32 published_seconds = 0;
		pbd::session_wait::leave_read leave_read;
		bool shown = false;

		explicit session_wait_modal(pbd::session_wait::leave_kind leave) : kind(leave) {}
		session_wait_modal(const session_wait_modal&) = delete;
		session_wait_modal& operator=(const session_wait_modal&) = delete;
		~session_wait_modal()
		{
			end();
		}

		// Called on every pass of the wait loop; true when the player took Leave at this read.
		bool poll()
		{
			const auto now = session_clock::now();
			const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - from);
			if (!shown)
			{
				if (waited < pbd::session_wait::show_after)
					return false;
				shown = true;
				published_seconds = static_cast<u32>(waited.count() / 1000);
				pbd::session_wait::seconds().store(published_seconds, std::memory_order_release);
				pbd::session_wait::leave().store(kind, std::memory_order_release);
				pbd::session_wait::leave_held_ms().store(0, std::memory_order_release);
				pbd::session_wait::showing().store(true, std::memory_order_release);
			}
			if (const u32 whole = static_cast<u32>(waited.count() / 1000); whole != published_seconds)
			{
				published_seconds = whole;
				pbd::session_wait::seconds().store(whole, std::memory_order_release);
			}
			bool chosen = false;
			if (kind != pbd::session_wait::leave_kind::none && waited >= pbd::session_wait::leave_after && now >= next_read)
			{
				next_read = now + std::chrono::milliseconds(5);
				if (pbd::settings_menu::claimed())
					leave_read = {};
				else
					leave_read = pbd::session_wait::read_leave(waited, kind, pbd_local_pad_word(), leave_read);
				pbd::session_wait::leave_held_ms().store(leave_read.held_ms, std::memory_order_release);
				chosen = leave_read.chosen;
			}
			if (now >= next_flip)
			{
				next_flip = now + std::chrono::milliseconds(33);
				rsx::set_native_ui_flip();
			}
			return chosen;
		}
		void end() noexcept
		{
			if (shown)
			{
				pbd::session_wait::showing().store(false, std::memory_order_release);
				pbd::session_wait::leave().store(pbd::session_wait::leave_kind::none, std::memory_order_release);
				pbd::session_wait::seconds().store(0, std::memory_order_release);
				pbd::session_wait::leave_held_ms().store(0, std::memory_order_release);
			}
			shown = false;
			leave_read = {};
		}
	};

	inline bool replay_sha256_text(std::string_view value) noexcept
	{
		return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char ch)
										 {
											 return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
										 });
	}

	// The loader captured this identity before opening the actual savestate reader. Its accessor rejects an old boot generation.
	// Bind to that file, so an environment flag cannot bless a continuing match or a different checkpoint with a similar name.
	inline bool replay_clean_checkpoint(const std::filesystem::path& declared, std::string_view expected_hash)
	{
		std::error_code error;
		if (!declared.is_absolute() || !replay_sha256_text(expected_hash))
			return false;
		const auto identity = Emu.PBDGetCheckpointBootIdentity();
		if (!identity || identity->bytes < 8 || identity->bytes > 2ull * 1024 * 1024 * 1024 || identity->sha256 != expected_hash)
			return false;
		const auto actual = std::filesystem::weakly_canonical(std::filesystem::path(std::u8string(identity->path.begin(), identity->path.end())), error);
		if (error)
			return false;
		const auto wanted = std::filesystem::weakly_canonical(declared, error);
		return !error && std::filesystem::equivalent(actual, wanted, error) && !error;
	}
	inline std::string number_or_null(bool present, u64 value)
	{
		return present ? fmt::format("%u", value) : "null";
	}
	inline const char* reason_text(u32 reason) noexcept
	{
		switch (reason)
		{
		case update_limit: return "update_limit";
		case output_failed: return "output_failed";
		case guard_failed: return "guard_failed";
		case setup_failed: return "setup_failed";
		case hook_invalidated: return "hook_invalidated";
		case user_stopped: return "user_stopped";
		case match_ended: return "match_ended";
		case left_vs_mode: return "left_vs_mode";
		case takeover_relaunch: return "takeover_relaunch";
		case lobby_set_ended: return "lobby_set_ended";
		default: return "emulation_stopped";
		}
	}
	// The code a session's end is recorded with (session-ended.json), which a watch's refusal names too: a setup or guard
	// failure by its own name, any other end by its reason.
	inline const char* end_code(u32 reason, const char* setup_failure, const char* guard_failure) noexcept
	{
		if (reason == setup_failed && setup_failure)
			return setup_failure;
		if (reason == guard_failed && guard_failure)
			return guard_failure;
		return reason_text(reason);
	}
	using pbd::practice::dummy_state;

	// Closing the game window stops the emulation while the owner may be inside a session wait (a barrier wait can last long
	// enough for RPCS3 to report "PS3 Game/Application Is Unresponsive"). Every long session wait ends when the emulation stops.
	inline bool pbd_emulation_stopping(const ppu_thread& ppu) noexcept
	{
		return !!(ppu.state & (cpu_flag::exit + cpu_flag::req_exit)) || Emu.IsStopped();
	}

	// One word of host entropy for a choice only this PC makes; the stock generator is never touched.
	inline u32 host_random_word() noexcept
	{
		try
		{
			std::random_device device;
			return static_cast<u32>(device());
		}
		catch (...)
		{
			const auto ticks = static_cast<u64>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
			return static_cast<u32>(ticks ^ (ticks >> 32));
		}
	}
} // namespace pbd::session_runtime

using namespace pbd::session_runtime;
