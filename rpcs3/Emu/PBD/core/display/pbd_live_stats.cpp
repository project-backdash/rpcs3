#include "Emu/PBD/core/display/pbd_live_stats.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>

namespace pbd::live_stats
{
	namespace
	{
		// The publisher saturates long samples at UINT32_MAX. Round in a wider type so they cannot wrap to zero.
		constexpr std::uint32_t rounded_ms(std::uint32_t us) noexcept
		{
			return static_cast<std::uint32_t>((std::uint64_t{us} + 500) / 1000);
		}

		template <typename Char>
		std::string_view short_ascii(const Char* value, std::array<char, 8>& buffer) noexcept
		{
			if (!value || !*value)
				return {};
			std::size_t n = 0;
			for (; value[n]; n++)
			{
				if (n + 1 >= buffer.size() || value[n] < 0x20 || value[n] > 0x7e)
				{
					buffer[0] = '?';
					return {buffer.data(), 1};
				}
				buffer[n] = static_cast<char>(value[n]);
			}
			return {buffer.data(), n};
		}

		template <typename Char>
		constexpr bool non_empty(const Char* value) noexcept
		{
			return value && *value;
		}

		template <typename Char>
		constexpr bool is_one(const Char* value) noexcept
		{
			return value && value[0] == '1' && !value[1];
		}

		const pbd::env::native_char* env(const char* name) noexcept
		{
			return pbd::configuration::current().find_native(name);
		}

		// Reads the frame capture variables now (not cached); the caller sets the switch.
		environment read_environment() noexcept
		{
			environment e;
#ifdef PBD_DIAGNOSTIC_BUILD
			e.queue_tag = is_one(env("PBD_PRESENT_IDENTITY_QUEUE_TAG"));
			e.identity_counter = non_empty(env("PBD_PRESENT_IDENTITY_COUNTER"));
			e.identity_segment = non_empty(env("PBD_PRESENT_IDENTITY_SEGMENT"));
			e.identity_anytime = is_one(env("PBD_PRESENT_IDENTITY_ANYTIME"));
			e.target_offsets = non_empty(env("PBD_PRESENT_TARGET_OFFSETS"));
			e.target_segment = non_empty(env("PBD_PRESENT_TARGET_SEGMENT"));
#endif
			return e;
		}
	} // namespace

	snapshot load(const block& b) noexcept
	{
		constexpr auto r = std::memory_order_relaxed;
		snapshot s;
		s.generation = b.generation.load(r);
#define PBD_LIVE_VALUE(type, name, initial) s.name = b.name.load(r);
#include "Emu/PBD/core/display/pbd_live_stats_values.inc"
#undef PBD_LIVE_VALUE
		return s;
	}

	const decision& net_decision() noexcept
	{
		static pbd::configuration::decoded_switch<decision> decoded;
		return decoded.get([](const auto&)
			{
				std::array<char, 8> buffer{};
				environment e = read_environment();
				e.overlay = short_ascii(env("PBD_NET_OVERLAY"), buffer);
				return decide_for_set(e, non_empty(env("PBD_SET_CHANNEL")) ||
											 non_empty(env("PBD_MATCH_STANDBY_CHANNEL")));
			});
	}

	bool frames_captured() noexcept
	{
		return capture_switch(read_environment()) != nullptr;
	}

	bool publishing(bool replay_viewer) noexcept
	{
		return net_decision().show() || (replay_viewer && !frames_captured());
	}

	std::uint32_t net_bars(const snapshot& s) noexcept
	{
		if (s.game_slow)
			return 1;
		if (!s.rtt_samples)
			return 0; // no measurement yet: all bars dim
		return net_bars(rounded_ms(s.rtt_avg_us), rounded_ms(s.rtt_jitter_us), s.loss_permille);
	}

	leave_hold::reading leave_hold::read(std::uint16_t pad, std::chrono::steady_clock::time_point now) noexcept
	{
		constexpr std::uint16_t chord = pad_bits::select | pad_bits::start;
		if ((pad & chord) != chord)
		{
			m_from.reset();
			return {(pad & pad_bits::select) != 0};
		}
		if (!m_from)
			m_from = now;
		const auto held = std::chrono::duration_cast<std::chrono::milliseconds>(now - *m_from);
		const bool done = held >= std::chrono::milliseconds(leave_hold_total_ms);
		return {true, done ? leave_hold_total_ms : static_cast<std::uint32_t>(held.count()), done};
	}

	leave_hold::reading leave_hold::read(std::span<const std::uint16_t> pads, std::chrono::steady_clock::time_point now) noexcept
	{
		constexpr std::uint16_t chord = pad_bits::select | pad_bits::start;
		const auto holds = [&](std::size_t device)
		{
			return device < pads.size() && (pads[device] & chord) == chord;
		};
		if (!holds(m_device))
		{
			m_from.reset();
			m_device = 0;
			while (m_device < pads.size() && !holds(m_device))
				++m_device;
		}
		if (holds(m_device))
			return read(pads[m_device], now);
		std::uint16_t any = 0;
		for (const auto pad : pads)
			any |= pad;
		return read(static_cast<std::uint16_t>(any & ~pad_bits::start), now);
	}

	std::string delay_text(const snapshot& s)
	{
		std::string value = "Delay " + std::to_string(s.input_delay) + "f";
		if (s.next_delay)
			value += "  Next " + std::to_string(s.next_delay - 1) + "f";
		if (s.peer_delay)
			value += "  Opponent " + std::to_string(s.peer_delay - 1) + "f";
		// With per-seat delay the other seat reports the rollback it sees, which this seat's own delay decides.
		if (s.peer_rollback)
			value += "  Their rollback " + std::to_string(s.peer_rollback - 1) + "f";
		return value;
	}

	std::string net_text(const snapshot& s)
	{
		const auto rtt = s.rtt_samples ? std::to_string(rounded_ms(s.rtt_avg_us)) + " ms" : std::string("-- ms");
		return rtt + "  \xC2\xB7  " + delay_text(s) + "  \xC2\xB7  Rollback " + std::to_string(s.depth_recent) + "f" +
		       (s.game_slow ? "  \xC2\xB7  Game slow" : "");
	}
} // namespace pbd::live_stats
