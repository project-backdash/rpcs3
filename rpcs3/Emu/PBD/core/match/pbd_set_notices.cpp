#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/core/match/pbd_drawn_value.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <atomic>

namespace pbd::set_notices
{
	namespace
	{
		std::atomic<u64> handoff_generation{0}, handoff_at_ms{0};
		drawn_value<snapshot> published;
	} // namespace

	plate plate_for(set_mode mode, const std::optional<pbd::rank_stakes::placement>& placing, u32 rank) noexcept
	{
		if (mode == set_mode::lobby)
			return {};
		if (mode == set_mode::ranked && placing && placing->total)
			return {plate::kind::placing, 0, placing->done, placing->total};
		return {plate::kind::rank, pbd::game_profile::rank_byte(rank), 0, 0};
	}

	// Compare and copy the same drawn fields, including captions that can change within a scene.
	template <typename Snapshot, typename Field>
	static void visit_view(Snapshot& out, const set_view& set, Field field)
	{
		field(out.active, true);
		field(out.mode, set.mode);
		// A lobby room whose players' ranks are known shows them the way a Quick Match does.
		const auto plate_mode = set.mode == set_mode::lobby && set.rank_profiles ? set_mode::quick : set.mode;
		for (u32 player = 0; player < 2; ++player)
		{
			field(out.sides[player].name, set.names[player]);
			field(out.sides[player].character, set.characters[player]);
			field(out.sides[player].shown, plate_for(plate_mode, set.placements[player], set.ranks[player]));
		}
		field(out.local, std::min<u32>(set.local, 1));
		field(out.game_number, set.game_number);
		field(out.first_to, set.first_to);
		field(out.games, set.games);
		field(out.replay, set.replay);
		field(out.stakes, set.mode == set_mode::ranked ? set.stakes : std::nullopt);
		field(out.game_stakes, set.game_stakes);
		field(out.plate_drawn, set.plate_drawn);
		field(out.promoted, set.promoted);
		field(out.now, set.now);
		field(out.first_intro, set.first_intro);
		field(out.intro_side, std::min(set.intro_side, no_side));
	}

	snapshot compose(const set_view& set)
	{
		snapshot out;
		visit_view(out, set, [](auto& target, const auto& value)
			{
				target = value;
			});
		return out;
	}

	bool publish_view(u64 generation, const set_view& set)
	{
		if (published.read([&](const snapshot& current)
				{
					bool same = current.generation == generation;
					visit_view(current, set, [&](const auto& target, const auto& value)
						{
							same = same && target == value;
						});
					return same;
				}))
			return false;
		return pbd::try_optional([&] { publish(generation, compose(set)); });
	}

	std::array<plate, 2> plates(u64 generation)
	{
		return published.read([&](const snapshot& current) -> std::array<plate, 2>
			{
				if (current.active && current.generation == generation)
					return {current.sides[0].shown, current.sides[1].shown};
				return {};
			});
	}

	bool intro_pill(const snapshot& set) noexcept
	{
		return set.active && set.mode == set_mode::ranked && set.now == screen::character_intro && set.first_intro &&
		       set.intro_side < 2 && set.sides[set.intro_side].shown.shown == plate::kind::placing && !set.game_stakes[0] &&
		       !set.game_stakes[1];
	}

	bool life_plate(const snapshot& set, u32 player) noexcept
	{
		return player < 2 && set.active && set.mode == set_mode::ranked && set.sides[player].shown.shown == plate::kind::placing &&
		       set.plate_drawn[player] && !set.promoted[player] &&
		       (set.now == screen::round_intro || set.now == screen::fight || set.now == screen::knockout);
	}

	stake_word word_for(const pbd::rank_stakes::game_stake& stake) noexcept
	{
		return stake.promotion ? stake_word::promotion : stake.demotion ? stake_word::demotion :
		                                                                  stake_word::none;
	}

	stake_word stake_for(const snapshot& set, u32 player, const std::array<u32, 2>& games) noexcept
	{
		if (!set.stakes || player > 1)
			return stake_word::none;
		return word_for(pbd::rank_stakes::at(*set.stakes, player, games, set.first_to));
	}

	std::string upper(std::string_view text)
	{
		std::string out(text);
		for (auto& c : out)
			if (c >= 'a' && c <= 'z')
				c = static_cast<char>(c - 'a' + 'A');
		return out;
	}

	std::string cover_caption(const snapshot& set, bool waiting)
	{
		if (waiting)
			return game_headline(set.game_number) + " \xC2\xB7 " + first_to_caption(set.first_to);
		return set.replay ? std::string("DRAW \xC2\xB7 PLAYED AGAIN") : first_to_caption(set.first_to);
	}

	std::string sets_to_go(u32 done, u32 total)
	{
		if (done >= total)
			return "1 more set";
		const u32 left = total - done;
		return std::to_string(left) + (left == 1 ? " set to go" : " sets to go");
	}

	std::string opponent_caption(const pbd::game_overlay::opponent_result& result)
	{
		if (result.shown.shown == plate::kind::rank)
			return "MMR " + std::to_string(result.rating);
		if (result.shown.shown != plate::kind::placing)
			return {};
		const u32 left = result.shown.total > result.shown.done ? result.shown.total - result.shown.done : 1;
		return std::to_string(left) + (left == 1 ? " set to rank" : " sets to rank");
	}

	std::string headline(const pbd::game_overlay::snapshot& panel)
	{
		using pbd::game_overlay::rank_change;
		if (panel.rank.kind == rank_change::up)
			return "RANK UP";
		if (panel.rank.kind == rank_change::attained)
			return "RANK ATTAINED";
		return upper(panel.title);
	}

	std::string score_caption(const pbd::game_overlay::snapshot& panel)
	{
		return panel.kind == pbd::game_overlay::panel_kind::post_set ? std::string("SET COMPLETE") : first_to_caption(panel.score.first_to);
	}

	std::string_view rival_line(const pbd::game_overlay::snapshot& panel) noexcept
	{
		if (!panel.rival.empty())
			return panel.rival;
		return panel.timer.present ? std::string_view(panel.timer.detail) : std::string_view{};
	}

	std::optional<u32> countdown_row(const pbd::game_overlay::snapshot& panel) noexcept
	{
		if (!panel.timer.present || !panel.row_count)
			return std::nullopt;
		return panel.countdown_row ? panel.countdown_row : std::optional<u32>(0);
	}

	std::string rating_change(const pbd::game_overlay::rank_result& rank)
	{
		using pbd::game_overlay::rank_change;
		if (rank.kind == rank_change::attained || rank.kind == rank_change::none)
			return {};
		const auto magnitude = static_cast<u32>(rank.change < 0 ? -static_cast<std::int64_t>(rank.change) : rank.change);
		return (rank.change < 0 ? "\xE2\x88\x92" : "+") + std::to_string(magnitude);
	}

	search_line search_words(bool ranked, std::optional<std::pair<u32, u32>> placing)
	{
		if (!ranked)
			return {"Quick Match", {}};
		if (!placing)
			return {"Ranked", {}};
		return {"Ranked · Placing ", std::to_string(placing->first) + "/" + std::to_string(placing->second)};
	}

	std::string connection_words(u32 delay, u32 rollback, bool relayed)
	{
		return "Connection: Delay " + std::to_string(delay) + "f \xC2\xB7 Rollback " + std::to_string(rollback) + "f \xC2\xB7 " +
		       (relayed ? "Relay" : "Direct");
	}

	std::string leave_words(set_mode mode, bool set_complete, bool done)
	{
		if (done)
			return "Leaving";
		if (mode == set_mode::ranked && !set_complete)
			return "{start}+{select} Hold to forfeit the set";
		return "{start}+{select} Hold to leave";
	}

	flip_look flip_at(const pbd::game_overlay::placing& placement, u64 elapsed_ms) noexcept
	{
		if (placement.after <= placement.before)
			return {placement.before, false, placement.before, 0.f};
		flip_look out{placement.before, false, placement.before, 0.f};
		if (elapsed_ms >= flip_lamp_ms)
		{
			out.lamps = placement.after;
			out.flash = elapsed_ms < flip_settle_ms;
		}
		if (elapsed_ms >= flip_number_ms)
		{
			out.count = placement.after;
			out.to_go = std::min(1.f, static_cast<float>(elapsed_ms - flip_number_ms) / static_cast<float>(flip_settle_ms - flip_number_ms));
		}
		return out;
	}

	panel_look look_of(const pbd::game_overlay::snapshot& panel) noexcept
	{
		using pbd::game_overlay::panel_kind;
		using pbd::game_overlay::rank_change;
		if (panel.selection_transition)
			return panel_look::cover;
		if (panel.question.present)
			return panel_look::question;
		if (panel.kind == panel_kind::post_set)
		{
			if (panel.rank.kind == rank_change::up || panel.rank.kind == rank_change::attained)
				return panel_look::rank_headline;
			if (panel.placement.present)
				return panel_look::placement;
			if (panel.rank.kind == rank_change::down || panel.rank.kind == rank_change::same)
				return panel_look::rank_line;
			return panel_look::result;
		}
		return panel.row_count ? panel_look::between : panel_look::prompt;
	}

	std::vector<pbd::control_bar::prompt> prompts(const pbd::game_overlay::snapshot& panel)
	{
		std::vector<pbd::control_bar::prompt> out;
		u32 open = 0;
		for (u32 i = 0; i < panel.row_count && i < pbd::game_overlay::max_rows; ++i)
			open += panel.rows[i].enabled ? 1u : 0u;
		if (!open)
			return out;
		if (open >= 2)
			out.push_back({"{dpad:ud}", "Move"});
		if (!panel.confirm.empty())
			out.push_back({"{cross}", panel.confirm});
		if (!panel.back.empty())
			out.push_back({"{circle}", panel.back});
		return out;
	}

	u64 flip_key(const pbd::game_overlay::snapshot& panel) noexcept
	{
		const auto& placement = panel.placement;
		if (!placement.present || placement.after <= placement.before)
			return 0;
		return (panel.command_serial << 16) | (u64{placement.before} << 8) | placement.after;
	}

	void hand_off(u64 generation, u64 now_ms) noexcept
	{
		handoff_at_ms.store(now_ms, std::memory_order_relaxed);
		handoff_generation.store(generation, std::memory_order_release);
	}

	float handoff_shade(u64 generation, u64 now_ms) noexcept
	{
		if (!generation || handoff_generation.load(std::memory_order_acquire) != generation)
			return 0.f;
		const u64 at = handoff_at_ms.load(std::memory_order_relaxed);
		return handoff_fade(now_ms > at ? now_ms - at : 0);
	}

	void publish(u64 generation, snapshot value)
	{
		published.publish(generation, std::move(value));
	}
	u64 revision()
	{
		return published.revision();
	}
	snapshot load()
	{
		return published.load();
	}
} // namespace pbd::set_notices
