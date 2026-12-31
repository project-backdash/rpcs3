#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

class ppu_thread;

// Sound preferences go through the title's setter routine, since saved bytes alone leave the mixer unchanged; applied
// once per boot before any rollback snapshot.
namespace pbd::sound_options
{
	inline constexpr std::uint32_t setter_entry = 0x1e9e8;
	inline constexpr std::uint32_t setter_opd = 0x447d18;
	inline constexpr std::size_t max_text_bytes = 64;
	// The stock menu runs from 0 (off) to 14.
	inline constexpr std::uint32_t max_volume = 14;

	// The game's defaults. Subtitles are left as the checkpoint holds them: only movies and story text read them.
	struct settings
	{
		std::uint32_t speaker = 1; // 0 mono, 1 stereo
		std::uint32_t bgm = 12;
		std::uint32_t se = 12;
		std::uint32_t stage = 12;
	};

	inline bool valid(const settings& value) noexcept
	{
		return value.speaker <= 1 && value.bgm <= max_volume && value.se <= max_volume && value.stage <= max_volume;
	}

	struct parse_result
	{
		std::optional<settings> value;
		std::string_view error;
	};

	// "speaker=1;bgm=12;se=12;stage=12": each of the four keys exactly once, in any order, decimal digits only.
	parse_result parse(std::string_view text) noexcept;

	struct preference_binding
	{
		std::uint32_t saved_byte;
		std::uint32_t item;
		std::uint32_t vtable;
		std::uint32_t callback_opd;
		std::uint32_t callback_entry;
	};

	// The four preferences, in order: speaker, BGM, SE, stage effects. make_plan checks each against the loaded executable
	// before any call.
	constexpr preference_binding binding(std::uint32_t index, std::uint32_t callback_opd, std::uint32_t callback_entry) noexcept
	{
		using namespace pbd::game_address;
		return {save_sound + index, option_items + (sound_option_item + index) * option_item_stride,
			sound_item_classes + index * sound_item_class_stride, callback_opd, callback_entry};
	}
	inline constexpr std::array<preference_binding, 4> bindings{{
		binding(0, 0x45d2f0, 0x26b44c),
		binding(1, 0x45d2f8, 0x26b4bc),
		binding(2, 0x45d300, 0x26b534),
		binding(3, 0x45d308, 0x26b5ac),
	}};

	// The callback code make_plan checks before it plans any call, by digest.
	inline constexpr code_digest::site<14> callback_words{{0x1ea14, 0x1ea2c, 0x1ea34, 0x26b478, 0x26b484, 0x26b4e8, 0x26b4ec,
															  0x26b4fc, 0x26b560, 0x26b564, 0x26b574, 0x26b5d8, 0x26b5dc, 0x26b5ec},
		code_digest::parse("119320318373103bd29214a2b33d8f5b7b75a9b8be7d27aee14492c3373a0528")};

	// One call of the setter: the option menu's item and the value it is set to.
	struct setter_request
	{
		std::uint32_t item, value;
	};
	using setter_requests = std::array<setter_request, bindings.size()>;

	struct plan_result
	{
		std::optional<setter_requests> value;
		std::string_view error;
	};

	// The calls that put `value` in place, once the game rests at its character select with the code and the option items
	// expected. read_word returns a guest word in host order, and nothing for memory it cannot read.
	template <typename ReadWord>
	plan_result make_plan(const settings& value, ReadWord&& read_word, const code_digest::site<14>& callbacks = callback_words)
	{
		const auto matches = [&](std::uint32_t address, std::uint32_t expected)
		{
			const auto actual = read_word(address);
			return actual && *actual == expected;
		};
		namespace game = pbd::supported_game;
		if (!matches(game::scene_address, game::scene::character_select) || !matches(game::subscene_address, game::scene::nothing_pending))
			return {{}, "clean_select_scene_required"};
		if (!matches(setter_opd, setter_entry) || !matches(setter_opd + 4, game::toc))
			return {{}, "setter_signature_mismatch"};
		const auto read = [&](std::uint32_t address, std::uint32_t& out)
		{
			const auto actual = read_word(address);
			if (actual)
				out = *actual;
			return actual.has_value();
		};
		if (!code_digest::matches(callbacks, read))
			return {{}, "callback_signature_mismatch"};
		for (const auto& item : bindings)
		{
			if (!matches(item.item, item.vtable) || !matches(item.item + 8, item.saved_byte) ||
				!matches(item.vtable + 12, item.callback_opd) || !matches(item.callback_opd, item.callback_entry) ||
				!matches(item.callback_opd + 4, game::toc))
				return {{}, "preference_layout_mismatch"};
		}
		const std::array<std::uint32_t, bindings.size()> values{value.speaker, value.bgm, value.se, value.stage};
		setter_requests out{};
		for (std::size_t index = 0; index < bindings.size(); index++)
			out[index] = {bindings[index].item, values[index]};
		return {out, {}};
	}

	enum class application_status
	{
		disabled,
		waiting,
		applied,
		refused
	};
	struct application_result
	{
		application_status status = application_status::disabled;
		std::string_view reason;
		// The owner thread's registers and stack are as the game left them. Always true when no setter ran; when false the
		// thread cannot continue safely.
		bool context_preserved = false;
		std::uint32_t setters_completed = 0;
	};

	// A restored thread does not imply that earlier mixer or preference changes were undone.
	inline const char* refusal_summary(const application_result& result) noexcept
	{
		if (!result.setters_completed)
			return "No sound setters completed";
		if (result.setters_completed < bindings.size())
			return "Sound settings may be partially applied";
		return "Sound settings could not be verified";
	}

	// Only an owner thread that could not be put back ends play.
	inline bool play_continues(const application_result& result) noexcept
	{
		return result.status != application_status::refused || result.context_preserved;
	}

	// One boot's request, used on the game's main thread. Configuring it reads the launcher's value and leaves the game alone.
	class runtime_application
	{
		bool requested = false, attempted = false;
		std::optional<settings> desired;
		std::string_view setup_error;
		std::uint64_t generation = 0;

		application_result apply(ppu_thread& ppu, bool first_boundary) noexcept;

	public:
		void configure_environment(std::uint64_t emulation_generation) noexcept;
		bool pending() const noexcept
		{
			return requested && !attempted;
		}
		// Uses the request up unless the thread first has work of its own to finish; the request then waits for the next boundary.
		application_result apply_at_owner_boundary(ppu_thread& ppu, std::uint32_t pc, bool first_boundary) noexcept;
	};
} // namespace pbd::sound_options
