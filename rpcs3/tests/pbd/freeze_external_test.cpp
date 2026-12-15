#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"
#include "Emu/PBD/core/session/pbd_requested_snapshot.h"
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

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
	unsigned get_pos() const { return pos; }
	unsigned last_cmd() const { return cmd; }
	unsigned pbd_cmd_pos() const { return header_pos; }
};
struct dma_fixture
{
	std::atomic<unsigned> get{0}, put{0}, ref{0};
};
struct display_fixture
{
	std::atomic<unsigned> flip{0};
	unsigned get_flip_status() const { return flip.load(); }
};
struct rsx_fixture
{
	std::atomic<unsigned> state{0};
	fifo_fixture* fifo_ctrl = nullptr;
	dma_fixture* ctrl = nullptr;
	struct { unsigned state = 0; } performance_counters;
	unsigned last_sema_cmd = 0, last_sema_addr = 0;
};

int main()
{
	using namespace pbd::freeze_probe;
	ppu_fixture ppu;
	pbd::requested_snapshot<ppu_snapshot> published;
	assert(published.request());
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
		dma.get = 0x108; dma.put = 0x200; dma.ref = 7;
		display.flip = 1;
		rsx.fifo_ctrl = &fifo; rsx.ctrl = &dma;
		rsx.state = 4; rsx.performance_counters.state = 4;
		rsx.last_sema_cmd = 0x80; rsx.last_sema_addr = 0x40300000;
		published.publish([&]() noexcept
			{
				return capture_ppu(ppu);
			});
		std::unique_lock lock(mutex);
		stuck = true;
		cv.notify_one();
		cv.wait(lock, [&] { return release; });
		returned = true;
	});
	{
		std::unique_lock lock(mutex);
		cv.wait(lock, [&] { return stuck; });
	}
	const auto snapshot = published.take();
	assert(snapshot);
	const auto p = read_ppu_snapshot(*snapshot);
	assert(p.pc == 0x1234 && p.lr == 0x123456789abcdef0ull && p.state_flags == 4);
	assert(p.current_function == "sys_semaphore_wait" && p.last_function == "cellGcmSetFlip");
	for (unsigned i = 0; i < 4; ++i)
	{
		assert(p.gpr[i] == 0x1111111100000000ull + i);
		assert(p.call_args[i] == 0x96000100 + i);
	}
	const auto ptext = outside_thread_text(0x1000000, true, p, "semaphore", 0x96000100, 0);
	assert(ptext.find("guest_lr 0x123456789abcdef0") != std::string::npos);
	assert(ptext.find("call_r3 0x0000000096000100") != std::string::npos);
	assert(ptext.find("current_function sys_semaphore_wait") != std::string::npos);
	assert(ptext.find("owner_published") != std::string::npos);
	const auto g = capture_graphics(rsx, display);
	assert(g.fifo_present && g.dma_present && g.state_flags == 4 && g.fifo_state == 4);
	assert(g.command_offset == 0x100 && g.command_header == 0x40064 && g.exec == 0x104);
	assert(g.get == 0x108 && g.put == 0x200 && g.ref == 7 && g.flip_status == 1);
	assert(g.semaphore_cmd == 0x80 && g.semaphore_guest == 0x40300000);
	const auto gtext = outside_graphics_text(g);
	assert(gtext.find("fifo_state_name lock_wait") != std::string::npos);
	assert(gtext.find("command_offset 0x00000100") != std::string::npos);
	assert(gtext.find("active_wait unavailable fence unavailable driver_call unavailable") != std::string::npos);
	assert(!returned.load());
	std::cout << ptext << gtext;
	{
		std::lock_guard lock(mutex);
		release = true;
	}
	cv.notify_one();
	owner.join();
	ppu_fixture idle;
	idle.last_function = "sys_event_queue_receive";
	const auto absent = read_ppu_snapshot(capture_ppu(idle));
	assert(absent.current_function == "none" && absent.last_function == "sys_event_queue_receive");
	assert(outside_thread_text(5, false, absent, "unavailable", 0, 0).find("call_r3 unavailable") != std::string::npos);
	rsx_fixture no_fifo;
	const auto no_graphics = capture_graphics(no_fifo, display);
	assert(!no_graphics.fifo_present && !no_graphics.dma_present);
	assert(outside_graphics_text(no_graphics).find("get unavailable put unavailable ref unavailable") != std::string::npos);
	assert(outside_graphics_text(capture_graphics(no_fifo, display)).find("command_offset unavailable") != std::string::npos);
	// A publisher may stop halfway through capture. No reader touches its value.
	pbd::requested_snapshot<ppu_snapshot> interrupted;
	assert(!interrupted.take());
	assert(interrupted.request());
	std::atomic<bool> capturing{false}, finish_capture{false};
	std::thread slow([&]
		{
			interrupted.publish([&]() noexcept
				{
					capturing.store(true, std::memory_order_release);
					while (!finish_capture.load(std::memory_order_acquire))
						std::this_thread::yield();
					return ppu_snapshot{.pc = 99};
				});
		});
	while (!capturing.load(std::memory_order_acquire))
		std::this_thread::yield();
	assert(!interrupted.take());
	assert(!interrupted.request());
	finish_capture.store(true, std::memory_order_release);
	slow.join();
	assert(interrupted.take()->pc == 99);
	assert(interrupted.request());
	assert(!interrupted.take()); // An unresponsive owner yields no evidence.
	assert(outside_thread_text(5, false, {}, "unavailable", 0, 0).find("register_status unavailable") != std::string::npos);

	// Repeated concurrent transfers must never expose a partially copied value.
	pbd::requested_snapshot<ppu_snapshot> moving;
	std::atomic<bool> done{false};
	std::thread producer([&]
		{
			unsigned sequence = 0;
			while (!done.load(std::memory_order_acquire))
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
		assert(moving.request());
		std::optional<ppu_snapshot> value;
		while (!(value = moving.take()))
			std::this_thread::yield();
		assert(value->pc == value->lr);
		for (const auto reg : value->gpr)
			assert(reg == value->pc);
	}
	done.store(true, std::memory_order_release);
	producer.join();
	std::cout << "PASS outside PPU and graphics fields while owner stays blocked; absent fields remain explicit\n";
}
