#include "stdafx.h"
#include "pbd_sound_options.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"

#include <algorithm>
#include <array>

namespace pbd::sound_options
{
	namespace
	{
		// The code the setter can reach, checked by digest before the first call: it runs on the owner inside a boundary,
		// so it must make no syscalls, reservation accesses or recursion.
		constexpr std::array<pbd::replay_memory::body_signature, 24> callback_code{{
			{setter_entry, 0x98, "8691e302b130ecfde8375e9f3d1679715c013a7f46cc414c23b8d1cc1afac108"},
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

		bool callback_graph_matches()
		{
			return std::ranges::all_of(callback_code, [](const auto& code)
				{
					return pbd::guest_code::body_matches(code);
				});
		}

		bool settings_read_back(const setter_requests& setters)
		{
			for (u32 index = 0; index < bindings.size(); ++index)
			{
				u8 saved = 0;
				if (!pbd::guest_memory::access(bindings[index].saved_byte, &saved, 1, false) || saved != setters[index].value)
					return false;
			}
			return true;
		}
	} // namespace

	parse_result parse(std::string_view text) noexcept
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
			if (!pbd::env::parse_u32_decimal(raw, *values[index]))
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

	// Absent or empty: the checkpoint keeps its own values and nothing is applied.
	void runtime_application::configure_environment(std::uint64_t emulation_generation) noexcept
	{
		*this = runtime_application{};
		generation = emulation_generation;
		const char* text = pbd::configuration::current().find("PBD_SOUND_OPTIONS");
		requested = text && *text;
		if (!requested)
			return;
		const auto parsed = parse(text);
		desired = parsed.value;
		setup_error = parsed.error;
	}

	// A refusal before any setter ran leaves the owner thread untouched.
	static application_result refuse(std::string_view reason, u32 completed = 0, bool preserved = true)
	{
		return application_result{application_status::refused, reason, preserved, completed};
	}

	application_result runtime_application::apply_at_owner_boundary(ppu_thread& ppu, std::uint32_t pc, bool first_boundary) noexcept
	{
		if (!requested)
			return {};
		if (attempted || pc != pbd::supported_game::boundary_pc || ppu.id != pbd::supported_game::main_ppu_id)
			return {application_status::waiting, {}};
		const auto result = apply(ppu, first_boundary);
		attempted = result.status != application_status::waiting;
		return result;
	}

	application_result runtime_application::apply(ppu_thread& ppu, bool first_boundary) noexcept
	{
		if (!setup_error.empty())
			return refuse(setup_error);
		if (!desired || !first_boundary || ppu.cia != pbd::supported_game::boundary_pc || ppu.current_function)
			return refuse("unsafe_owner_boundary");
		if (!generation || generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
			return refuse("emulation_changed");
		// Scheduler work is done here. A flag that stays, such as a pause, may be gone at the next boundary, so the settings
		// wait for it as long as play has not begun.
		if (!pbd::replay_native::service_owner(ppu, generation))
			return {application_status::waiting, {}};
		const pbd::replay_native::owner_guard guard(ppu);
		if (!pbd::supported_executable::running())
			return refuse("unsupported_executable");
		u32 completed = 0;
		try
		{
			const auto plan = make_plan(*desired, [](u32 address)
				{
					return guest_memory::read<u32>(address);
				});
			if (!plan.value)
				return refuse(plan.error);
			if (!callback_graph_matches())
				return refuse("callback_graph_mismatch");
			// Runs the title's setter routine once per preference.
			for (const auto& setter : *plan.value)
			{
				const auto called = pbd::guest_call::call(ppu, setter_entry, {setter.item, setter.value});
				if (!called.done())
					return refuse(called.refusal, completed, called.thread_restored);
				++completed;
			}
			if (!settings_read_back(*plan.value))
				return refuse("setting_readback_mismatch", completed);
			return {application_status::applied, {}, true, completed};
		}
		catch (...)
		{
			return refuse("sound_application_failed", completed);
		}
	}
} // namespace pbd::sound_options
