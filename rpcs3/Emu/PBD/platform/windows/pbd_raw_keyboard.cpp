#include "Emu/PBD/platform/windows/pbd_raw_keyboard.h"

#include <array>
#include <span>

namespace pbd::raw_keyboard
{
	void key_levels::observe(const report& key)
	{
		if (!key.make_code || key.make_code >= m_down.size() || key.vkey >= vk_filler || (key.flags & key_e1))
			return;
		const bool down = !(key.flags & key_break);
		if (!(key.flags & key_e0))
			m_down[key.make_code].store(down, std::memory_order_relaxed);
		else if (key.vkey == 0x0d && key.make_code == 0x1c)
			m_keypad_enter.store(down, std::memory_order_relaxed);
	}

	void key_levels::clear()
	{
		for (auto& down : m_down)
			down.store(false, std::memory_order_relaxed);
		m_keypad_enter.store(false, std::memory_order_relaxed);
	}

	report key_message::raw() const
	{
		return {static_cast<std::uint16_t>((lparam >> 16) & 0xff),
			static_cast<std::uint16_t>((pressed() ? 0 : key_break) | (extended() ? key_e0 : 0)), vkey, message};
	}

	key_message translator::make(std::uint32_t message, std::uint16_t vkey, std::uint16_t scan, bool alt, bool previous)
	{
		const bool released = message == wm_keyup || message == wm_syskeyup;
		return {message, vkey,
			1u | (std::uint32_t{scan & 0xffu} << 16) | ((scan & 0x100u) ? 1u << 24 : 0u) | (alt ? 1u << 29 : 0u) |
				(previous ? 1u << 30 : 0u) | (released ? 1u << 31 : 0u)};
	}

	std::optional<key_message> translator::translate(const report& key)
	{
		// Fillers of escaped sequences (the fake shifts around navigation keys, Pause's second half) and overruns.
		if (key.vkey >= vk_filler || key.make_code == overrun_make_code ||
			((key.flags & key_e0) && (key.make_code == 0x2a || key.make_code == 0x36)))
			return std::nullopt;
		const std::uint16_t vk = key.vkey;
		const bool pressed = !(key.flags & key_break);
		// Window messages name Pause by 0x45 (raw input sends E1 1D) and Num Lock by an extended 0x45.
		std::uint16_t scan = static_cast<std::uint16_t>((key.make_code & 0xff) | ((key.flags & key_e0) ? 0x100 : 0));
		if (vk == vk_pause)
			scan = 0x45;
		else if (vk == vk_numlock)
			scan = 0x145;
		// F11 and Alt+F4 stay with the game window's own messages (fullscreen and close): a press never comes here, nor
		// the release of a key this side did not press.
		if (pressed ? (vk == vk_f11 || (vk == vk_f4 && held().alt)) : ((vk == vk_f11 || vk == vk_f4) && !m_down[scan]))
			return std::nullopt;
		const bool previous = m_down[scan];
		m_down[scan] = pressed;
		if (pressed)
			m_vkey[scan] = vk;
		const bool alt = held().alt;
		std::uint32_t message = key.message;
		if (message != wm_keydown && message != wm_keyup && message != wm_syskeydown && message != wm_syskeyup)
			message = pressed ? (alt ? wm_syskeydown : wm_keydown) : (alt ? wm_syskeyup : wm_keyup);
		return make(message, vk, scan, alt, pressed ? previous : true);
	}

	std::vector<key_message> translator::input(const report& key, bool focused)
	{
		if (!focused)
			return release_all();
		std::vector<key_message> out;
		if (const auto message = translate(key))
			out.push_back(*message);
		return out;
	}

	std::vector<key_message> translator::release_all()
	{
		std::vector<key_message> out;
		for (std::uint16_t scan = 0; scan < m_down.size(); ++scan)
			if (m_down[scan])
				out.push_back(make(wm_keyup, m_vkey[scan], scan, false, true));
		m_down.reset();
		return out;
	}

	modifiers translator::held() const
	{
		return {m_down[0x2a] || m_down[0x36], m_down[0x1d] || m_down[0x11d],
			m_down[0x38] || m_down[0x138], m_down[0x15b] || m_down[0x15c]};
	}

#ifdef _WIN32
	sink::sink(deliver_fn deliver, std::function<bool()> focused, std::function<void()> lost, decltype(&CreateEventW) create_event)
		: m_deliver(std::move(deliver)), m_focused(std::move(focused)), m_lost(std::move(lost))
	{
		m_stop.value = create_event(nullptr, TRUE, FALSE, nullptr);
		if (!m_stop.value)
			return;
		std::promise<void> ready;
		auto started = ready.get_future();
		m_thread = std::jthread([this, ready = std::move(ready)]() mutable
			{
				run(ready);
			});
		started.wait();
	}

	sink::~sink()
	{
		if (m_stop.value)
			SetEvent(m_stop.value);
		if (m_thread.joinable())
			m_thread.join();
	}

	void sink::route(deliver_fn deliver, std::function<bool()> focused, std::function<void()> lost)
	{
		std::lock_guard lock(m_route_mutex);
		this->deliver(m_keys.release_all());
		m_deliver = std::move(deliver);
		m_focused = std::move(focused);
		m_lost = std::move(lost);
	}

	void sink::window_key(const key_message& key)
	{
		if (!active())
			m_levels.observe(key.raw());
	}

	void sink::fallback_message(const MSG& message)
	{
		if (active())
			return;
		if (message.message == WM_KILLFOCUS)
			m_levels.clear();
		else if (message.message == WM_KEYDOWN || message.message == WM_KEYUP ||
				 message.message == WM_SYSKEYDOWN || message.message == WM_SYSKEYUP)
			window_key({message.message, static_cast<std::uint16_t>(message.wParam), static_cast<std::uint32_t>(message.lParam)});
	}

	void sink::release()
	{
		if (const HWND target = m_window.load())
			PostMessageW(target, release_message, 0, 0);
		else
			m_levels.clear();
	}

	bool sink::registered_to(HWND target)
	{
		// Checked four times a second during play, so it takes no memory. The game and Qt register a few devices at most.
		std::array<RAWINPUTDEVICE, 32> devices{};
		UINT count = static_cast<UINT>(devices.size());
		const UINT found = GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE));
		if (found == static_cast<UINT>(-1))
			return false;
		for (const auto& device : std::span(devices).first(found))
			if (device.usUsagePage == 0x01 && device.usUsage == 0x06)
				return device.hwndTarget == target;
		return false;
	}

	void sink::deliver(const std::vector<key_message>& messages)
	{
		if (m_deliver)
			for (const auto& message : messages)
				m_deliver(message, m_keys.held());
	}

	void sink::on_input(LPARAM handle)
	{
		RAWINPUT input{};
		UINT size = sizeof(input);
		if (GetRawInputData(reinterpret_cast<HRAWINPUT>(handle), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) ==
				static_cast<UINT>(-1) ||
			input.header.dwType != RIM_TYPEKEYBOARD || !m_active.load())
			return;
		const auto& key = input.data.keyboard;
		const report raw{key.MakeCode, key.Flags, key.VKey, key.Message};
		m_levels.observe(raw);
		std::lock_guard lock(m_route_mutex);
		deliver(m_keys.input(raw, m_focused && m_focused()));
	}

	LRESULT CALLBACK sink::procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
	{
		auto* self = reinterpret_cast<sink*>(GetWindowLongPtrW(window, GWLP_USERDATA));
		if (message == WM_NCCREATE)
		{
			self = static_cast<sink*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
			SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		}
		if (self && message == WM_INPUT)
			self->on_input(lparam);
		if (self && message == release_message)
		{
			self->m_levels.clear();
			std::lock_guard lock(self->m_route_mutex);
			self->deliver(self->m_keys.release_all());
			return 0;
		}
		// WM_INPUT also goes on, so the system frees the report.
		return DefWindowProcW(window, message, wparam, lparam);
	}

	void sink::check_registration(HWND window)
	{
		if (!m_active.load() || registered_to(window))
			return;
		m_levels.start_fallback(m_active);
		std::lock_guard lock(m_route_mutex);
		deliver(m_keys.release_all());
		if (m_lost)
			m_lost();
	}

	void sink::run(std::promise<void>& ready)
	{
		WNDCLASSW type{};
		type.lpfnWndProc = procedure;
		type.hInstance = GetModuleHandleW(nullptr);
		type.lpszClassName = class_name;
		RegisterClassW(&type);
		const HWND window = CreateWindowExW(0, class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, this);
		const RAWINPUTDEVICE keyboard{0x01, 0x06, RIDEV_INPUTSINK, window};
		m_active.store(window && RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard)) && registered_to(window));
		m_window.store(window);
		ready.set_value();
		if (!window)
			return;
		MSG message{};
		ULONGLONG next_check = GetTickCount64() + poll_ms;
		for (;;)
		{
			const auto result = MsgWaitForMultipleObjects(1, &m_stop.value, FALSE, poll_ms, QS_ALLINPUT);
			if (result == WAIT_OBJECT_0 || result == WAIT_FAILED)
				break;
			while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
				DispatchMessageW(&message);
			if (GetTickCount64() >= next_check)
			{
				check_registration(window);
				next_check = GetTickCount64() + poll_ms;
			}
		}
		if (registered_to(window))
		{
			const RAWINPUTDEVICE remove{0x01, 0x06, RIDEV_REMOVE, nullptr};
			RegisterRawInputDevices(&remove, 1, sizeof(remove));
		}
		m_active.store(false);
		m_window.store(nullptr);
		DestroyWindow(window);
	}

	std::shared_ptr<sink> shared_sink(bool create)
	{
		static std::mutex mutex;
		static std::weak_ptr<sink> current;
		std::lock_guard lock(mutex);
		auto value = current.lock();
		if (!value && create)
		{
			value = std::make_shared<sink>();
			current = value;
		}
		return value;
	}
#endif
} // namespace pbd::raw_keyboard
