#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_freeze_records.h"
#include "Emu/System.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/Cell/lv2/sys_cond.h"
#include "Emu/Cell/lv2/sys_lwmutex.h"
#include "Emu/Cell/lv2/sys_lwcond.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_event_flag.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"
#include "Emu/PBD/core/session/pbd_freeze_lock.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"
#include "Emu/PBD/core/session/pbd_requested_snapshot.h"
#include <array>
#include <chrono>
#include <optional>
#include <span>
#include <thread>

namespace pbd::freeze_probe
{
	namespace
	{
		// One guest thread, and what it waits for.
		struct thread_row
		{
			u32 id = 0, object = 0, owner = 0;
			const char* kind = "unavailable";
			outside_ppu registers;
			std::shared_ptr<pbd::requested_snapshot<ppu_snapshot>> snapshot;
			u32 joiner = 0;
			bool requested = false;
		};

		// A fixed diagnostic-only budget, independent of how many owners are stuck.
		// Slots outlive removed threads; no retained thread can join on this reader.
		void take_registers(std::span<thread_row> rows)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
			for (;;)
			{
				bool missing = false;
				for (auto& row : rows)
				{
					if (row.registers.available || !row.requested)
						continue;
					if (const auto value = row.snapshot->take())
						row.registers = read_ppu_snapshot(*value);
					else
						missing = true;
				}
				if (!missing || std::chrono::steady_clock::now() >= deadline)
					break;
				std::this_thread::yield();
			}
		}

		// Join registration already publishes the joining PPU ID atomically on the target thread.
		// This captures that dependency without adding any publication to the join path.
		void note_joins(std::span<thread_row> rows)
		{
			for (const auto& target : rows)
			{
				if (target.joiner < static_cast<u32>(ppu_join_status::max))
					continue;
				for (auto& row : rows)
					if (row.id == target.joiner && !row.object)
					{
						row.kind = "ppu_join";
						row.object = target.id;
					}
			}
		}
	} // namespace

	std::string thread_records()
	{
		std::array<thread_row, 256> rows{};
		u32 count = 0, missed_locks = 0;
		bool truncated = false;
		{
			auto registry = try_reader(id_manager::g_mutex);
			if (!registry)
				return std::string("PPU census ") + lock_busy;
			if (Emu.IsStopped())
				return "PPU census unavailable: stopped\n";
			idm::select<named_thread<ppu_thread>>([&](u32 id, named_thread<ppu_thread>& thread)
				{
					if (count == rows.size())
					{
						truncated = true;
						return;
					}
					auto& row = rows[count++];
					row.id = id;
					// Request under registry lifetime protection; retain only the independent value slot.
				    // Retaining the thread itself could destroy and join it on this reader.
					row.registers.state_flags = static_cast<u32>(thread.state.load());
					row.snapshot = thread.pbd_freeze_snapshot;
					row.snapshot->take(); // Discard a response to an earlier timed-out census.
					row.requested = request_registers(id, *row.snapshot);
					if (row.requested)
						thread.add_remove_flags(cpu_flag::pending, {});
					row.joiner = static_cast<u32>(thread.joiner.load());
				},
				idm::unlocked);

			// Only numeric object/owner edges are copied while locked. The queues' own locks protect traversal,
			// and the registry reader keeps every queued thread alive. Registers are never read through a queue.
			const auto walk = [&](ppu_thread* waiter, u32 object, const char* kind, u32 owner)
			{
				u32 links = 0;
				for (; waiter && links < 256; ++links, waiter = atomic_storage<ppu_thread*>::load(waiter->next_cpu))
					for (u32 i = 0; i < count; ++i)
						if (rows[i].id == waiter->id)
						{
							rows[i].object = object;
							rows[i].kind = kind;
							rows[i].owner = owner;
							break;
						}
				truncated |= waiter != nullptr;
			};
			const auto scan = [&]<typename T>(const char* kind, auto get_queue)
			{
				idm::select<lv2_obj, T>([&](u32 id, T& object)
					{
						auto lock = try_reader(object.mutex);
						if (!lock)
						{
							++missed_locks;
							return;
						}
						walk(get_queue(object), id, kind, 0);
					},
					idm::unlocked);
			};
			scan.template operator()<lv2_sema>("semaphore", [](lv2_sema& o)
				{
					return o.sq;
				});
			scan.template operator()<lv2_event_flag>("event_flag", [](lv2_event_flag& o)
				{
					return o.sq;
				});
			scan.template operator()<lv2_event_queue>("event_queue", [](lv2_event_queue& o)
				{
					return o.pq;
				});
			scan.template operator()<lv2_lwmutex>("lwmutex", [](lv2_lwmutex& o)
				{
					return o.lv2_control.load().sq;
				});
			scan.template operator()<lv2_lwcond>("lwcond", [](lv2_lwcond& o)
				{
					return o.sq;
				});
			idm::select<lv2_obj, lv2_mutex>([&](u32 id, lv2_mutex& object)
				{
					auto lock = try_reader(object.mutex);
					if (!lock)
					{
						++missed_locks;
						return;
					}
					const auto control = object.control.load();
					walk(control.sq, id, "mutex", control.owner);
				},
				idm::unlocked);
			idm::select<lv2_obj, lv2_cond>([&](u32 id, lv2_cond& object)
				{
					auto lock = try_reader(object.mutex->mutex);
					if (!lock)
					{
						++missed_locks;
						return;
					}
					walk(object.sq, id, "condition", object.mtx_id);
				},
				idm::unlocked);
		}
		const std::span seen(rows.data(), count);
		take_registers(seen);
		note_joins(seen);
		std::string text =
			fmt::format("PPU census count %u truncated %u object_locks_unavailable %u register_source owner_published consistency completed_snapshot\n", count,
				u32{truncated}, missed_locks);
		if (missed_locks)
			text += std::string("PPU object queues ") + lock_busy;
		for (u32 i = 0; i < count; ++i)
		{
			const auto& row = rows[i];
			// Formatting uses copied values after releasing the registry.
			text += outside_thread_text(row.id, row.id == supported_game::main_ppu_id, row.registers,
				row.kind, row.object, row.owner);
		}
		return text;
	}

	// These adjacent scene words are read only after the freeze trigger, without a per-frame memory probe.
	std::string scene_records()
	{
		std::array<u8, 8> words{};
		const auto read = vm::try_read_nonblocking(pbd::supported_game::scene_address, words.data(), u32{words.size()});
		if (read == vm::read_result::lock_busy)
			return std::string("scene/subscene ") + lock_busy;
		if (read != vm::read_result::ok)
			return "scene unavailable subscene unavailable\n";
		return fmt::format("scene %u subscene %u source freeze_guest_read\n",
			be32(words.data()), be32(words.data() + 4));
	}

	// A busy registry or guest object is marked unavailable rather than blocking the freeze writer.
	std::string geometry_probe()
	{
		std::string unavailable;
		const auto read = [&]<typename Image>(u32 address, std::optional<Image>& image)
		{
			image.emplace();
			const auto status = vm::try_read_nonblocking(address, image->data(), static_cast<u32>(image->size()));
			if (status == vm::read_result::lock_busy)
				unavailable += "geometry memory 0x" + word(address) + " " + lock_busy;
			if (status != vm::read_result::ok)
				image.reset();
		};
		std::optional<manager_image> manager;
		std::optional<list_image> pending, requests;
		std::optional<draw_image> draw;
		read(manager_address, manager);
		read(pending_address, pending);
		read(request_address, requests);
		read(draw_address, draw);
		std::optional<semaphore_facts> semaphore;
		// This thread is not joined at abort; the id manager's shared lock keeps the semaphore
		// alive while it is walked.
		auto registry = try_reader(id_manager::g_mutex);
		if (!registry)
			unavailable += std::string("geometry registry ") + lock_busy;
		if (const auto id = semaphore_id(manager); registry && id && !Emu.IsStopped())
			if (auto ptr = idm::check_unlocked<lv2_obj, lv2_sema>(*id))
				[&](lv2_sema& sema)
				{
					auto object_lock = try_reader(sema.mutex);
					if (!object_lock)
					{
						unavailable += std::string("geometry semaphore ") + lock_busy;
						return;
					}
					semaphore_facts facts{.value = sema.val.load()};
					const ppu_thread* waiter = sema.sq;
					for (; waiter && facts.waiters < 256; waiter = atomic_storage<ppu_thread*>::load(waiter->next_cpu))
						if (!facts.waiters++)
							facts.first_waiter = waiter->id;
					if (waiter)
						unavailable += "geometry semaphore waiters truncated at 256\n";
					semaphore = facts;
				}(*ptr);
		if (registry)
			registry.unlock();
		return unavailable + geometry_text(manager, pending, requests, semaphore) + draw_text(draw);
	}
} // namespace pbd::freeze_probe
