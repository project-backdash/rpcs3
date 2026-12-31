#include "Emu/PBD/core/game/pbd_executable_profile.h"
#include "Emu/PBD/core/peer/pbd_peer_inputs.h"
#include "Emu/PBD/core/rollback/pbd_apply_checkpoint.h"
#include "Emu/PBD/core/rollback/pbd_undo_restore.h"
#include "Emu/PBD/core/util/pbd_platform.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Crypto/utils.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pbd::example
{
	namespace
	{
		using page = std::array<std::uint8_t, undo_restore::page_bytes>;
		struct machine
		{
			page positions{}, scores{};
			std::uint32_t tick = 0;

			void play(std::uint16_t input)
			{
				positions[0] = static_cast<std::uint8_t>(positions[0] + input + tick);
				scores[1] = static_cast<std::uint8_t>(scores[1] + positions[0]);
				++tick;
			}
			bool operator==(const machine&) const = default;
		};

		// One static page and the first write to one journalled page. This machine has a single
		// thread, so nothing can claim a sound during the rewind or change its history.
		struct memory_host
		{
			machine& live;
			page positions = live.positions;
			std::uint32_t owner = live.tick;
			std::optional<page> scores{};
			unsigned pictures = 0;

			void play(std::uint16_t input)
			{
				if (!scores)
					scores = live.scores;
				live.play(input);
			}
			bool lock_sound() const
			{
				return true;
			}
			bool sound_history_ok() const
			{
				return true;
			}
			void unlock_sound() const {}
			void rewind(auto write) const
			{
				write();
			}
			bool count_picture()
			{
				++pictures;
				return true;
			}
			void cancel_picture()
			{
				--pictures;
			}
			bool undo()
			{
				if (scores)
					live.scores = *scores;
				return true;
			}
			bool write_pages()
			{
				live.positions = positions;
				return true;
			}
			bool read_pages() const
			{
				return live.positions == positions;
			}
			void write_owner()
			{
				live.tick = owner;
			}
		};
	} // namespace

	// Only this host knows the invented revision. Its synthetic table lives at 0x3000.
	bool relocated_mapping()
	{
		auto other = executables::retail;
		other.ppu_hash = "example-relocated";
		other.file_sha256 = "example-only";
		other.sites.mapping_pointer = 0x1200;
		const std::array<const executables::profile*, 2> known{&executables::retail, &other};
		const auto* selected = executables::select(other.title, other.ppu_hash, known);
		const auto read = [](std::uint32_t address, std::uint32_t& value)
		{
			value = 0x3000;
			return address == 0x1200;
		};
		return executables::mapping_pointer_matches(selected, 0x3000, read) &&
		       !executables::mapping_pointer_matches(&executables::retail, 0x3000, read) && !executables::select(other.title, other.ppu_hash);
	}

	bool correct_late_input(std::string_view title, std::string_view hash)
	{
		if (executables::select(title, hash) != &executables::retail)
			return false;

		machine on_time, late;
		// Tick 2 arrives before tick 1. Keep the words actually played until the gap closes.
		std::array<std::optional<std::uint16_t>, 3> inputs{2, std::nullopt, 7};
		const auto usable = [&](std::size_t tick)
		{
			return inputs[tick].has_value();
		};
		const auto word = [&](std::size_t tick)
		{
			return *inputs[tick];
		};
		late.play(word(0));
		memory_host host{late};
		std::array<std::uint16_t, 3> played{};
		while (late.tick < inputs.size())
		{
			played[late.tick] = peer_inputs::predict(late.tick, usable, word);
			host.play(played[late.tick]);
		}

		inputs[1] = 5;
		for (auto input : inputs)
			on_time.play(*input);
		const auto wrong = peer_inputs::first_mispredicted(host.owner, late.tick, [](auto)
			{
				return false;
			},
			[&](std::size_t tick)
			{
				return word(tick) != played[tick];
			});
		if (wrong != host.owner || late == on_time)
			return false;

		checkpoint::result restored;
		if (!checkpoint::apply(host, {true, true, true}, restored) || late.tick != wrong || host.pictures != 1)
			return false;
		while (late.tick < inputs.size())
			late.play(word(late.tick));
		return late == on_time;
	}
} // namespace pbd::example

// Stand-ins for the functions core calls but does not define. The example has no fight tape, renderer or native
// platform service.
namespace pbd
{
	bool fight_tape_enabled()
	{
		return false;
	}
	void observe_fight_tape(std::uint32_t, std::optional<std::uint32_t>, std::optional<std::uint32_t>, std::optional<std::uint32_t>, std::uint32_t) {}
	std::optional<input_script_output> fight_tape_at(std::uint32_t, std::uint64_t)
	{
		return {};
	}
} // namespace pbd
namespace pbd::replay_pacing
{
	void notify_vblank() {}
} // namespace pbd::replay_pacing
void mbedtls_zeroize(void* value, size_t size)
{
	// Volatile stores keep the compiler from dropping the erase of a dead key.
	volatile unsigned char* bytes = static_cast<volatile unsigned char*>(value);
	while (size--)
		*bytes++ = 0;
}

namespace pbd::platform
{
	availability query(service) noexcept
	{
		return availability::not_available;
	}
} // namespace pbd::platform
