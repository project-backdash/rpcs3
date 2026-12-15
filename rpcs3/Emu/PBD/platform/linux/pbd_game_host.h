#pragma once

#include "rpcs3qt/pbd_game_host.h"
#include "rpcs3qt/pbd_game_host_policy.h"
#include "pbd_host_channel.h"
#include "Emu/PBD/core/display/pbd_settings_runtime.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"

#include <QCoreApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QScreen>
#include <QWindow>

#include <atomic>
#include <climits>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace pbd::game_host
{
	struct window::state : channel
	{
		QWindow& game;
		std::uint32_t token = 0;
		std::uintptr_t native_window = 0;
		std::atomic<int> width{0}, height{0};
		bool managed = false, fullscreen_mode = true, presentation_requested = false;
		std::atomic<bool> closing{false}, shown{false}, front{false}, frame{false}, minimized{false};
		std::mutex refresh_mutex;
		display_rate::sample refresh_rate{60., "Qt screen query has no successful result (default 60 Hz)"};
		QObject screen_observer;
		QMetaObject::Connection rate_connection;
		std::jthread control_thread;
		inline static const int command_event = QEvent::registerEventType();
		struct command : QEvent
		{
			int action;
			explicit command(int value) : QEvent(static_cast<Type>(command_event)), action(value) {}
		};

		explicit state(QWindow& target) : game(target)
		{
			const QByteArray bytes(pbd::session_mode::game_host_text());
			if (bytes.isEmpty())
				return;
			QJsonParseError error{};
			const auto object = QJsonDocument::fromJson(bytes, &error).object();
			const auto pid = object["pid"].toInteger();
			const auto secret = object["token"].toInteger();
			if (error.error != QJsonParseError::NoError || object["schema"] != "pbd-game-host-1" ||
				pid <= 0 || pid > INT_MAX || pid == ::getpid() || secret <= 0 || secret > INT_MAX)
				throw std::runtime_error("The PROJECT BACKDASH game window could not be opened. Restart the launcher.");
			const auto mode = object["displayMode"].toString(QStringLiteral("fullscreen"));
			if (mode != QStringLiteral("fullscreen") && mode != QStringLiteral("borderless") && mode != QStringLiteral("windowed"))
				throw std::runtime_error("game_host_display_mode_invalid");
			fullscreen_mode = mode != QStringLiteral("windowed");
			if (mode == QStringLiteral("borderless"))
				game.setFlag(Qt::FramelessWindowHint, true);
			token = static_cast<std::uint32_t>(secret);
			auto endpoint = object["controlSocket"].toString().toStdString();
			const auto placeholder = endpoint.find("{pid}");
			if (placeholder == std::string::npos || endpoint.find("{pid}", placeholder + 5) != std::string::npos)
				throw std::runtime_error("game_host_endpoint_invalid");
			endpoint.replace(placeholder, 5, std::to_string(::getpid()));
			if (!open(static_cast<std::uint32_t>(pid), endpoint))
				throw std::runtime_error("The game could not start safely. Restart the launcher.");
			managed = true;
			native_window = static_cast<std::uintptr_t>(game.winId());
			pbd::output_gain::output().visible(false);
			QObject::connect(&game, &QWindow::screenChanged, &screen_observer, [this](QScreen* screen)
				{
					watch_screen(screen);
				});
			watch_screen(game.screen());
			observe();
			control_thread = std::jthread([this](std::stop_token stop)
				{
					bool deferred_close = false;
					run(stop, [] {}, [this, &deferred_close](std::string_view request)
						{
							deferred_close = false;
							audio_control audio;
							strip_control strip;
							const int action = parse_control(request, token, &audio, &strip);
							// A concealed loading frame must not start the launcher's visibility timeout.
					        // Both a ready reply and an accepted recovery start that clock.
							const bool ready = can_show_frame(frame.load(), pbd::held_presentation::output().can_show());
							const bool accepted = action != 0 && (action != 6 || ready);
							if (action == 9)
								pbd::player_volume::set(audio.volume, audio.muted, audio.revision);
							else if (action == 10)
								pbd::settings_menu::set_launcher_strip(strip.choice, strip.revision);
							else if (accepted && action != 5 && !closing.load())
							{
								if (action == 1)
									deferred_close = true;
								else
									QCoreApplication::postEvent(&game, new command(action));
							}
							// Qt can observe its own top-level window on X11 and Wayland; no foreign window is embedded.
							if (action == 5)
								return linux_visibility_response(ready, shown.load(), front.load(), minimized.load());
							return control_response(action, accepted);
						}, [this, &deferred_close]
						{
							// Qt close stops this channel, so its response must be acknowledged first.
							if (deferred_close && !closing.load())
								QCoreApplication::postEvent(&game, new command(1));
						});
				});
		}
		~state()
		{
			shutdown();
			if (control_thread.joinable())
				control_thread.join();
		}
		void shutdown()
		{
			if (managed && !closing.exchange(true))
			{
				stop();
				control_thread.request_stop();
			}
		}
		void observe()
		{
			width.store(static_cast<int>(game.width() * game.devicePixelRatio()));
			height.store(static_cast<int>(game.height() * game.devicePixelRatio()));
			minimized.store(game.visibility() == QWindow::Minimized);
			shown.store(game.isVisible() && !minimized.load());
			front.store(game.isActive());
		}
		void update_refresh(QScreen* screen)
		{
			if (screen)
			{
				std::lock_guard lock(refresh_mutex);
				refresh_rate = {screen->refreshRate(), "Qt QScreen::refreshRate, game screen " + screen->name().toStdString()};
			}
		}
		void watch_screen(QScreen* screen)
		{
			QObject::disconnect(rate_connection);
			if (screen)
				rate_connection = QObject::connect(screen, &QScreen::refreshRateChanged, &screen_observer,
					[this, screen](qreal)
					{
						update_refresh(screen);
					});
			QObject::connect(&game, &QWindow::visibilityChanged, &screen_observer, [this] { observe(); });
			QObject::connect(&game, &QWindow::activeChanged, &screen_observer, [this] { observe(); });
			QObject::connect(&game, &QWindow::widthChanged, &screen_observer, [this] { observe(); });
			QObject::connect(&game, &QWindow::heightChanged, &screen_observer, [this] { observe(); });
			update_refresh(screen);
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
		bool event(QEvent* event)
		{
			if (event->type() != command_event)
			{
				observe();
				return false;
			}
			if (closing.load())
				return true;
			const auto action = static_cast<command*>(event)->action;
			if (action == 1)
				game.close();
			else if (action == 3)
			{
				presentation_requested = false;
				pbd::output_gain::output().visible(false);
				game.hide();
			}
			else if (action == 8)
			{
				QCoreApplication::postEvent(&game, new QKeyEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier));
				QCoreApplication::postEvent(&game, new QKeyEvent(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier));
			}
			else if (action == 4 || action == 6)
			{
				presentation_requested = true;
				pbd::output_gain::output().visible(true);
				show_game();
			}
			observe();
			return true;
		}
	};
} // namespace pbd::game_host
