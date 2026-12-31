#include "stdafx.h"
#include "pbd_custom_editor.h"
#include "pbd_custom_catalogue_native.h"
#include "pbd_practice_costume.h"
#include "pbd_worn_picture.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"

#include <filesystem>
#include <vector>

LOG_CHANNEL(pbd_customize_log, "PBD Customize");

namespace pbd::custom_editor
{
	bool blocks_saves(std::uint64_t generation) noexcept
	{
		return pbd::custom_editor::detail::save_blocked.load(std::memory_order_acquire) && pbd::custom_editor::detail::save_generation.load(std::memory_order_acquire) == generation;
	}

	namespace shop_state
	{
		namespace
		{
			constexpr bool leaving(u32 state) noexcept
			{
				return state == 3 || state == 6;
			}
		} // namespace
	} // namespace shop_state

	bool at_select(const observation& value) noexcept
	{
		return value.verified && value.offline && value.user == editor_user && value.mode == supported_game::versus_mode &&
		       value.scene == supported_game::scene::character_select && value.pending == supported_game::scene::nothing_pending;
	}

	// The stock item screen opens within seconds. Without it after a minute the launcher is told, so its player does not wait for
	// a screen that never comes.
	constexpr u32 opening_frames = 3600;

	action flow::step(const observation& value, std::uint16_t pad, bool settings_owns) noexcept
	{
		// Start can open Settings here: that press does not finish the costume too.
		const auto pressed = static_cast<std::uint16_t>(settings_owns ? 0 : pad & ~m_held);
		m_held = pad;
		if (m_finished)
			return action::wait;
		if (!at_select(value) || (!m_open && ++m_frames > opening_frames))
		{
			m_finished = true;
			return action::refuse;
		}
		if (!m_entered)
		{
			if (!value.parent_ready || value.selector != selector_state::character || value.next_selector != selector_state::character)
				return action::wait;
			m_entered = true;
			return action::enter;
		}
		// The stock controller may also finish when the select timer expires. Catch either exit before the next tick.
		const bool in_shop = value.selector == selector_state::shop;
		const bool leaves =
			value.next_selector == selector_state::done || value.selector == selector_state::done || (in_shop && shop_state::leaving(value.shop));
		if ((m_open && (pressed & pad_bits::start)) || leaves)
		{
			m_finished = true;
			return m_open ? action::capture : action::refuse;
		}
		if (value.selector != selector_state::set_up_again && !in_shop)
		{
			m_finished = true;
			return action::refuse;
		}
		if (in_shop && value.shop == shop_state::menu)
		{
			if (m_open)
			{
				m_finished = true;
				return action::capture;
			}
			m_open = true;
			return action::open_items;
		}
		return action::wait;
	}

	namespace
	{
		struct saved_span
		{
			u32 address;
			std::vector<u8> bytes;
			bool read()
			{
				return pbd::guest_memory::access(address, bytes.data(), bytes.size(), false);
			}
			bool matches() const
			{
				std::vector<u8> current(bytes.size());
				return pbd::guest_memory::access(address, current.data(), current.size(), false) && current == bytes;
			}
			bool restore()
			{
				return pbd::guest_memory::access(address, bytes.data(), bytes.size(), true) && matches();
			}
		};
		struct edit_session
		{
			flow steps;
			u64 generation = 0;
			u32 logged_shop = ~0u;
			custom_files::customize request;
			std::filesystem::path output;
			// What the shop may change, put back at the end, and the copies of the save it must leave alone.
			std::vector<saved_span> held, protected_save;
			bool editing = false, captured = false;
		};

		bool put_word(u32 address, u32 value)
		{
			be_t<u32> bytes{value};
			return pbd::guest_memory::access(address, &bytes, sizeof(bytes), true) && guest_memory::word(address) == value;
		}
		bool put_byte(u32 address, u8 value)
		{
			return pbd::guest_memory::access(address, &value, sizeof(value), true) && guest_memory::byte(address) == value;
		}
		bool remember(edit_session& state)
		{
			constexpr u32 editor_state_bytes = 0x98;
			state.held = {{custom_look::record_address(0), std::vector<u8>(game_profile::record_stride)},
				{game_address::select_record(0), std::vector<u8>(game_address::select_player_stride)}, {game_address::selected_rows[0], std::vector<u8>(4)},
				{game_address::editor_state, std::vector<u8>(editor_state_bytes)}, {game_address::select_timer, std::vector<u8>(4)}};
			state.protected_save = {{custom_look::save_image, std::vector<u8>(setup_digest::save_size)},
				{game_address::editor_save_records, std::vector<u8>(setup_digest::record_stride * 2)}};
			for (auto& span : state.held)
				if (!span.read())
					return false;
			for (auto& span : state.protected_save)
				if (!span.read())
					return false;
			state.captured = true;
			return true;
		}

		// The first four words of the select sprite's draw and of each profile draw, by digest.
		constexpr code_digest::digest select_sprite_entry = code_digest::parse("d040ab193972a90b4654c6fe3ce7cb86de46b0e6572305322cccb02fbd26efd6");
		constexpr std::array<code_digest::digest, 2> profile_draw_entries{
			code_digest::parse("6f45f20bec587b17c66d193e43f1f7e8ef4ca63cd4fcc152035700c8bbb7b4be"),
			code_digest::parse("5001ebace61ece395cff14a8970455ff84f26af7c5a0e27519aa2ace01ed0f28")};

		// Refuses all saving from here on and lets the select open its shop on the request's costume.
		void begin(edit_session& state, custom_files::customize request)
		{
			state.request = std::move(request);
			state.editing = true;
			pbd::custom_editor::detail::save_generation.store(state.generation, std::memory_order_release);
			pbd::custom_editor::detail::save_blocked.store(true, std::memory_order_release);
		}

		// The result the launcher waits for: saved only when the look was read and the game is as it was before the visit.
		bool write_result(const edit_session& state, const std::optional<custom_look::look>& look, bool unchanged, bool restored)
		{
			const bool safe = look && unchanged && restored;
			// EXIT saves to the requested slot before closing; pictures come from the first time the look is worn.
			const auto text = custom_files::result(state.request, safe ? "saved" : "unavailable", state.request.slot, look);
			return custom_files::commit_result(state.output, text);
		}

		// Ends the visit and this boot of the game. Without a look, `reason` says why there is none.
		void finish(ppu_thread& ppu, edit_session& state, const char* reason, const std::optional<custom_look::look>& look = {})
		{
			state.editing = false;
			bool unchanged = state.captured, restored = state.captured;
			if (state.captured)
			{
				for (const auto& span : state.protected_save)
					unchanged = span.matches() && unchanged;
				for (auto& span : state.held)
					restored = span.restore() && restored;
			}
			const bool written = write_result(state, look, unchanged, restored);
			pbd_customize_log.notice("Customize result: %s; save unchanged %u; restored %u; result written %u", reason, unchanged, restored, written);
			// Restored selector bytes must never execute against the shop's newly allocated preview tasks.
			ppu.state += cpu_flag::exit;
			Emu.CallFromMainThread([]
				{
					Emu.Kill(true, false);
				});
		}

		// Reads the launcher's request at the first boundary of a boot. Without one this boot edits nothing.
		void start(ppu_thread& ppu, edit_session& state)
		{
			if (!custom_wire::enabled())
				return;
			const auto path = configuration::current().path("PBD_CUSTOMIZE_REQUEST");
			if (path.empty())
				return;
			if (!custom_catalogue::current())
				custom_catalogue::reject_missing();
			std::optional<custom_files::customize> request;
			if (path.is_absolute() && path.filename() == "customize-request.json")
			{
				state.output = path.parent_path() / "customize-result.json";
				if (const auto text = pbd::small_file::read(path, 8192).value)
					request = custom_files::parse_customize(*text);
			}
			if (!request)
				return finish(ppu, state, "customize_request_unavailable");
			begin(state, std::move(*request));
		}

		observation observe(const ppu_thread& ppu)
		{
			constexpr u32 state_byte = game_address::select_record(0) + game_address::select_state;
			const u32 parent = guest_memory::word(game_address::editor_parent);
			observation out;
			out.verified = practice::native::boundary_readable(ppu) && hidden_selection::pinned_binary();
			out.offline = session_mode::offline_play();
			out.parent_ready = parent && parent != ~0u && vm::check_addr(parent, vm::page_readable, 0x100);
			out.user = Emu.GetUsrId();
			out.mode = guest_memory::word(supported_game::game_mode_address);
			out.scene = guest_memory::word(supported_game::scene_address);
			out.pending = guest_memory::word(supported_game::subscene_address);
			out.selector = guest_memory::byte(state_byte);
			out.next_selector = guest_memory::byte(state_byte + 1);
			out.shop = guest_memory::word(game_address::editor_state);
			return out;
		}

		// Puts the costume on the player's record and sends the stock select into its shop. Returns why it could not, or null.
		const char* enter_shop(edit_session& state)
		{
			if (!guest_code::body_matches(editor_initializer, 0x194, "91294e8d3b7a212957d2b2e65cec47142880b45fc8037c4e71ec8bef83f85624") || !remember(state))
				return "editor_snapshot_or_initializer_refused";
			constexpr u32 record = game_address::select_record(0);
			const u32 row = state.request.start.row;
			auto blocks = *custom_look::shop_blocks(state.request.start);
			const bool applied = pbd::guest_memory::access(custom_look::record_address(0), blocks.data(), blocks.size(), true) &&
			                     put_word(record + game_address::select_row, row) && put_word(game_address::selected_rows[0], row) &&
			                     put_byte(record + game_address::select_state, selector_state::set_up_again) &&
			                     put_byte(record + game_address::select_state + 1, selector_state::set_up_again);
			return applied ? nullptr : "editor_entry_write_failed";
		}

		// The look the player leaves the shop with; none when it cannot be read or belongs to another fighter.
		std::optional<custom_look::look> read_look(const edit_session& state)
		{
			std::array<u8, custom_look::blocks_size> blocks{};
			if (!pbd::guest_memory::access(custom_look::record_address(0), blocks.data(), blocks.size(), false))
				return {};
			const u32 row = guest_memory::word(game_address::selected_rows[0]);
			if (!state.request.owns(row))
				return {};
			return custom_look::read_record(blocks, row);
		}

		void edit(ppu_thread& ppu, edit_session& state)
		{
			const auto value = observe(ppu);
			const auto [pad, settings] = settings_menu::sample_pad(pbd_local_pad_word);
			const auto next = state.steps.step(value, pad, settings);
			switch (next)
			{
			case action::wait: break;
			case action::refuse: return finish(ppu, state, "editor_context_or_transition_refused");
			case action::enter:
				if (const char* refusal = enter_shop(state))
					return finish(ppu, state, refusal);
				break;
			case action::open_items:
				// This is the exact next state of the item shop's stock confirm, after the preview is ready.
				if (!put_word(game_address::editor_state, shop_state::items))
					return finish(ppu, state, "editor_items_write_failed");
				break;
			case action::capture:
			{
				const auto look = read_look(state);
				return finish(ppu, state, look ? "customize_saved" : "customize_look_unavailable", look);
			}
			}
			// Keep the stock select timer from closing a look while its player is editing: every frame sets it back to a value
			// that one frame cannot use up.
			constexpr u32 renewed_select_timer = 3600;
			if (state.steps.renew_timer() && !put_word(game_address::select_timer, renewed_select_timer))
				return finish(ppu, state, "customize_timer_unavailable");
			if (value.shop != state.logged_shop)
			{
				state.logged_shop = value.shop;
				pbd_customize_log.notice(
					"Customize entry: selector %u/%u, shop %u, row %u", value.selector, value.next_selector, value.shop, state.request.start.row);
			}
		}

		// The picture of a saved look on its first use. A failure costs this boot its pictures, never the game.
		void capture_picture(ppu_thread& ppu, u64 generation)
		{
			static thread_local u64 failed = 0;
			if (failed == generation)
				return;
			try
			{
				custom_photo::capture_worn_look(ppu, generation);
			}
			catch (...)
			{
				failed = generation;
				pbd_customize_log.warning("First-use picture unavailable; play continues.");
			}
		}
	} // namespace

	bool suppress_profile_paint(ppu_thread& ppu, u32 address) noexcept
	{
		if (!session_mode::customize() || !blocks_saves(static_cast<u64>(Emu.GetEmulationIdentifier())) || Emu.GetUsrId() != editor_user ||
			ppu.id != supported_game::main_ppu_id || guest_memory::word(supported_game::game_mode_address) != supported_game::versus_mode ||
			guest_memory::word(supported_game::scene_address) != supported_game::scene::character_select ||
			guest_memory::word(supported_game::subscene_address) != supported_game::scene::nothing_pending ||
			!hidden_selection::pinned_binary())
			return false;
		if (select_rank_sprite(address, static_cast<u32>(ppu.lr)) &&
			guest_code::matches({address, address + 4, address + 8, address + 12}, select_sprite_entry))
		{
			// The select draws this sprite while its card word is one (a card is present) and hides it at zero.
			// Keep the resource update and only hide this select sprite, leaving the shop's preview tasks running.
			constexpr u32 card_present = 0x9c;
			put_word(static_cast<u32>(ppu.gpr[3]) + card_present, 0);
		}
		return (address == profile_draws[0] && guest_code::matches({address, address + 4, address + 8, address + 12}, profile_draw_entries[0])) ||
		       (address == profile_draws[1] && guest_code::matches({address, address + 4, address + 8, address + 12}, profile_draw_entries[1]));
	}

	bool boundary(ppu_thread& ppu, u32 address) noexcept
	{
		if (address != supported_game::boundary_pc || ppu.id != supported_game::main_ppu_id || practice::native::in_native_call())
			return true;
		try
		{
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			practice_costume::boundary(ppu, generation);
			capture_picture(ppu, generation);
			static thread_local edit_session state;
			if (state.generation != generation)
			{
				state = {};
				state.generation = generation;
				pbd::custom_editor::detail::save_blocked.store(false, std::memory_order_release);
				start(ppu, state);
			}
			if (state.editing)
				edit(ppu, state);
			return true;
		}
		catch (...)
		{
			pbd_customize_log.error("Customize failed.");
			return false;
		}
	}
} // namespace pbd::custom_editor
