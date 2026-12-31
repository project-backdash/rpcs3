#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/match/pbd_match_indicators.h"
#include "Emu/PBD/core/practice/pbd_move_readiness.h"
#include "Emu/PBD/core/practice/pbd_punish_recovery.h"

namespace pbd::match_indicators
{
	// At the application call r9 still holds the contact record's flags. The game rotates left by 37
	// and takes bit zero of that 64-bit word to set the victim's counter flag at +0x1f6.
	constexpr bool counter_flag(u32 flags) noexcept
	{
		return (flags & (1u << 27)) != 0;
	}

	// Look up a committed motion or applied contact while both fighters still have the move data it describes.
	// The reader remembers any missing field. Discard the event as a whole in that case.
	template <typename Memory>
	struct readings
	{
		Memory& memory;
		const executables::addresses& sites;
		unsigned side;
		u32 actor, opponent;
		u32 own, other;

		readings(Memory& source, const executables::addresses& layout, unsigned fighter) noexcept
			: memory(source), sites(layout), side(fighter), actor(sites.actor(side)), opponent(sites.actor(1 - side)),
			  own(memory.word(actor + actor_field::moveset)), other(memory.word(opponent + actor_field::moveset))
		{
		}

		auto words() const noexcept
		{
			return [this](u32 address)
			{
				return memory.word(address);
			};
		}
		auto halves() const noexcept
		{
			return [this](u32 address)
			{
				return memory.half(address);
			};
		}
		u32 bank(u32 record) const noexcept
		{
			for (const u32 set : {own, other})
				if (move_data::moveset_address(set) && move_data::contains(set, move_data::moves, record, words()))
					return set;
			return 0;
		}

		std::optional<move> committed(u32 selected, bool reaction) const noexcept
		{
			move m;
			m.address = memory.word(actor + actor_field::move);
			const u32 from = bank(m.address);
			if (!from || !move_data::committed_move(actor, from, m.address, selected, words(), halves()))
				return {};
			m.own = from == own;
			m.cursor = memory.half(actor + actor_field::frame);
			m.direction = memory.half(actor + actor_field::frame_direction);
			m.state = memory.word(actor + actor_field::state);
			m.holding = move_list::holds_opponent(actor, opponent, m.address, words(), halves());
			m.first = memory.half(m.address + move_field::attack_first);
			m.last = memory.half(m.address + move_field::attack_last);
			m.length = memory.half(m.address + move_field::length);
			m.flags = memory.word(m.address + move_field::flags);
			m.neutral = m.own && (m.address == move_data::target_move(own, move_data::standing, words()) ||
									 m.address == move_data::target_move(own, move_data::crouching, words()));
			m.readiness = move_list::readiness(from, m.address, m.cursor, frames::contact::unavailable, words(), halves(), reaction);
			return m;
		}

		std::optional<strike> applied(u32 record, u32 flags, const frames::calculator& data) const noexcept
		{
			const u32 records = actor + actor_field::hit_contacts;
			if ((record != records && record != records + actor_field::hit_contact_bytes) || memory.word(record) != opponent)
				return {};
			strike hit;
			hit.kind = punishment::applied_kind(memory.word(actor + actor_field::state), flags);
			hit.counter = counter_flag(flags);
			hit.blockable = hit.kind == frames::contact::hit &&
			                (memory.byte(actor + actor_field::reaction_guard) || frames::guarding(memory.word(actor + actor_field::live_flags)));
			hit.attack = memory.word(opponent + actor_field::move);
			hit.level = memory.half(opponent + actor_field::contact_level);
			const u32 from = bank(hit.attack);
			if (!from)
				return {};
			frames::contact_reading reading;
			reading.attacker_level = memory.word(hit.attack + move_field::hit_level);
			const u32 victim = memory.word(actor + actor_field::move);
			const u32 victim_bank = bank(victim);
			if (!victim_bank)
				return {};
			reading.defender_flags = memory.word(victim + move_field::flags);
			const u32 reaction = memory.word(actor + actor_field::queued_move);
			if (const u32 set = bank(reaction))
			{
				reading.reaction_flags = memory.word(reaction + move_field::flags);
				reading.reaction_landing = memory.half(reaction + move_field::landing);
				reading.reaction_landed = memory.half(reaction + move_field::landed);
				reading.reaction_plain = move_list::actionable(set, reaction, words(), halves()).has_value();
			}
			hit.label = frames::classify(hit.kind, reading);
			hit.grounded = hit.kind != frames::contact::block && !frames::throw_hold(hit.level) &&
			               frames::on_floor(reading.defender_flags, memory.word(actor + actor_field::live_flags));
			if (hit.kind != frames::contact::unavailable)
				hit.recovery = move_list::readiness(from, hit.attack, memory.half(opponent + actor_field::frame), hit.kind, words(), halves());
			if (hit.kind == frames::contact::hit && !hit.blockable && from == other)
				hit.before = punishment::read_recovery(data, reading, words(), halves(), [this](u32 at)
					{
						return memory.byte(at);
					},
					side, sites);
			return hit;
		}
	};

	// The rollback checkpoint can supply the clock without a retained copy of the combat regions.
	struct checkpoint
	{
		u32 scene, now;
		bool usable;
		const std::array<std::uint8_t, replay_memory::actor_records_bytes>* actors = nullptr;
		u32 mode = 0;
	};

	// One check per boot and display epoch. A readable mismatch stays rejected. An unavailable
	// VM share or word leaves the check for a later boundary.
	class match_reader
	{
		enum class identity
		{
			unchecked,
			mismatch,
			verified
		};
		const executables::profile* image;
		identity state = identity::unchecked;

	public:
		constexpr explicit match_reader(const executables::profile* selected = nullptr) noexcept
			: image(selected)
		{
		}
		const executables::profile* profile() const noexcept
		{
			return image;
		}
		template <class Memory>
		void verify(Memory& memory) noexcept
		{
			if (state != identity::unchecked || !executables::native_driver(image))
				return;
			const auto read_word = [&](u32 at, u32& value)
			{
				value = memory.word(at);
				return memory.valid;
			};
			if (code_digest::matches(image->match.code, read_word) && code_digest::matches(image->match.punish_code, read_word))
				state = identity::verified;
			else if (memory.valid)
				state = identity::mismatch;
		}

		template <class Memory>
		std::optional<sample> boundary(Memory& memory, const checkpoint* saved = nullptr) const noexcept
		{
			if (state != identity::verified)
				return {};
			const auto& sites = image->sites;
			sample value;
			value.scene = saved ? saved->scene : memory.word(sites.scene_address);
			if (value.scene != supported_game::scene::round_play)
				return {};
			value.phase = memory.word(sites.pending_phase);
			if (!value.fighting() || (saved && !saved->usable))
				return {};
			const auto* kept = saved ? saved->actors : nullptr;
			const u32 mode = kept ? saved->mode : memory.word(sites.game_mode_address);
			if (!memory.valid || mode != supported_game::versus_mode)
				return {};
			value.now = saved ? saved->now : memory.word(sites.battle_counter);
			for (unsigned side = 0; side < 2; ++side)
			{
				const auto field = [&](u32 offset)
				{
					return kept ? bytes::be32(kept->data() + side * sites.actor_stride + offset) : memory.word(sites.actor(side) + offset);
				};
				const auto byte = [&](u32 offset)
				{
					return kept ? (*kept)[side * sites.actor_stride + offset] : memory.byte(sites.actor(side) + offset);
				};
				value.life[side] = field(actor_field::life);
				// A reaction lets its fighter guard through the property. A roll or a stance does it through its own flags.
				value.guards[side] = byte(actor_field::reaction_guard) || frames::guarding(field(actor_field::live_flags));
				if (value.life[side] > (1000u << 16) || field(actor_field::opponent) != sites.actor(1 - side))
					return {};
			}
			return memory.valid ? std::optional{value} : std::nullopt;
		}

		// A callback for another actor or the classification call is a no-op. An unread event
		// for these fighters ends the run, but the next boundary still checks the round and clock.
		template <class Memory>
		std::optional<combat_event> event(Memory& memory, u32 address, std::uint64_t lr, const std::uint64_t (&gpr)[32],
			const frames::calculator& data) const noexcept
		{
			if (state != identity::verified)
				return {};
			const auto& match = image->match;
			const bool contact = address == match.contact();
			if (contact ? lr != match.contact_applied() : address != match.commit())
				return combat_event{};
			const auto& sites = image->sites;
			const u32 actor = static_cast<u32>(gpr[contact ? 3 : 31]);
			if (actor != sites.actor(0) && actor != sites.actor(1))
				return combat_event{};
			if (!memory.valid)
				return {};
			const unsigned side = actor == sites.actor(0) ? 0 : 1;
			const u32 now = memory.word(sites.battle_counter);
			const readings facts{memory, sites, side};
			if (contact)
			{
				const auto hit = facts.applied(static_cast<u32>(gpr[4]), static_cast<u32>(gpr[9]), data);
				if (hit && memory.valid)
					return combat_event{1 - side, now, *hit};
			}
			else
			{
				const auto move = facts.committed(static_cast<u32>(gpr[7]), data.reacting(side, now));
				if (move && memory.valid)
					return combat_event{side, now, *move};
			}
			return {};
		}
	};
} // namespace pbd::match_indicators
