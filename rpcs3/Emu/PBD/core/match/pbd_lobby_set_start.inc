// Private start payload construction for lobby_set::driver.
		// A fixed set reports its agreed picks; an in-game set reports what this game applied (game_started and game_result).
		json_value picks() const
		{
			const auto& m = output.identity();
			const bool chosen = in_game(m) && observed;
			return json_value::object({{"gameNumber", json_value::number(m.game_number)}, {"stageId", json_value::number(chosen ? observed->stage : m.stage_id)},
				{"leftCharacterRow", json_value::number(chosen ? observed->left_row : m.left.row)},
				{"rightCharacterRow", json_value::number(chosen ? observed->right_row : m.right.row)}});
		}
		std::optional<pbd::rematch::sealed_state> state_at(u32 end_frame) const
		{
			if (!observed || !observed->verified)
				return {};
			const auto& p = *observed;
			pbd::rematch::sealed_state value{output.identity().game_number, end_frame, rematch_epoch,
				{{p.left_row, p.right_row}, p.stage}, {p.rounds, p.time_index, p.handicap}};
			return pbd::rematch::valid(value) ? std::optional{value} : std::nullopt;
		}
		json_value start_payload() const
		{
			auto payload = json_value::object({{"gameNumber", json_value::number(output.identity().game_number)},
				{"cleanStart", json_value::object({{"seed", json_value::number(clean.seed)},
								   {"checkpointCompatibility", json_value::string(pbd::checkpoint_compatibility::key)},
								   {"recipeSha256", json_value::string(clean.recipe_sha256)}, {"titleId", json_value::string(clean.title_id)},
								   {"generation", json_value::number(clean.generation)}})},
				{"start", json_value::object({{"encoding", json_value::string("pbd-spectator-start-v1")},
							  {"kind", json_value::string(clean.natural ? "natural_vs" : "clean_character_select")},
							  {"seed", json_value::number(clean.seed)}, {"recipeSha256", json_value::string(clean.recipe_sha256)},
							  {"titleId", json_value::string(clean.title_id)}, {"checkpointSha256", json_value::string(clean.checkpoint_sha256)},
							  {"originBoundary", json_value::number(game_origin)}, {"originCounter", json_value::number(clean.counter)},
							  {"syncEncoding", json_value::string("pbd-sync-facts-v1")}, {"syncDefinition", json_value::string("pbd-peer-sync-v3")},
							  {"pairedEncoding", json_value::string("pbd-paired-pad-v1")}, {"appliedEncoding", json_value::string("pbd-applied-pad-v1")},
							  {"inputPolicy", json_value::object({{"sessionStartSkip", json_value::boolean(clean.start_skip)},
												  {"exitGate", json_value::boolean(clean.exit_gate)}, {"keyedDraws", json_value::boolean(clean.keyed_draws)},
												  {"banJinpachi", json_value::boolean(clean.ban_jinpachi)},
												  {"phaseDelay", json_value::boolean(clean.phase_delay)},
												  {"battleClockVersion", json_value::number(clean.battle_clock_version)}, {"menuHashMask", json_value::number(clean.menu_hash_mask)}})}})}});
			if (clean.direct_start)
				payload.fields.back().second.fields.back().second.fields.emplace_back("directStart", json_value::boolean(true));
			// Watchers run the rule as the players' games do; a start before the delay is applied names none yet.
			if (clean.throw_break.any())
				payload.fields.back().second.fields.back().second.fields.emplace_back(std::string(pbd::throw_break::record_key),
					pbd::throw_break::record_json(clean.throw_break));
			if (clean.publish_from_start)
				payload.fields.back().second.fields.emplace_back("roundWitnessRequired", json_value::boolean(true));
			if (current_load)
				payload.fields.back().second.fields.emplace_back("load", pbd::rematch::load_json<json_value>(*current_load));
			// A watcher writes the same values into its own game at the same points. Taken as the game began, so its game_preparing
			// and its game_started name the same ones.
			if (rank_values && rank_values->any())
				payload.fields.back().second.fields.emplace_back("rankScreens", pbd::rank_stakes::values_json(*rank_values));
			if (output.identity().rank_profiles)
			{
				const auto profile = [](const fighter& player)
				{
					if (!player.ranks)
						return json_value::object({{"rank", json_value::number(player.rank)}});
					std::vector<json_value> groups;
					for (const auto& group : *player.ranks)
					{
						std::vector<json_value> rows;
						for (const auto row : group.rows)
							rows.push_back(json_value::number(row));
						groups.push_back(json_value::object({{"rows", json_value::array(std::move(rows))}, {"rank", json_value::number(group.rank)}}));
					}
					return json_value::object({{"ranks", json_value::array(std::move(groups))}});
				};
				payload.fields.back().second.fields.emplace_back("rankProfiles", json_value::object({{"left", profile(output.identity().left)}, {"right", profile(output.identity().right)}}));
			}
			return payload;
		}
