#include "Emu/PBD/core/display/pbd_game_host_policy.h"
#include "pbd_host_channel.h"
#include "pbd_keyboard.h"
#include "Emu/PBD/platform/pbd_window_contract.h"
#include "Emu/PBD/platform/qt/pbd_window_host.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"

#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QMetaObject>
#include <QObject>
#include <QScreen>
#include <QWindow>

#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace pbd::game_host
{
	class linux_host final : public window_host
	{
		QWindow& game;
		std::uint32_t token = 0;
		std::uintptr_t native_window = 0;
		bool launched = false, fullscreen_mode = true, presentation_requested = false;
		channel launcher_channel;
		// Written by the window's thread and read by the others.
		std::atomic<int> width{0}, height{0};
		std::atomic<bool> closing{false}, shown{false}, front{false}, frame{false}, minimized{false};
		display_rate::latest rate{"Qt screen query has no successful result (default 60 Hz)"};
		QObject screen_observer;
		QMetaObject::Connection rate_connection;
		close_request close_after_reply;
		QAbstractEventDispatcher* dispatcher = nullptr;
		// Last, so that it ends before anything it uses does.
		std::jthread control_thread;

		inline static const int command_event = QEvent::registerEventType();
		struct command : QEvent
		{
			control action;
			explicit command(control value) : QEvent(static_cast<Type>(command_event)), action(value) {}
		};

		// The socket the contract names, with this game's process id in place of its one "{pid}".
		static std::string endpoint_of(const window_contract& contract)
		{
			constexpr std::string_view placeholder = "{pid}";
			auto endpoint = contract.control_socket;
			const auto at = endpoint.find(placeholder);
			if (at == std::string::npos || endpoint.find(placeholder, at + placeholder.size()) != std::string::npos)
				throw std::runtime_error(contract_refused);
			return endpoint.replace(at, placeholder.size(), std::to_string(::getpid()));
		}

		void watch_window()
		{
			const auto changed = [this]
			{
				observe();
			};
			QObject::connect(&game, &QWindow::visibilityChanged, &screen_observer, changed);
			QObject::connect(&game, &QWindow::activeChanged, &screen_observer, changed);
			QObject::connect(&game, &QWindow::widthChanged, &screen_observer, changed);
			QObject::connect(&game, &QWindow::heightChanged, &screen_observer, changed);
			observe();
		}

		void observe()
		{
			width.store(static_cast<int>(game.width() * game.devicePixelRatio()));
			height.store(static_cast<int>(game.height() * game.devicePixelRatio()));
			minimized.store(game.visibility() == QWindow::Minimized);
			shown.store(game.isVisible() && !minimized.load());
			front.store(game.isActive());
		}

		void watch_screen(QScreen* screen)
		{
			QObject::disconnect(rate_connection);
			if (!screen)
			{
				rate.store({});
				return;
			}
			const auto store_rate = [this, screen]
			{
				rate.store({screen->refreshRate(), "Qt QScreen::refreshRate, game screen " + screen->name().toStdString()});
			};
			rate_connection = QObject::connect(screen, &QScreen::refreshRateChanged, &screen_observer, store_rate);
			store_rate();
		}

		// Answers one launcher request, on the channel's thread. A command reaches the window as a Qt event.
		std::string_view answer(std::string_view request)
		{
			audio_control audio;
			strip_control strip;
			const auto action = parse_control(request, token, &audio, &strip);
			close_after_reply.begin(action == control::close);
			// A concealed loading frame must not start the launcher's visibility timeout. Both a ready reply and an accepted
			// recovery start that clock.
			const bool ready = can_show_frame(frame.load(), pbd::held_presentation::output().can_show());
			const bool accepted = action != control::none && (action != control::recover || ready);
			switch (action)
			{
			case control::none: break;
			case control::audio: pbd::player_volume::set(audio.volume, audio.muted, audio.revision); break;
			case control::strip: pbd::settings_menu::set_launcher_strip(strip.choice, strip.revision); break;
			// Qt can observe its own top-level window on X11 and Wayland; no foreign window is embedded.
			case control::visible: return linux_visibility_response(ready, shown.load(), front.load(), minimized.load());
			// Qt close stops this channel, so its response must be acknowledged first.
			case control::close: break;
			default:
				if (accepted)
					post_command(action);
				break;
			}
			return control_response(action, accepted);
		}

		void post_command(control action)
		{
			if (!closing.load())
				QCoreApplication::postEvent(&game, new command(action));
		}

		void serve_launcher(std::stop_token stop)
		{
			launcher_channel.run(
				stop, [this](std::string_view request)
				{
					return answer(request);
				},
				[this]
				{
					close_after_reply.acknowledge([this]
						{
							dispatcher->wakeUp();
						});
				});
		}

		void obey(control action)
		{
			switch (action)
			{
			case control::close: game.close(); break;
			case control::launcher:
				presentation_requested = false;
				pbd::output_gain::output().visible(false);
				game.hide();
				break;
			case control::escape:
				QCoreApplication::postEvent(&game, new QKeyEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier));
				QCoreApplication::postEvent(&game, new QKeyEvent(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier));
				break;
			case control::game:
			case control::recover:
				presentation_requested = true;
				pbd::output_gain::output().visible(true);
				show_game();
				break;
			default: break;
			}
		}

		void show_game()
		{
			// Control commands can reach this Qt window without the render frame show hook.
			if (!pbd::held_presentation::output().can_show())
				return;
			if (fullscreen_mode)
				game.showFullScreen();
			else
				game.showNormal();
			game.raise();
			game.requestActivate();
		}

	public:
		explicit linux_host(QWindow& target) : game(target)
		{
			const char* text = pbd::session_mode::game_host_text();
			if (!text || !*text)
				return;
			const auto contract = parse_window_contract(text, static_cast<std::uint32_t>(::getpid()));
			if (!contract)
				throw std::runtime_error(contract_refused);
			fullscreen_mode = contract->display != display_mode::windowed;
			if (contract->display == display_mode::borderless)
				game.setFlag(Qt::FramelessWindowHint, true);
			token = contract->token;
			// Deliver acknowledged closes on the window thread without allocating a Qt event after the reply.
			dispatcher = QAbstractEventDispatcher::instance();
			if (!dispatcher || !QObject::connect(dispatcher, &QAbstractEventDispatcher::awake, &screen_observer, [this]
								   {
									   if (close_after_reply.take() && !closing.load())
										   obey(control::close);
								   }) ||
				!launcher_channel.open(contract->launcher_pid, endpoint_of(*contract)))
				throw std::runtime_error("The game could not start safely. Restart the launcher.");
			launched = true;
			native_window = static_cast<std::uintptr_t>(game.winId());
			pbd::output_gain::output().visible(false);
			QObject::connect(&game, &QWindow::screenChanged, &screen_observer, [this](QScreen* screen)
				{
					watch_screen(screen);
				});
			watch_screen(game.screen());
			watch_window();
			control_thread = std::jthread([this](std::stop_token stop)
				{
					serve_launcher(stop);
				});
		}
		~linux_host() override
		{
			shutdown();
			if (control_thread.joinable())
				control_thread.join();
		}
		bool managed() const override
		{
			return launched;
		}
		bool configured() const override
		{
			return launched;
		}
		bool focused() const override
		{
			return front.load();
		}
		bool fullscreen() const override
		{
			return launched && game.visibility() == QWindow::FullScreen;
		}
		bool visible() const override
		{
			return shown.load();
		}
		std::uintptr_t native_handle() const override
		{
			return native_window;
		}
		int width_px() const override
		{
			return width.load();
		}
		int height_px() const override
		{
			return height.load();
		}
		display_rate::sample refresh_rate() const override
		{
			return launched ? rate.read() : display_rate::sample{};
		}
		void show_loading() override
		{
			if (!launched)
				return;
			// Shader loading can temporarily hide the Qt surface after the launcher's show command.
			if (!presentation_requested)
				game.hide();
			else if (!game.isVisible())
				show_game();
		}
		void first_frame() override
		{
			frame.store(launched);
		}
		void toggle_fullscreen() override
		{
			if (!launched)
				return;
			fullscreen_mode = !fullscreen();
			if (fullscreen_mode)
				game.showFullScreen();
			else
				game.showNormal();
		}
		void shutdown() override
		{
			if (launched && !closing.exchange(true))
			{
				launcher_channel.stop();
				control_thread.request_stop();
			}
		}
		bool event(QEvent* event) override
		{
			pbd::linux_keyboard::observe(event);
			if (!launched)
				return false;
			const bool from_launcher = event->type() == command_event;
			if (from_launcher && closing.load())
				return true;
			if (from_launcher)
				obey(static_cast<command*>(event)->action);
			observe();
			return from_launcher;
		}
	};

	std::unique_ptr<window_host> make_window_host(QWindow& game)
	{
		return std::make_unique<linux_host>(game);
	}
} // namespace pbd::game_host
