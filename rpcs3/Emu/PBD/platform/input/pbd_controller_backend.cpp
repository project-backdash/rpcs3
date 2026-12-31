#include "stdafx.h"
#include "Input/pbd_controller_backend.h"
#include "Emu/PBD/platform/input/pbd_launcher_controls.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/core/match/pbd_player_seats.h"
#include "Emu/PBD/core/match/pbd_versus_input.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/platform/input/pbd_controller_keyboard.h"
#include "Emu/PBD/platform/input/pbd_sdl_pads.h"

namespace pbd::controllers
{
	namespace
	{
		// The launcher's layout (its settings file, or the Controls page's last change): each physical button's
		// action, so a face button or shoulder can be any attack or combination and a stick click with an action is that action.
		state map_actions(state value, const settings::layout& mapping)
		{
			const auto original = value.buttons;
			value.buttons &= ~(bit(square) | bit(triangle) | bit(cross) | bit(circle) | bit(l1) | bit(r1) | bit(l2) | bit(r2));
			constexpr std::array<unsigned, 10> physical{square, triangle, cross, circle, l1, r1, l2, r2, l3, r3};
			constexpr std::array<unsigned, 4> attacks{square, triangle, cross, circle};
			for (unsigned i = 0; i < physical.size(); ++i)
			{
				const bool click = physical[i] == l3 || physical[i] == r3;
				if (!click && !(original & bit(physical[i])))
					continue;
				const auto& assigned = mapping[i];
				std::uint32_t jobs = 0;
				for (const auto c : assigned)
					if (c >= '1' && c <= '4')
						jobs |= bit(attacks[c - '1']);
				if (click && jobs)
					value.buttons &= ~bit(physical[i]);
				if (original & bit(physical[i]))
					value.buttons |= jobs;
			}
			return value;
		}
	} // namespace

} // namespace pbd::controllers

// Who plays with which controller. A poll reads the controllers and the keyboard, gives each player its input and tells the
// menus, the prompts and the launcher what it saw.
class pbd::controllers::backend::impl
{
	launcher_controls m_launcher;
	// The launcher's own view of the pads (run_controller_stream), without a game.
	const bool m_standalone;
	pbd::platform::controller_keyboard m_keyboard;
#ifdef HAVE_SDL3
	sdl_pads m_pads{m_standalone};
#endif
	readings m_now;
	std::uint64_t m_polled_us = 0;
	bool m_focused = false;
	state m_last_report;
	stream_sample m_stream;

	selector m_first;
	std::string m_requested; // the settings file's last used controller, which m_first starts from
	// Offline Player 2 locks to its Start-joined seat; other modes select among devices Player 1 is not using.
	selector m_second{std::string()};

	// Offline play: each local player keeps its controller (pbd_player_seats.h), and each controller its own layout once
	// Button setup changed it there (`m_layouts`; until then player 1 has the launcher's and player 2 the default).
	const bool m_seated = !m_standalone && pbd::session_mode::offline_versus();
	seats::table m_players;
	std::uint64_t m_seats_shown = 0;
	std::uint32_t m_seats_opened = 0;

	settings::layouts m_layouts;
	// The Controls page's last change: its layout, and the controller it was made on, which then plays.
	std::optional<settings::values> m_page_change;
	std::uint64_t m_page_revision = m_standalone ? 0 : settings::current_revision();
	std::uint64_t m_page_published_us = 0;
	pbd::pad_bits::word m_customize_previous = 0;
	settings::menu_sample m_menu;

	const pbd::configuration::environment* m_switches = nullptr;
	bool m_raw_buttons = false; // read from `m_switches`

	// Practice, replays and spectating take the buttons as they are: they apply the layout themselves, after their menu and
	// shortcuts have had their buttons.
	bool takes_raw_buttons()
	{
		// A snapshot of the environment never changes and is never freed, so its address says whether this one was read.
		const auto& environment = pbd::configuration::current();
		if (m_switches != &environment)
		{
			m_switches = &environment;
			m_raw_buttons = pbd::session_mode::customize() || environment.find("PBD_PRACTICE_BUTTON_MAP") || environment.find("PBD_REPLAY_VIEWER") ||
			                environment.find("PBD_REPLAY_V2_GAME") || environment.find("PBD_SPECTATOR_CHANNEL");
#ifdef PBD_DIAGNOSTIC_BUILD
			m_raw_buttons = m_raw_buttons || environment.find("PBD_SESSION_REPLAY");
#endif
		}
		return m_raw_buttons;
	}

	void read_launcher_settings()
	{
		const auto found = m_launcher.refresh();
		if (found == launcher_controls::found::nothing)
			return;
		// A layout from the Controls page stays until the launcher saves another layout or controller.
		if (!m_page_change || found == launcher_controls::found::controls)
		{
			m_page_change.reset();
			m_layouts.first = m_launcher.buttons();
		}
		const auto last_used = m_launcher.last_used();
		if (last_used != m_requested && (last_used == "keyboard" || last_used.starts_with("sdl3:")))
		{
			m_requested = last_used;
			// A controller that plays already keeps what it holds, and a seated player keeps its own controller.
			if (m_first.owner() != m_requested && m_players.player(0).empty())
				m_first = selector(m_requested);
		}
	}

	void take_page_changes()
	{
		for (auto& change : settings::take(m_page_revision))
		{
			// Offline play: the layout belongs to the controller the Controls page showed, and the players keep theirs.
			if (m_seated)
				m_layouts.saved[change.device] = change.mapping;
			else
			{
				m_page_change = std::move(change);
				m_first = selector(m_page_change->device);
				m_layouts.first = m_page_change->mapping;
			}
		}
	}

	state read_keyboard() const
	{
		return pbd::platform::read_controller_keyboard(m_launcher.keys(), m_focused, m_keyboard);
	}

	void read_controllers([[maybe_unused]] std::uint64_t now_us)
	{
		m_now.clear();
#ifdef HAVE_SDL3
		if (m_pads.ready())
			m_pads.read(m_launcher, m_seated && pbd::versus::input::active().load(std::memory_order_acquire), m_now);
#endif
		m_now.sources.push_back({"keyboard", read_keyboard(), true});
	}

	bool present(std::string_view id) const
	{
		return std::any_of(m_now.sources.begin(), m_now.sources.end(), [&](const source& input)
			{
				return input.id == id;
			});
	}

	std::string name_of(std::string_view id) const
	{
		if (id == "keyboard")
			return "Keyboard";
		for (const pad_report& pad : m_now.pads)
			if (pad.id == id)
				return pad.name;
		return std::string(id);
	}

	void announce_player(unsigned player, const std::string& id) const
	{
		pbd::controller_takeover::announce_text("Player " + std::to_string(player + 1) + ": " + name_of(id));
	}

	// Each controller's buttons as the question of which player it is reads them. A lever that reports as a left stick moves
	// through the question. Select asks it only at the Versus character select, and not from a player's open Controller
	// Setup, where it removes a button.
	std::vector<seats::pad> seat_reports() const
	{
		std::vector<seats::pad> reports;
		for (const auto& input : m_now.sources)
		{
			auto value = input.value;
			fold_left_stick(value);
			if (!pbd::versus::input::select().load(std::memory_order_acquire))
				value.buttons &= ~bit(select);
			for (unsigned i = 0; i < seats::players; ++i)
				if (m_players.player(i) == input.id && pbd::versus::input::panel()[i].load(std::memory_order_acquire))
					value.buttons &= ~bit(select);
			reports.push_back({input.id, name_of(input.id), value.buttons});
		}
		return reports;
	}

	// Start on a controller without a player takes the first free player.
	void join_on_start()
	{
		for (const auto& input : m_now.sources)
			if ((input.value.buttons & bit(start)) && !m_players.seated(input.id))
				for (unsigned i = 0; i < seats::players; ++i)
					if (m_players.claim(i, input.id))
					{
						announce_player(i, input.id);
						break;
					}
	}

	// Offline play (pbd_player_seats.h): the controller being asked, or still letting go of the press that joined or answered,
	// gives the game nothing. The keyboard is one more controller, with Enter as its Start; it is never unplugged, so it
	// leaves a player when the VS mode opens again or by changing sides.
	void seat_players()
	{
		auto result = m_players.update(seat_reports());
		if (const auto opened = pbd::versus::input::opened().load(std::memory_order_acquire); opened != m_seats_opened)
		{
			m_seats_opened = opened;
			m_players.reset();
			result = seats::outcome::none;
		}
		join_on_start();
		if (result == seats::outcome::setup)
			pbd::settings_menu::request_controls_open(m_players.answered());
		if (result == seats::outcome::seated)
			announce_player(m_players.answered_player(), m_players.answered());
		for (auto& input : m_now.sources)
			if (m_players.withheld(input.id))
				input.value = state{};
	}

	// The first controller nobody plays with; the keyboard comes last. Empty without one.
	std::string free_device() const
	{
		for (const pad_report& pad : m_now.pads)
			if (!m_players.seated(pad.id))
				return pad.id;
		return m_players.seated("keyboard") ? std::string() : "keyboard";
	}

	// A free player's prompts show the controller that can join.
	void publish_players() const
	{
		std::array<display, seats::players> shown;
		for (unsigned i = 0; i < seats::players; ++i)
		{
			const auto id = m_players.player(i).empty() ? free_device() : m_players.player(i);
			if (id.empty())
				continue;
			shown[i] = pad_display(m_now.pads, id, present(id), prompt_target::seat);
			shown[i].keys = m_launcher.key_labels();
		}
		pbd::controllers::publish_players(std::move(shown));
	}

	// Player 1: its controller, whoever else presses. While it has none the keyboard works the game's menus, unless it is
	// player 2; at the Versus select a free player waits for a controller's Start.
	state sample_seated_first(bool typing)
	{
		const auto& first = m_players.player(0);
		if (!first.empty())
			return m_first.sample(m_now.sources, m_focused, typing, first);
		std::vector<source> keyboard;
		if (!pbd::versus::input::select().load(std::memory_order_acquire))
			for (const auto& input : m_now.sources)
				if (input.keyboard && !m_players.seated(input.id))
					keyboard.push_back(input);
		return m_first.sample(keyboard, m_focused, typing);
	}

	// A lock holds the controller of the Controls page's change once there is one, else the one it names.
	state sample_first(bool typing, std::string_view locked)
	{
		if (!locked.empty() && m_page_change)
			locked = m_page_change->device;
		return m_first.sample(m_now.sources, m_focused, typing, locked);
	}

	void publish_prompts() const
	{
		const auto& owner = m_first.owner();
		auto shown = pad_display(m_now.pads, owner, present(owner), prompt_target::owner);
		shown.keys = m_launcher.key_labels();
		publish(std::move(shown));
	}

	// The keyboard's part of the HUD button, by the selector's focus and release rules. A pad's Up was read with the pad.
	void add_keyboard_hud(const selector& player, const state& value)
	{
		if (!player.owner().starts_with("sdl3:"))
			m_now.dpad |= canonical(value);
	}

	// The in-game menu reads the buttons of every poll and, four times a second, the controllers and their layouts.
	void publish_menu(const state& value, std::uint64_t now_us, bool seats_changed)
	{
		m_menu.first = canonical(value);
		settings::active().store(true, std::memory_order_release);
		pbd::settings_menu::customize_start(pbd::session_mode::customize(), canonical(value), m_customize_previous);
		if (!settings::publish_due(seats_changed, now_us, m_page_published_us))
			return;
		m_page_published_us = now_us;
		settings::values controls;
		controls.device = m_first.owner();
		controls.mapping = m_layouts.first;
		std::vector<settings::device> devices{{"keyboard", "Keyboard"}};
		for (const pad_report& pad : m_now.pads)
			devices.push_back({pad.id, pad.name});
		if (m_seated)
		{
			auto view = m_layouts.presentation(controls.device, std::move(devices), m_players.player(0));
			controls = std::move(view.current);
			devices = std::move(view.devices);
		}
		settings::publish(std::move(controls), std::move(devices), m_page_revision);
	}

public:
	impl(const std::string& settings_file, bool standalone) : m_launcher(settings_file), m_standalone(standalone)
	{
		read_launcher_settings();
		// The launch device takes precedence over an older last-used value in the settings file.
		if (!m_standalone)
		{
			const char* initial = pbd::configuration::current().find("PBD_CONTROLLER_INITIAL");
			m_first = selector(initial_owner(initial ? initial : "", m_requested, m_launcher.saved_pad()));
		}
	}

	bool available() const
	{
#ifdef HAVE_SDL3
		return m_pads.ready();
#else
		return false;
#endif
	}
	bool local_lock() const
	{
		return m_launcher.lock();
	}
	bool controller_asleep() const
	{
		return m_polled_us && !m_seated && m_now.pads.empty() && m_first.owner().starts_with("sdl3:");
	}
	void publish_buttons()
	{
		if (pbd::settings_menu::closing_buttons())
			pbd::settings_menu::still_down(m_menu.first | m_menu.second);
		m_menu.publish();
	}

	std::uint16_t dpad() const
	{
		return m_now.dpad;
	}

	state poll(bool focused, bool typing, std::string_view locked)
	{
		const auto now_us = steady_us();
		// The game samples at the same rate with or without the focus, since its controllers keep playing in the background
		// and a press and release between two samples is never seen. Only the launcher's stream slows down behind the game.
		if (!m_stream.due(now_us - m_polled_us, m_standalone, focused, m_focused))
			return m_last_report;
		if (focused != m_focused)
			m_launcher.look_now();
		m_focused = focused;
		m_polled_us = now_us;
		read_launcher_settings();
		if (!m_standalone)
			take_page_changes();
		read_controllers(now_us);
		if (m_seated)
		{
			seat_players();
			publish_players();
		}
		auto value = m_seated ? sample_seated_first(typing) : sample_first(typing, locked);
		if (!m_standalone)
			publish_prompts();
		add_keyboard_hud(m_first, value);
		fold_left_stick(value);
		const auto view = m_seated ? m_players.snapshot() : seats::view{};
		const bool seats_changed = m_seated && view.revision != m_seats_shown;
		if (!m_standalone)
			publish_menu(value, now_us, seats_changed);
		// Setup must find the new player's mapping as soon as it sees the seat.
		if (seats_changed)
		{
			m_seats_shown = view.revision;
			seats::publish(view);
		}
		// The menu reads physical buttons. Keep its presses out of the game's tap buffer, including when two
		// different buttons map to the same attack.
		if (!m_standalone)
			mask_buttons(value, pbd::settings_menu::claimed() ? 0xffff : pbd::settings_menu::closing_buttons());
		if (m_seated)
			pbd::versus::input::words()[0].store(canonical(value), std::memory_order_release);
		// In a fight a stick click with an action is that action; with none it stays the click it was. Offline play's Versus reads
		// the buttons themselves at its select (pbd_versus_input.h).
		const bool versus_select = m_seated && pbd::versus::input::select().load(std::memory_order_acquire);
		if (!m_standalone && !versus_select && !takes_raw_buttons())
			value = map_actions(value, m_seated ? m_layouts.for_player(m_players.player(0), 0) : m_layouts.first);
		m_last_report = value;
		return value;
	}

	state poll_second(bool focused)
	{
		state value;
		// Offline play's player 2 is its own controller, or nobody until a controller joins with Start (seat_players).
		if (!m_seated)
			value = m_second.sample(without(m_now.sources, m_first.owner()), focused, false);
		else if (!m_players.player(1).empty())
			value = m_second.sample(m_now.sources, focused, false, m_players.player(1));
		add_keyboard_hud(m_second, value);
		fold_left_stick(value);
		// Either player works the in-game menu, which holds both ports while it is open (Emu/Cell/Modules/pbd_pad_read.cpp).
		if (!m_standalone)
		{
			m_menu.second = canonical(value);
			mask_buttons(value, pbd::settings_menu::claimed() ? 0xffff : pbd::settings_menu::closing_buttons());
		}
		// Offline play's player 2 plays with its controller's own layout (Button setup) or the default one.
		if (m_seated)
		{
			pbd::versus::input::words()[1].store(canonical(value), std::memory_order_release);
			if (!pbd::versus::input::select().load(std::memory_order_acquire))
				value = map_actions(value, m_layouts.for_player(m_players.player(1), 1));
		}
		return value;
	}

	const std::string& snapshot()
	{
		return m_stream.snapshot([&]
			{
				return controller_snapshot(m_now.pads, m_first.owner(), m_first.serial());
			});
	}
};

namespace pbd::controllers
{
	backend::backend(const std::string& settings_file, bool standalone) : m(std::make_unique<impl>(settings_file, standalone)) {}
	backend::~backend() = default;
	bool backend::available() const
	{
		return m->available();
	}
	bool backend::controller_asleep() const
	{
		return m->controller_asleep();
	}
	bool backend::local_lock() const
	{
		return m->local_lock();
	}
	void backend::publish_buttons()
	{
		m->publish_buttons();
	}
	std::uint16_t backend::dpad() const
	{
		return m->dpad();
	}
	state backend::poll(bool focused, bool typing, std::string_view locked)
	{
		return m->poll(focused, typing, locked);
	}
	state backend::poll_second(bool focused)
	{
		return m->poll_second(focused);
	}
	const std::string& backend::snapshot() const
	{
		return m->snapshot();
	}
} // namespace pbd::controllers

bool pbd::controllers::up_arrow() noexcept
{
	return pbd::platform::controller_keyboard::up_arrow();
}
