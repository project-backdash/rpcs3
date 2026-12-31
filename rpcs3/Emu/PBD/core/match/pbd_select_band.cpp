#include "Emu/PBD/core/match/pbd_select_band.h"
#include "Emu/PBD/core/match/pbd_drawn_value.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::select_band
{
	namespace
	{
		drawn_value<snapshot> published;
	} // namespace

	std::string display_name(std::string_view raw)
	{
		std::string kept;
		for (const char c : raw)
			if (c >= 0x20 && c <= 0x7e)
				kept += c;
		const auto first = kept.find_first_not_of(' ');
		if (first == std::string::npos)
			return std::string(unnamed_opponent);
		kept = kept.substr(first, kept.find_last_not_of(' ') - first + 1);
		if (kept.size() > name_limit)
			kept.resize(name_limit);
		while (kept.back() == ' ')
			kept.pop_back(); // a cut can end on a space; the first character is not one
		return kept;
	}

	snapshot compose(const pbd::select_timer::band& countdown, const pbd::select_timer::view& now, u32 local_role, std::string_view opponent)
	{
		using namespace pbd::select_timer;
		snapshot out;
		if (!now.verified || !now.vs_mode || now.scene != supported_game::scene::character_select || local_role > 1 ||
			(countdown.chooser && *countdown.chooser > 1))
			return out;
		const std::string name = display_name(opponent);
		if (countdown.current == phase::character && countdown.chooser)
		{
			// Change character: both screens count the chooser's countdown.
			const u32 chooser = *countdown.chooser;
			if (chooser == local_role)
			{
				out.title = "Choose your fighter";
				out.detail = name + " keeps the same fighter";
			}
			else
			{
				out.title = std::string(kept_fighter_title);
				out.detail_waiting = countdown.choosing[chooser];
				out.detail = name + (out.detail_waiting ? " is choosing a new fighter" : " is ready");
			}
		}
		else if (countdown.current == phase::character)
		{
			out.title = "Choose your fighter";
			out.detail_waiting = countdown.choosing[local_role ^ 1u];
			out.detail = name + (out.detail_waiting ? " is choosing" : " is ready");
		}
		else if (countdown.current == phase::stage && now.stage_open)
		{
			if (countdown.chooser)
			{
				out.title = std::string(same_stage_title);
				out.detail = std::string(same_stage_detail);
			}
			else if (countdown.random_stage)
			{
				out.title = std::string(random_stage_title);
				out.detail = std::string(random_stage_detail);
			}
			else if (countdown.stage_owner == local_role)
			{
				out.title = "Pick the stage";
				out.hint = std::string(picker_hint);
			}
			else
			{
				out.title = name + " picks the stage";
				if (countdown.stage_owner == 1)
					out.detail = std::string(right_side_rule);
			}
		}
		else
			return out;
		out.visible = true;
		out.seconds = countdown.seconds;
		out.frames = countdown.frames;
		out.total = countdown.total;
		return out;
	}

	bool publish_view(u64 generation, const pbd::select_timer::band& countdown, const pbd::select_timer::view& now, u32 local_role,
		std::string_view opponent) noexcept
	{
		return pbd::try_optional([&] { publish(generation, compose(countdown, now, local_role, opponent)); });
	}

	void publish(u64 generation, snapshot value)
	{
		published.publish(generation, std::move(value));
	}
	void hide(u64 generation)
	{
		publish(generation, {});
	}
	u64 revision()
	{
		return published.revision();
	}
	snapshot load()
	{
		return published.load();
	}
} // namespace pbd::select_band
