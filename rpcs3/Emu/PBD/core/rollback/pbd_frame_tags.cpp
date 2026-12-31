#include "Emu/PBD/core/rollback/pbd_frame_tags.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::frame_presentation
{
	counter_select_result counter_epoch_selector::observe(std::uint64_t context)
	{
		if (context == ~std::uint64_t{0})
			return counter_select_result::wait;
		const auto segment = static_cast<std::uint32_t>(context >> 32);
		const auto counter = static_cast<std::uint32_t>(context);
		if (segment < requested_segment)
			return counter_select_result::wait;
		if (segment > requested_segment)
			return counter_select_result::reject_segment;
		if (counter == requested_counter)
		{
			epoch_seen = true;
			return counter_select_result::select;
		}
		if (!epoch_seen)
		{
			// A barrier can publish the new segment one boundary before the input counter resets; high values still
			// belong to the previous epoch.
			if (counter < requested_counter)
			{
				epoch_seen = true;
				last_counter = counter;
			}
			return counter_select_result::wait;
		}
		// The counter restarts at phase changes (round transitions): once the first epoch has ended
		// without the requested value, a later equal value names a different logical tick.
		if (counter < last_counter)
			return counter_select_result::reject_epoch_ended;
		last_counter = counter;
		return counter < requested_counter ? counter_select_result::wait : counter_select_result::reject_counter;
	}

	const char* command_state_name(command_state state) noexcept
	{
		switch (state)
		{
		case command_state::pending: return "pending";
		case command_state::exact: return "exact";
		case command_state::via_chain: return "via_chain";
		case command_state::mismatch: return "mismatch";
		case command_state::no_command: return "no_command";
		}
		return "unknown";
	}

	void frame_tag_queue::note_unaligned() noexcept
	{
		if (++unaligned == max_unaligned + 1)
			faults++;
	}

	// A missing registration makes a later reuse of the same command address ambiguous until reset.
	void frame_tag_queue::disable() noexcept
	{
		++faults;
		disabled = true;
		aligned = false;
		pending.clear();
	}

	bool frame_tag_queue::bind_generation(const record& tag, std::uint32_t address, bool jumped) noexcept
	{
		if (try_optional([&]
			{
				executed[address] = tag.fifo_generation;
				if (jumped)
				{
					// A segment switch moves the write to the command's actual address.
					if (auto found = written.find(tag.entry_current); found != written.end() && !--found->second)
						written.erase(found);
					written[address]++;
				}
			}))
			return true;
		disable();
		return false;
	}

	frame_tag_queue::record frame_tag_queue::push_record(std::uint32_t buffer, std::uint64_t context, std::uint32_t boundary, bool live,
		const record* identity) noexcept
	{
		std::lock_guard lock(mutex);
		if (disabled)
			return {buffer};
		record result{buffer, boundary, context, ++produced, live, false};
		if (identity)
		{
			const auto sequence = result.sequence;
			result = *identity;
			result.buffer = buffer;
			result.boundary = boundary;
			result.context = context;
			result.sequence = sequence;
			result.live = live;
		}
		if (buffer > 7 || pending.size() >= 256)
		{
			faults++;
			return result;
		}
		if (result.entry_current != no_address)
		{
			// Writing where an unconsumed command still lies would silently
			// replace the command a pending record is waiting for.
			for (const auto& other : pending)
				if (other.entry_current == result.entry_current)
				{
					overwrites++;
					faults++;
					break;
				}
		}
		else if (!armed)
		{
			// Legacy path (no address): a savestate may resume with an older
			// flip command in the FIFO; the first pair is an alignment sentinel.
			result.context = invalid;
			result.live = false;
		}
		result.accepted = true;
		if (!try_optional([&]
			{
				if (result.entry_current != no_address)
					written[result.entry_current]++;
				pending.push_back(result);
			}))
		{
			disable();
			return {buffer};
		}
		armed = true;
		return result;
	}

	frame_tag_queue::record frame_tag_queue::pop_record(std::uint32_t buffer)
	{
		std::lock_guard lock(mutex);
		if (pending.empty())
		{
			if (armed)
				faults++;
			return {buffer};
		}
		const auto tag = pending.front();
		pending.pop_front();
		consumed++;
		if (tag.buffer != buffer)
		{
			faults++;
			auto failed = tag;
			failed.buffer = buffer;
			failed.context = invalid;
			failed.live = false;
			return failed;
		}
		return tag;
	}

	void frame_tag_queue::fault() noexcept
	{
		std::lock_guard lock(mutex);
		faults++;
	}

	frame_tag_queue::counters frame_tag_queue::snapshot()
	{
		std::lock_guard lock(mutex);
		return {produced, consumed, faults, pending.size(), unaligned, overwrites, aligned};
	}

	void frame_tag_queue::reset()
	{
		std::lock_guard lock(mutex);
		pending.clear();
		written.clear();
		executed.clear();
		armed = aligned = disabled = false;
		produced = consumed = faults = unaligned = overwrites = 0;
	}
} // namespace pbd::frame_presentation
