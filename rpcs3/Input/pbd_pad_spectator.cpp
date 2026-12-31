#include "stdafx.h"
#include "pbd_pad_spectator.h"
#include "pbd_pad_takeover.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "pad_thread.h"
#include "Emu/Io/PadHandler.h"
#include "Emu/Io/pad_config.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/System.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include "pbd_controller_backend.h"

#include <algorithm>
#include <atomic>

extern atomic_t<bool> g_game_window_focused;

namespace
{
	// The watcher's controllers as one canonical word (digital1 << 8 | digital2); 0 outside spectating.
	std::atomic<u16> g_pbd_spectator_word{0};
	// The same without the left stick's directions, for the HUD button.
	std::atomic<u16> g_pbd_spectator_dpad{0};
} // namespace

u16 pbd_spectator_pad_word() noexcept
{
	return g_pbd_spectator_word.load(std::memory_order_acquire);
}

u16 pbd_spectator_dpad_word() noexcept
{
	return g_pbd_spectator_dpad.load(std::memory_order_acquire);
}

namespace pbd::pads
{
	std::unique_ptr<spectator_watch> spectator_watch::create()
	{
		// The watcher's own controllers drive its screen, never the watched game.
		if (Emu.IsVsh() || !pbd::spectator::watch_capable())
			return nullptr;
		input_log.notice("PBD spectating: the watcher's controller drives its own screen (button bar and chat)");
		return std::make_unique<spectator_watch>();
	}

	void spectator_watch::publish(u16 word, u16 dpad)
	{
		const bool watching = pbd::spectator::active(static_cast<u64>(Emu.GetEmulationIdentifier()));
		const auto filtered = m_watch.focus.sample(watching && g_game_window_focused, word, dpad);
		g_pbd_spectator_word.store(filtered.first, std::memory_order_release);
		g_pbd_spectator_dpad.store(filtered.second, std::memory_order_release);
	}

	void spectator_watch::prepare_handlers()
	{
		auto& watch = m_watch;
		if (!watch.ready)
		{
			watch.ready = true;

			for (const pad_handler type : player_handlers)
			{
				std::shared_ptr<PadHandlerBase> handler = pad_thread::GetHandler(type);

				if (!handler || !handler->Init())
				{
					continue;
				}

				// The handler's own default mapping names its buttons (A, Cross or South for Cross, and so on).
				cfg_pad defaults;
				handler->init_config(&defaults);

				watch_state::family family;
				family.handler = std::move(handler);

				const std::array<std::pair<const cfg::string*, u16>, 18> mapped{{
					{&defaults.cross, pad_bits::cross},
					{&defaults.circle, pad_bits::circle},
					{&defaults.square, pad_bits::square},
					{&defaults.triangle, pad_bits::triangle},
					{&defaults.l1, pad_bits::l1},
					{&defaults.r1, pad_bits::r1},
					{&defaults.l2, pad_bits::l2},
					{&defaults.r2, pad_bits::r2},
					{&defaults.start, pad_bits::start},
					{&defaults.select, pad_bits::select},
					{&defaults.up, pad_bits::up},
					{&defaults.right, pad_bits::right},
					{&defaults.down, pad_bits::down},
					{&defaults.left, pad_bits::left},
					{&defaults.ls_up, pad_bits::up},
					{&defaults.ls_right, pad_bits::right},
					{&defaults.ls_down, pad_bits::down},
					{&defaults.ls_left, pad_bits::left},
				}};

				for (const auto& [setting, bit] : mapped)
				{
					const std::string name = setting->def_to_string();

					if (!name.empty())
					{
						const bool stick = setting == &defaults.ls_up || setting == &defaults.ls_right || setting == &defaults.ls_down ||
						                   setting == &defaults.ls_left;
						family.buttons.push_back({name, bit, stick});
					}
				}

				watch.families.push_back(std::move(family));
			}

			input_log.notice("PBD spectating: reading the watcher's controllers through %d pad handler(s)", watch.families.size());
		}
	}

	void spectator_watch::update_device_list(u64 now)
	{
		auto& watch = m_watch;
		if (now >= watch.next_list_ms)
		{
			watch.next_list_ms = now + 2000;

			for (auto& family : watch.families)
			{
				family.devices.clear();

				for (const pad_list_entry& entry : family.handler->list_devices())
				{
					if (!entry.is_buddy_only)
					{
						family.devices.push_back(entry.name);
					}
				}
				std::erase_if(family.held, [&](const auto& pad)
				{
					return std::find(family.devices.begin(), family.devices.end(), pad.first) == family.devices.end();
				});
			}
		}
	}

	std::pair<u16, u16> spectator_watch::read_words()
	{
		auto& watch = m_watch;
		// Every listed pad of every family adds what it shows: a button beyond its handler's press threshold, or the left stick
		// pushed past its threshold (one direction per stick, as the handler reports it). A pad that is not connected answers
		// "disconnected" without calling back and shows nothing; one with no new data answers "no_data" without calling back and
		// keeps what it showed last. The same pad listed by two families shows the same buttons twice, which changes nothing.
		// The second word leaves the stick out: the HUD button is D-pad Up alone.
		u16 word = 0, dpad = 0;

		for (auto& family : watch.families)
		{
			for (const std::string& name : family.devices)
			{
				std::pair<u16, u16> shown{};
				const PadHandlerBase::connection status = family.handler->get_next_button_press(name,
					[&shown, &family](std::map<std::string, u16>&& buttons, std::array<std::pair<std::string, u16>, 2>&& sticks, std::string, u32,
						pad_preview_values&&, pad_capabilities&&)
					{
						for (const auto& button : family.buttons)
						{
							if (buttons.contains(button.name) || (!sticks[0].first.empty() && sticks[0].first == button.name))
							{
								shown.first |= button.bit;
								if (!button.stick)
									shown.second |= button.bit;
							}
						}
					},
					nullptr, PadHandlerBase::gui_call_type::normal, {});

				shown = family.held[name].sample(status != PadHandlerBase::connection::disconnected,
					status == PadHandlerBase::connection::connected, shown);
				word |= shown.first;
				dpad |= shown.second;
			}
		}
		return {word, dpad};
	}

	void spectator_watch::poll()
	{
		auto& watch = m_watch;
		if (!pbd::spectator::active(static_cast<u64>(Emu.GetEmulationIdentifier())))
		{
			watch.focus.focused = false;
			g_pbd_spectator_word.store(0, std::memory_order_release);
			g_pbd_spectator_dpad.store(0, std::memory_order_release);
			return;
		}
		const u64 now = pbd::steady_ms();

		if (now < watch.next_poll_ms)
		{
			return;
		}

		watch.next_poll_ms = now + 8;

		// Only while the game window itself has the focus. The watcher's profile allows background input, so input being allowed
		// says nothing here, and the launcher's lobby reads the same pad while it has the focus: a Circle pressed there (to go back,
		// to close a panel) must never also stop the watch.
		if (!g_game_window_focused)
		{
			watch.focus.focused = false;
			g_pbd_spectator_word.store(0, std::memory_order_release);
			g_pbd_spectator_dpad.store(0, std::memory_order_release);
			return;
		}

		if (!watch.focus.focused)
			for (auto& family : watch.families)
				family.held.clear();
		prepare_handlers();
		// Each handler processes new devices and events before its listed pads are read.
		for (auto& family : watch.families)
			family.handler->process();
		update_device_list(now);
		auto [word, dpad] = read_words();
		// The Up arrow is D-pad Up too.
		if (pbd::controllers::up_arrow())
		{
			word |= pad_bits::up;
			dpad |= pad_bits::up;
		}

		// A button already held when the game window takes the focus (the press in the launcher that brought it forward) is no
		// press on the watcher's screen: it stays out until it is released.
		publish(word, dpad);
	}
} // namespace pbd::pads
