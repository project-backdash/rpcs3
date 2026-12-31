#pragma once

#include "Emu/PBD/core/input/pbd_physical_key.h"

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include "Emu/PBD/platform/pbd_os_handle.h"

#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#endif

// The hosted game's keyboard, read as raw input by a message-only window on a thread of its own. The hosted child window's
// thread shares the launcher's input queue, so its key messages wait whenever the launcher's UI thread is busy; this
// thread's queue is its own. Each report becomes the key message the child window would have received, so the game sees
// the same keys, scan codes and repeats as from the window (docs/design/game-hosting.md).
namespace pbd::raw_keyboard
{
	// Win32 RAWKEYBOARD flags and key-message values.
	inline constexpr std::uint16_t key_break = 1, key_e0 = 2, key_e1 = 4;
	inline constexpr std::uint32_t wm_keydown = 0x100, wm_keyup = 0x101, wm_syskeydown = 0x104, wm_syskeyup = 0x105;
	inline constexpr std::uint16_t vk_pause = 0x13, vk_f4 = 0x73, vk_f11 = 0x7a, vk_numlock = 0x90, vk_filler = 0xff;
	// A keyboard overrun, not a key.
	inline constexpr std::uint16_t overrun_make_code = 0xff;

	// One RAWKEYBOARD report.
	struct report
	{
		std::uint16_t make_code = 0, flags = 0, vkey = 0;
		std::uint32_t message = 0;
	};

	// Scan levels for position bindings and for Enter keys that share a virtual key.
	class key_levels
	{
		std::array<std::atomic<bool>, 128> m_down{};
		std::atomic<bool> m_keypad_enter{};

	public:
		void observe(const report& key);
		void clear();
		void start_fallback(auto& active)
		{
			// A window key can arrive as soon as it observes the inactive sink.
			clear();
			active.store(false);
		}
		template <typename Query>
		bool pressed(std::string_view name, Query query) const
		{
			if (name == "Num+Enter")
				return m_keypad_enter.load(std::memory_order_relaxed);
			if (name == "Return")
				return m_down[0x1c].load(std::memory_order_relaxed);
			if (const unsigned scan = pbd::physical_key::scan(name))
				return m_down[pbd::physical_key::windows_scan(scan)].load(std::memory_order_relaxed);
			return query(name);
		}
	};

	// A key message as the window procedure receives it: lparam carries the repeat count (1), the scan code in bits 16-23,
	// the extended-key flag (bit 24), Alt held (bit 29), the previous key state (bit 30) and the transition (bit 31).
	struct key_message
	{
		std::uint32_t message = 0;
		std::uint16_t vkey = 0;
		std::uint32_t lparam = 0;

		bool pressed() const
		{
			return message == wm_keydown || message == wm_syskeydown;
		}
		bool repeat() const
		{
			return pressed() && (lparam & (1u << 30));
		}
		bool extended() const
		{
			return (lparam & (1u << 24)) != 0;
		}
		// The scan code with the extended flag as 0x100, the form the keyboard pad handler names keys by.
		std::uint32_t scan() const
		{
			return ((lparam >> 16) & 0xff) | (extended() ? 0x100u : 0u);
		}
		// The report of the same key.
		report raw() const;
	};

	struct modifiers
	{
		bool shift = false, control = false, alt = false, meta = false;
	};

	class translator
	{
		// Physical scans include the E0 bit; keys sharing a virtual key retain independent press and release state.
		std::bitset<512> m_down;
		std::array<std::uint16_t, 512> m_vkey{};

		static key_message make(std::uint32_t message, std::uint16_t vkey, std::uint16_t scan, bool alt, bool previous);
		std::optional<key_message> translate(const report& key);

	public:
		// The messages for one report: its key message while the game has the keyboard (a press of a key already down is
		// a repeat), or, the first time a report comes while it does not, the release of every key still down.
		std::vector<key_message> input(const report& key, bool focused);

		// Releases every key still down, as the game would see them released: the focus left, or a secure desktop (Win+L,
		// a UAC prompt) swallowed the key-ups.
		std::vector<key_message> release_all();
		modifiers held() const;
	};

#ifdef _WIN32
	// The message-only window and its thread. It registers for the keyboard with RIDEV_INPUTSINK, so reports come whatever
	// window has the focus; `focused` decides whether they reach the game. Raw input registration is per process: if any
	// other window takes the keyboard registration, the sink notices within a poll, reports `lost` once and stays inactive,
	// and the game reads keys from its window messages again.
	class sink
	{
	public:
		using deliver_fn = std::function<void(const key_message&, const modifiers&)>;

		sink(deliver_fn deliver = {}, std::function<bool()> focused = {}, std::function<void()> lost = {},
			decltype(&CreateEventW) create_event = CreateEventW);
		~sink();
		sink(const sink&) = delete;
		sink& operator=(const sink&) = delete;

		// The hosted window consumes messages; controller polling reads the same registration's physical key levels.
		void route(deliver_fn deliver, std::function<bool()> focused, std::function<void()> lost);
		const key_levels& levels() const
		{
			return m_levels;
		}
		// A key message of the game window. The key levels come from these while raw input is lost.
		void window_key(const key_message& key);
		void fallback_message(const MSG& message);

		// Registered, and still the process's keyboard target.
		bool active() const
		{
			return m_active.load();
		}
		HWND window() const
		{
			return m_window.load();
		}
		// Releases every held key on the sink's thread (the game window lost the focus).
		void release();

	private:
		static constexpr UINT release_message = WM_APP + 0x44;
		static constexpr DWORD poll_ms = 250;
		static constexpr const wchar_t* class_name = L"PbdRawKeyboard";

		deliver_fn m_deliver;
		std::function<bool()> m_focused;
		std::function<void()> m_lost;
		std::mutex m_route_mutex;
		translator m_keys;
		key_levels m_levels;
		os_handle m_stop;
		std::atomic<HWND> m_window{nullptr};
		std::atomic<bool> m_active{false};
		std::jthread m_thread;

		static bool registered_to(HWND target);
		void deliver(const std::vector<key_message>& messages);
		void on_input(LPARAM handle);
		static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

		// Checked every poll_ms, between messages; once taken, the held keys are released and the sink goes quiet.
		void check_registration(HWND window);
		void run(std::promise<void>& ready);
	};

	// Raw keyboard registration is process-wide, shared by the hosted window and controller backend.
	std::shared_ptr<sink> shared_sink(bool create = true);
#endif
} // namespace pbd::raw_keyboard
