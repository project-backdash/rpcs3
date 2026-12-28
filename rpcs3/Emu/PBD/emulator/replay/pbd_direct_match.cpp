#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match_state.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

using namespace pbd::direct_match_detail;

namespace pbd::direct_match_detail
{
	std::atomic<pbd::direct_match*> active{nullptr};
	std::filesystem::path game_path()
	{
		if (const auto path = pbd::configuration::current().find_native("PBD_REPLAY_V2_GAME"); path && *path)
			return path;
#ifdef PBD_DIAGNOSTIC_BUILD
		if (const auto path = pbd::configuration::current().find_native("PBD_TEST_REPLAY_V2_DIRECT_GAME"); path && *path)
			return path;
#endif
		return {};
	}
} // namespace pbd::direct_match_detail

pbd::direct_match::direct_match() noexcept = default;
pbd::direct_match::~direct_match()
{
	auto* self = this;
	active.compare_exchange_strong(self, nullptr);
}
bool pbd::direct_match::requested() noexcept
{
	try
	{
		const auto* capsule = pbd::configuration::current().find("PBD_SPECTATOR_NATIVE_2");
		const auto* channel = pbd::configuration::current().find("PBD_SPECTATOR_CHANNEL");
		return !game_path().empty() || pbd::replay_standby::requested() ||
		       (capsule && std::string_view(capsule) == "1" && channel && *channel);
	}
	catch (...)
	{
		pbd_replay_log.error("Replay request unreadable; the game runs without it: %s", pbd::current_exception_text());
		return false;
	}
}
u32 pbd::direct_match::captured_rounds() const noexcept
{
	return data ? data->captured_round_mask.load(std::memory_order_acquire) : 0;
}
std::optional<u32> pbd::direct_match::round_frame(u32 round) const noexcept
{
	if (!data || data->external_inputs || !round || round > data->round_starts.size() ||
		!(captured_rounds() & (u32{1} << (round - 1))))
		return std::nullopt;
	return pbd::replay_rewind::recorded_frame(data->round_starts[round - 1], 0, data->first_battle_input);
}
u32 pbd::direct_match::position() const noexcept
{
	return data ? data->logical_position.load(std::memory_order_acquire) : 0;
}
u32 pbd::direct_match::recorded_frame(u32 boundary) const noexcept
{
	return data ? pbd::replay_rewind::recorded_frame(boundary, data->anchor, data->first_battle_input) : 0;
}
u32 pbd::direct_match::recorded_round(u32 boundary) const noexcept
{
	if (!data || data->external_inputs || data->anchor == ~0u || boundary < data->anchor)
		return 0;
	return data->round_at(boundary - data->anchor).round;
}
u32 pbd::direct_match::input_count() const noexcept
{
	return data ? static_cast<u32>(data->inputs.size()) : 0;
}
const std::array<std::string, 2>& pbd::direct_match::player_names() const noexcept
{
	static const std::array<std::string, 2> nobody{};
	return data ? data->player_names : nobody;
}
std::array<u32, 2> pbd::direct_match::player_ranks() const noexcept
{
	return data ? data->player_ranks : std::array<u32, 2>{};
}
std::array<pbd::game_profile::record, 2> pbd::direct_match::player_records() const noexcept
{
	return data ? data->player_records : std::array<pbd::game_profile::record, 2>{};
}
pbd::custom_wire::pair pbd::direct_match::player_looks() const noexcept
{
	return data ? data->player_looks : pbd::custom_wire::pair{};
}
std::optional<pbd::rank_stakes::game_values> pbd::direct_match::rank_screens() const noexcept
{
	return data ? data->rank_screens : std::nullopt;
}
pbd::throw_break::lookahead_setting pbd::direct_match::throw_break_setting(u32 boundary) const noexcept
{
	if (!data || data->external_inputs || data->anchor == ~0u || boundary < data->anchor)
		return {};
	auto value = data->throw_break.at(boundary - data->anchor);
	const auto continuation = data->continuation.load(std::memory_order_acquire);
	if (continuation != pbd::replay_continuation::recorded)
		value.lookahead[continuation == pbd::replay_continuation::take_left ? 0 : 1] = 0;
	return value;
}
std::optional<u16> pbd::direct_match::recorded_word(u32 boundary, u32 port) const noexcept
{
	if (!data || data->external_inputs || data->anchor == ~0u || boundary < data->anchor || port > 1)
		return std::nullopt;
	const usz offset = boundary - data->anchor;
	if (offset < data->inputs.size())
		return data->inputs[offset].words[port];
	// Past the file's end a taken game goes on, and its recorded side stands still (sample).
	if (data->continuation.load(std::memory_order_acquire) != pbd::replay_continuation::recorded)
		return u16{0};
	return std::nullopt;
}
bool pbd::direct_match::throw_break_recorded() const noexcept
{
	return data && data->throw_break.any();
}
bool pbd::direct_match::follows_recording() const noexcept
{
	return !data || data->continuation.load(std::memory_order_acquire) == pbd::replay_continuation::recorded;
}
bool pbd::direct_match::begun() const noexcept
{
	return data && data->redirected;
}
bool pbd::direct_match::owns_game() const noexcept
{
	return data && !(data->external_inputs && data->redirected);
}
pbd::replay_cursor pbd::direct_match::capture_cursor() const noexcept
{
	const auto* owner = get_current_cpu_thread<ppu_thread>();
	if (!data || !data->redirected || data->failed || data->anchor == ~0u || !owner || owner->id != pbd::supported_game::main_ppu_id)
		return {};
	const auto& s = *data;
	return {s.generation, s.anchor, s.logical_position.load(std::memory_order_acquire),
		s.continuation.load(std::memory_order_acquire), true, s.battle_seen};
}
bool pbd::direct_match::can_restore_cursor(const pbd::replay_cursor& cursor) const noexcept
{
	const auto* owner = get_current_cpu_thread<ppu_thread>();
	return data && data->redirected && !data->failed && owner && owner->id == pbd::supported_game::main_ppu_id &&
	       cursor.valid && cursor.generation == data->generation &&
	       cursor.generation == static_cast<u64>(Emu.GetEmulationIdentifier()) && cursor.anchor != ~0u &&
	       static_cast<u8>(cursor.continuation) <= 2 &&
	       (cursor.continuation != pbd::replay_continuation::recorded || cursor.position <= data->inputs.size());
}
bool pbd::direct_match::restore_cursor(const pbd::replay_cursor& cursor) noexcept
{
	if (!can_restore_cursor(cursor))
		return false;
	auto& s = *data;
	s.anchor = cursor.anchor;
	s.logical_position.store(cursor.position, std::memory_order_release);
	s.continuation.store(cursor.continuation, std::memory_order_release);
	s.battle_seen = cursor.battle_seen;
	return true;
}
bool pbd::direct_match::set_continuation(u64 generation, pbd::replay_continuation continuation) noexcept
{
	if (!data || generation != data->generation || static_cast<u8>(continuation) > 2)
		return false;
	if (continuation == pbd::replay_continuation::recorded &&
		data->continuation.load(std::memory_order_acquire) != continuation)
		return false;
	data->continuation.store(continuation, std::memory_order_release);
	return true;
}
