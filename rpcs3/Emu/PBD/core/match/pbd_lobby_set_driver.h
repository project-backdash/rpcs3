#pragma once

#include "Emu/PBD/core/match/pbd_lobby_set_model.h"
#include "Emu/PBD/core/session/pbd_session_health.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::lobby_set
{
	struct rejected_observation
	{
		pbd::match_recording::observation phase;
		context picks;
		pbd::match_recording::refusal reason;
	};
	class driver
	{
		struct sample
		{
			pbd::match_recording::observation phase;
			context picks;
		};
		// The confirmed updates that no confirmed_inputs event holds yet. Each list has one record per update.
		struct confirmed_inputs
		{
			std::vector<std::uint8_t> own, both, applied; // this side's pad, both pads, and the pads the game ran with
			std::vector<std::uint8_t> facts;
			std::size_t count = 0;

			void add(const input_records& words, bool customs, std::size_t own_side, const sync_facts& shown);
			void clear();
		};
		channel& output;
		pbd::match_recording::lifecycle lifecycle;
		std::map<u32, sample> pending;
		confirmed_inputs unsent;
		clean_start clean;
		u32 next = 0, frame = 0, chunk_first = 0, game_origin = 0;
		std::optional<sealed_game_result> sealed;
		std::optional<rejected_observation> rejected;
		bool started = false, begun = false, failed = false, stream_enabled = true;
		// This game's spectator stream has ended: something it needs is missing. The next game starts a new one.
		bool stream_lost = false;
		// In-game selection: the stage and rows this game applied, read where its game_started is written.
		std::optional<context> observed;
		score games;
		std::function<std::string(const std::vector<std::uint8_t>&)> digest;
		std::function<std::shared_ptr<const std::string>()> read_start_record;
		std::string start_emulator;
		std::function<std::optional<pbd::fight_timing::result>(u32, u32)> read_performance;
		std::function<void(const char*)> start_record_lost; // told why a recorded start could not be sent
		std::function<void(const char*)> stream_ended;      // told why a game's spectator stream ended, once
		std::uint64_t rematch_epoch = 0;
		std::optional<pbd::rematch::load> current_load;
		// The values the stock Ranked screens are written with in this game, recorded in its start, and
		// those given for the next game, which it takes as it begins.
		std::optional<pbd::rank_stakes::game_values> rank_values, next_rank_values;

		bool event(std::string_view type, json_value value);
		// A fixed set reports its agreed picks; an in-game set reports what this game applied (game_started and game_result).
		json_value picks() const;
		std::optional<pbd::rematch::sealed_state> state_at(u32 end_frame) const;
		// The policy a watcher's game runs with.
		json_value input_policy() const;
		// Where this game starts for a watcher. `round` is the native round call the players' games made, once it was read.
		json_value start_payload(const context* round = nullptr) const;
		bool prepare_stream();
		// Ends this game's spectator stream where it is: no further confirmed inputs, so what was sent has no gap. The match
		// goes on.
		void end_stream(const char* why);
		// `count` of the unsent updates from the one at `first` on.
		json_value inputs_payload(std::size_t first, std::size_t count) const;
		void flush();
		// The start this game recorded of itself, or nothing where it is not the start of exactly this game.
		std::optional<json_value> own_start_record(u32 observed_boundary) const;
		// The record is an addition: a game without one is played and spectated from its first game as usual.
		void append_start_record(json_value& payload, u32 observed_boundary);

		bool start_game(const sample& value);

		json_value result_payload(const pbd::match_recording::event& row, const pbd::rematch::sealed_state& rematch_state) const;
		bool finish_game(const pbd::match_recording::event& row);
		// The sealed game as the PLAYER DATA bar counts it once a command confirms it; none after a draw.
		std::optional<decided_game> decided() const;

		bool consume(const sample& value);

	public:
		driver(channel& target, std::function<std::string(const std::vector<std::uint8_t>&)> hash,
			std::function<std::shared_ptr<const std::string>()> start_record = {}, std::string source_emulator = {},
			std::function<std::optional<pbd::fight_timing::result>(u32, u32)> performance = {}, std::function<void(const char*)> record_lost = {},
			std::function<void(const char*)> stream_end = {});
		bool healthy() const
		{
			return !failed && output.healthy();
		}
		bool active() const
		{
			return begun && healthy() && lifecycle.active();
		}
		bool complete() const
		{
			return lifecycle.complete();
		}
		bool round_closed() const
		{
			return lifecycle.round_closed();
		}
		std::optional<pbd::rematch::sealed_state> rematch_state() const;
		bool may_be_decided() const
		{
			return lifecycle.may_be_decided();
		}
		pbd::match_recording::refusal result_refusal() const
		{
			return lifecycle.refused();
		}
		std::optional<rejected_observation> last_refusal() const
		{
			return rejected;
		}
		std::optional<pbd::session_health::progress> confirmed_progress() const;
		std::optional<sealed_game_result> sealed_game() const;
		bool refuse(std::string_view code, std::string_view detail);
		bool begin(u32 origin, u32 counter, clean_start identity);
		bool record(pbd::match_recording::observation phase, context applied);
		template <typename Executed, typename Pad, typename Facts>
		bool publish_through(u32 through, Executed executed, Pad pad, Facts facts)
		{
			if (!active())
				return healthy();
			for (; next < through; ++next)
			{
				auto found = pending.find(next);
				if (found == pending.end())
				{
					if (executed(next))
						return refuse("confirmed_phase_missing", "A confirmed update has no verified native observation.");
					continue;
				}
				const auto value = found->second;
				pending.erase(found);
				if (!consume(value))
					return false;
				if (complete())
					return true;
				const auto& m = output.identity();
				// A set that never publishes gathers nothing. One that does keeps gathering with no watcher there yet.
				if (m.publish_confirmed_inputs)
				{
					// Only a watcher misses what could not be read here. Whether the two games still agree is for their own
					// comparison of states to say (emulator/peer/pbd_state_comparison.h).
					const auto words = pad(next);
					if (!words.verified)
						end_stream("an update's inputs could not be read back");
					const auto shown = facts(next);
					if (!shown.verified || shown.boundary != next || !possible(shown))
						end_stream("an update's state could not be read");
					const bool customs = in_game(m) && (m.left.custom_fields || m.right.custom_fields);
					if (!stream_lost)
						unsent.add(words, customs, m.local_side == side::left ? 0u : 1u, shown);
				}
				++frame;
				if (!started && frame > presentation_limit(m))
					end_stream("the time before the fight ran past what the stream holds");
				if ((started || clean.publish_from_start) && unsent.count >= confirmed_chunk_frames)
					flush();
			}
			// The natural scene exit is the exclusive end. It does not contain a new match input record.
			const auto end = pending.find(through);
			if (end != pending.end() && end->second.phase.native_phase == pbd::match_recording::phase::match_end)
			{
				const auto value = end->second;
				pending.erase(end);
				return consume(value);
			}
			return true;
		}
		// The values the stock Ranked screens write in the next game this driver begins (none without them): given before its
		// begin, continue_game or next_set, so its game_preparing, its game_started and its fight all have the same values.
		void rank_screens(std::optional<pbd::rank_stakes::game_values> values);
		// The throw break rule from the next start record on, once the session applies the agreed delay.
		void throw_break(const pbd::throw_break::lookahead_setting& value);
		bool apply_stream_status(const command& value);
		// A deliberate quit gives up this player's seat. Only a healthy set writes it, so a refused contract or failed
		// channel never becomes a forfeit.
		bool leave_seat(std::string_view cause);
		// The player left while waiting for the other PC to load; the lobby ends the set with no result, never a
		// forfeit.
		bool leave_peer_wait();
		bool continue_game(const command& value, u32 origin, u32 counter);
		// Join Battle against the same opponent: the next set starts in the same session with the same seed, options
		// and delay.
		bool next_set(const command& value, u32 origin, u32 counter);

	private:
		// The next game's presentation starts at the previous game's natural end, which the stock flow loads from (natural_vs).
		bool begin_natural(u32 game, u32 origin, u32 counter, std::string_view refusal);
	};
} // namespace pbd::lobby_set
