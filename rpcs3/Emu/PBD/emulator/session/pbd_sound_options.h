#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

class ppu_thread;

// Sound preferences go through the title's setter routine, since saved bytes alone leave the mixer unchanged; applied
// once per boot before any rollback snapshot.
namespace pbd::sound_options
{
	inline constexpr std::string_view executable_sha256 = "b56e25e9210ed3c4fc19f3dfae686b7246aef386cdd4f88c80e0b89141ff887d";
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
	inline parse_result parse(std::string_view text) noexcept
	{
		if (text.size() > max_text_bytes)
			return {{}, "too_long"};
		settings out;
		std::array<bool, 4> seen{};
		constexpr std::array<std::string_view, 4> keys{"speaker", "bgm", "se", "stage"};
		const std::array<std::uint32_t*, 4> values{&out.speaker, &out.bgm, &out.se, &out.stage};
		for (bool more = true; more;)
		{
			const auto end = text.find(';');
			const auto entry = text.substr(0, end);
			more = end != std::string_view::npos;
			if (more)
				text.remove_prefix(end + 1);
			const auto separator = entry.find('=');
			if (separator == std::string_view::npos)
				return {{}, "bad_entry"};
			const auto key = entry.substr(0, separator), raw = entry.substr(separator + 1);
			std::size_t index = 0;
			for (; index < keys.size() && key != keys[index]; index++)
			{
			}
			if (index == keys.size())
				return {{}, "unknown_key"};
			if (seen[index])
				return {{}, "duplicate_key"};
			if (raw.empty())
				return {{}, "bad_value"};
			for (const char c : raw)
				if (c < '0' || c > '9')
					return {{}, "bad_value"};
			const auto [tail, error] = std::from_chars(raw.data(), raw.data() + raw.size(), *values[index]);
			if (error != std::errc{} || tail != raw.data() + raw.size())
				return {{}, "bad_value"};
			seen[index] = true;
		}
		for (bool present : seen)
			if (!present)
				return {{}, "missing_key"};
		if (!valid(out))
			return {{}, "out_of_range"};
		return {out, {}};
	}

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

	struct runtime_context
	{
		std::string_view title_id;
		std::string_view loaded_executable_sha256;
		std::uint64_t emulation_generation = 0;
		std::uint32_t current_ppu_id = 0;
		std::uint32_t owner_ppu_id = 0;
		bool at_input_boundary = false;
		std::uint32_t scene = 0, selector = 0;
	};

	struct setter_request
	{
		std::uint32_t entry;
		std::uint32_t toc;
		std::uint32_t item_argument;
		std::uint32_t value_argument;
		std::uint32_t expected_callback;
	};

	struct application_plan
	{
		std::uint64_t emulation_generation;
		std::uint32_t owner_ppu_id;
		std::array<setter_request, bindings.size()> setters;
	};

	struct plan_result
	{
		std::optional<application_plan> value;
		std::string_view error;
	};

	// read_word returns an optional host-order big-endian guest word, and nothing for unmapped or unreadable memory.
	// The executor must recheck generation and owner identity, preserve all live CPU state and guard callback reentry.
	template <typename ReadWord>
	plan_result make_plan(const settings& value, const runtime_context& context, ReadWord&& read_word,
		const code_digest::site<14>& callbacks = callback_words)
	{
		if (!valid(value))
			return {{}, "out_of_range"};
		if (context.title_id != pbd::supported_game::title_id || context.loaded_executable_sha256 != executable_sha256)
			return {{}, "unsupported_game"};
		if (!context.emulation_generation)
			return {{}, "no_emulation"};
		if (!context.at_input_boundary || !context.owner_ppu_id || context.current_ppu_id != context.owner_ppu_id)
			return {{}, "not_owner_boundary"};
		if (context.scene != 3 || context.selector != 44)
			return {{}, "clean_select_scene_required"};
		const auto matches = [&](std::uint32_t address, std::uint32_t expected)
		{
			const auto actual = read_word(address);
			return actual && *actual == expected;
		};
		if (!matches(setter_opd, setter_entry) || !matches(setter_opd + 4, pbd::supported_game::toc))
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
				!matches(item.callback_opd + 4, pbd::supported_game::toc))
				return {{}, "preference_layout_mismatch"};
		}
		application_plan plan{context.emulation_generation, context.owner_ppu_id, {}};
		const std::array<std::uint32_t, bindings.size()> values{value.speaker, value.bgm, value.se, value.stage};
		for (std::size_t index = 0; index < bindings.size(); index++)
			plan.setters[index] = {setter_entry, pbd::supported_game::toc, bindings[index].item, values[index], bindings[index].callback_entry};
		return {plan, {}};
	}

	struct code_span
	{
		std::uint32_t address, bytes;
		std::string_view sha256;
	};

	// The code the setter can reach, checked by digest before the first call: it runs on the owner inside a boundary,
	// so it must make no syscalls, reservation accesses or recursion.
	inline constexpr std::array<code_span, 24> callback_code{{
		{0x1e9e8, 0x98, "8691e302b130ecfde8375e9f3d1679715c013a7f46cc414c23b8d1cc1afac108"},
		{0x26b5ac, 0x78, "dbbfa957e718dae7a4a0e7a4d8b0b58434d7769a46b52de73211470f4525414a"},
		{0xa9dec, 0x130, "83dcd47100c63fb790f9125bc7ca300eb848d3ffde836593563dcdb3d8e701e9"},
		{0xa9d60, 0x8c, "e12cff1f4d7d3d12e5ebec228727d2adf4cf1c2f3bfb5090342010fc1bfe4465"},
		{0xa9ca0, 0xc0, "8670f60342a51d9cc6ad5f57e82a548d38cf1b8c2f2951d32770b583ddbb4d48"},
		{0x3270e0, 0x2c, "0e2821631fc187ceb88407fbb3db835b7bafaa085edc676ea27e265147054f7a"},
		{0x329660, 0x5c, "24eb59aeb99b1b5a8f5c5271c9b2104c6a062ee95cedbee497511dc511ac3014"},
		{0xa9a7c, 0x64, "5b42afa275899a4e54d8d7011b5fb75f3d6c2e225965290f91f1a51610d876dc"},
		{0xa99b8, 0x14, "375e7dd912b40ce3593078a7dda0bfa8686ee10163e54163c16c9794d96ffbf6"},
		{0x331e20, 0xc4, "8a9bcd33471d832a177c3b4f3b32fdfceeff0aa6bee7f2de44a8f7ae72a18cfd"},
		{0x331c74, 0x4c, "6c4e2c527466f9b013a8f4b9e8f9838a244e315a954bf03430250615b18eb62a"},
		{0x26b534, 0x78, "8a87b9a2e17c3ca656e81a22fc6941555323b84860c6a3f1a0f6041b5fdc9ca1"},
		{0x26b4bc, 0x78, "ceed370093f6b5b4ae1b31e6e618c29d3213d18094b6db992043fa82f0eb7ece"},
		{0x26b44c, 0x70, "37341ba9d5a39ab2b0dda0e49b2c05bcd456932d9bde9796409c2058774b7021"},
		{0xaa180, 0x54, "9724d80b473822ba49a28b10d2b49817c0a9c886e028e1fefe1b865d34d0c0fc"},
		{0xa99cc, 0xb0, "d968901aaedd27c640f22449125666b5f5b30570765d1938530b3738d9db9919"},
		{0x326a70, 0x30, "4f5ab19facf797f553cb4cc5af521c26fc657584f47224caa9cbd4d49a6a0466"},
		{0x32bdb4, 0x74, "5ba041a6082509abe67aefc7ae950a08b6426962e7ed7955bb3263a6953794c1"},
		{0x338f34, 0x20, "d80828d32fbc8f9643db267975f249e6fcb605e1f4277f332594bf1f2494ff5d"},
		{0x32ee6c, 0x2c, "06423aaeda1b0416f5c651542c05650410b63ad39a6568c7b148e015ce132ea8"},
		{0x33113c, 0x48, "95e3e1bd40595efda6866746ac985d4a59ebefdf4a7ec01adb3e7d6f0a98d1a4"},
		{0x330c70, 0xc0, "db122421b526b92acd323e53c74000899f0d77c2a6c423187fe4ca001b2f511f"},
		{0x339fcc, 0xa8, "ec0d4f792d23a0d58ebccba106bf4212d422dd4020c2004f04ccb32ba4f451b5"},
		{0x3309cc, 0xf4, "f64bb687b43b3c4ddfecf022600893fbdd05fc7c9ba78d41f55b17594c6e1e38"},
	}};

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

	// A refusal keeps the stock values and play goes on; only an owner thread that could not be put back ends it.
	inline bool play_continues(const application_result& result) noexcept
	{
		return result.status != application_status::refused || result.context_preserved;
	}

	// Generation-local and owner-thread only. Configure parses launch values without touching guest memory.
	class runtime_application
	{
		bool requested = false, attempted = false, executing = false;
		std::optional<settings> desired;
		std::string_view setup_error;
		std::uint64_t generation = 0;

	public:
		void configure_environment(std::uint64_t emulation_generation) noexcept;
		bool in_guest_call() const noexcept
		{
			return executing;
		}
		bool pending() const noexcept
		{
			return requested && !attempted;
		}
		application_result apply_at_owner_boundary(ppu_thread& ppu, std::uint32_t pc, bool first_boundary) noexcept;
	};
} // namespace pbd::sound_options
