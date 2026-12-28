#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_capture.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/Memory/vm.h"
#include "util/asm.hpp"

#include <algorithm>

pbd::session_runtime::checkpoint_pages::~checkpoint_pages()
{
	m_stop.store(true, std::memory_order_release);
	m_generation.fetch_add(1, std::memory_order_acq_rel);
	m_generation.notify_all();
	for (auto& t : m_threads)
		t.join();
}

void pbd::session_runtime::checkpoint_pages::start(std::vector<u32> addresses, u32 helpers)
{
	m_addresses = std::move(addresses);
	share_out(helpers + 1);
	for (u32 k = 1; k <= helpers; k++)
		m_threads.emplace_back([this, k]
			{
				help(m_shares[k]);
			});
}

bool pbd::session_runtime::checkpoint_pages::copy(u8* out) noexcept
{
	const u32 helpers = static_cast<u32>(m_threads.size());
	m_failed.store(false, std::memory_order_release);
	m_done.store(0, std::memory_order_release);
	m_destination.store(out, std::memory_order_release);
	m_generation.fetch_add(1, std::memory_order_acq_rel);
	m_generation.notify_all();
	const bool ok = copy_share(m_shares[0], out);
	pbd::stall_metrics::scope measure_wait("checkpoint_helpers_wait");
	for (u32 spin = 0; m_done.load(std::memory_order_acquire) < helpers; spin++)
	{
		if (spin < 200000)
			_mm_pause();
		else
			std::this_thread::yield();
	}
	return ok && !m_failed.load(std::memory_order_acquire);
}

void pbd::session_runtime::checkpoint_pages::share_out(u32 count)
{
	std::vector<run> runs;
	for (usz i = 0; i < m_addresses.size(); i++)
	{
		if (!runs.empty() && runs.back().address + runs.back().bytes == m_addresses[i])
			runs.back().bytes += 4096;
		else
			runs.push_back({m_addresses[i], i * 4096ull, 4096});
	}
	m_shares.assign(count, {});
	u64 filled = 0;
	for (const auto& r : runs)
	{
		m_shares[std::min<usz>(count - 1, static_cast<usz>(filled * count / bytes()))].push_back(r);
		filled += r.bytes;
	}
}

bool pbd::session_runtime::checkpoint_pages::copy_share(const std::vector<run>& runs, u8* out) noexcept
{
	pbd::stall_metrics::scope measure_copy("checkpoint_shard_copy");
	bool ok = true;
	for (const auto& r : runs)
		ok = vm::try_read_stream(r.address, out + r.offset, r.bytes) && ok;
	return ok;
}

void pbd::session_runtime::checkpoint_pages::help(const std::vector<run>& runs) noexcept
{
	// A helper that sleeps has to be woken by the next copy, and the game waits for it. A correction copies once for every
	// tick it runs again, so a helper first looks for the next copy for about as long as one such tick takes. With an
	// earlier sleep corrections were slower on both computers it was measured on. A player's game has one helper.
	constexpr u32 looks_before_sleep = 60000;

	u32 seen = 0;
	for (;;)
	{
		u32 g = m_generation.load(std::memory_order_acquire);
		for (u32 spin = 0; g == seen && spin < looks_before_sleep && !m_stop.load(std::memory_order_relaxed); spin++)
		{
			_mm_pause();
			g = m_generation.load(std::memory_order_acquire);
		}
		if (g == seen && !m_stop.load(std::memory_order_relaxed))
		{
			m_generation.wait(seen);
			continue;
		}
		if (m_stop.load(std::memory_order_relaxed))
			return;
		seen = g;
		if (!copy_share(runs, m_destination.load(std::memory_order_acquire)))
			m_failed.store(true, std::memory_order_release);
		m_done.fetch_add(1, std::memory_order_acq_rel);
	}
}
