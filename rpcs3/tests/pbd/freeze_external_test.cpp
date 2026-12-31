#include "pbd_test.h"

#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"
#include "Emu/PBD/core/session/pbd_requested_snapshot.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

using pbd::test::check;
using namespace pbd::freeze_probe;

namespace
{
	// The members capture_ppu and capture_graphics read from the emulator's PPU and RSX threads.
	struct ppu_fixture
	{
		std::atomic<unsigned> state{0};
		unsigned cia = 0;
		std::uint64_t lr = 0, gpr[32]{}, syscall_args[8]{};
		const char* current_function = nullptr;
		const char* last_function = nullptr;
	};
	struct fifo_fixture
	{
		unsigned pos = 0, cmd = 0, header_pos = 0;
		unsigned get_pos() const
		{
			return pos;
		}
		unsigned last_cmd() const
		{
			return cmd;
		}
		unsigned pbd_cmd_pos() const
		{
			return header_pos;
		}
	};
	struct dma_fixture
	{
		std::atomic<unsigned> get{0}, put{0}, ref{0};
	};
	struct display_fixture
	{
		std::atomic<unsigned> flip{0};
		unsigned get_flip_status() const
		{
			return flip.load();
		}
	};
	struct rsx_fixture
	{
		std::atomic<unsigned> state{0};
		fifo_fixture* fifo_ctrl = nullptr;
		dma_fixture* ctrl = nullptr;
		struct
		{
			unsigned state = 0;
		} performance_counters;
		unsigned last_sema_cmd = 0, last_sema_addr = 0;
	};
} // namespace

PBD_TEST(PbdFreezeExternal, OwnerPublishedFieldsAreReadWhileTheOwnerStaysBlocked)
{
	ppu_fixture ppu;
	pbd::requested_snapshot<ppu_snapshot> published;
	check(published.request());
	fifo_fixture fifo;
	dma_fixture dma;
	display_fixture display;
	rsx_fixture rsx;
	std::mutex mutex;
	std::condition_variable cv;
	bool stuck = false, release = false;
	std::atomic<bool> returned{false};
	std::thread owner([&]
		{
			ppu.cia = 0x1234;
			ppu.lr = 0x123456789abcdef0ull;
			ppu.state = 4;
			ppu.current_function = "sys_semaphore_wait";
			ppu.last_function = "cellGcmSetFlip";
			for (unsigned i = 0; i < 4; ++i)
			{
				ppu.gpr[i + 3] = 0x1111111100000000ull + i;
				ppu.syscall_args[i] = 0x96000100 + i;
			}
			fifo = {0x104, 0x40064, 0x100};
			dma.get = 0x108;
			dma.put = 0x200;
			dma.ref = 7;
			display.flip = 1;
			rsx.fifo_ctrl = &fifo;
			rsx.ctrl = &dma;
			rsx.state = 4;
			rsx.performance_counters.state = 4;
			rsx.last_sema_cmd = 0x80;
			rsx.last_sema_addr = 0x40300000;
			published.publish([&]() noexcept
				{
					return capture_ppu(ppu);
				});
			std::unique_lock lock(mutex);
			stuck = true;
			cv.notify_one();
			cv.wait(lock, [&]
				{
					return release;
				});
			returned = true;
		});
	{
		std::unique_lock lock(mutex);
		cv.wait(lock, [&]
			{
				return stuck;
			});
	}
	// Everything is read while the owner is blocked; the checks run once it has been let go.
	const auto snapshot = published.take();
	const auto g = capture_graphics(rsx, display);
	const bool returned_while_read = returned.load();
	{
		std::lock_guard lock(mutex);
		release = true;
	}
	cv.notify_one();
	owner.join();

	check(snapshot);
	const auto p = read_ppu_snapshot(*snapshot);
	check(p.pc == 0x1234 && p.lr == 0x123456789abcdef0ull && p.state_flags == 4);
	check(p.current_function == "sys_semaphore_wait" && p.last_function == "cellGcmSetFlip");
	for (unsigned i = 0; i < 4; ++i)
	{
		check(p.gpr[i] == 0x1111111100000000ull + i);
		check(p.call_args[i] == 0x96000100 + i);
	}
	const auto ptext = outside_thread_text(0x1000000, true, p, "semaphore", 0x96000100, 0);
	check(ptext.starts_with("ppu_id 0x01000000 main 1 "));
	check(ptext.find("guest_pc 0x00001234") != std::string::npos);
	check(ptext.find("wait_kind semaphore object_id 0x96000100") != std::string::npos);
	check(ptext.find("guest_lr 0x123456789abcdef0") != std::string::npos);
	check(ptext.find("call_r3 0x0000000096000100") != std::string::npos);
	check(ptext.find("current_function sys_semaphore_wait") != std::string::npos);
	check(ptext.find("owner_published") != std::string::npos);
	check(g.fifo_present && g.dma_present && g.state_flags == 4 && g.fifo_state == 4);
	check(g.command_offset == 0x100 && g.command_header == 0x40064 && g.exec == 0x104);
	check(g.get == 0x108 && g.put == 0x200 && g.ref == 7 && g.flip_status == 1);
	check(g.semaphore_cmd == 0x80 && g.semaphore_guest == 0x40300000);
	const auto gtext = outside_graphics_text(g);
	check(gtext.starts_with("freeze_state owner_published "));
	check(gtext.find("last_semaphore_guest 0x40300000 flip_status 1") != std::string::npos);
	check(gtext.find("fifo_state_name lock_wait") != std::string::npos);
	check(gtext.find("command_offset 0x00000100") != std::string::npos);
	check(gtext.find("active_wait unavailable fence unavailable driver_call unavailable") != std::string::npos);
	check(!returned_while_read);

	ppu_fixture idle;
	idle.last_function = "sys_event_queue_receive";
	const auto absent = read_ppu_snapshot(capture_ppu(idle));
	check(absent.current_function == "none" && absent.last_function == "sys_event_queue_receive");
	check(outside_thread_text(5, false, absent, "unavailable", 0, 0).find("call_r3 unavailable") != std::string::npos);
	rsx_fixture no_fifo;
	const auto no_graphics = capture_graphics(no_fifo, display);
	check(!no_graphics.fifo_present && !no_graphics.dma_present);
	check(outside_graphics_text(no_graphics).find("get unavailable put unavailable ref unavailable") != std::string::npos);
	check(outside_graphics_text(capture_graphics(no_fifo, display)).find("command_offset unavailable") != std::string::npos);
}

PBD_TEST(PbdFreezeExternal, AFailedCaptureLeavesTheRequestPending)
{
	pbd::requested_snapshot<unsigned> snapshot;
	pbd::test::check(snapshot.request());
	snapshot.publish([]() -> unsigned
		{
			throw std::bad_alloc{};
		});
	pbd::test::check(!snapshot.take() && !snapshot.request());
	snapshot.publish([]
		{
			return 42u;
		});
	pbd::test::check(snapshot.take() == 42u);
}

PBD_TEST(PbdFreezeExternal, ReadersNeverTouchAValueBeingPublished)
{
	// A publisher may stop halfway through capture. No reader touches its value.
	pbd::requested_snapshot<ppu_snapshot> interrupted;
	check(!interrupted.take());
	check(interrupted.request());
	std::atomic<bool> capturing{false}, finish_capture{false}, returned{false};
	std::thread slow([&]
		{
			interrupted.publish([&]() noexcept
				{
					capturing.store(true, std::memory_order_release);
					while (!finish_capture.load(std::memory_order_acquire))
						std::this_thread::yield();
					return ppu_snapshot{.pc = 99};
				});
			returned.store(true, std::memory_order_release);
		});
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!capturing.load(std::memory_order_acquire) && !returned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < limit)
		std::this_thread::yield();
	const bool entered = capturing.load(std::memory_order_acquire);
	const bool taken_while_writing = interrupted.take().has_value();
	const bool requested_while_writing = interrupted.request();
	finish_capture.store(true, std::memory_order_release);
	slow.join();

	check(entered, "the publisher never entered capture");
	check(!taken_while_writing);
	check(!requested_while_writing);
	const auto finished = interrupted.take();
	check(finished && finished->pc == 99);
	check(interrupted.request());
	check(!interrupted.take()); // An unresponsive owner yields no evidence.
	check(outside_thread_text(5, false, {}, "unavailable", 0, 0).find("register_status unavailable") != std::string::npos);
}

PBD_TEST(PbdFreezeExternal, RepeatedTransfersNeverExposeAPartialCopy)
{
	pbd::requested_snapshot<ppu_snapshot> moving;
	// Stopping and joining the producer on every exit keeps a failed check from leaving it running.
	std::jthread producer([&](std::stop_token stop)
		{
			unsigned sequence = 0;
			while (!stop.stop_requested())
				moving.publish([&]() noexcept
					{
						ppu_snapshot value;
						value.pc = ++sequence;
						value.lr = value.pc;
						value.gpr.fill(value.pc);
						return value;
					});
		});
	for (unsigned i = 0; i < 10000; ++i)
	{
		check(moving.request());
		std::optional<ppu_snapshot> value;
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!(value = moving.take()))
		{
			if (std::chrono::steady_clock::now() >= until)
				check(false, "snapshot producer stopped making progress");
			std::this_thread::yield();
		}
		check(value->pc == value->lr);
		for (const auto reg : value->gpr)
			check(reg == value->pc);
	}
}
