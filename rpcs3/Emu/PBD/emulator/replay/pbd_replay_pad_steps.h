#pragma once

namespace pbd::session_runtime
{
	struct replay_pad_steps : replay_steps
	{
		const std::array<u16, 2>& pads;
		const u16 pad, pressed;
		const bool viewer;
		static constexpr auto buttons = pbd::replay_controls::playback_buttons;
		replay_pad_steps(replay_steps& steps, const std::array<u16, 2>& words, u16 word, u16 edges, bool has_viewer)
			: replay_steps(steps), pads(words), pad(word), pressed(edges), viewer(has_viewer) {}
		void run()
		{
			if (release_barrier())
				return;
			choose_prompt_side();
			if (direct_attempt())
				return;
			if (watch_controls())
				return;
			if (plain_takeover())
				return;
			if (viewer)
				viewer_controls();
			else if (legacy_controls())
				return;
			publish_leave_status();
		}

		bool release_barrier()
		{
			if (!viewer && engine.direct_match.enabled() && playback.takeover.ignore_pad_until_release)
			{
				playback.replay.pad_prev = pad;
				playback.replay.pad = 0;
				if (!pad)
					playback.takeover.ignore_pad_until_release = false;
				return true;
			}
			return false;
		}

		void choose_prompt_side()
		{
			if (!viewer && playback.replay.takeover && playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt)
			{
				const u32 side = pbd::replay_controls::prompt_side(pad, playback.replay.pad_prev, playback.takeover.port);
				if (side != playback.takeover.port)
				{
					playback.takeover.port = side;
					log_event("takeover_confirm", static_cast<s32>(side));
				}
			}
		}

		bool direct_attempt()
		{
			if (!viewer && engine.direct_match.enabled() && playback.replay.takeover &&
				(playback.takeover.phase == pbd::replay_takeover::phase::controlling || playback.takeover.phase == pbd::replay_takeover::phase::end_prompt || playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt))
			{
				if (playback.takeover.phase == pbd::replay_takeover::phase::controlling && !playback.replay.paused &&
					pbd::replay_viewer::takeover_finished(index, playback.takeover.deadline, fighting_now,
						engine.last_fight_index, playback.takeover.start))
					show_prompt(pad);
				using command = pbd::replay_controls::playback_command;
				const auto action = pbd::replay_controls::attempt_command(pad, playback.replay.pad_prev);
				if (direct_prompt(action))
					return true;
				switch (action)
				{
				case command::retry:
					if (playback.takeover.phase != pbd::replay_takeover::phase::enable_prompt)
						try_again();
					break;
				case command::return_to_replay:
					if (playback.takeover.phase != pbd::replay_takeover::phase::enable_prompt)
						return_to_replay();
					break;
				case command::pause:
					if (playback.takeover.phase == pbd::replay_takeover::phase::controlling)
						set_pause(!playback.replay.paused);
					break;
				case command::leave:
					if (engine.session.pending_end == collecting)
					{
						engine.session.pending_end = user_stopped;
						log_event("leave", 0);
					}
					break;
				default: break;
				}
				playback.replay.pad_prev = pad;
				playback.replay.pad = playback.takeover.phase == pbd::replay_takeover::phase::controlling ?
				                          pbd::replay_controls::taken_word(pad, pads,
											  pbd::replay_controls::taken_input_port(playback.replay.control_port, playback.replay.input_port)) :
				                          0;
				return true;
			}
			return false;
		}

		bool direct_prompt(pbd::replay_controls::playback_command action)
		{
			using command = pbd::replay_controls::playback_command;
			if ((playback.takeover.phase == pbd::replay_takeover::phase::end_prompt || playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt) && !(pad & buttons.select))
			{
				const u16 choices = playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt ? 0x1000 | 0x4000 :
				                                                                                            buttons.step_forward | buttons.step_back | 0x1000 | 0x4000;
				if (pressed & choices)
				{
					playback.takeover.choice ^= 1;
					log_event("takeover_choice", static_cast<s32>(playback.takeover.choice));
				}
				if (pressed & (0x0040 | buttons.start))
				{
					if (playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt)
					{
						if (playback.takeover.choice == 0)
							start_takeover(playback.takeover.port);
						else
							cancel_arm_prompt();
					}
					else if (playback.takeover.choice == 0)
						try_again();
					else
						return_to_replay();
					playback.takeover.ignore_pad_until_release = true;
				}
				else if ((playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt && (pressed & 0x0020)) ||
						 (playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt && action == command::leave))
				{
					cancel_arm_prompt();
					playback.takeover.ignore_pad_until_release = true;
				}
				playback.replay.pad_prev = pad;
				playback.replay.pad = 0;
				return true;
			}
			return false;
		}

		bool watch_controls()
		{
			const bool watching = playback.takeover.phase == pbd::replay_takeover::phase::watching && playback.replay.control_port == 0;
			if (!viewer && (watching || (!playback.replay.takeover && (pressed & buttons.select))))
			{
				using command = pbd::replay_controls::playback_command;
				const auto action = pbd::replay_controls::watch_command(pad, playback.replay.pad_prev,
					playback.replay.paused, fighting_now, engine.session.in_match, true);
				switch (action)
				{
				case command::leave:
					if (engine.session.pending_end == collecting)
					{
						engine.session.pending_end = user_stopped;
						log_event("leave", 0);
					}
					break;
				case command::pause: set_pause(!playback.replay.paused); break;
				case command::step: playback.replay.step = true; break;
				case command::slower: set_speed(playback.replay.speed - 1); break;
				case command::faster: set_speed(playback.replay.speed + 1); break;
				// Advance the original inputs to the next fight; no round reconstruction is needed.
				case command::skip_scene: next_round(); break;
				case command::take:
				{
					playback.takeover.null_input = false;
					const char* preferred = pbd::configuration::current().find("PBD_REPLAY_DEFAULT_SIDE");
					const u32 default_side = preferred && std::string_view(preferred) == "2" ? 2 :
					                         preferred && std::string_view(preferred) == "1" ? 1 :
					                                                                           0;
					const u32 side = pbd::replay_controls::take_side(pads, playback.replay.input_port, default_side);
					if (playback.replay.takeover)
						show_arm_prompt(side, playback.replay.paused);
					else
						log_event("take_refused", static_cast<s32>(side));
					playback.takeover.ignore_pad_until_release = playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt || playback.replay.control_port != 0;
					break;
				}
				case command::none:
				case command::retry:
				case command::return_to_replay: break;
				}
				playback.replay.pad_prev = pad;
				playback.replay.pad = 0;
				return true;
			}
			return false;
		}

		bool plain_takeover()
		{
			if (!viewer && playback.replay.control_port && playback.takeover.phase == pbd::replay_takeover::phase::watching)
			{
				// A plain takeover lasts through this game. Shoulders and directions now belong to the selected fighter.
				if (playback.takeover.ignore_pad_until_release)
				{
					playback.replay.pad_prev = pad;
					playback.replay.pad = 0;
					if (!pad)
						playback.takeover.ignore_pad_until_release = false;
					return true;
				}
				if (pbd::replay_controls::taken_command(pad, playback.replay.pad_prev) == pbd::replay_controls::playback_command::pause)
					set_pause(!playback.replay.paused);
				playback.replay.pad_prev = pad;
				playback.replay.pad = pbd::controllers::settings::remap_attacks(pbd::replay_controls::taken_word(pad, pads,
					pbd::replay_controls::taken_input_port(playback.replay.control_port, playback.replay.input_port)));
				return true;
			}
			return false;
		}

		void viewer_controls()
		{
			settings_pause();
			if (playback.takeover.ignore_pad_until_release)
			{
				playback.replay.viewer.barrier(pad);
				if (!pad)
					playback.takeover.ignore_pad_until_release = false;
			}
			// Expiry owns this boundary before a Retry/Return/Start word can dispatch or restore.
			// This also runs on paused/slowed polls; no game sample or step at the expired index can escape.
			if (playback.replay.takeover && pbd::replay_viewer::takeover_prompt_due(playback.takeover.phase, index,
												playback.takeover.deadline, fighting_now, engine.last_fight_index, playback.takeover.start))
				show_prompt(pad);
			viewer_action(pad);
			// The taken fighter reads the player's own controller: the public Watch keeps it on port 2 whichever side is taken.
			if (playback.replay.control_port)
				playback.replay.pad = pbd::controllers::settings::remap_attacks(pbd::replay_controls::taken_word(playback.replay.pad, pads,
					pbd::replay_controls::taken_input_port(playback.replay.control_port, playback.replay.input_port)));
		}

		bool legacy_controls()
		{
			if (playback.takeover.ignore_pad_until_release)
			{
				playback.replay.pad_prev = pad;
				playback.replay.pad = 0;
				if (!pad)
					playback.takeover.ignore_pad_until_release = false;
				return true;
			}
			const u16 pressed = static_cast<u16>(pad & ~playback.replay.pad_prev);
			const bool select = (pad & session_select_bit) != 0, start = (pad & session_start_bit) != 0;
			if (start && !(playback.replay.pad_prev & session_start_bit))
				playback.replay.start_clean = !select;
			else if (start && select)
				playback.replay.start_clean = false;
			if (!start && (playback.replay.pad_prev & session_start_bit) && playback.replay.start_clean &&
				playback.takeover.phase != pbd::replay_takeover::phase::end_prompt && playback.takeover.phase != pbd::replay_takeover::phase::enable_prompt)
				set_pause(!playback.replay.paused);
			if (playback.replay.takeover)
				legacy_takeover(pressed, select);
			else if (select)
			{
				if (pressed & buttons.step_back)
					take(1); // LEFT
				if (pressed & buttons.step_forward)
					take(2); // RIGHT
				if (pressed & 0x4000)
					take(0); // DOWN
			}
			else if (pressed & buttons.faster) // R1
			{
				if (playback.replay.paused)
					playback.replay.step = true;
				else
					set_speed(playback.replay.speed + 1);
			}
			else if ((pressed & buttons.slower) && !playback.replay.paused)
				set_speed(playback.replay.speed - 1); // L1
			return false;
		}

		void legacy_takeover(u16 pressed, bool select)
		{
			if (playback.replay.takeover)
			{
				// Once armed, the first ordinary fight button or direction belongs to the game and defines the exact Retry anchor.
				// START, SELECT and the stick clicks retain their replay UI roles and cannot accidentally start control.
				constexpr u16 player_input_bits = 0xf0ff;
				if (playback.takeover.phase == pbd::replay_takeover::phase::armed)
				{
					if (engine.session.in_match && (pressed & player_input_bits))
						start_takeover(playback.takeover.port);
				}
				// The replay buttons. In control, every other button belongs to the game (see the taken side's input).
				else if (playback.takeover.phase == pbd::replay_takeover::phase::controlling)
				{
					if (select && (pressed & 0x0040))
						try_again(); // SELECT + CROSS
					else if (select && (pressed & 0x0020))
						return_to_replay(); // SELECT + CIRCLE
				}
				else if (playback.takeover.phase == pbd::replay_takeover::phase::end_prompt || playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt)
					legacy_prompt(pressed);
				else if (!select)
				{
					if (pressed & 0x0200)
					{
						playback.takeover.null_input = false;
						show_arm_prompt(1, playback.replay.paused);
					} // L3
					else if (pressed & 0x0400)
					{
						playback.takeover.null_input = false;
						show_arm_prompt(2, playback.replay.paused);
					} // R3
					else if (pressed & 0x0004)
						previous_round(); // L1
					else if (pressed & 0x0008)
						next_round(); // R1
					else if (pressed & 0x0002)
					{
						if (playback.replay.paused)
							playback.replay.step = true;
						else
							set_speed(playback.replay.speed + 1);
					} // R2
					else if ((pressed & 0x0001) && !playback.replay.paused)
						set_speed(playback.replay.speed - 1); // L2
				}
			}
		}

		void legacy_prompt(u16 pressed)
		{
			if (playback.takeover.phase == pbd::replay_takeover::phase::end_prompt)
			{
				if (pressed & (0x1000 | 0x4000))
					playback.takeover.choice ^= 1; // UP / DOWN
				if (pressed & 0x0040)
				{
					if (playback.takeover.choice == 0)
						try_again();
					else
						return_to_replay();
				} // CROSS
				else if (pressed & 0x0020)
					return_to_replay(); // CIRCLE
			}
			else if (playback.takeover.phase == pbd::replay_takeover::phase::enable_prompt)
			{
				if (pressed & (0x1000 | 0x4000))
					playback.takeover.choice ^= 1; // UP / DOWN
				if (pressed & 0x0040)
				{
					if (playback.takeover.choice == 0)
						arm_takeover(playback.takeover.port);
					else
						cancel_arm_prompt();
				} // CROSS
				else if (pressed & 0x0020)
					cancel_arm_prompt(); // CIRCLE
			}
		}

		void publish_leave_status()
		{
			const auto now = session_clock::now();
			const bool select = (pad & session_select_bit) != 0, start = (pad & session_start_bit) != 0;
			if (select && start)
			{
				if (!playback.replay.leave_held)
					playback.replay.leave_from = now;
				playback.replay.leave_held = true;
			}
			else
				playback.replay.leave_held = false;
			const u32 hold_ms = playback.replay.leave_held ? static_cast<u32>(std::chrono::duration_cast<std::chrono::milliseconds>(now - playback.replay.leave_from).count()) : 0;
			if (hold_ms >= pbd::live_stats::leave_hold_total_ms && engine.session.pending_end == collecting)
			{
				engine.session.pending_end = user_stopped;
				log_event("leave", 0);
				pbd_session_log.warning("Replay: START + SELECT held at boundary %u: the player leaves the replay.", index);
			}
			if (engine.live_stats)
				engine.live_pub.leave(select, std::min(hold_ms, pbd::live_stats::leave_hold_total_ms));
			if (!viewer)
			{
				playback.replay.pad_prev = pad;
				playback.replay.pad = playback.replay.control_port ?
				                          pbd::controllers::settings::remap_attacks(pbd::replay_controls::taken_word(pad, pads, playback.replay.control_port)) :
				                          pad;
			}
		}
	};
} // namespace pbd::session_runtime
