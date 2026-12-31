#pragma once

#include <atomic>

namespace spu_block
{
	// The compilation context spans any register allocation retry. A duplicate can stop waiting
	// when the original entry was published or the last attempt returned without one.
	struct translation
	{
		std::atomic<bool> finished{false};

		void finish()
		{
			finished.store(true);
			finished.notify_all();
		}

		struct failure
		{
			translation* pending = nullptr;
			~failure()
			{
				if (pending)
					pending->finish();
			}
		};
	};

	constexpr unsigned int segment_size(unsigned int store, unsigned int offset, unsigned int size)
	{
		if (!offset && size == store)
			return store;
		const unsigned int remaining = store - offset % store;
		return size % store < remaining ? size % store : remaining;
	}

	// Only sample these fields while all the SPUs are suspended.
	struct save_status
	{
		unsigned int id;
		unsigned int pc;
		bool unsavable;
		bool in_function;

		template <typename Thread>
		static save_status capture(const Thread& thread)
		{
			return {thread.id, thread.pc, thread.unsavable, thread.current_func != nullptr};
		}
	};

	// check_state can acknowledge suspension and stay there until the save finishes.
	template <typename Thread>
	bool check_state(Thread& thread, bool registers_stored)
	{
		if (registers_stored)
			thread.unsavable = false;

		return thread.check_state();
	}

	// A duplicate waits on the entry point, independently of dispatcher allocation.
	template <typename Entry, typename Function, typename Rebuild>
	bool install(Entry& entry, Function fn, Rebuild rebuild)
	{
		entry.compiled = fn;
		const bool ready = rebuild();
		entry.compiled.notify_all();
		return ready;
	}
}
