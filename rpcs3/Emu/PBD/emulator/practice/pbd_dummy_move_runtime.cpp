#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"

#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_move_notation.h"
#include "Emu/PBD/core/practice/pbd_move_catalog.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/System.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::practice::dummy_move
{
	namespace
	{
		// A reaction whose contact is this long ago has missed its moment.
		constexpr u32 stale_contact_frames = 600;

		void observe(runtime& current, event_kind kind, u32 counter, u32 value = 0)
		{
			if (current.event_count < current.events.size())
				current.events[current.event_count++] = {kind, counter, current.active_choice.id, current.active_choice.variant, value};
		}

		// Empty when the text ends or goes on in the middle of a surrogate pair.
		std::string utf8(std::u16string_view value)
		{
			std::string out;
			for (std::size_t i = 0; i < value.size(); ++i)
			{
				u32 code = value[i];
				if (code >= 0xd800 && code <= 0xdbff)
				{
					if (i + 1 == value.size() || value[i + 1] < 0xdc00 || value[i + 1] > 0xdfff)
						return {};
					code = 0x10000 + ((code - 0xd800) << 10) + value[++i] - 0xdc00;
				}
				pbd::json::append_utf8(out, code);
			}
			return out;
		}

		const pbd::move_list::entry* find(const runtime& current, u32 id)
		{
			if (!current.catalog)
				return nullptr;
			const auto& entries = current.catalog->entries;
			const auto found = std::find_if(entries.begin(), entries.end(), [id](const auto& row)
				{
					return row.id == id;
				});
			return found == entries.end() ? nullptr : &*found;
		}

		const picker_row* find_picker(const runtime& current, u32 id)
		{
			const auto& moves = current.picker.moves;
			const auto found = std::find_if(moves.begin(), moves.end(), [id](const auto& row)
				{
					return row.id == id;
				});
			return found == moves.end() ? nullptr : &*found;
		}

		std::optional<variant_info> lookup(const runtime& current, u32 id)
		{
			const auto* row = find_picker(current, id);
			const auto* entry = find(current, id);
			if (!row || !row->selectable || !entry)
				return {};
			return variant_info{entry->variants, entry->execution};
		}

		// The buttons of one command of the loaded list, written for a fighter on the left.
		std::optional<std::vector<std::uint16_t>> read_words(u32 moveset, u32 command_id)
		{
			const auto command = pbd::move_list::read_command(moveset, command_id, guest_memory::word, guest_memory::halfword);
			return command ? command_words(*command) : std::nullopt;
		}

		// Whether the dummy can play the move as button presses: only some of the list's conditions and executions are known to
		// work, and every variant needs a command that can be written as buttons.
		bool selectable(u32 moveset, const pbd::move_list::entry& row)
		{
			if (!row.execution || !row.variants || row.variants > 64)
				return false;
			if (row.conditions != 0 && row.conditions != 4 && row.conditions != 5 && row.conditions != 8 && row.conditions != 9)
				return false;
			if ((row.execution == 2 || row.execution == 4) && row.variants < 2)
				return false;
			for (u32 variant = 0; variant < row.variants; ++variant)
				if (!read_words(moveset, row.command_id + variant))
					return false;
			return true;
		}

		// Reads the move list of the dummy's character, once for each fighter and emulation.
		bool ensure_catalog(runtime& current, const dummy_identity& identity, std::uint64_t generation)
		{
			if (generation == current.generation && identity == current.identity && current.catalog)
				return true;
			current.live = false;
			reset_on_restart(current);
			current.catalog = pbd::move_list::read_catalog(identity.moveset, identity.fighter, guest_memory::word, guest_memory::halfword);
			if (!current.catalog)
				return false;
			current.identity = identity;
			current.generation = generation;
			++current.epoch;
			current.picker = {std::to_string(generation) + "-" + std::to_string(current.epoch), identity.fighter, identity.row};
			for (const auto& row : current.catalog->entries)
				current.picker.moves.push_back({row.id, utf8(row.name), utf8(row.notation), selectable(identity.moveset, row), row.variants});
			current.next_publish = {};
			return true;
		}

		// The launcher's move picker reads the list and the moves that are on from a file, and writes its choice to another.
		void publish_picker(runtime& current, practice_store::writer& files)
		{
			const auto root = pbd::configuration::current().local_path("PBD_MENU_CHANNEL");
			if (root.empty())
				return;
			current.link.root = root.parent_path() / "moves";
			const auto now = std::chrono::steady_clock::now();
			if (now >= current.next_poll)
			{
				current.next_poll = now + std::chrono::milliseconds(100);
				if (current.link.poll(current.picker))
					current.next_publish = {};
			}
			if (now >= current.next_publish)
			{
				current.next_publish = now + std::chrono::milliseconds(500);
				const auto player_row = guest_memory::halfword(game_address::actor(1 - current.identity.port) + pbd::actor_field::row);
				const auto text = current.link.status(current.picker, player_row);
				files.submit(current.link.root / "status.json", [text]
					{
						return text;
					});
			}
		}

		// Prepares the reaction chosen at the latest contact, a recorded action or a move, to start when the dummy can act.
		void arm_pending(runtime& current, const recorded_action& recording)
		{
			if (!current.selections.pending)
				return;
			const auto selected = std::exchange(current.selections.pending, {});
			current.start_reported = false;
			std::optional<std::vector<std::uint16_t>> words;
			if (selected->kind == source::recording)
				words = recording(selected->slot);
			else if (const auto* row = find(current, selected->id))
				words = read_words(current.identity.moveset, row->command_id + selected->variant);
			if (words && current.play.arm(std::move(*words), current.identity.port) && current.recovery)
				current.play.recovery(current.recovery->counter, current.recovery->cursor, current.recovery->first);
		}
	} // namespace

	std::optional<std::string_view> picker_move_name(const runtime& current, u32 id)
	{
		const auto* row = find_picker(current, id);
		return row ? std::optional<std::string_view>(row->name) : std::nullopt;
	}

	void reset_playback(runtime& current)
	{
		current.play.stop();
		current.selections.reset();
		current.recovery.reset();
	}

	void reset_on_restart(runtime& current)
	{
		reset_playback(current);
		current.contacts = {};
	}

	std::optional<std::vector<std::uint16_t>> move_words(const runtime& current, std::vector<u32> ids, u32& rng)
	{
		if (!current.catalog || ids.empty() || ids.size() > 64)
			return {};
		std::sort(ids.begin(), ids.end());
		ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
		const auto picked = choose(reaction{source::moves, 0, std::move(ids)}, rng, [&](u32 id)
			{
				return lookup(current, id);
			});
		const auto* row = picked ? find(current, picked->id) : nullptr;
		return row ? read_words(current.identity.moveset, row->command_id + picked->variant) : std::nullopt;
	}

	std::vector<move_list_view::row> list_rows(const runtime& current)
	{
		std::vector<move_list_view::row> out;
		if (!current.catalog)
			return out;
		const auto& entries = current.catalog->entries;
		const auto& headers = current.catalog->headers;
		std::size_t next_header = 0;
		for (std::size_t at = 0; at < entries.size(); ++at)
		{
			for (; next_header < headers.size() && headers[next_header].position <= at; ++next_header)
				out.push_back({0, utf8(headers[next_header].name), {}, true, false});
			const auto& entry = entries[at];
			const auto* picker = find_picker(current, entry.id);
			out.push_back({entry.id, utf8(entry.name), pbd::move_list::notation_text(entry.notation), false,
				picker && picker->selectable, pbd::move_list::notation_glyphs(entry.notation)});
		}
		return out;
	}

	std::optional<std::uint16_t> input(runtime& current, u32 port, bool allowed, bool on_right)
	{
		if (!controls_dummy(current))
			return {};
		if (!allowed && port == current.identity.port)
			return std::uint16_t{0};
		auto word = current.play.input(port);
		if (!word)
			return {};
		if (current.play.permitted && !current.start_reported)
		{
			current.start_reported = true;
			observe(current, event_kind::input_started, current.counter + 1, *word);
		}
		return on_right ? pbd::practice::movement::mirrored(*word) : *word;
	}

	void applied_contact(runtime& current, u32 counter, u32 defender, bool guard)
	{
		if (!current.live || defender != current.identity.port)
			return;
		current.contacts.applied(counter, guard);
		if (!current.react_allowed || !current.link.reactions.enabled())
			return;
		current.play.stop();
		current.recovery.reset();
		current.contact_counter = counter;
		current.selections.applied_contact(counter, guard ? contact::guard : contact::hit, current.link.reactions, [&](u32 id)
			{
				return lookup(current, id);
			},
			current.requested_gate);
		if (current.selections.pending)
		{
			current.active_choice = *current.selections.pending;
			observe(current, event_kind::chosen, counter, guard ? 0 : 1);
		}
	}

	void recovery(runtime& current, u32 counter, u32 side, u32 cursor, u32 first)
	{
		if (!current.live || side != current.identity.port)
			return;
		// Every reaction after a hit or block starts from this reading, not only the moves.
		current.contacts.terminal(counter, cursor, first);
		if (counter < current.contact_counter || counter - current.contact_counter > stale_contact_frames)
			return;
		current.recovery = recovery_reading{counter, cursor, first};
		if (cursor <= first)
			current.selections.recovered(counter + first - cursor);
		current.play.recovery(counter, cursor, first);
	}

	void committed(runtime& current, u32 side, u32 counter, u32 move)
	{
		if (current.live && side == current.identity.port && current.play.started && current.play.sent &&
			current.play.position >= current.play.first_attack && !current.play.accepted)
		{
			current.play.accepted = true;
			observe(current, event_kind::accepted, counter, move);
		}
	}

	void boundary(runtime& current, ppu_thread& ppu, gate requested_gate, const boundary_state& now, practice_store::writer* files,
		const recorded_action& recording)
	{
		// Contact callbacks use the latest gate even when no readable Practice boundary follows.
		current.requested_gate = requested_gate;
		if (!files || !now.live || now.port > 1 || !pbd::practice::native::boundary_readable(ppu))
		{
			current.live = false;
			current.play.stop();
			current.selections.reset();
			current.prior_counter.reset();
			current.contacts = {};
			return;
		}
		const u32 actor = game_address::actor(now.port), moveset = guest_memory::word(actor + actor_field::moveset);
		if (!pbd::move_data::moveset_address(moveset))
		{
			current.live = false;
			reset_playback(current);
			return;
		}
		const dummy_identity identity{moveset, guest_memory::halfword(actor + actor_field::fighter),
			guest_memory::halfword(actor + actor_field::row), guest_memory::word(moveset + moveset_field::move_list),
			guest_memory::word(moveset + moveset_field::move_list_count), now.port};
		if (guest_memory::word(actor + actor_field::opponent) != game_address::actor(1 - now.port) ||
			guest_memory::halfword(actor + actor_field::port) != now.port ||
			identity.fighter >= supported_game::character_count || identity.row >= supported_game::character_row_count)
		{
			current.live = false;
			current.play.stop();
			return;
		}
		if (!ensure_catalog(current, identity, static_cast<std::uint64_t>(Emu.GetEmulationIdentifier())))
			return;
		if (current.prior_counter && now.counter != *current.prior_counter && now.counter != *current.prior_counter + 1)
			reset_on_restart(current);
		current.prior_counter = now.counter;
		current.counter = now.counter;
		current.live = true;
		current.react_allowed = now.react_allowed;
		if (current.play.active() && now.counter - current.contact_counter > stale_contact_frames)
			reset_playback(current);
		publish_picker(current, *files);
		if (current.configured != current.link.reactions || current.configured_gate != current.requested_gate)
		{
			current.configured = current.link.reactions;
			current.configured_gate = current.requested_gate;
			reset_playback(current);
		}
		current.selections.advance(now.counter);
		if (!now.react_allowed)
		{
			reset_playback(current);
			return;
		}
		arm_pending(current, recording);
		current.play.boundary(now.counter, now.advanced, !now.paused);
	}
} // namespace pbd::practice::dummy_move
