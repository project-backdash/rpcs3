#include "pbd_test.h"
#include "test_ppu.h"
#include "test_switches.h"

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/session/pbd_sound_options.h"
#include "Emu/System.h"

#include <map>
#include <string>

using pbd::test::check;

// Stand-in callback words at the real addresses and a site made from them: these tests exercise the plan's checks, not the
// game's code.
static std::uint32_t stand_in_word(std::uint32_t address)
{
	return address * 2654435761u;
}
static const pbd::code_digest::site<14>& test_callbacks()
{
	static const auto code = []
	{
		const auto& addresses = pbd::sound_options::callback_words.addresses;
		std::array<std::uint8_t, 4 * 14> bytes{};
		for (std::size_t i = 0; i < addresses.size(); ++i)
			pbd::bytes::put_be32(bytes.data() + 4 * i, stand_in_word(addresses[i]));
		return pbd::code_digest::site<14>{addresses, pbd::code_digest::of(bytes)};
	}();
	return code;
}

static void sound_memory_checks(std::map<std::uint32_t, std::uint32_t>& memory, const pbd::sound_options::settings& defaults, const auto& read)
{
	using namespace pbd::sound_options;
	const auto good_memory = memory;
	for (const auto address : {pbd::supported_game::scene_address, pbd::supported_game::subscene_address})
	{
		memory[address]++;
		check(make_plan(defaults, read, test_callbacks()).error == "clean_select_scene_required");
		memory.erase(address);
		check(make_plan(defaults, read, test_callbacks()).error == "clean_select_scene_required");
		memory = good_memory;
	}
	memory[setter_opd + 4]++;
	check(make_plan(defaults, read, test_callbacks()).error == "setter_signature_mismatch");
	for (const auto address : callback_words.addresses)
	{
		memory = good_memory;
		memory[address] ^= 1;
		check(make_plan(defaults, read, test_callbacks()).error == "callback_signature_mismatch");
	}
	for (const auto& item : bindings)
	{
		for (const auto address : {item.item, item.item + 8, item.vtable + 12, item.callback_opd, item.callback_opd + 4})
		{
			memory = good_memory;
			memory[address]++;
			check(make_plan(defaults, read, test_callbacks()).error == "preference_layout_mismatch");
		}
	}
	memory = good_memory;
	memory.erase(0x26b564);
	check(!make_plan(defaults, read, test_callbacks()).value);
}

PBD_TEST(PbdSoundOptions, ParsesTheLauncherValue)
{
	using namespace pbd::sound_options;
	const auto defaults = parse("speaker=1;bgm=12;se=12;stage=12");
	check(defaults.value && defaults.value->speaker == 1 && defaults.value->bgm == 12 && defaults.value->se == 12 &&
		  defaults.value->stage == 12);
	const auto loud = parse("stage=14;se=13;bgm=0;speaker=0");
	check(loud.value && loud.value->speaker == 0 && loud.value->bgm == 0 && loud.value->se == 13 && loud.value->stage == 14,
		"any key order, and the game's menu goes to 14");
	check(valid(settings{}) && valid(*loud.value));
	check(!valid(settings{2, 12, 12, 12}) && !valid(settings{1, 15, 12, 12}) && !valid(settings{1, 12, 15, 12}) &&
		  !valid(settings{1, 12, 12, 15}));
	for (const auto bad : {
			 "",
			 "speaker=1;bgm=12;se=12",
			 "speaker=1;bgm=12;se=12;stage=12;speaker=0",
			 "speaker=1;bgm=12;se=12;stage=12;subtitle=0",
			 "speaker=1;bgm=12;se=12;stage=12;",
			 ";speaker=1;bgm=12;se=12;stage=12",
			 "speaker=1;;bgm=12;se=12;stage=12",
			 "speaker=1,bgm=12,se=12,stage=12",
			 "speaker=1\nbgm=12\nse=12\nstage=12",
			 "PBD-SOUND-1\nspeaker=1\nbgm=12\nse=12\nstage=12\nsubtitle=0\n",
			 "speaker=2;bgm=12;se=12;stage=12",
			 "speaker=1;bgm=15;se=12;stage=12",
			 "speaker=1;bgm=12;se=15;stage=12",
			 "speaker=1;bgm=12;se=12;stage=15",
			 "speaker=-1;bgm=12;se=12;stage=12",
			 "speaker=+1;bgm=12;se=12;stage=12",
			 "speaker= 1;bgm=12;se=12;stage=12",
			 "speaker=1 ;bgm=12;se=12;stage=12",
			 "speaker=;bgm=12;se=12;stage=12",
			 "=1;bgm=12;se=12;stage=12",
			 "speaker=4294967296;bgm=12;se=12;stage=12",
			 "SPEAKER=1;bgm=12;se=12;stage=12",
		 })
		check(!parse(bad).value);
	check(parse("speaker=1;bgm=12;se=12;stage=12;subtitle=0").error == "unknown_key");
	check(parse("speaker=1;bgm=12;se=12").error == "missing_key");
	check(parse("speaker=1;bgm=12;se=12;stage=15").error == "out_of_range");
	check(parse(std::string(max_text_bytes + 1, '1')).error == "too_long");
	std::string nul = "speaker=1;bgm=12;se=12;stage=12";
	nul.insert(14, 1, '\0');
	check(!parse(nul).value);
}

PBD_TEST(PbdSoundOptions, PlansTheFourSetters)
{
	using namespace pbd::sound_options;
	namespace game = pbd::supported_game;
	std::map<std::uint32_t, std::uint32_t> memory{{game::scene_address, game::scene::character_select}, {game::subscene_address, game::scene::nothing_pending},
		{setter_opd, setter_entry}, {setter_opd + 4, game::toc}};
	for (const auto address : callback_words.addresses)
		memory[address] = stand_in_word(address);
	for (const auto& item : bindings)
	{
		memory[item.item] = item.vtable;
		memory[item.item + 8] = item.saved_byte;
		memory[item.vtable + 12] = item.callback_opd;
		memory[item.callback_opd] = item.callback_entry;
		memory[item.callback_opd + 4] = game::toc;
	}
	const auto read = [&](std::uint32_t address) -> std::optional<std::uint32_t>
	{
		const auto found = memory.find(address);
		return found == memory.end() ? std::nullopt : std::optional<std::uint32_t>{found->second};
	};
	const auto loud = parse("speaker=0;bgm=0;se=13;stage=14");
	check(loud.value);
	const auto plan = make_plan(*loud.value, read, test_callbacks());
	check(plan.value && plan.value->size() == 4, "the subtitle preference is never called");
	constexpr std::array<setter_request, 4> expected{{{0x106846e4, 0}, {0x106846f0, 0}, {0x106846fc, 13}, {0x10684708, 14}}};
	for (std::size_t i = 0; i < expected.size(); ++i)
		check((*plan.value)[i].item == expected[i].item && (*plan.value)[i].value == expected[i].value);
	for (const auto& item : bindings)
		check(item.saved_byte >= 0x1068496a && item.saved_byte < 0x1068496e, "the saved bytes the setup digest leaves out");

	sound_memory_checks(memory, settings{}, read);
}

PBD_TEST(PbdSoundOptions, ARefusalKeepsPlayingUnlessTheOwnerThreadWasNotPutBack)
{
	using namespace pbd::sound_options;
	check(play_continues({application_status::applied, {}, true, 4}));
	check(play_continues({application_status::waiting, {}, false, 0}));
	check(play_continues({application_status::refused, "clean_select_scene_required", true, 0}));
	check(play_continues({application_status::refused, "setting_readback_mismatch", true, 4}));
	check(std::string_view(refusal_summary({application_status::refused, "clean_select_scene_required", true, 0})) == "No sound setters completed");
	check(std::string_view(refusal_summary({application_status::refused, "guest_call_stopped", true, 2})) == "Sound settings may be partially applied");
	check(std::string_view(refusal_summary({application_status::refused, "setting_readback_mismatch", true, 4})) == "Sound settings could not be verified");
	check(!play_continues({application_status::refused, "owner_context_restore_failed", false, 2}));
}

PBD_TEST(PbdSoundOptions, PendingWorkOfTheThreadKeepsTheRequest)
{
	using namespace pbd::sound_options;
	Emu.SetTestMode();
	const pbd::test::test_switches switches{{"PBD_SOUND_OPTIONS", "speaker=1;bgm=12;se=12;stage=12"}};
	const auto thread = pbd::test::make_ppu("sound-options-test");
	auto& owner = *thread;
	owner.cia = pbd::supported_game::boundary_pc;

	runtime_application application;
	application.configure_environment(static_cast<u64>(Emu.GetEmulationIdentifier()));
	check(application.pending());
	owner.state.store(cpu_flag::dbg_pause + cpu_flag::notify);
	check(application.apply_at_owner_boundary(owner, owner.cia, true).status == application_status::waiting);
	check(application.pending(), "a flag on the thread does not use the request up");
	const auto late = application.apply_at_owner_boundary(owner, owner.cia, false);
	check(late.status == application_status::refused && late.reason == "unsafe_owner_boundary" && play_continues(late));
	check(!application.pending(), "past the first boundary the game keeps its own settings");
}
