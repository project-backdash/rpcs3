#include "stdafx.h"
#include "pbd_move_observer.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/stats/pbd_move_capture.h"
#include "Emu/PBD/core/stats/pbd_tick_rows.h"
#include "Utilities/File.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string_view>
#include <utility>
#include <vector>

LOG_CHANNEL(pbd_move_log, "PBD_MOVES");

namespace pbd::move_observer
{
	bool g_armed = false;

	bool write_result(const std::string& path, const trace_result& result)
	{
		const std::string text = fmt::format("{\"records\":%u,\"confirmed\":%u,\"failed\":%s,\"closed\":%s}\n", result.records,
			result.confirmed, result.failed ? "true" : "false", result.closed ? "true" : "false");
		fs::pending_file out(path);
		return out.file && out.file.write_checked(text.data(), text.size()) == text.size() && out.commit(true, true);
	}

	namespace
	{
		namespace tr = pbd::tick_rows;
		using row = tr::row;

		// One row a tick: about 2 minutes of rows, so the writer can stall for that long.
		constexpr std::size_t ring_rows = 1u << 13;
		constexpr std::size_t batch_rows = 1024;
		// The result says how far the rows reach. A game that ends without closing its trace loses the rows after the last
		// one, so once a second is often enough.
		constexpr auto result_period = std::chrono::seconds(1);

		bool read(u32 address, void* out, u32 size)
		{
			return pbd::guest_memory::access(address, out, size, false);
		}

		// A session's rows file and the ring that feeds it: the writer thread drains the confirmed rows, numbers them in
		// file order and says in <file>.result.json how far they reach.
		struct capture
		{
			pbd::move_capture::recorder<row> game{ring_rows};
			fs::file output;
			std::string result_path;
			std::vector<row> batch = std::vector<row>(batch_rows);
			u64 written = 0;
			u32 confirmed = 0, reported_confirmed = 0;
			std::chrono::steady_clock::time_point next_result{};
			bool write_failed = false;
			std::stop_source stopping;
			std::string path;

			bool open()
			{
				static constexpr char magic[8]{'P', 'B', 'D', 'T', 'R', '1', 0, 0};
				constexpr u32 width = tr::words * sizeof(u32), version = tr::format_version;
				result_path = path + ".result.json";
				if (!output.open(path, fs::write_new + fs::isfile))
					return false;
				if (output.write_checked(magic, 8) != 8 || output.write_checked(&width, 4) != 4 || output.write_checked(&version, 4) != 4 || !report(false))
					return false;
				pbd_move_log.notice("Move trace: writing this session's confirmed rows to %s.", path);
				return true;
			}

			void abandon() noexcept
			{
				game.abandon();
			}

			// `confirmed` was read before draining, so every complete row below it has been written unless the file failed.
			bool report(bool closed)
			{
				return write_result(result_path, {written, confirmed, write_failed || game.rows().lost(), closed});
			}

			void drain()
			{
				confirmed = game.rows().confirmed();
				// After a short write the file takes nothing more: a later row would not start where a row does.
				if (!write_failed && !pbd::move_capture::write_rows(game, output, batch, written))
					write_failed = true;
				if (const auto now = std::chrono::steady_clock::now(); confirmed != reported_confirmed && now >= next_result)
				{
					next_result = now + result_period;
					// Refused while a reader keeps the last one open. The next says more, and the rows are not harmed.
					if (report(false))
						reported_confirmed = confirmed;
				}
			}

			void close(bool failed) noexcept
			try
			{
				if (!output)
				{
					pbd_move_log.error("Move trace: could not create %s; this session is not recorded.", path);
					return;
				}
				if (!output.sync_checked() || failed)
					write_failed = true;
				output.close();
				if (!report(true))
					pbd_move_log.error("Move trace: could not write its result.");
			}
			catch (...)
			{
				pbd_move_log.error("Move trace: could not finish its result.");
			}
		};
		// The folder named by PBD_MOVE_TRACE, and the capture of the session being played (none outside a lobby session or
		// the reader's).
		std::filesystem::path* g_folder = nullptr;
		std::shared_ptr<capture> g_capture;
	} // namespace

	bool configure()
	{
		static const bool ready = arm(pbd::configuration::current().find_native("PBD_MOVE_TRACE"));
		g_armed = ready;
		return ready;
	}

	bool arm(const std::filesystem::path::value_type* folder) noexcept
	{
		std::unique_ptr<std::filesystem::path> next;
		if (folder && *folder)
			pbd::try_optional([&]
				{
					auto path = std::make_unique<std::filesystem::path>(folder);
					if (!path->is_absolute())
					{
						pbd_move_log.error("Move trace: PBD_MOVE_TRACE must name an absolute folder.");
						return;
					}
					next = std::move(path);
				});
		delete std::exchange(g_folder, next.release());
		g_armed = g_folder != nullptr;
		return g_armed;
	}

	bool recording() noexcept
	{
		return g_capture != nullptr;
	}

	void begin_session(std::string_view session_id) noexcept
	{
		if (!g_armed)
			return;
		finish();
		try
		{
			const auto name = pbd::move_capture::trace_name(session_id);
			if (!name)
			{
				pbd_move_log.error("Move trace: the session id cannot name a file; this session is not recorded.");
				return;
			}
			auto c = std::make_shared<capture>();
			c->path = pbd::env::to_utf8(*g_folder / *name);
			pbd::move_capture::start_writer(c);
			g_capture = std::move(c);
		}
		catch (...)
		{
			pbd_move_log.error("Move trace: this session is not recorded.");
		}
	}

	void begin_tick(u32 tick) noexcept
	{
		if (!g_capture)
			return;
		g_capture->game.boundary(tick, [](u32 ran)
			{
				return tr::sample(ran, read);
			});
	}

	void restored(u32 tick) noexcept
	{
		if (!g_capture)
			return;
		g_capture->game.restored(tick);
	}

	void confirm(u32 through) noexcept
	{
		if (g_capture)
			g_capture->game.confirm(through);
	}

	void finish() noexcept
	{
		if (auto c = std::exchange(g_capture, nullptr))
			c->stopping.request_stop();
	}
} // namespace pbd::move_observer
