#include "stdafx.h"
#include "pbd_live_replay.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_anchor_dump.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/emulator/replay/pbd_replay_capsule_start.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Utilities/File.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <vector>
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/replay/pbd_replay_journal.h"

LOG_CHANNEL(pbd_record_log, "PBD_REPLAY_RECORD");

namespace
{
	using json = pbd::set_channel::json_value;
	std::atomic<pbd_live_replay*> active{nullptr};
	// Identifies the supported release in every recorded game_start (gameExecutableSha256). Replays recorded by earlier
	// versions carry the same value, so it never changes.
	constexpr const char* supported_executable_digest = "b56e25e9210ed3c4fc19f3dfae686b7246aef386cdd4f88c80e0b89141ff887d";
} // namespace

#include "pbd_live_replay_capture.h"

#include "pbd_live_replay_state.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

pbd_live_replay::pbd_live_replay() noexcept = default;
void pbd_live_replay::drain() const noexcept
{
	if (data)
		data->journal.drain();
}
bool pbd_live_replay::enabled() const noexcept
{
	// A failed observer must leave the confirmed-prefix path before it can turn journal refusal into session failure.
	return data && !data->failed.load(std::memory_order_acquire) && !data->closed.load(std::memory_order_acquire) && data->journal.healthy();
}
std::shared_ptr<const std::string> pbd_live_replay::game_start_record(u64 generation) const noexcept
{
	try
	{
		if (!data || data->generation != generation || data->checkpoint_source)
			return {};
		std::lock_guard lock(data->mutex);
		if (data->failed || data->closed)
			return {};
		return data->read_start_record;
	}
	catch (...)
	{
		return {};
	}
}
void pbd_live_replay::record_throw_break(throw_break_source source) noexcept
{
	try
	{
		if (!data)
			return;
		std::lock_guard lock(data->mutex);
		data->throw_break = std::move(source);
	}
	catch (...)
	{
		// A failed lock leaves the previous binding intact; optional recording must not interrupt play.
	}
}
void pbd_live_replay::record_player_names(names_source source) noexcept
{
	try
	{
		if (!data)
			return;
		std::lock_guard lock(data->mutex);
		data->names = std::move(source);
	}
	catch (...)
	{
		// A failed lock leaves the previous binding intact; optional recording must not interrupt play.
	}
}
void pbd_live_replay::record_player_stats(records_source source) noexcept
{
	try
	{
		if (!data)
			return;
		std::lock_guard lock(data->mutex);
		data->records = std::move(source);
	}
	catch (...)
	{
		// A failed lock leaves the previous binding intact; optional recording must not interrupt play.
	}
}
void pbd_live_replay::record_custom_looks(looks_source source) noexcept
{
	try
	{
		if (!data)
			return;
		std::lock_guard lock(data->mutex);
		data->looks = std::move(source);
	}
	catch (...)
	{
		// A failed lock leaves the previous binding intact; optional recording must not interrupt play.
	}
}
pbd_live_replay::~pbd_live_replay()
{
	auto* self = this;
	active.compare_exchange_strong(self, nullptr);
	close_incomplete("runtime_closed");
}
void pbd_live_replay::close_incomplete(const char* reason) noexcept
{
	if (!data)
		return;
	try
	{
		std::lock_guard lock(data->mutex);
		data->closed = true;
		data->abandon_game(reason);
	}
	catch (...)
	{
		data->failed = true;
	}
}
void pbd_live_replay::abandon_game(const char* reason) noexcept
{
	if (!data)
		return;
	try
	{
		std::lock_guard lock(data->mutex);
		data->abandon_game(reason);
	}
	catch (...)
	{
		data->failed = true;
	}
}
bool pbd_live_replay::requested() noexcept
{
#ifdef _WIN32
	const auto text = pbd::configuration::current().find_wide("PBD_REPLAY_V2_RECORD");
	return text && std::wstring_view(text) == L"1";
#else
	const auto text = pbd::configuration::current().find("PBD_REPLAY_V2_RECORD");
	return text && std::string_view(text) == "1";
#endif
}
bool pbd_live_replay::configure(u64 generation, const std::filesystem::path& run, bool session, bool lifecycle,
	bool playback_or_practice, u32 seed, std::array<player, 2> players, bool checkpoint_source) noexcept
{
	if (!requested())
		return true;
	try
	{
		if (data || !session || !lifecycle || playback_or_practice || !seed || !run.is_absolute() ||
			Emu.GetTitleID() != pbd::supported_game::title_id || Emu.GetExecutableHash() != pbd::supported_game::executable_hash)
			return false;
		for (const auto& value : players)
			if (value.id.empty() || value.id.size() > 128 || value.name.empty() || value.name.size() > 128 ||
				!pbd::set_channel::detail::valid_utf8(value.id) || !pbd::set_channel::detail::valid_utf8(value.name))
				return false;
		auto s = std::make_unique<state>();
		s->generation = generation;
		s->seed = seed;
		s->players = std::move(players);
		s->checkpoint_source = checkpoint_source;
		s->directory = run / "replay-v2-live";
		s->journal.start();
		if (!std::filesystem::create_directory(s->directory))
			return false;
		auto* empty = static_cast<pbd_live_replay*>(nullptr);
		data = std::move(s);
		if (!active.compare_exchange_strong(empty, this))
		{
			data.reset();
			return false;
		}
		return true;
	}
	catch (...)
	{
		data.reset();
		return false;
	}
}
bool pbd_live_replay::function_event(ppu_thread& owner, u32 address) noexcept
{
	auto* recorder = active.load(std::memory_order_acquire);
	if (!recorder || !recorder->data || owner.id != pbd::supported_game::main_ppu_id)
		return true;
	auto& s = *recorder->data;
	try
	{
		if (s.generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || pbd::fn_hook::current_pass.load())
			return true;
		std::lock_guard lock(s.mutex);
		if (s.closed)
			return true;
		if (s.failed || !s.journal.healthy())
			return false;
		if (address == 0x5a554)
		{
			bool read = true;
			s.style_producer = json::object({{"generatorContext", generators(owner, read)},
				{"nativeOrdinal", number(pbd::game_address::round_ordinal, read)}, {"nativeReplayFlag", number(pbd::game_address::replay_mode_flag, read)},
				{"leftRow", number(pbd::game_address::selected_rows[0], read)}, {"rightRow", number(pbd::game_address::selected_rows[1], read)}});
			s.style_producer_boundary = pbd::fn_hook::current_tick.load();
			if (!read)
			{
				// A game start without this sample is refused, so only the coming game goes unrecorded.
				s.style_producer = {};
				return false;
			}
		}
		if (address == 0x159f0 && (owner.gpr[3] == 2 || owner.gpr[3] == 8))
			if (!s.start(owner, static_cast<u32>(owner.gpr[3])))
			{
				// This game has no recording and no start for watchers; the next game start is captured afresh.
				s.abandon_game("game_start_refused");
				pbd_record_log.warning("Game-start capture refused at 0x%x; this game is not recorded, gameplay continues.", address);
				return false;
			}
		if (address == 0x159f0 && owner.gpr[3] == 2)
			pbd::anchor_dump::write(s.game, "live");
		if (address == 0x159f0 && (owner.gpr[3] == 4 || owner.gpr[3] == 5 || owner.gpr[3] == 6))
			if (!s.capture_round(owner, static_cast<u32>(owner.gpr[3])))
			{
				s.failed = true;
				return false;
			}
		return true;
	}
	catch (...)
	{
		s.failed = true;
		return false;
	}
}
void pbd_live_replay::observe_boundary(u32 boundary, u32 scene) noexcept
{
	if (!data)
		return;
	auto& s = *data;
	try
	{
		std::lock_guard lock(s.mutex);
		if (!s.journal || s.failed || boundary <= s.anchor || s.end_boundary != ~0u)
			return;
		if (scene == 16 || scene == 17)
			s.battle_seen = true;
		else if (s.battle_seen)
		{
			// Preserve results at the actual owner boundary, not when a delayed confirmed prefix catches up.
			bool read = true;
			auto left = bytes(pbd::game_address::actor(0) + pbd::game_address::actor_result, 4, read), right = bytes(pbd::game_address::actor(1) + pbd::game_address::actor_result, 4, read);
			if (!read)
			{
				s.failed = true;
				return;
			}
			s.end_boundary = boundary;
			s.end = json::object({{"type", json::string("game_end")}, {"game", json::number(s.game)},
				{"boundary", json::number(boundary)}, {"scoreLeftHex", std::move(left)},
				{"scoreRightHex", std::move(right)}, {"resultQualified", json::boolean(false)}});
		}
	}
	catch (...)
	{
		s.failed = true;
	}
}
bool pbd_live_replay::confirmed(u32 boundary, u32 segment, u32 counter, std::array<u16, 2> input,
	u32 scene, bool executed, const pbd::lobby_set::sync_facts& sync) noexcept
{
	if (!data)
		return true;
	auto& s = *data;
	try
	{
		std::lock_guard lock(s.mutex);
		if (s.failed || !s.journal.healthy())
			return false;
		if (!s.journal || boundary < s.next)
			return true;
		if (boundary > s.next)
			return false;
		++s.next;
		if (boundary == s.end_boundary)
		{
			if (!s.append(std::move(s.end), true))
				return false;
			s.journal.close();
			return true;
		}
		if (!executed)
			return s.append(json::object({{"type", json::string("alignment_gap")},
				{"boundary", json::number(boundary)}, {"sourceSegment", json::number(segment)}}));
		if (scene != 8 && scene != 16 && scene != 17)
			return false; // No character-select input in a game recording.
		if (!sync.verified || sync.boundary != boundary || sync.segment != segment || sync.scene != scene ||
			((scene == 16 || scene == 17) && sync.mask != 7))
			return false;
		const auto encoded = pbd::lobby_set::sync_record(sync);
		const std::vector<u8> facts(encoded.begin(), encoded.end());
		// Persistence runs on the journal writer; this callback only queues the captured immutable record.
		return s.append(json::object({{"type", json::string("input")}, {"boundary", json::number(boundary)},
			{"sourceSegment", json::number(segment)}, {"counter", json::number(counter)},
			{"leftDigital", json::number(input[0])}, {"rightDigital", json::number(input[1])},
			{"syncFacts", json::string(pbd::lobby_set::base64url(facts))}}));
	}
	catch (...)
	{
		s.failed = true;
		return false;
	}
}
