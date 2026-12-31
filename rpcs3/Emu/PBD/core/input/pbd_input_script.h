#pragma once

// Diagnostic input uses per-port pad polls, or update frames when anchored to round one.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace pbd
{
	// Do not derive from STL exception types: RPCS3 mixes MSVC _HAS_EXCEPTIONS
	// settings, which changes the standard exception base class across units.
	struct input_script_error
	{
		const char* message;
	};

	struct input_script_sample
	{
		std::uint8_t digital1 = 0;
		std::uint8_t digital2 = 0;
		std::array<std::uint8_t, 4> sticks{128, 128, 128, 128}; // RX, RY, LX, LY

		bool neutral() const
		{
			return !digital1 && !digital2 && sticks == std::array<std::uint8_t, 4>{128, 128, 128, 128};
		}
	};

	struct input_script_output
	{
		input_script_sample sample;
		std::uint64_t poll = 0;
		bool final = false;
		std::size_t event_index = 0;
		std::size_t completed_action = 0;
		std::size_t completed_actions_total = 0;
	};

	class pad_input_script
	{
		struct event
		{
			std::uint64_t poll;
			input_script_sample sample;
			// One-based only on the neutral transition completing a non-neutral input.
			std::size_t completed_action = 0;
		};
		bool m_fight_anchor = false;
		std::array<std::vector<event>, 2> m_events;
		std::array<std::uint64_t, 2> m_polls{};
		std::array<std::size_t, 2> m_indices{};
		std::array<bool, 2> m_finished{};
		std::array<std::size_t, 2> m_completed_actions{};

	public:
		// A stored format header: external scripts write these exact bytes.
		static constexpr std::string_view header = "DR2026-PAD-TAPE 1";
		static constexpr std::size_t max_bytes = 64 * 1024;
		static constexpr std::size_t max_events = 4096;
		static constexpr std::uint64_t max_poll = 10'000'000;

		static pad_input_script parse(std::string_view text);

		// Called under the existing pad mutex, only after the device checks succeed.
		bool admit_checkpoint(bool practice);
		std::optional<input_script_output> next(std::uint32_t port, bool verify_release = false);

		bool fight_anchored() const noexcept
		{
			return m_fight_anchor;
		}

		// Frame lookup is immutable: repeated polls and rollback reads cannot advance or consume the input script.
		std::optional<input_script_output> at_frame(std::uint32_t port, std::uint64_t frame) const;

		// A default-constructed input script has no events.
		bool enabled() const
		{
			return !m_events[0].empty() || !m_events[1].empty();
		}

		// A peer's local input script cannot write the other peer's pad record.
		bool supplies_only_port(std::uint32_t port) const
		{
			return port < m_events.size() && !m_events[port].empty() && m_events[port ^ 1].empty();
		}
	};
} // namespace pbd
