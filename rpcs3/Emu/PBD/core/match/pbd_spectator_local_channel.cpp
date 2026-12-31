#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"

#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_spectator_mouse.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <fstream>
#include <new>
#include <vector>

namespace pbd::spectator
{
	namespace
	{
		// Cover the players' 90 s recovery or 120 s scene barrier. A waiting control renews this interval.
		constexpr std::chrono::seconds input_wait{130};
	} // namespace

	wait_outcome input_wait_outcome(std::chrono::steady_clock::time_point from, std::optional<std::chrono::steady_clock::time_point> alive,
		std::chrono::steady_clock::time_point now)
	{
		const bool fed = alive && *alive >= from;
		if (now >= (fed ? *alive : from) + input_wait)
			return fed ? wait_outcome::source_stalled : wait_outcome::buffer_timeout;
		return wait_outcome::waiting;
	}

	const char* wait_reason(wait_outcome outcome)
	{
		switch (outcome)
		{
		case wait_outcome::source_stalled: return "spectator_source_stalled";
		default: return "spectator_buffer_timeout";
		}
	}

	local_channel::local_channel(const std::filesystem::path& directory, manifest identity, bool background)
		: m_identity(std::move(identity)), m_reports(directory, m_identity, background), m_controls({directory, "spectator-control"}),
		  m_packets({directory, "spectator-input", ".bin"}, false, maximum_packet_bytes)
	{
		std::error_code ec;
		if (!directory.is_absolute() || !std::filesystem::is_directory(directory, ec) || std::filesystem::is_symlink(directory, ec) || ec)
			m_ending = ending::refused;
	}

	bool local_channel::publish(std::string_view type, value details)
	{
		const u32 capsule_game = m_identity.capsule_game ? m_identity.capsule_game : 1;
		return m_ending != ending::refused && m_reports.report(m_native_generation, m_game ? m_game : capsule_game, type, std::move(details));
	}

	bool local_channel::end_watch(ending how, std::string_view reason)
	{
		// A boundary may add a general failure after the channel has already reported the precise cause.
		if (!healthy())
			return false;
		try
		{
			m_reason = reason;
			m_end_report_failed = !publish(how == ending::refused ? "refused" : "stopped",
				value::object({{"reason", value::string(m_reason)}, {"through", value::number(m_consumed)}}));
		}
		catch (const std::bad_alloc&)
		{
			// A missing final report fails the flush. The end still stands and takes the screen back.
			m_end_report_failed = true;
		}
		m_ending = how;
		draw_end();
		return false;
	}

	bool local_channel::refuse(std::string_view reason)
	{
		return end_watch(ending::refused, reason);
	}

	bool local_channel::close(std::string_view reason)
	{
		return end_watch(ending::stopped, reason);
	}

	bool local_channel::prepare(u64 native_generation, u32 owner, u32 boundary, u32 counter, std::string_view checkpoint, std::string_view emulator)
	{
		const bool from_capsule = !m_identity.start_capsule.empty();
		if (!healthy() || prepared() || !native_generation || owner != pbd::supported_game::main_ppu_id || boundary != 0 ||
			(!from_capsule && counter != clean_start_counter()) || checkpoint != m_identity.checkpoint || emulator != m_identity.emulator)
			return refuse("clean_start_unverified");
		m_native_generation = native_generation;
		publish_presentation(native_generation, m_presentation);
		if (!publish("prepared",
				value::object({{"proof", value::string(from_capsule ? "capsule-clean-owner-v1" : "clean-cs-owner-v1")}, {"owner", value::number(owner)},
					{"cia", value::number(pbd::supported_game::boundary_pc)}, {"origin", value::number(boundary)}, {"through", value::number(0)},
					{"checkpointSha256", value::string(std::string(checkpoint))}, {"emulatorSha256", value::string(std::string(emulator))},
					{"recipeSha256", value::string(m_identity.recipe)}, {"seed", value::number(m_identity.seed)}, {"counter", value::number(counter)},
					{"titleId", value::string(m_identity.title)}, {"scene", value::number(pbd::supported_game::scene::character_select)},
					{"subscene", value::number(pbd::supported_game::scene::nothing_pending)}})))
			return refuse("report_publish_failed");
		return true;
	}

	bool local_channel::set_native_anchor(u32 boundary)
	{
		if (m_identity.start_capsule.empty() || boundary > maximum_boundary)
			return false;
		if (m_native_anchor)
			return *m_native_anchor == boundary || refuse("capsule_native_anchor_changed");
		m_native_anchor = boundary;
		return publish("capsule_initialized", value::object({{"proof", value::string("native-capsule-owner-v1")},
												  {"capsuleGameNumber", value::number(m_identity.capsule_game)},
												  {"sourceBoundary", value::number(m_identity.source_origin)},
												  {"sourceSegment", value::number(m_identity.source_segment)},
												  {"nativeBoundary", value::number(boundary)}})) ||
		       refuse("report_publish_failed");
	}

	u32 local_channel::recorded_boundary(u32 boundary) const
	{
		if (m_identity.start_capsule.empty())
			return boundary;
		if (!m_native_anchor || boundary < *m_native_anchor || m_identity.source_origin >= maximum_boundary ||
			boundary - *m_native_anchor > maximum_boundary - m_identity.source_origin - 1)
			return ~0u;
		return m_identity.source_origin + 1 + boundary - *m_native_anchor;
	}

	u32 local_channel::watch_native_boundary(u32 source) const
	{
		if (m_identity.start_capsule.empty())
			return source;
		if (!m_native_anchor || source <= m_identity.source_origin || source > maximum_boundary ||
			source - m_identity.source_origin - 1 > maximum_boundary - *m_native_anchor)
			return ~0u;
		return *m_native_anchor + source - m_identity.source_origin - 1;
	}

	bool local_channel::bound_packet(const packet_header& header) const
	{
		return header.generation == m_identity.generation && header.binding == m_identity.binding &&
		       header.serial == m_packets.taken() + 1 && (header.applied || !m_identity.applied);
	}

	const char* local_channel::capsule_entry_fault(const frame& first, std::span<const std::uint8_t, pbd::lobby_set::sync_record_bytes> facts) const
	{
		// The initializer precedes the intro or battle barrier. Bind its successor to the paired input's own segment.
		const bool after_barrier = m_identity.input_segment != m_identity.source_segment;
		if (first.boundary != m_identity.source_origin + 1 || first.segment != m_identity.input_segment ||
			(after_barrier && first.scene != supported_game::scene::pre_vs_load && !supported_game::battle_scene(first.scene)))
			return "capsule_coordinate_mismatch";
		if (m_identity.watch_paired && !std::equal(facts.begin(), facts.end(), m_identity.pair_first.begin()))
			return "capsule_proof_mismatch";
		return nullptr;
	}

	bool local_channel::poll_input(packet_hash hash)
	{
		if (!healthy() || !prepared() || !game_active() || all_frames_received() || m_next_game_packet || m_frames.size() > lookahead_frames() || m_reserved)
			return healthy();
		const auto outstanding = m_receipts.size() + (m_phase == game_phase::opening) + (!m_native_anchor && !m_identity.start_capsule.empty());
		const auto room = m_reports.packet_room(outstanding);
		if (room == report_writer::intake::wait)
			return true;
		const auto file = m_packets.next();
		if (!file.value)
			return file.error == "unavailable" || refuse("packet_invalid");
		const std::span packet(reinterpret_cast<const std::uint8_t*>(file.value->data()), file.value->size());
		const auto header = read_packet_header(packet);
		if (!header)
			return refuse("packet_invalid");
		if (!complete(*header, packet.size()) || !bound_packet(*header) ||
			hash(packet.data() + header_bytes, packet.size() - header_bytes) != header->payload)
			return refuse("packet_binding_or_sequence_mismatch");
		// Control and input serials advance independently. A draw can even restart at zero under the same game number.
		// Wait under the ordinary input deadline. Only the next begin_game can read and validate this packet for play.
		if (!m_end && m_receipt && !header->first && (header->game == m_game || header->game == next_game()))
		{
			m_next_game_packet = true;
			return true;
		}
		if (header->game != m_game || header->first != m_receipt || header->first + header->count > m_end.value_or(maximum_frames))
			return refuse("packet_binding_or_sequence_mismatch");
		if (room == report_writer::intake::failed)
			return refuse("report_publish_failed");
		std::vector<frame> incoming;
		const bool costumes = m_identity.in_game && m_identity.custom_fields;
		if (const char* fault = read_packet_frames(packet, *header, costumes, m_origin, incoming))
			return refuse(fault);
		if (capsule_play() && header->first == m_identity.watch_first_frame)
			if (const char* fault = capsule_entry_fault(incoming.front(), first_sync_record(packet)))
				return refuse(fault);
		if (!m_frames.empty() && incoming.front().boundary <= m_frames.back().boundary)
			return refuse("sync_facts_invalid");
		// Check the original paired bytes first. Counters, menu seeds and state comparisons use the session number.
		for (auto& item : incoming)
			item.segment += m_segment_base;
		m_frames.insert(m_frames.end(), incoming.begin(), incoming.end());
		m_receipt += header->count;
		m_packets.take();
		m_receipts.push_back({header->serial, m_receipt, header->payload});
		if (!publish("received", value::object({{"chunkSerial", value::number(header->serial)}, {"chunkDigest", value::string(hex(header->payload))},
									 {"through", value::number(m_receipt)}, {"frameCount", value::number(header->count)}})))
			return refuse("report_publish_failed");
		return true;
	}

	std::optional<frame> local_channel::reserve()
	{
		if (!healthy() || !prepared() || !game_active() || m_frames.empty() || m_reserved ||
			(m_frames.size() <= lookahead_frames() && !all_frames_received()))
			return {};
		m_reserved = true;
		return m_frames.front();
	}

	std::optional<std::uint16_t> local_channel::queued_pad(u32 boundary, u32 port) const
	{
		const u32 source = recorded_boundary(boundary);
		if (!healthy() || !game_active() || (!m_reserved && !m_posted_pad) || port > 1 || source == ~0u)
			return {};
		if (m_posted_pad && m_posted_pad->boundary == source)
			return m_posted_pad->pads[port];
		for (const auto& item : m_frames)
			if (item.boundary == source)
				return item.pads[port];
		return {};
	}

	bool local_channel::verify_state(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask, const std::array<u64, 3>& combat)
	{
		if (!healthy() || !m_reserved || m_frames.empty())
			return refuse("state_without_input");
		const auto& item = m_frames.front();
		const auto found = pbd::replay_difference::find(item, segment, scene, counter, mask, combat, m_identity.exact_hashes);
		if (item.boundary != recorded_boundary(boundary) || found.what == pbd::replay_difference::kind::coordinate)
			return refuse("native_coordinate_mismatch");
		if (found)
		{
			// A spectate that asks for exact hashes ends at any difference. Otherwise a difference, on the first frame after a
			// start capsule too, is only told in the log: the session, the game, the fighters, the coordinates and the inputs
			// are each held to the players' own.
			if (m_identity.exact_hashes)
				return refuse("peer_sync_hash_mismatch");
			if (!m_hash_difference)
				m_hash_difference.emplace(found.region);
		}
		// What the screen may call verified: the regions both games read and found equal.
		m_matched = 0;
		for (u32 region = 0; region < combat.size(); ++region)
			if ((item.mask & mask & (1u << region)) && pbd::replay_difference::both_read(item.combat[region], combat[region]) &&
				item.combat[region] == combat[region])
				m_matched |= 1u << region;
		m_checked = m_consumed + 1;
		return true;
	}

	bool local_channel::expose(u32 owner, u32 boundary, u32 stage, u32 left, u32 right, u32 rounds, bool first_intro, const native_round* actual_round)
	{
		const picks applied{stage_rule::played(stage), left, right};
		if (!healthy() || !m_reserved || m_phase != game_phase::opening || owner != pbd::supported_game::main_ppu_id || !first_intro ||
			rounds != m_identity.rounds || !plausible(applied) || (!m_identity.in_game && applied != fixed_picks()))
			return refuse("applied_intro_unverified");
		if (m_reported_picks && applied != *m_reported_picks)
			return refuse("game_picks_mismatch");
		if (m_load && !keeps(*m_load, applied))
			return refuse("rematch_picks_changed");
		if (needs_round_state() && !m_expected_round)
			return refuse("native_round_start_missing");
		if (m_expected_round && (!actual_round || *actual_round != *m_expected_round))
			return refuse("native_round_start_mismatch");
		m_applied_picks = applied;
		m_phase = game_phase::playing;
		draw();
		auto details = value::object({{"proof", value::string("applied-intro-v1")}, {"owner", value::number(owner)},
			{"cia", value::number(pbd::supported_game::boundary_pc)}, {"origin", value::number(m_origin)}, {"through", value::number(m_consumed)},
			{"introBoundary", value::number(recorded_boundary(boundary))}, {"introFrame", value::number(m_consumed)}, {"stageId", value::number(applied.stage)},
			{"leftCharacterRow", value::number(left)}, {"rightCharacterRow", value::number(right)}, {"roundsPerGame", value::number(rounds)}});
		if (m_expected_round)
			details.fields.emplace_back("nativeRound", actual_round->json());
		return publish("ready", std::move(details)) || refuse("report_publish_failed");
	}

	bool local_channel::finish_frame(
		u32 owner, u32 pc, u32 boundary, bool whole, const std::array<bool, 2>& pads_read, const std::array<std::uint16_t, 2>& expected)
	{
		const u32 source = recorded_boundary(boundary);
		if (!healthy() || !m_reserved || m_frames.empty() || owner != pbd::supported_game::main_ppu_id || pc != pbd::supported_game::tick_complete ||
			m_frames.front().boundary != source || m_checked != m_consumed + 1 || !whole)
			return refuse("completed_row_unverified");
		const auto& executed = m_frames.front();
		for (u32 port = 0; port < 2; ++port)
		{
			if (executed.applied_verified && executed.applied[port] != expected[port])
				return refuse("source_applied_input_mismatch");
			if (!pads_read[port])
				return refuse("two_pad_readback_mismatch");
		}
		// History is published after every real two-port post and state check. Packet receipt never updates it.
		for (u32 port = 0; port < 2; ++port)
			m_presentation.add_input(port, executed.pads[port], expected[port]);
		m_presentation.native_through = m_consumed + 1;
		m_presentation.sync_mask = m_matched;
		m_posted_pad = posted_pad{executed.boundary, executed.pads};
		++m_consumed;
		m_reserved = false;
		m_frames.pop_front();
		if (m_presentation.mode == view_mode::analyze || (m_round_check == round_check::from_later && m_consumed == 1))
			draw();
		if (m_receipts.empty() || m_consumed != m_receipts.front().through)
			return true;
		const receipt done = m_receipts.front();
		m_receipts.pop_front();
		return publish("consumed",
				   value::object({{"proof", value::string("two-pad-post-v1")}, {"owner", value::number(owner)}, {"cia", value::number(pc)},
					   {"chunkSerial", value::number(done.serial)}, {"chunkDigest", value::string(hex(done.payload))}, {"through", value::number(m_consumed)},
					   {"boundaryThrough", value::number(source + 1)}, {"hashCheckedThrough", value::number(m_checked)}})) ||
		       refuse("report_publish_failed");
	}

	bool local_channel::finish_game(u32 boundary, exit_state exit, const std::optional<final_score>& score)
	{
		if (!awaiting_end() || exit == exit_state::in_battle || m_phase != game_phase::playing || !m_frames.empty())
			return refuse("natural_end_unverified");

		// All the players' input was played. Without a local exit or a conclusive score the next game's load
		// still tells us whether the players replayed a draw. Never infer a winner from partial results.
		m_phase = game_phase::unscored;
		if (exit == exit_state::left_battle && score)
		{
			const auto rounds = static_cast<std::int32_t>(m_identity.rounds);
			if (score->side && *score->side < 2 && score->won[*score->side] == rounds &&
				score->won[*score->side ^ 1] >= 0 && score->won[*score->side ^ 1] < rounds)
				m_phase = game_phase::ended;
			// A drawn game: winner bytes naming neither side with both fighters at the rounds to win.
			else if (!score->side && score->won[0] == rounds && score->won[1] == rounds)
				m_phase = game_phase::drawn;
		}
		if (drawn())
			m_presentation.notice = std::string(draw_notice);
		draw();
		auto details = value::object({{"proof", value::string("natural-match-end-v1")}, {"through", value::number(m_consumed)},
			{"boundaryThrough", value::number(recorded_boundary(boundary))}, {"hashCheckedThrough", value::number(m_checked)}});
		if (m_phase == game_phase::unscored)
			details.fields.emplace_back("localObservation", value::string(exit == exit_state::left_battle ? "exit_without_score" : "source_end_only"));
		if (drawn())
			details.fields.emplace_back("outcome", value::string("draw"));
		return publish("ended", std::move(details)) || refuse("report_publish_failed");
	}

	void local_channel::draw()
	{
		auto shown = m_presentation;
		shown.hidden = shown.hidden || !can_show() || !healthy();
		publish_presentation(m_native_generation, shown);
		draw_ui();
	}

	void local_channel::draw_end()
	{
		m_presentation.hidden = true;
		try
		{
			publish_presentation(m_native_generation, m_presentation);
			draw_ui();
		}
		catch (const std::bad_alloc&)
		{
			// The empty cover and controls need no copies of the names, notices or chat.
			publish_presentation(m_native_generation, {});
			spectator_ui::publish(m_native_generation, {});
		}
	}

	bool local_channel::preview_waits() const
	{
		return m_ui && m_ui->new_line && !m_preview_since && ui_shown() && !m_ui->chat && !turn_drawn() &&
		       pbd::watch_view::controls_on(pbd::watch_view::current());
	}

	void local_channel::draw_ui()
	{
		// A preview keeps its full time until it is really on screen: not under a cover, a turn or the open chat, before the
		// first fight or in a view without the controls.
		const bool turn = turn_drawn();
		if (preview_waits())
			m_preview_since = std::max<u64>(1, steady_ms());
		// The notice's time runs from when the game is first on screen with it, in any view.
		if (m_ui && m_ui->notice && !m_notice_since && !covered() && m_presentation.mode != view_mode::broadcast && healthy() && !turn)
			m_notice_since = std::max<u64>(1, steady_ms());
		spectator_ui::view shown;
		if (m_ui)
		{
			shown.present = true;
			shown.shown = ui_shown();
			shown.strip = spectator_ui::strip_shown(&*m_ui, covered(), healthy());
			shown.bar = m_ui->bar;
			shown.game = m_game;
			shown.first_to = m_ui->first_to;
			shown.left_score = m_presentation.left_score;
			shown.right_score = m_presentation.right_score;
			shown.left_name = m_presentation.left_name;
			shown.right_name = m_presentation.right_name;
			shown.unread = m_ui->unread;
			// The turn takes the place of the preview, which waits under it.
			if (turn)
				shown.turn = m_ui->turn;
			else
			{
				shown.new_line = m_ui->new_line;
				shown.new_line_since_ms = m_ui->new_line ? m_preview_since : 0;
				shown.notice = m_ui->notice;
				shown.notice_since_ms = m_ui->notice ? m_notice_since : 0;
			}
			shown.chat = m_ui->chat;
		}
		spectator_ui::publish(m_native_generation, std::move(shown));
	}

	void local_channel::observe_phase(u32 scene, std::optional<u32> pending)
	{
		auto now = m_fights;
		if (now != fights::none_yet || (pending && spectator_ui::fight_on_screen(scene, *pending)))
			now = pending && pbd::supported_game::battle_scene(scene) ? fights::on_screen : fights::off_screen;
		if (now == m_fights)
			return;
		m_fights = now;
		draw_ui();
	}

	void local_channel::read_pad(std::uint16_t word, bool menu, bool hud)
	{
		if (!prepared() || !healthy())
			return;
		if (menu != m_menu)
		{
			m_menu = menu;
			draw_ui();
		}
		const std::uint16_t clicked = click_word(menu);
		word |= clicked;
		// A click on the bar's HUD is that button.
		hud = hud || (clicked & pad_bits::up);
		const auto revision = m_ui ? m_ui->revision : 0;
		const auto* turn = turn_drawn() ? &*m_ui->turn : nullptr;
		// Retry only the previous sample, before any fresh edges. A new watch_ui discards it.
		if (!menu)
			for (const auto& press : m_retry)
				if (!m_reports.press(press, m_retry_shown, revision, turn))
					break;
		m_retry.clear();
		const bool shown = ui_shown();
		for (const auto& press :
			m_pad.read(word, m_ui ? &*m_ui : nullptr, shown, menu, hud, !covered() && m_presentation.mode != view_mode::broadcast))
		{
			// The view is this screen's own: applied here, never sent to the launcher or the watched game.
			if (press.which == spectator_ui::button::view)
				pbd::watch_view::cycle();
			else if (!m_retry.empty() || !m_reports.press(press, shown, revision, turn))
			{
				m_retry_shown = shown;
				m_retry.push_back(press);
			}
		}
		// The view has just brought the controls back.
		if (preview_waits())
			draw_ui();
	}

	std::uint16_t local_channel::click_word(bool menu)
	{
		while (const auto click = mouse::take())
		{
			if (click->what == mouse::kind::button || click->what == mouse::kind::view)
				m_clicks.push_back({static_cast<std::uint16_t>(click->value), click->chat});
			// The picture, while the view hides the controls: they come back, unless the in-game menu holds the screen.
			else if (click->what == mouse::kind::picture)
			{
				if (!menu)
					pbd::watch_view::show_all();
			}
			else if (m_ui && m_ui->chat)
			{
				// A tab is reached with as many L1 or R1 presses as it lies away from the current one.
				const u32 current = m_ui->chat->tab;
				for (u32 step = current; step < click->value; ++step)
					m_clicks.push_back({pad_bits::r1, true});
				for (u32 step = click->value; step < current; ++step)
					m_clicks.push_back({pad_bits::l1, true});
			}
		}
		// The in-game menu holds the controller and draws over the screen the clicks were meant for.
		if (menu)
			m_clicks.clear();
		// Circle ends the chat while it is open and stops watching once it is closed: a click counts only for what it was on.
		const bool chat = m_ui && m_ui->chat;
		// A mouse Start is Skip to Live. A new turn can own the pad's Start but never that click.
		std::erase_if(m_clicks, [chat, turn = turn_drawn()](const pressed_control& click)
			{
				return click.chat != chat || (turn && click.word == pad_bits::start);
			});
		if (m_click_held || m_clicks.empty())
		{
			m_click_held = false;
			return 0;
		}
		const std::uint16_t next = m_clicks.front().word;
		m_clicks.pop_front();
		m_click_held = true;
		return next;
	}
} // namespace pbd::spectator
