#include "pbd_test.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"

#include <algorithm>

using pbd::test::check;

namespace
{
	// The editor's own boot at the stock select, ready to open the shop.
	pbd::custom_editor::observation select_ready()
	{
		using namespace pbd::custom_editor;
		using namespace pbd::supported_game;
		return {true, true, true, editor_user, versus_mode, scene::character_select, scene::nothing_pending, selector_state::character,
			selector_state::character, 0};
	}
} // namespace

PBD_TEST(PbdCustomEditor, CustomizeOwnsItsControllerOnlyInAnOfflineRequest)
{
	using pbd::session_mode::customize_requested;
	check(customize_requested("1", "0", "1", "customize-request.json"));
	check(customize_requested("1", nullptr, "1", "customize-request.json"));
	check(!customize_requested("1", "1", "1", "customize-request.json"));
	check(!customize_requested(nullptr, "0", "1", "customize-request.json"));
	check(!customize_requested("1", "0", "0", "customize-request.json"));
	check(!customize_requested("1", "0", "1", ""));
	check(!customize_requested("1", "0", "1", nullptr));
}

PBD_TEST(PbdCustomEditor, RankOpacityIsLimitedToTheSelectSpriteUpdate)
{
	using namespace pbd::custom_editor;
	check(select_rank_sprite(select_rank_update, select_rank_return));
	check(!select_rank_sprite(select_rank_update, 0x1176bc));
	check(!select_rank_sprite(0x1059cc, select_rank_return));
	check(std::find(profile_draws.begin(), profile_draws.end(), 0x1059cc) == profile_draws.end());
	check(std::find(profile_draws.begin(), profile_draws.end(), editor_initializer) == profile_draws.end());
}

PBD_TEST(PbdCustomEditor, EditingHasNoDeadlineAndExitCapturesOnce)
{
	using namespace pbd::custom_editor;
	namespace pad = pbd::pad_bits;
	flow entry;
	auto value = select_ready();
	check(entry.step(value, pad::start) == action::enter);
	value.selector = value.next_selector = selector_state::shop;
	value.shop = shop_state::menu;
	check(entry.step(value, pad::start) == action::open_items);
	value.shop = shop_state::items;
	for (u32 frame = 0; frame < 72000; ++frame)
		check(entry.step(value, pad::start) == action::wait, "START held since before the shop left it");
	check(entry.step(value, 0) == action::wait);
	check(entry.step(value, pad::start, true) == action::wait && entry.step(value, pad::start) == action::wait, "the press that opened Settings");
	check(entry.step(value, 0) == action::wait);
	check(entry.step(value, pad::start | pad::select) == action::capture);
	check(entry.step(value, 0) == action::wait);
	check(entry.step(value, pad::start) == action::wait);
}

PBD_TEST(PbdCustomEditor, OnlyIsolatedOfflineSelectCanEnter)
{
	using namespace pbd::custom_editor;
	const auto ready = select_ready();
	check(at_select(ready));
	const auto refuse = [&](const char* reason, auto change)
	{
		auto value = ready;
		change(value);
		check(flow{}.step(value) == action::refuse, reason);
	};
	refuse("unverified", [](auto& value)
		{
			value.verified = false;
		});
	refuse("online", [](auto& value)
		{
			value.offline = false;
		});
	refuse("unknown user", [](auto& value)
		{
			value.user = 2;
		});
	refuse("practice", [](auto& value)
		{
			value.mode = pbd::supported_game::practice_mode;
		});
	refuse("in battle", [](auto& value)
		{
			value.scene = pbd::supported_game::scene::round_play;
		});
	refuse("loading resources", [](auto& value)
		{
			value.pending = pbd::supported_game::scene::resource_load;
		});
	refuse("second player", [](auto& value)
		{
			value.user = 1;
		});
	auto waiting = ready;
	waiting.parent_ready = false;
	flow entry;
	check(entry.step(waiting) == action::wait && !entry.renew_timer());
	check(entry.step(ready) == action::enter && entry.renew_timer());
}

PBD_TEST(PbdCustomEditor, SaveIsolationExpiresWithItsEmulationAndWaitingIsBounded)
{
	using namespace pbd::custom_editor;
	pbd::custom_editor::detail::save_generation.store(42);
	pbd::custom_editor::detail::save_blocked.store(true);
	const bool isolated = blocks_saves(42) && !blocks_saves(43);
	pbd::custom_editor::detail::save_blocked.store(false);
	check(isolated && !blocks_saves(42));
	flow entry;
	auto waiting = select_ready();
	waiting.parent_ready = false;
	for (u32 frame = 0; frame < 3600; ++frame)
		check(entry.step(waiting) == action::wait);
	check(entry.step(waiting) == action::refuse);
}

PBD_TEST(PbdCustomEditor, OpensItemsOnceAndInterceptsEveryExitBeforeGameStart)
{
	using namespace pbd::custom_editor;
	for (unsigned exit = 0; exit < 4; ++exit)
	{
		flow entry;
		auto value = select_ready();
		check(entry.step(value) == action::enter);
		value.selector = value.next_selector = selector_state::set_up_again;
		check(entry.step(value) == action::wait);
		value.selector = value.next_selector = selector_state::shop;
		value.shop = 1;
		check(entry.step(value) == action::wait);
		value.shop = shop_state::menu;
		check(entry.step(value) == action::open_items);
		value.shop = shop_state::items;
		check(entry.step(value) == action::wait);
		value.shop = 5;
		check(entry.step(value) == action::wait);
		if (exit == 0)
			value.shop = shop_state::menu;
		if (exit == 1)
			value.shop = 3;
		if (exit == 2)
			value.shop = 6;
		if (exit == 3)
			value.next_selector = selector_state::done;
		check(entry.step(value) == action::capture);
		check(entry.step(value) == action::wait);
	}
	flow premature;
	auto value = select_ready();
	check(premature.step(value) == action::enter);
	value.selector = value.next_selector = selector_state::shop;
	value.shop = 6;
	check(premature.step(value) == action::refuse);
}
