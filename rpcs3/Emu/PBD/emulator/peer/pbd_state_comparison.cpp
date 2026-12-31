#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_state_comparison.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "util/sysinfo.hpp"

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>

bool pbd::session_runtime::state_comparison::awaits(s32 tick) const
{
	const auto& confirmation = peer.confirmation;
	if (tick > confirmation.hash_checked)
		return true;
	constexpr s32 reach = static_cast<s32>(std::tuple_size_v<decltype(confirmation.compared_tick)>);
	const u32 at = static_cast<u32>(tick);
	return tick > confirmation.hash_checked - reach && at >= confirmation.segment_first && rows.contains(at) &&
	       confirmation.compared_tick[at % reach] != at + 1;
}

void pbd::session_runtime::state_comparison::record(u32 boundary, s32 confirmed, const std::array<u64, 3>& hashes, bool deferred)
{
	using namespace pbd::confirmed_hash;
	auto& confirmation = peer.confirmation;
	const u32 mask = hash_mask(rows, session, confirmed);
	confirmation.differences.agree(static_cast<u32>(confirmed), mask, rows.tick_at(confirmed).combat, hashes);
	compare_and_record(boundary, static_cast<u32>(confirmed), mask,
		deferred ? arrival::deferred : arrival::immediate, rows.tick_at(confirmed).combat, hashes,
		[&](const comparison& compared)
		{
			if (deferred)
				confirmation.pending_hash_tick[static_cast<u32>(confirmed) % confirmation.pending_hash_tick.size()] = 0;
			confirmation.compared_tick[compared.tick % confirmation.compared_tick.size()] = compared.tick + 1;
			confirmation.differences.checked(compared.tick);
			auto& counts = confirmation.segment_states;
			counts.compared += compared.mask ? 1 : 0;
			if (confirmed > confirmation.hash_checked)
			{
				count_missing(compared.tick);
				confirmation.hash_checked = confirmed;
			}
			else
			{
				// Overtaken by a newer tick's hashes, which counted this one as missing.
				counts.missing -= compared.mask ? 1 : 0;
			}
			if (deferred)
				confirmation.hash_deferred++;
			if (!compared.equal)
			{
				// A report of a tick that is no longer waited for is too old to say anything about the games now.
				if (confirmed <= confirmation.confirmed - longest_wait)
					log_passed(compared);
				else
					confirmation.differences.differ(compared);
				return;
			}
			peer.file.write_line([&]
				{
					return hash_row(compared, confirmation.hash_deferred);
				});
		});
}

void pbd::session_runtime::state_comparison::take_waiting(u32 boundary, s32 through)
{
	const auto& confirmation = peer.confirmation;
	for (s32 tick = confirmation.hash_checked + 1; tick <= through; ++tick)
	{
		const u32 slot = static_cast<u32>(tick) % confirmation.pending_hash_tick.size();
		if (confirmation.pending_hash_tick[slot] == static_cast<u32>(tick) + 1u)
			record(boundary, tick, confirmation.pending_hash[slot], true);
	}
}

bool pbd::session_runtime::state_comparison::decide()
{
	using namespace pbd::confirmed_hash;
	auto& confirmation = peer.confirmation;
	std::array<std::optional<u32>, 3> candidates{};
	const std::optional<comparison> current = confirmation.differences.lasting([this](const comparison& overtaken)
		{
			log_passed(overtaken);
		}, &candidates);
	for (u32 region = 0; region < candidates.size(); ++region)
		if (candidates[region])
			session.combat_history.preserve(region, *candidates[region]);
	if (!current)
		return true;
	// The launcher takes an unequal hash row for the end of the set, so only this difference writes one.
	peer.file.write_line([&]
		{
			return hash_row(*current, confirmation.hash_deferred);
		});
	peer.file.write_line([&]
		{
			return mismatch_row(peer.session, peer.role, *current, utils::get_cpu_brand());
		});
	if (!peer.fault)
		peer.fault = "peer_confirmed_state_mismatch";
	write_mismatch_bundle(session.combat_history, capture_directory, static_cast<s32>(current->tick));
	return false;
}

void pbd::session_runtime::state_comparison::let_pass()
{
	peer.confirmation.differences.clear([this](const pbd::confirmed_hash::comparison& passed)
		{
			log_passed(passed);
		});
}

void pbd::session_runtime::state_comparison::log_passed(const pbd::confirmed_hash::comparison& compared)
{
	peer.file.write_line([&]
		{
			return pbd::confirmed_hash::passing_difference_row(compared);
		});
}

void pbd::session_runtime::state_comparison::stop_waiting()
{
	auto& confirmation = peer.confirmation;
	const s32 given_up = confirmation.confirmed - longest_wait;
	if (given_up <= confirmation.hash_checked)
		return;
	count_missing(static_cast<u32>(given_up) + 1);
	confirmation.hash_checked = given_up;
}

void pbd::session_runtime::state_comparison::count_missing(u32 end)
{
	for (u32 t = static_cast<u32>(peer.confirmation.hash_checked + 1); t < end; ++t)
		peer.confirmation.segment_states.missing += hash_mask(rows, session, t) ? 1 : 0;
}

pbd::session_runtime::peer_state::confirmation_state::state_counts pbd::session_runtime::state_comparison::end_segment(u32 end)
{
	count_missing(end);
	const auto ended = std::exchange(peer.confirmation.segment_states, {});
	peer.confirmation.session_states.compared += ended.compared;
	peer.confirmation.session_states.missing += ended.missing;
	return ended;
}
