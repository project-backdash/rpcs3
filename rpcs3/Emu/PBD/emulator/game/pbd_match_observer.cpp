#include "stdafx.h"
#include "pbd_match_observer.h"

#include "Emu/PBD/core/match/pbd_match_readings.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "pbd_indicator_memory.h"
#include "Emu/System.h"

namespace pbd::match_observer
{
	namespace
	{
		namespace hud = match_indicators;

		using indicator_memory::owns_memory;
		using indicator_memory::reader;

		// One owner, the title's main PPU. Neither the renderer nor the settings thread touches this history.
		struct observation
		{
			hud::feed rows;
			u64 generation = ~u64{0};
			u32 epoch = 0, offline_index = 0;
			hud::match_reader source;

			void begin(const executables::profile* selected, u64 boot, u32 token) noexcept
			{
				if (boot == generation && epoch == token >> 3 && source.profile() == selected)
					return;
				rows.clear();
				offline_index = 0;
				epoch = token >> 3;
				source = hud::match_reader{selected};
				generation = boot;
			}

			void publish(ppu_thread& ppu, u32 token, u32 index, u32 confirmed, const hud::checkpoint* saved) noexcept
			{
				std::optional<hud::sample> value;
				if (owns_memory(ppu))
				{
					reader memory;
					source.verify(memory);
					value = source.boundary(memory, saved);
				}
				hud::output.publish(token, rows.boundary(index, confirmed, value));
			}
		};
		constinit observation owner;
	} // namespace

	void boundary(ppu_thread& ppu, u64 generation, u32 index, u32 confirmed, const hud::checkpoint* saved) noexcept
	{
		const u32 token = hud::output.token();
		const auto* image = supported_title::loaded();
		if (!hud::display::enabled(token) || !executables::native_driver(image) || ppu.id != image->sites.main_ppu_id)
			return;
		owner.begin(image, generation, token);
		owner.publish(ppu, token, index, confirmed, saved);
	}

	void restored(u32 index) noexcept
	{
		if (!hud::display::enabled(hud::output.token()))
			return;
		owner.rows.restore(index);
	}

	void rewind() noexcept
	{
		hud::output.clear();
		owner.rows.clear();
	}

	void event(ppu_thread& ppu, u32 address) noexcept
	{
		const auto* image = supported_title::loaded();
		if (!executables::native_driver(image) || ppu.id != image->sites.main_ppu_id ||
			(address != image->match.commit() && address != image->match.contact() && address != image->sites.boundary_pc))
			return;
		const u32 token = hud::output.token();
		if (!hud::display::enabled(token) || practice::native::in_native_call())
			return;
		const auto boot = static_cast<u64>(Emu.GetEmulationIdentifier());
		if (address == image->sites.boundary_pc)
		{
			// Local Versus has no input tape or outstanding predictions.
			if (!session_mode::offline_versus() || session_mode::rollback_input())
				return;
			owner.begin(image, boot, token);
			const u32 index = owner.offline_index++;
			owner.publish(ppu, token, index, index, nullptr);
			return;
		}
		if (owner.source.profile() != image || owner.epoch != token >> 3 || owner.generation != boot)
			return;
		if (auto* current = owner.rows.events())
		{
			reader memory{owns_memory(ppu)};
			if (const auto event = owner.source.event(memory, address, ppu.lr, ppu.gpr, current->calculated()))
				current->apply(*event);
			else
				current->missed();
		}
	}
} // namespace pbd::match_observer
