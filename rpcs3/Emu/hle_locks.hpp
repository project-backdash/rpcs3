#pragma once

#include "util/atomic.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct hle_locks_t
{
	hle_locks_t();
	const bool record_calls;
	atomic_t<s64> lock_val{0};
	// PBD: the calls that hold the lock, by thread. Each thread notes its own: the thread that saves must not read the name
	// from a PPU thread that runs.
	std::mutex calls_mutex;
	struct call_names
	{
		struct stack
		{
			std::vector<std::string> names;
			usz unnamed = 0;
		};
		std::map<std::thread::id, stack> threads;
		void push(std::string (*describe)()) noexcept;
		void pop();
	};
	call_names calls;
	std::string open_calls();

	enum states : s64
	{
		waiting_for_evaluation = -1,
		finalized = -2,
	};

	[[noreturn]] void lock();
	bool try_lock();
	void unlock();
	bool try_finalize(std::function<bool()> test);

	template <typename Counter, typename Test>
	static bool finalize(Counter& value, Test test)
	{
		if (!test() || !value.compare_and_swap_test(0, waiting_for_evaluation))
			return false;

		// A guest call may already be waiting for evaluation on either outcome.
		const bool accepted = test();
		ensure(value.compare_and_swap_test(waiting_for_evaluation, accepted ? finalized : 0));
		value.notify_all();
		return accepted;
	}
};
