#include "pbd_test.h"
#include "failing_allocations.h"
#include "release_on_exit.h"
#include "Emu/RSX/FIFOCheckpoint.h"

#include "Emu/PBD/core/rollback/pbd_frame_tags.h"
#include "Emu/PBD/core/rollback/pbd_tag_trace.h"

#include <semaphore>

#include <cstdint>

using pbd::test::check;

PBD_TEST(PbdFrameTags, TheCounterIsReadOnlyInItsOwnEpoch)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	using decision = pbd::frame_presentation::counter_select_result;
	pbd::frame_presentation::counter_epoch_selector selector(11, 770);
	check(selector.observe((std::uint64_t{10} << 32) | 952) == decision::wait);
	check(selector.observe((std::uint64_t{11} << 32) | 953) == decision::wait);
	check(selector.observe((std::uint64_t{11} << 32) | 0) == decision::wait);
	check(selector.observe((std::uint64_t{11} << 32) | 769) == decision::wait);
	check(selector.observe((std::uint64_t{11} << 32) | 770) == decision::select);
	pbd::frame_presentation::counter_epoch_selector missed(11, 770);
	check(missed.observe((std::uint64_t{11} << 32) | 0) == decision::wait);
	check(missed.observe((std::uint64_t{11} << 32) | 771) == decision::reject_counter);
	// After the first epoch, a counter restart before the target means the target missed its epoch.
	pbd::frame_presentation::counter_epoch_selector epoch(11, 770);
	check(epoch.observe((std::uint64_t{11} << 32) | 0) == decision::wait);
	check(epoch.observe((std::uint64_t{11} << 32) | 500) == decision::wait);
	check(epoch.observe((std::uint64_t{11} << 32) | 0) == decision::reject_epoch_ended);
	pbd::frame_presentation::counter_epoch_selector absent(11, 770);
	check(absent.observe(queue::invalid) == decision::wait);
	check(absent.observe((std::uint64_t{12} << 32)) == decision::reject_segment);
}

// Guest FIFO memory as the command-address binding sees it: the NOP/JUMP words walked from the frame's write pointer to the
// command, or -1.
static int fifo_walk(const pbd::frame_presentation::frame_tag_queue::record& r, std::uint32_t to)
{
	if (r.entry_current == to)
		return 0;
	if (r.entry_current == 0x1000fff8 && to == 0x10010000)
		return 1; // segment switch: JUMP at the old write pointer
	return -1;
}

static pbd::frame_presentation::frame_tag_queue::record command_record(std::uint32_t buffer, std::uint32_t entry, std::uint64_t context)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue::record r{};
	r.entry_current = entry;
	r.context = context;
	r.live = context != queue::invalid;
	r.buffer = buffer;
	return r;
}

PBD_TEST(PbdFrameTags, MissingAddressStorageCannotShiftAFlipToALaterFrame)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	const auto tag = command_record(1, 0x10001000, 67);
	queue::record rejected;
	{
		const pbd::test::failing_allocations fail;
		rejected = q.push_record(1, 67, 1, true, &tag);
	}
	check(!rejected.accepted && !rejected.live && q.snapshot().faults == 1);
	check(!q.push_record(1, 68, 2, true, &tag).accepted);
	check(q.pop_command(1, tag.entry_current, fifo_walk).context == queue::invalid);
	q.reset();
	check(q.push_record(1, 69, 3, true, &tag).accepted);
	{
		const pbd::test::failing_allocations fail;
		rejected = q.pop_command(1, tag.entry_current, fifo_walk);
	}
	check(!rejected.live && q.snapshot().faults == 1);
	q.reset();
	check(q.push_record(1, 70, 4, true, &tag).accepted);
	check(q.pop_command(1, tag.entry_current, fifo_walk).context == 70);
}

PBD_TEST(PbdFrameTags, StalledTraceKeepsTheSubmissionOrderAndClockAndReportsLoss)
{
	using namespace pbd::frame_presentation;
	static std::binary_semaphore entered{0}, release{0}, closed{0};
	static std::string saved;
	static std::atomic<unsigned> failures{0};
	static const auto caller = std::this_thread::get_id();
	struct file
	{
		~file() { closed.release(); }
		bool open(const std::string&)
		{
			return std::this_thread::get_id() != caller;
		}
		std::size_t write(const void* bytes, std::size_t size)
		{
			if (saved.empty())
			{
				entered.release();
				release.acquire();
			}
			saved.append(static_cast<const char*>(bytes), size);
			return size;
		}
	};
	const auto incomplete = []() noexcept
	{
		++failures;
	};
	for (const bool overflow : {false, true})
	{
		saved.clear();
		failures = 0;
		bool blocked = false, submitted = true;
		{
			bool created = false;
			pbd::test::release_on_exit finished([&] { if (created) closed.acquire(); });
			tag_output<file, 512> trace;
			created = true;
			check(trace.start("trace", incomplete));
			pbd::test::release_on_exit unblock([] { release.release(); });
			blocked = entered.try_acquire_for(std::chrono::seconds(2));
			frame_tag_queue tags;
			auto entry = command_record(1, 0x10000200, 5);
			const auto produced = tags.push_record(1, 5, 5, true, &entry);
			std::uint64_t now = 100;
			const auto submit = [&](const char* type, const frame_tag_queue::record& record)
			{
				return trace.submit([&](auto& row)
					{
						row.string("type", type).integer("sequence", record.sequence);
					},
					[&]
					{
						return now;
					});
			};
			submitted &= submit("produce", produced);
			now = 200;
			const auto consumed = tags.pop_command(1, entry.entry_current, fifo_walk);
			submitted &= submit("consume", consumed);
			now = 300;
			if (overflow)
				submitted &= !trace.submit([](auto& row)
								 {
									 row.string("type", std::string(512, 'x'));
								 }) &&
				             !trace;
			unblock.finish();
		}
		check(blocked && submitted && failures == static_cast<unsigned>(overflow));
		check(saved.ends_with("{\"ordinal\":1,\"type\":\"produce\",\"sequence\":1,\"steady_ns\":100}\n"
							  "{\"ordinal\":2,\"type\":\"consume\",\"sequence\":1,\"steady_ns\":200}\n"));
	}
}

PBD_TEST(PbdFrameTags, CommandsBeforeAlignmentFaultOnlyOnce)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	using state = pbd::frame_presentation::command_state;
	// Savestate resumed between a DRIVER_QUEUE and its FLIP_HEAD: the forced frame end
	// before alignment is counted, not a fault; a head that never aligns faults once.
	queue s;
	auto s1 = command_record(1, 0x10000200, 5);
	s.push_record(1, 5, 5, true, &s1);
	check(s.pop_command(0, queue::no_address, fifo_walk).command == state::no_command && s.snapshot().faults == 0 && s.snapshot().unaligned == 1);
	for (int i = 0; i < 7; i++)
		s.pop_command(0, 0x10000100, fifo_walk);
	check(s.snapshot().unaligned == 8 && s.snapshot().faults == 0);
	s.pop_command(0, 0x10000100, fifo_walk);
	check(s.snapshot().unaligned == 9 && s.snapshot().faults == 1 && s.snapshot().pending == 1);
}

PBD_TEST(PbdFrameTags, TwoFramesAtOnePendingAddressAreAmbiguous)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	using state = pbd::frame_presentation::command_state;
	// Writing over a still-pending command's address is detected at registration.
	queue o;
	auto w1 = command_record(0, 0x10000200, 1);
	auto w2 = command_record(1, 0x10000200, 2);
	o.push_record(0, 1, 1, true, &w1);
	o.push_record(1, 2, 2, true, &w2);
	check(o.snapshot().overwrites == 1 && o.snapshot().faults == 1);
	// Two pending registrations that could both have produced the executed command: ambiguous, fault.
	queue amb;
	auto a1 = command_record(0, 0x10020000, 1);
	auto a2 = command_record(1, 0x10020000, 2);
	amb.push_record(0, 1, 1, true, &a1);
	amb.push_record(1, 2, 2, true, &a2); // (also an overwrite fault at registration)
	const auto ambp = amb.pop_command(0, 0x10020000, fifo_walk);
	check(ambp.command == state::mismatch && amb.snapshot().faults >= 2);
}

PBD_TEST(PbdFrameTags, AnAddressUsedAgainStartsAnotherGeneration)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	using state = pbd::frame_presentation::command_state;
	// Ring reuse: the same address bound twice in order carries generations 1 then 2.
	queue g;
	auto g1 = command_record(0, 0x10000200, 1);
	g.push_record(0, 1, 1, true, &g1);
	check(g.pop_command(0, 0x10000200, fifo_walk).fifo_generation == 1);
	auto g2 = command_record(1, 0x10000200, 2);
	g.push_record(1, 2, 2, true, &g2);
	const auto g2p = g.pop_command(1, 0x10000200, fifo_walk);
	check(g2p.command == state::exact && g2p.fifo_generation == 2 && g.snapshot().faults == 0);
	// verified() requires the FLIP_HEAD proof too.
	auto v = g2p;
	check(!v.verified());
	v.flip_head_verified = true;
	check(v.verified());
}

PBD_TEST(PbdFrameTags, ACommandBelongsToTheFrameRegisteredAtItsAddress)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	using state = pbd::frame_presentation::command_state;
	queue c;
	// A savestate-era DRIVER_QUEUE executes before any registration: counted, not a fault, nothing bound.
	auto early = c.pop_command(0, 0x10000100, fifo_walk);
	check(early.command == state::mismatch && c.snapshot().faults == 0 && c.snapshot().unaligned == 1 && !c.snapshot().aligned);
	auto r1 = command_record(1, 0x10000200, 870);
	r1.scene = 3;
	c.push_record(1, 870, 1790, true, &r1);
	r1.scene = 8;
	// The savestate-era command may also execute after the first registration: the head stays queued.
	early = c.pop_command(0, 0x10000180, fifo_walk);
	check(early.command == state::mismatch && c.snapshot().pending == 1 && c.snapshot().unaligned == 2 && c.snapshot().faults == 0);
	auto p1 = c.pop_command(1, 0x10000200, fifo_walk);
	check(p1.command == state::exact && p1.fifo_address == 0x10000200 && p1.fifo_generation == 1 && p1.context == 870 && p1.live);
	check(p1.scene == 3, "A later VS boundary cannot relabel a queued character-select image");
	check(c.snapshot().aligned && c.snapshot().faults == 0);
	// Segment switch: the command lies after a JUMP from the registered write pointer.
	auto r2 = command_record(0, 0x1000fff8, 871);
	c.push_record(0, 871, 1791, true, &r2);
	auto p2 = c.pop_command(0, 0x10010000, fifo_walk);
	check(p2.command == state::via_chain && p2.chain_words == 1 && p2.fifo_address == 0x10010000 && p2.fifo_generation == 1);
	// After alignment, a command the head did not register is a fault and invalidates the head's identity.
	auto r3 = command_record(1, 0x10010100, 872);
	c.push_record(1, 872, 1792, true, &r3);
	auto p3 = c.pop_command(1, 0x10010300, fifo_walk);
	check(p3.command == state::mismatch && p3.context == queue::invalid && !p3.live && c.snapshot().faults == 1);
	// Buffer disagreement is a fault even at the right address.
	auto r4 = command_record(0, 0x10010400, 873);
	c.push_record(0, 873, 1793, true, &r4);
	check(c.pop_command(1, 0x10010400, fifo_walk).command == state::mismatch && c.snapshot().faults == 2);
	// A forced/unqueued frame end carries no command and is a fault once armed.
	check(c.pop_command(0, queue::no_address, fifo_walk).command == state::no_command && c.snapshot().faults == 3);
	// An underflow after alignment is a fault.
	check(c.pop_command(0, 0x10010500, fifo_walk).command == state::mismatch && c.snapshot().faults == 4);
}

PBD_TEST(PbdFrameTags, FramesKeepTheirOrderAndIdentityOnceAligned)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	check(q.pop(0) == queue::invalid && q.snapshot().faults == 0);
	// The first accepted label is deliberately invalid: it aligns a newly
	// created host queue with any savestate-era flip already in the RSX FIFO.
	q.push(0, 769);
	check(q.pop(0) == queue::invalid && q.snapshot().faults == 0);
	// Identical buffer IDs retain distinct ordered frame identities; replay is consumed too.
	const auto live = q.push_record(1, 770, 1689, true);
	const auto replay = q.push_record(1, queue::invalid, 1689, false);
	q.push(1, 771);
	check(live.accepted && live.sequence == 2 && live.boundary == 1689 && live.live && live.context == 770);
	check(replay.accepted && replay.sequence == 3 && replay.boundary == 1689 && !replay.live && replay.context == queue::invalid);
	const auto live_pop = q.pop_record(1);
	const auto replay_pop = q.pop_record(1);
	check(live_pop.accepted && live_pop.sequence == live.sequence && live_pop.boundary == 1689 && live_pop.live && live_pop.context == 770);
	check(replay_pop.accepted && replay_pop.sequence == replay.sequence && replay_pop.boundary == 1689 && !replay_pop.live &&
		  replay_pop.context == queue::invalid);
	check(q.pop(1) == 771);
	check(q.snapshot().produced == 4 && q.snapshot().consumed == 4 && q.snapshot().faults == 0);
	check(q.pop(1) == queue::invalid && q.snapshot().faults == 1);
}

PBD_TEST(PbdFrameTags, ASavestateCommandThatTakesTheFirstLabelFaults)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	q.push(0, 798);
	check(q.pop(0) == queue::invalid && q.pop(0) == queue::invalid && q.snapshot().faults == 1);
	// A reset queue counts from zero and aligns again. If a savestate-era command consumes the sentinel, the corresponding new
	// command has no tag and faults instead of silently shifting the stream.
	q.reset();
	q.push(0, 799);
	check(q.pop(0) == queue::invalid && q.snapshot().faults == 0);
	check(q.pop(0) == queue::invalid && q.snapshot().faults == 1);
}

PBD_TEST(PbdFrameTags, ACommandForAnotherBufferFaults)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	q.push(0, 800);
	check(q.pop(0) == queue::invalid && q.snapshot().faults == 0);
	q.push(0, 801);
	check(q.pop(1) == queue::invalid && q.snapshot().faults == 1);
}

PBD_TEST(PbdFrameTags, AFullQueueRefusesTheNextFrame)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	for (unsigned i = 0; i < 256; i++)
		q.push(i % 2, i);
	q.push(0, 256);
	check(q.snapshot().faults == 1 && q.snapshot().pending == 256);
	for (unsigned i = 0; i < 256; i++)
		check(q.pop(i % 2) == (i ? i : queue::invalid));
}

PBD_TEST(PbdFrameTags, AnUnknownBufferIsRefused)
{
	using queue = pbd::frame_presentation::frame_tag_queue;
	queue q;
	q.push(8, 100);
	check(q.snapshot().faults == 1 && q.snapshot().pending == 0);
}

PBD_TEST(PbdFrameTags, AWaitingPacketResumesAfterTheConsumedArgument)
{
	const auto waiting = rsx::FIFO::resume_at(0x1004, 1, false);
	const auto retry = rsx::FIFO::resume_at(0x1004, 1, true);
	const auto header = rsx::FIFO::resume_at(0x1000, 2, false);
	const auto idle = rsx::FIFO::resume_at(0x100c, 0, false);
	check(waiting.position == 0x1008 && waiting.count == 1);
	check(retry.position == 0x1004 && retry.count == 2);
	check(header.position == retry.position && header.count == retry.count);
	check(idle.position == 0x100c && !idle.count);
}
