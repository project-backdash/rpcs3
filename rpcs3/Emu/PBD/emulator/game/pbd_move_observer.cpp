#include "stdafx.h"
#include "pbd_move_observer.h"

#include "Emu/Memory/vm.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/stats/pbd_move_capture.h"
#include "Emu/PBD/core/stats/pbd_tick_rows.h"
#include "Utilities/File.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

LOG_CHANNEL(pbd_move_log, "PBD_MOVES");

namespace pbd::move_observer
{
	bool g_armed = false;

	namespace
	{
		namespace tr = pbd::tick_rows;
		using row = tr::row;

		// One row a tick: about 2 minutes of rows, so the writer can stall for that long.
		constexpr std::size_t ring_rows = 1u << 13;
		constexpr std::size_t batch_rows = 1024;
		constexpr auto write_period = std::chrono::milliseconds(100);

		bool read(u32 address, void* out, u32 size)
		{
			return vm::try_access(address, out, size, false);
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
			u32 reported_confirmed = ~0u;
			bool write_failed = false;
			// A row the game thread could not read; set there, read here.
			std::atomic<bool> read_failed{false};
			std::mutex mutex;
			std::condition_variable wake;
			bool stopping = false;
			std::thread writer;

			bool open(const std::string& path)
			{
				static constexpr char magic[8]{'P', 'B', 'D', 'T', 'R', '1', 0, 0};
				constexpr u32 width = tr::words * sizeof(u32), version = tr::format_version;
				result_path = path + ".result.json";
				output.open(path, fs::write_new + fs::isfile);
				return output && output.write(magic, 8) == 8 && output.write(&width, 4) == 4 && output.write(&version, 4) == 4 &&
				       write_result(0, false);
			}

			// `confirmed` was read before the rows below it were written, so the file holds every row it names.
			bool write_result(u32 confirmed, bool closed)
			{
				const bool failed = write_failed || read_failed || game.rows().lost();
				const std::string text = fmt::format("{\"records\":%u,\"confirmed\":%u,\"failed\":%s,\"closed\":%s}\n", written,
					confirmed, failed ? "true" : "false", closed ? "true" : "false");
				fs::file result(result_path, fs::rewrite);
				return result && result.write(text.data(), text.size()) == text.size();
			}

			void drain()
			{
				const u32 confirmed = game.rows().confirmed();
				for (std::size_t n; (n = game.rows().drain(batch.data(), batch.size())) != 0;)
				{
					for (std::size_t i = 0; i < n; ++i)
						batch[i][0] = static_cast<u32>(written + i);
					if (output.write(batch.data(), n * sizeof(row)) != n * sizeof(row))
						write_failed = true;
					written += n;
				}
				if (confirmed != reported_confirmed)
				{
					reported_confirmed = confirmed;
					if (!write_result(confirmed, false))
						write_failed = true;
				}
			}

			void run()
			{
				std::unique_lock lock(mutex);
				while (!stopping)
				{
					wake.wait_for(lock, write_period);
					lock.unlock();
					drain();
					lock.lock();
				}
			}
		};
		// The folder named by PBD_MOVE_TRACE, and the capture of the session being played (none outside a lobby session or
		// the reader's).
		std::filesystem::path* g_folder = nullptr;
		capture* g_capture = nullptr;

		// Writes what is left of a session's rows and its final result, then frees it.
		void close(capture* c) noexcept
		{
			if (!c)
				return;
			{
				std::lock_guard lock(c->mutex);
				c->stopping = true;
			}
			c->wake.notify_one();
			if (c->writer.joinable())
				c->writer.join();
			c->drain();
			c->output.sync();
			c->output.close();
			if (!c->write_result(c->reported_confirmed == ~0u ? 0 : c->reported_confirmed, true))
				pbd_move_log.error("Move trace: could not write its result.");
			delete c;
		}

		// The row of `tick`, which has just run: both fighters' actors and movesets and the match facts, read and copied.
		row sample_row(capture& c, u32 tick) noexcept
		{
			std::array<std::array<u32, tr::fighter_words>, 2> fighters{};
			for (u32 side = 0; side < 2; ++side)
			{
				std::array<u8, tr::actor_bytes> actor{};
				std::array<u8, tr::moveset_header_bytes> own{}, running{};
				if (!read(pbd::replay_memory::actors + side * pbd::replay_memory::actor_stride, actor.data(), tr::actor_bytes))
				{
					c.read_failed = true;
					continue;
				}
				const u32 own_set = tr::be32(actor.data(), 0x50), move_set = tr::be32(actor.data(), 0xbc);
				const bool own_read = own_set && read(own_set, own.data(), tr::moveset_header_bytes);
				const bool running_read = move_set && read(move_set, running.data(), tr::moveset_header_bytes);
				fighters[side] = tr::fighter(actor.data(), own_read ? own.data() : nullptr, running_read ? running.data() : nullptr);
			}
			std::array<u8, 12> facts_bytes{};
			std::array<u32, tr::fact_words> facts{~0u, ~0u, ~0u, ~0u, ~0u};
			if (read(tr::ground_distance, facts_bytes.data(), 8))
			{
				facts[4] = tr::be32(facts_bytes.data(), 0);
				facts[0] = tr::be32(facts_bytes.data(), 4);
			}
			if (read(tr::phase, facts_bytes.data(), 12))
				for (u32 i = 0; i < 3; ++i)
					facts[1 + i] = tr::be32(facts_bytes.data(), 4 * i);
			return tr::make(tick, facts, fighters);
		}
	} // namespace

	bool configure()
	{
		static const bool armed = []
		{
			const auto folder = pbd::configuration::current().path("PBD_MOVE_TRACE");
			if (folder.empty())
				return false;
			if (!folder.is_absolute())
			{
				pbd_move_log.error("Move trace: PBD_MOVE_TRACE must name an absolute folder.");
				return false;
			}
			g_folder = new std::filesystem::path(folder);
			return true;
		}();
		g_armed = armed;
		return armed;
	}

	void begin_session(std::string_view session_id) noexcept
	{
		if (!g_armed)
			return;
		close(std::exchange(g_capture, nullptr));
		const auto name = pbd::move_capture::trace_name(session_id);
		if (!name)
		{
			pbd_move_log.error("Move trace: the session id cannot name a file; this session is not recorded.");
			return;
		}
		try
		{
			const auto utf8 = (*g_folder / *name).u8string();
			const std::string path(utf8.begin(), utf8.end());
			auto c = std::make_unique<capture>();
			if (!c->open(path))
			{
				pbd_move_log.error("Move trace: could not create %s; this session is not recorded.", path);
				return;
			}
			c->writer = std::thread([raw = c.get()]
				{
					raw->run();
				});
			g_capture = c.release();
			pbd_move_log.notice("Move trace: writing this session's confirmed rows to %s.", path);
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
				return sample_row(*g_capture, ran);
			});
	}

	void restored(u32 tick) noexcept
	{
		if (g_capture)
			g_capture->game.restored(tick);
	}

	void confirm(u32 through) noexcept
	{
		if (g_capture)
			g_capture->game.confirm(through);
	}

	void finish() noexcept
	{
		if (g_armed)
			close(std::exchange(g_capture, nullptr));
	}
} // namespace pbd::move_observer
