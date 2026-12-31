#include "pbd_test.h"
#include <cerrno>
#include "test_switches.h"
#include "rpcs3qt/pbd_game_host.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QWindow>

#include <cstring>
#include <chrono>
#include <future>
#include <thread>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
	class game_window : public QWindow
	{
	public:
		pbd::game_host::window* host = nullptr;
		bool event(QEvent* value) override
		{
			if (host && host->event(value))
				return true;
			if (host && value->type() == QEvent::Close)
				host->shutdown();
			return QWindow::event(value);
		}
		int size_observers() const
		{
			return receivers(SIGNAL(widthChanged(int)));
		}
	};

	QGuiApplication& application()
	{
		static int argc = 1;
		static char name[] = "pbd-window-test";
		static char* argv[]{name, nullptr};
		static QGuiApplication app(argc, argv);
		return app;
	}

	// The switch with which the launcher names itself and its control socket.
	std::string launcher_at(const QString& endpoint)
	{
		return QJsonDocument(QJsonObject{
								 {"schema", "pbd-game-host-1"}, {"pid", static_cast<qint64>(::getppid())}, {"token", 12345},
								 {"controlSocket", endpoint}, {"displayMode", "windowed"}})
		    .toJson(QJsonDocument::Compact)
		    .toStdString();
	}

	void exchange(const std::string& endpoint, std::string_view command,
		std::promise<void>* replied = nullptr, std::shared_future<void> acknowledge = {})
	{
		struct connection
		{
			int value = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			~connection()
			{
				if (value >= 0)
					::close(value);
			}
		} socket;
		pbd::test::check(socket.value >= 0);
		timeval timeout{1, 0};
		pbd::test::check(::setsockopt(socket.value, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		pbd::test::check(endpoint.size() < sizeof(address.sun_path));
		std::memcpy(address.sun_path, endpoint.c_str(), endpoint.size() + 1);
		pbd::test::check(::connect(socket.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
		const std::string request = "PBD1 12345 " + std::string(command) + "\n";
		pbd::test::check(::send(socket.value, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size()));
		char reply[3]{};
		for (std::size_t used = 0; used < sizeof(reply);)
		{
			const auto received = ::recv(socket.value, reply + used, sizeof(reply) - used, 0);
			if (received < 0 && errno == EINTR)
				continue;
			pbd::test::check(received > 0);
			used += static_cast<std::size_t>(received);
		}
		pbd::test::check(std::string_view(reply, 3) == "OK\n");
		if (replied)
			replied->set_value();
		if (acknowledge.valid())
			pbd::test::check(acknowledge.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
		pbd::test::check(::send(socket.value, "ACK\n", 4, MSG_NOSIGNAL) == 4);
	}
} // namespace

PBD_TEST(PbdLinuxGameHost, LoadingFlipPreservesTheLatestAuthenticatedOwner)
{
	using pbd::test::check;
	(void)application();
	QTemporaryDir directory;
	check(directory.isValid());
	const auto endpoint = directory.path() + "/game-{pid}.sock";
	const pbd::test::test_switches launcher{{"PBD_GAME_HOST", launcher_at(endpoint)}};
	game_window game;
	game.create();
	pbd::game_host::window host(game);
	game.host = &host;
	check(host.managed());
	const auto channel = QString(endpoint).replace("{pid}", QString::number(::getpid())).toStdString();
	const auto request = [&](std::string_view command)
	{
		auto sent = std::async(std::launch::async, [&]
			{
				exchange(channel, command);
			});
		sent.get();
		QCoreApplication::sendPostedEvents();
		QCoreApplication::processEvents();
	};
	check(!game.isVisible());
	host.show_loading();
	check(!game.isVisible(), "loading does not grant presentation");
	request("game");
	check(game.isVisible());
	host.first_frame();
	host.show_loading();
	check(game.isVisible(), "the first loading flip must not undo an earlier authenticated show");
	game.hide();
	host.show_loading();
	check(game.isVisible(), "shader loading must restore the presentation its temporary hide interrupted");
	request("launcher");
	check(!game.isVisible());
	host.show_loading();
	check(!game.isVisible(), "a loading flip must not take input back from the launcher");
	request("game");
	check(game.isVisible());
	host.show_loading();
	check(game.isVisible());
	host.shutdown();
	game.host = nullptr;
}

PBD_TEST(PbdLinuxGameHost, MovingBetweenScreensAddsNoObservers)
{
	using pbd::test::check;
	(void)application();
	QTemporaryDir directory;
	check(directory.isValid());
	const pbd::test::test_switches launcher{{"PBD_GAME_HOST", launcher_at(directory.path() + "/game-{pid}.sock")}};
	game_window game;
	game.create();
	pbd::game_host::window host(game);
	game.host = &host;
	const int before = game.size_observers();
	check(host.managed() && before > 0);
	for (int i = 0; i < 3; ++i)
		game.screenChanged(game.screen());
	check(game.size_observers() == before);
	host.shutdown();
	game.host = nullptr;
}

PBD_TEST(PbdLinuxGameHost, CloseWaitsForTheClientsAcknowledgementBeforeStoppingItsChannel)
{
	using pbd::test::check;
	(void)application();
	QTemporaryDir directory;
	check(directory.isValid());
	const auto endpoint = directory.path() + "/game-{pid}.sock";
	const pbd::test::test_switches launcher{{"PBD_GAME_HOST", launcher_at(endpoint)}};
	game_window game;
	game.create();
	pbd::game_host::window host(game);
	game.host = &host;
	const auto channel = QString(endpoint).replace("{pid}", QString::number(::getpid())).toStdString();
	game.show();
	std::promise<void> replied, release;
	auto response = replied.get_future();
	auto acknowledgement = release.get_future().share();
	auto client = std::async(std::launch::async, [&]
		{
			exchange(channel, "close", &replied, acknowledgement);
		});
	const bool answered = response.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
	QCoreApplication::sendPostedEvents();
	QCoreApplication::processEvents();
	const bool open_before_ack = game.isVisible();
	release.set_value();
	check(answered, "the close request must receive its response");
	check(open_before_ack, "close must not stop its own channel before the client acknowledges its response");
	client.get();
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
	while (game.isVisible() && std::chrono::steady_clock::now() < deadline)
	{
		QCoreApplication::sendPostedEvents();
		QCoreApplication::processEvents();
		std::this_thread::yield();
	}
	check(!game.isVisible(), "an acknowledged close reaches the real Qt window");
	host.shutdown();
	game.host = nullptr;
}
