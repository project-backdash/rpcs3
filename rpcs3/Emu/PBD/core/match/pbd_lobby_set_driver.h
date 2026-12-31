#pragma once

#include "Emu/PBD/core/match/pbd_spectator_chunk.h"
#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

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
		channel& output;
		pbd::match_recording::lifecycle lifecycle;
		static constexpr u32 confirmation_window = 4096;
		std::map<u32, sample> pending;
		// This game's spectator stream: what it has still to send. None once the stream has ended because something it needs is
		// missing; the next game starts a new one.
		std::optional<std::vector<spectator_frame>> unsent;
		clean_start clean;
		u32 next = 0, frame = 0, chunk_first = 0, game_origin = 0;
		u32 segment_base = 0;
		u32 init_frames = 0, vs_load_frames = 0, battle_load_frames = 0;
		void count_load(u32 scene);
		std::optional<sealed_game_result> sealed;
		std::optional<rejected_observation> rejected;
		bool started = false, failed = false, stream_enabled = true;
		// The newest consumed update was inside the battle scene.
		bool in_fight = false;
		// A refusal of a running fight: its contract_error, unwritten until the fight is left, because the lobby closes the game
		// on reading it.
		std::optional<std::pair<std::string, std::string>> held;
		// In-game selection: the stage and rows this game applied, read where its game_started is written.
		std::optional<context> observed;
		score games;
		std::function<std::string(const std::vector<std::uint8_t>&)> digest;
		std::function<std::shared_ptr<const std::string>()> read_start_record;
		std::string start_emulator;
		std::function<std::optional<pbd::fight_timing::result>(u32, u32)> read_performance;
		std::function<void(const char*)> start_record_lost; // told why a recorded start could not be sent
		std::function<void(const char*)> stream_ended;      // told why a game's spectator stream ended, once
		std::optional<pbd::rematch::load> current_load;     // the Rematch load this game started from, if it had one
		// The values the stock Ranked screens are written with in this game, recorded in its start, and
		// those given for the next game, which it takes as it begins.
		std::optional<pbd::rank_stakes::game_values> rank_values, next_rank_values;

		bool event(std::string_view type, json_value value);
		// A fixed set reports its agreed picks; an in-game set reports what this game applied (game_started and game_result).
		json_value picks() const;
		std::optional<pbd::rematch::sealed_state> state_at(u32 end_frame) const;
		// The policy a watcher's game runs with.
		json_value input_policy(bool preparing) const;
		// Where this game starts for a watcher. `round` is the native round call the players' games made, once it was read.
		json_value start_payload(bool preparing, const context* round = nullptr) const;
		bool prepare_stream();
		// Ends this game's spectator stream where it is: no further confirmed inputs, so what was sent has no gap. The match
		// goes on.
		void end_stream(const char* why);
		// Where the stream's work starts, the arguments of every call in it included. A failure ends this game's stream alone,
		// and an ended stream asks for nothing more.
		template <typename Work>
		void stream(Work&& work)
		{
			if (unsent && !pbd::try_optional(work))
				end_stream("its data could not be prepared");
		}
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
		static bool outside_battle(const pbd::match_recording::observation& o)
		{
			using pbd::match_recording::phase;
			return o.phase_verified && (o.native_phase == phase::loading || o.native_phase == phase::vs || o.native_phase == phase::match_end);
		}
		// A refused fight takes nothing more from its confirmed updates except where it leaves the battle scene: false there.
		bool play_out(u32 through);

	public:
		driver(channel& target, std::function<std::string(const std::vector<std::uint8_t>&)> hash,
			std::function<std::shared_ptr<const std::string>()> start_record = {}, std::string source_emulator = {},
			std::function<std::optional<pbd::fight_timing::result>(u32, u32)> performance = {}, std::function<void(const char*)> record_lost = {},
			std::function<void(const char*)> stream_end = {});
		bool healthy() const
		{
			return !failed && !held && output.healthy();
		}
		// The peers can still play the admitted game after its writer gives up or its lifecycle is refused. Keep observing it
		// through the native exit. Publication, sealing, a forfeit and any successor still need a healthy set.
		bool active() const
		{
			return !failed && (lifecycle.active() || held) && output.valid();
		}
		bool can_continue() const
		{
			return healthy() || active();
		}
		bool complete() const
		{
			return lifecycle.complete();
		}
		std::optional<pbd::rematch::sealed_state> rematch_state() const;
		pbd::match_recording::refusal result_refusal() const
		{
			return lifecycle.refused();
		}
		std::optional<rejected_observation> last_refusal() const
		{
			return rejected;
		}
		// The code of a refusal that waits for its fight to be left, or null.
		const char* held_refusal() const
		{
			return held && !failed ? held->first.c_str() : nullptr;
		}
		// Writes a waiting refusal, once: at the fight's exit, or when the session ends before it.
		// False if this call lost the event. The set stays refused either way.
		bool write_refusal();
		std::optional<pbd::session_health::progress> confirmed_progress() const;
		std::optional<sealed_game_result> sealed_game() const;
		bool refuse(std::string_view code, std::string_view detail);
		bool begin(u32 origin, u32 counter, clean_start identity);
		bool record(pbd::match_recording::observation phase, context applied);
		// Whether the game can start at this update. Only such an update's applied settings are used; its pending phase is
		// wanted at every update.
		bool can_start_at(const pbd::match_recording::observation& phase) const;

		// The current observation is already queued. Before running another one, publication
		// must be able to retire at least the oldest outstanding boundary.
		bool needs_confirmation(u32 through) const
		{
			return pending.size() >= confirmation_window && through <= pending.begin()->first && active();
		}

		template <typename Executed, typename Pad, typename Facts>
		bool publish_through(u32 through, Executed executed, Pad pad, Facts facts)
		{
			if (!active())
				return healthy();
			if (held)
				return play_out(through);
			for (; next < through; ++next)
			{
				auto found = pending.find(next);
				if (found == pending.end())
				{
					if (executed(next))
					{
						refuse("confirmed_phase_missing", "A confirmed update has no verified native observation.");
						return !failed && play_out(through);
					}
					continue;
				}
				const auto value = found->second;
				pending.erase(found);
				if (!consume(value))
					return !failed && play_out(through);
				if (complete())
					return true;
				const auto& m = output.identity();
				// A set that never publishes gathers nothing. One that does keeps gathering with no watcher there yet.
				if (m.publish_confirmed_inputs)
					stream([&]
						{
							// Only a watcher misses what could not be read here. Whether the two games still agree is for their own
						    // comparison of states to say (emulator/peer/pbd_state_comparison.h).
							const auto words = pad(next);
							if (!words.verified)
								end_stream("an update's inputs could not be read back");
							auto shown = facts(next);
							// Only the stream copy is relative. Peer agreement and saved games use the full number.
							if (!shown.verified || shown.boundary != next || !possible(shown))
								end_stream("an update's state could not be read");
							else if (shown.segment < segment_base || shown.segment - segment_base > max_sync_segment)
								end_stream("an update's segment is outside this game's stream");
							else
								shown.segment -= segment_base;
							const bool customs = in_game(m) && (m.left.custom_fields || m.right.custom_fields);
							if (unsent)
							{
								if (!started && clean.exit_gate)
									count_load(shown.scene);
								unsent->push_back(encode_spectator_frame(words, customs, shown));
							}
						});
				++frame;
				// Loads can extend a live selection, but never the queue kept for a late start.
				if (!started && unsent && (unsent->size() > presentation_limit(m) || frame - init_frames - vs_load_frames - battle_load_frames > presentation_limit(m)))
					end_stream("the time before the fight ran past what the stream holds");
				if ((started || clean.stream == stream_start::from_selection) && unsent && unsent->size() >= confirmed_chunk_frames)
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
		bool continue_game(const command& value, u32 origin, u32 counter, u32 segment = 0);
		// Join Battle against the same opponent: the next set starts in the same session with the same seed, options
		// and delay.
		bool next_set(const command& value, u32 origin, u32 counter, u32 segment = 0);

	private:
		// The next game's presentation starts at the previous game's natural end, which the stock flow loads from (natural_vs).
		bool begin_natural(u32 game, u32 origin, u32 counter, u32 segment, std::string_view refusal);
	};
} // namespace pbd::lobby_set
