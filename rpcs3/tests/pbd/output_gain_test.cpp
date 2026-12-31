#include "pbd_test.h"
#include "release_on_exit.h"
#include "failing_allocations.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/core/session/pbd_player_audio.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/IdManager.h"
#include "Emu/Audio/audio_utils.h"
#include "Emu/Cell/Modules/cellAudio.h"
#include "Emu/system_config.h"

#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

using pbd::test::check;

PBD_TEST(PbdOutputGain, RememberedMuteAndHostMutePreserveTheChosenLevel)
{
	using namespace pbd::player_audio;
	check(startup_muted(R"({"audio":{"masterVolume":60,"muted":true}})"));
	for (const auto settings : {"", "{}", R"({"audio":{"muted":false}})", R"({"audio":{"muted":"true"}})", "{"})
		check(!startup_muted(settings), settings);
	check(audible_volume(60, false, false) == 60);
	check(audible_volume(60, true, false) == 0);
	check(audible_volume(75, true, true) == 0);
	check(audible_volume(75, false, true) == 0);
	check(audible_volume(75, false, false) == 75);
	check(audible_volume(-1, false, false) == 0 && audible_volume(201, false, false) == 200);
}

namespace
{
	// The player's volume and its mutes as a test found them.
	struct restore_volume
	{
		int configured = static_cast<int>(g_cfg.audio.volume.get());
		int player;
		bool host_muted, user_muted;
		std::uint64_t revision;
		restore_volume()
		{
			auto& s = pbd::player_volume::state();
			std::lock_guard lock(s.mutex);
			player = s.player;
			host_muted = s.muted;
			user_muted = s.player_muted;
			revision = s.launcher_revision;
		}
		~restore_volume()
		{
			auto& s = pbd::player_volume::state();
			std::lock_guard lock(s.mutex);
			s.player = player;
			s.muted = host_muted;
			s.player_muted = user_muted;
			s.launcher_revision = revision;
			g_cfg.audio.volume.set(configured);
		}
	};
} // namespace

PBD_TEST(PbdOutputGain, LivePlayerChoicesCannotReleaseAHostMute)
{
	using namespace pbd::player_volume;
	const restore_volume saved;
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		s.player = -1;
		s.player_muted = s.muted = false;
		g_cfg.audio.volume.set(0);
	}
	check(output() == 0);
	g_cfg.audio.volume.set(75);
	check(output() == 75, "hidden output did not freeze the chosen volume at zero");
	mute();
	check(get() == 75 && output() == 0);
	restore();
	check(output() == 75);
	set(60, false, 1);
	restore();
	check(output() == 60);
	mute();
	set(75, true, 2);
	check(output() == 0 && get() == 75);
	restore();
	check(output() == 0, "a host restore keeps the player's mute");
	set(35);
	check(read().volume == 35 && read().muted && output() == 0);
	mute();
	set(80, false, 3);
	check(output() == 0, "unmuting the player keeps a host mute");
	restore();
	check(output() == 80 && read().revision == 3);
}

PBD_TEST(PbdOutputGain, OnlyTheSupportedTitlePlaysOnTheVolumeCurve)
{
	const restore_volume saved;
	struct running_game
	{
		const pbd::executables::profile* previous = pbd::supported_title::loaded();
		running_game()
		{
			g_fxo->reset();
			g_fxo->init<audio::audio_fxo>();
		}
		~running_game()
		{
			g_fxo->clear();
			pbd::supported_title::note_boot(previous);
		}
	} const game;
	pbd::player_volume::set(50, false, 1);
	pbd::player_volume::restore();
	pbd::supported_title::note_boot(nullptr);
	check(audio::get_volume() == 0.5f, "another game keeps the level its volume names");
	pbd::supported_title::note_boot(&pbd::executables::retail);
	check(audio::get_volume() == 0.25f);
	g_fxo->get<audio::audio_fxo>().audio_muted = true;
	check(audio::get_volume() == 0.0f);
}

namespace
{
	using namespace pbd::output_gain;

	// cellAudio's block: 256 frames of stereo.
	constexpr std::uint32_t block = 256, channels = 2;

	// A block of a full-scale tone: every sample 1, so each output sample is the gain of its frame.
	std::vector<float> tone()
	{
		return std::vector<float>(block * channels, 1.0f);
	}

	// The gain of every frame over `blocks` blocks toward `target`.
	std::vector<float> run(gate& g, std::uint32_t blocks, float target)
	{
		std::vector<float> gains;
		for (std::uint32_t b = 0; b < blocks; ++b)
		{
			auto samples = tone();
			g.apply(samples.data(), channels, block, target);
			for (std::uint32_t frame = 0; frame < block; ++frame)
			{
				check(samples[frame * channels] == samples[frame * channels + 1], "both channels get the same gain");
				gains.push_back(samples[frame * channels]);
			}
		}
		return gains;
	}

	// Opens a gate and lets it settle at `target`.
	void settle(gate& g, float target)
	{
		g.open(fade_in_ms);
		run(g, frames_in(fade_in_ms) / block + 1, target);
	}

	// The first frame at which the gain equals `value`, counted from 1.
	std::size_t reaches(const std::vector<float>& gains, float value)
	{
		for (std::size_t i = 0; i < gains.size(); ++i)
			if (gains[i] == value)
				return i + 1;
		return 0;
	}

	void check_monotonic(const std::vector<float>& gains, bool rising, float largest_step)
	{
		for (std::size_t i = 1; i < gains.size(); ++i)
		{
			const float change = gains[i] - gains[i - 1];
			check(rising ? change >= 0.0f : change <= 0.0f, "the ramp never turns back");
			check(std::fabs(change) <= largest_step, "no frame jumps further than one ramp step");
		}
	}
} // namespace

PBD_TEST(PbdOutputGain, AClosedGateOutputsSilenceWhateverTheVolume)
{
	gate g;
	for (const float target : {1.0f, 0.36f, 4.0f})
	{
		auto samples = tone();
		g.apply(samples.data(), channels, block, target);
		for (const float sample : samples)
			check(sample == 0.0f, "nothing is heard before the gate opens");
	}
	check(!g.opened());
}

PBD_TEST(PbdOutputGain, TheFirstFrameOpensOnlyARunWithoutTheInputHook)
{
	gate hooked;
	hooked.first_frame(true);
	check(!hooked.opened(), "the input probe opens the gate itself, after the start sync");
	gate plain;
	plain.first_frame(false);
	check(plain.opened());
}

PBD_TEST(PbdOutputGain, HiddenPreparationAndReturningToTheLauncherStaySilent)
{
	check(initially_visible(nullptr, nullptr) && initially_visible("", "0"));
	check(!initially_visible("host", "0") && !initially_visible(nullptr, "1"));
	gate g(nullptr, false);
	g.first_frame(false);
	for (const auto sample : run(g, 300, level(65)))
		check(sample == 0.0f);
	g.visible(true);
	check(run(g, frames_in(fade_in_ms) / block + 2, level(65)).back() == level(65));
	g.visible(false);
	for (const auto sample : run(g, 1, level(65)))
		check(sample == 0.0f);
	// A changed volume while hidden is restored without changing the player's choice or other host mutes.
	for (const auto sample : run(g, 2, level(40)))
		check(sample == 0.0f);
	g.visible(true);
	check(run(g, frames_in(fade_in_ms) / block + 2, level(40)).back() == level(40));
	g.visible(false);
	g.visible(true);
	check(run(g, 2, 0.0f).back() == 0.0f);
}

PBD_TEST(PbdOutputGain, TheFirstOpeningFadesInOverItsFadeLength)
{
	gate g;
	g.open(fade_in_ms);
	const auto gains = run(g, frames_in(fade_in_ms) / block + 2, 1.0f);
	check(reaches(gains, 1.0f) == frames_in(fade_in_ms), "the fade lands on the volume at its last frame");
	check(gains.front() > 0.0f && gains.front() < 0.0001f, "the fade starts from silence");
	check_monotonic(gains, true, 1.0f / static_cast<float>(frames_in(fade_in_ms)) * 1.01f);
	g.open(10);
	check(g.opened(), "a second open changes nothing");
}

PBD_TEST(PbdOutputGain, AMuteReachesSilenceIn20msAndARestoreReturnsIn250ms)
{
	gate g;
	settle(g, 1.0f);
	const auto down = run(g, 8, 0.0f);
	check(reaches(down, 0.0f) == frames_in(fall_ms), "a mute is silent after 20 ms");
	check(frames_in(fall_ms) == 960);
	check_monotonic(down, false, 1.0f / 960.0f * 1.01f);
	const auto up = run(g, frames_in(rise_ms) / block + 2, 1.0f);
	check(reaches(up, 1.0f) == frames_in(rise_ms), "a restore is back at the volume after 250 ms");
	check(frames_in(rise_ms) == 12000);
	check_monotonic(up, true, 1.0f / 12000.0f * 1.01f);
}

PBD_TEST(PbdOutputGain, AMuteDuringTheFadeInKeepsTheFadeForTheFirstRise)
{
	gate g;
	g.open(fade_in_ms);
	run(g, 10, 1.0f);
	run(g, 10, 0.0f);
	const auto again = run(g, frames_in(fade_in_ms) / block + 2, 1.0f);
	check(reaches(again, 1.0f) == frames_in(fade_in_ms), "the player hears the whole fade-in once");
}

PBD_TEST(PbdOutputGain, AVolumeStepGlidesFromWhereTheGainIs)
{
	gate g;
	settle(g, level(60));
	const auto louder = run(g, frames_in(rise_ms) / block + 2, level(65));
	check(reaches(louder, level(65)) == frames_in(rise_ms));
	check(louder.front() > level(60) && louder.front() < level(65));
	// A change in the middle of a ramp starts the next ramp from the gain reached, without a jump.
	const auto half = run(g, 2, 0.0f);
	check(half.back() > 0.0f, "two blocks are less than the 20 ms of a fall");
	const auto back = run(g, 2, level(65));
	check(back.front() > half.back(), "the rise starts from the gain the fall reached");
	check(back.front() - half.back() <= level(65) / 12000.0f * 1.01f);
}

PBD_TEST(PbdOutputGain, AtASettledGainOfOneTheMixIsLeftBitForBit)
{
	gate g;
	settle(g, 1.0f);
	std::vector<float> mixed(block * channels);
	for (std::size_t i = 0; i < mixed.size(); ++i)
		mixed[i] = std::sin(static_cast<float>(i) * 0.37f) * 0.8f + 1e-30f * static_cast<float>(i % 3);
	auto out = mixed;
	g.apply(out.data(), channels, block, 1.0f);
	check(std::memcmp(out.data(), mixed.data(), mixed.size() * sizeof(float)) == 0, "the output is the mix, unchanged");
	// Any other settled gain is one multiply per sample, as the mix's master volume was.
	gate half;
	settle(half, level(50));
	out = mixed;
	half.apply(out.data(), channels, block, level(50));
	for (std::size_t i = 0; i < out.size(); ++i)
		check(out[i] == mixed[i] * 0.25f);
}

PBD_TEST(PbdOutputGain, TheVolumeCurveIsSquaredUpTo100)
{
	check(level(0) == 0.0f);
	check(level(100) == 1.0f);
	check(level(50) == 0.25f);
	check(std::fabs(level(60) - 0.36f) < 1e-6f, "the launcher's default is about 9 dB below full");
	check(std::fabs(20.0f * std::log10(level(60)) + 8.87f) < 0.01f);
	for (int v = 5; v <= 100; v += 5)
		check(level(v) > level(v - 5), "every step is louder than the one below");
	check(level(150) == 1.5f && level(200) == 2.0f, "above 100 the gain stays linear");
	check(level(-5) == 0.0f && level(250) == 2.0f, "out-of-range values are clamped");
}

PBD_TEST(PbdOutputGain, ReplayChecksDoNotUnhideOrUnmuteStandby)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	gate g(&presentation);
	settle(g, 1.0f);
	check(!presentation.can_show() && presentation.hold_audio());
	check(presentation.bound());
	check(!presentation.bound(), "one resident runtime cannot accept a second bind");
	presentation.picture(true);
	presentation.audio(1.0f);
	presentation.submitted(true);
	check(!presentation.ready() && !presentation.can_show(), "accepting the file does not stand for a picture or sound");
	const auto silent = run(g, 2, 1.0f);
	for (const auto sample : silent)
		check(sample == 0.0f);
}

PBD_TEST(PbdOutputGain, ReplaySoundWaitsForVisiblePictureThenRestoresTheCurrentVolume)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	gate g(&presentation);
	check(presentation.bound());
	presentation.play(1234);
	check(presentation.can_show() && presentation.hold_audio());
	presentation.picture(false);
	g.open(fade_in_ms);
	const auto silent = run(g, 2, level(80));
	for (const auto sample : silent)
		check(sample == 0.0f);
	presentation.picture(true);
	check(!presentation.ready(), "a picture alone does not acknowledge restored sound");
	const auto restored = run(g, frames_in(fade_in_ms) / block + 2, level(65));
	check(reaches(restored, level(65)) == frames_in(fade_in_ms));
	check(!presentation.ready(), "mixing alone does not prove the output backend consumed sound");
	presentation.submitted(false);
	check(!presentation.ready(), "a silent output buffer does not prove restored nonzero volume");
	presentation.submitted(true);
	check(presentation.ready() && presentation.boundary() == 1234);
	check(presentation.gain() == level(65) && presentation.audio_us() >= presentation.picture_us());
}

PBD_TEST(PbdOutputGain, ReplayReadinessPreservesAnIntentionalPlayerMute)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	gate g(&presentation);
	check(presentation.bound());
	presentation.play(5);
	presentation.picture(true);
	g.open(fade_in_ms);
	run(g, 1, 0.0f);
	presentation.submitted(false);
	check(presentation.ready() && presentation.gain() == 0.0f);
}

PBD_TEST(PbdOutputGain, EndingReplayStandbyIsTerminalAndImmediatelySilent)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	gate g(&presentation);
	check(presentation.bound());
	presentation.play(3);
	presentation.picture(true);
	settle(g, 1.0f);
	presentation.submitted(true);
	check(presentation.ready());
	presentation.end();
	presentation.play(4);
	presentation.picture(true);
	check(!presentation.can_show() && !presentation.ready() && !presentation.bound());
	for (const auto sample : run(g, 1, 1.0f))
		check(sample == 0.0f, "a stale callback or previous open audio gate cannot revive a closed standby");
}

PBD_TEST(PbdOutputGain, OrdinaryPlaybackNeedsNoStandbyAcknowledgement)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::none);
	gate g(&presentation);
	check(!presentation.active() && presentation.can_show() && !presentation.hold_audio());
	presentation.end();
	settle(g, 1.0f);
	check(!presentation.active() && presentation.can_show());
	for (const auto sample : run(g, 1, 1.0f))
		check(sample == 1.0f);
}

PBD_TEST(PbdOutputGain, HeldMatchWaitsForItsOwnBindAndVisiblePicture)
{
	namespace held = pbd::held_presentation;
	held::lifecycle presentation(held::requested(nullptr, "C:/private/match"));
	gate g(&presentation);
	g.open(fade_in_ms);
	presentation.play(0);
	presentation.picture(true);
	check(!presentation.can_show() && !presentation.bound(), "a replay cannot take a game held for a match");
	for (const auto sample : run(g, 2, level(80)))
		check(sample == 0.0f);
	check(presentation.bound(held::purpose::match));
	check(!presentation.can_show() && presentation.hold_audio(), "taking the match is not yet showing it");
	presentation.play(7);
	check(!presentation.can_show());
	pbd::frame_presentation::frame_tag_queue::record token;
	token.boundary = 7;
	token.session_epoch = 42;
	token.scene = 8;
	token.live = token.accepted = token.flip_head_verified = true;
	token.command = pbd::frame_presentation::command_state::exact;
	check(presentation.play_image(token, 42, true));
	presentation.picture(false);
	for (const auto sample : run(g, 1, level(65)))
		check(sample == 0.0f);
	presentation.picture(true);
	const auto restored = run(g, frames_in(fade_in_ms) / block + 2, level(65));
	check(reaches(restored, level(65)) == frames_in(fade_in_ms), "restore uses the current saved volume");
	check(!presentation.ready());
	presentation.submitted(true);
	check(presentation.ready() && presentation.gain() == level(65) && presentation.boundary() == 7);
	presentation.end();
	check(!presentation.bound(held::purpose::match), "a held fighter is single-use per pristine generation");
	for (const auto sample : run(g, 1, level(65)))
		check(sample == 0.0f);
}

PBD_TEST(PbdOutputGain, HeldMatchRejectsCachedSelectAndUnprovedOrOldVsImages)
{
	namespace held = pbd::held_presentation;
	held::lifecycle presentation(held::purpose::match);
	check(presentation.bound(held::purpose::match));
	pbd::frame_presentation::frame_tag_queue::record token;
	token.boundary = 3;
	token.session_epoch = 42;
	token.scene = 3;
	token.live = token.accepted = token.flip_head_verified = true;
	token.command = pbd::frame_presentation::command_state::via_chain;
	check(!presentation.play_image(token, 42, true));
	token.scene = 8;
	check(!presentation.play_image(token, 41, true));
	check(!presentation.play_image(token, 42, false));
	token.live = false;
	check(!presentation.play_image(token, 42, true));
	token.live = true;
	token.command = pbd::frame_presentation::command_state::mismatch;
	check(!presentation.play_image(token, 42, true));
	token.command = pbd::frame_presentation::command_state::exact;
	token.flip_head_verified = false;
	check(!presentation.play_image(token, 42, true));
	check(!presentation.can_show() && presentation.hold_audio());
	token.flip_head_verified = true;
	check(presentation.play_image(token, 42, true));
	check(presentation.can_show() && presentation.boundary() == 3);
	presentation.rearm();
	check(!presentation.play_image(token, 42, true));
	check(presentation.bound(held::purpose::match));
	token.scene = 12;
	check(presentation.play_image(token, 42, true));
}

PBD_TEST(PbdOutputGain, AVerifiedVsOrBattleImageRecoversAfterBothLoadsWereLost)
{
	namespace held = pbd::held_presentation;
	for (const auto scene : {10u, 11u, 16u, 17u})
	{
		held::lifecycle presentation(held::purpose::match);
		check(presentation.bound_match(true));
		pbd::frame_presentation::frame_tag_queue::record token;
		token.session_epoch = 9;
		token.boundary = 700;
		token.live = token.accepted = token.flip_head_verified = true;
		token.command = pbd::frame_presentation::command_state::exact;
		token.scene = scene;
		check(!presentation.play_image(token, 9, false) && !presentation.play_image(token, 8, true));
		check(presentation.play_image(token, 9, true) && presentation.can_show());
		check(presentation.hold_audio());
		presentation.picture(true);
		check(!presentation.hold_audio());
	}
}

PBD_TEST(PbdOutputGain, HeldLobbySelectShowsAfterAdmissionButFixedPicksWaitForVs)
{
	namespace held = pbd::held_presentation;
	held::lifecycle lobby(held::purpose::match);
	lobby.play(0);
	check(!lobby.can_show(), "a waiting game stays hidden before it has a match");
	check(lobby.bound_match(false));
	check(!lobby.can_show(), "having a match does not yet show the waiting game");
	lobby.play(0);
	check(lobby.can_show(), "in-game picks must be visible at the first live boundary");
	check(lobby.hold_audio(), "sound waits for a visible picture");
	lobby.picture(true);
	check(!lobby.hold_audio());

	held::lifecycle fixed(held::purpose::match);
	check(fixed.bound_match(true));
	fixed.play(0);
	check(!fixed.can_show(), "fixed picks continue hiding the cached character select");
}

PBD_TEST(PbdOutputGain, AStandbyAdmittedAsASpectatorCanJoinDuringAFight)
{
	namespace held = pbd::held_presentation;
	held::lifecycle presentation(held::purpose::match);
	check(!presentation.watching() && presentation.bound_watch() && presentation.watching());
	presentation.play(782);
	check(presentation.can_show() && presentation.boundary() == 782);
	presentation.rearm();
	check(!presentation.watching());
	check(presentation.bound(held::purpose::match));
	presentation.play(0);
	check(!presentation.can_show());
}

PBD_TEST(PbdOutputGain, AColdFixedMatchUsesTheSameVsImageGate)
{
	namespace held = pbd::held_presentation;
	check(held::requested(nullptr, nullptr, "C:/private/set", "1") == held::purpose::match);
	check(held::requested(nullptr, nullptr, "C:/private/set", "0") == held::purpose::none);
	check(held::requested(nullptr, nullptr, "", "1") == held::purpose::none);
	check(held::requested("1", nullptr, "C:/private/set", "1") == held::purpose::conflict);
	held::lifecycle presentation(held::requested(nullptr, nullptr, "C:/private/set", "1"));
	check(!presentation.can_show() && presentation.bound(held::purpose::match));
	presentation.play(0);
	check(!presentation.can_show() && presentation.hold_audio());
}

PBD_TEST(PbdOutputGain, ConflictingHeldPurposesStayHiddenAndSilent)
{
	namespace held = pbd::held_presentation;
	held::lifecycle presentation(held::requested("1", "C:/private/match"));
	gate g(&presentation);
	check(!presentation.bound() && !presentation.bound(held::purpose::match) && !presentation.bound(held::purpose::conflict));
	presentation.play(1);
	presentation.picture(true);
	settle(g, 1.0f);
	presentation.submitted(true);
	check(!presentation.can_show() && !presentation.ready());
	for (const auto sample : run(g, 1, 1.0f))
		check(sample == 0.0f);
}

PBD_TEST(PbdOutputGain, MatchAndReplayCallbacksShareOnePresentationGate)
{
	namespace held = pbd::held_presentation;
	check(held::requested(nullptr, nullptr) == held::purpose::none);
	check(held::requested("0", "") == held::purpose::none);
	check(held::requested("1", "") == held::purpose::replay);
	held::lifecycle replay(held::purpose::replay);
	check(!replay.bound(held::purpose::match) && replay.bound(), "a match cannot take a game held for a replay");
}

PBD_TEST(PbdOutputGain, StandbyPresentationAcknowledgesOnlyTheAdmittedReplay)
{
	namespace standby = pbd::replay_standby;
	const standby::bind_record binding{123, 456, {}, std::string(64, 'a'), std::string(64, 'b'),
		std::string(64, 'c'), std::string(64, 'd')};
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	check(presentation.bound());
	check(standby::presentation_text(binding, presentation).empty());
	check(standby::picture_text(binding, presentation).empty());
	presentation.play(1234);
	presentation.picture(false);
	check(standby::picture_text(binding, presentation).empty(), "hidden picture is not presentation");
	presentation.picture(true);
	const auto picture = pbd::json::json_parser(standby::picture_text(binding, presentation), 64).parse();
	check(picture.value && pbd::json::is(picture.value->find("schema"), standby::picture_schema) &&
			  pbd::json::is(picture.value->find("type"), "picture-ready"),
		"first picture must not wait for audio");
	check(pbd::json::serialize(*picture.value->find("startBoundary")) == "1234");
	check(pbd::json::serialize(*picture.value->find("pictureElapsedUs")) == std::to_string(presentation.picture_us()));
	presentation.audio(0.36f);
	check(standby::presentation_text(binding, presentation).empty(), "mixing is not a device acknowledgement");
	presentation.submitted(true);
	const auto bound = pbd::json::json_parser(standby::bound_text(binding), 64).parse();
	const auto shown = pbd::json::json_parser(standby::presentation_text(binding, presentation), 64).parse();
	check(bound.value && shown.value &&
			  pbd::json::is(shown.value->find("schema"), standby::presentation_schema) &&
			  pbd::json::is(shown.value->find("type"), "presentation-ready"),
		"presentation report does not parse");
	for (const auto* key : {"nativeGeneration", "seed", "checkpointSha256", "emulatorSha256", "recipeSha256", "replaySha256"})
		check(pbd::json::serialize(*shown.value->find(key)) ==
				  pbd::json::serialize(*bound.value->find(key)),
			"presentation acknowledged another binding");
	for (const auto* key : {"nativeGeneration", "seed", "checkpointSha256", "emulatorSha256", "recipeSha256", "replaySha256"})
		check(pbd::json::serialize(*picture.value->find(key)) ==
				  pbd::json::serialize(*bound.value->find(key)),
			"picture acknowledged another binding");
	presentation.end();
	check(standby::presentation_text(binding, presentation).empty(), "ended standby publishes ready");
	check(standby::picture_text(binding, presentation).empty(), "ended standby publishes picture");
}

PBD_TEST(PbdOutputGain, AFailedPictureReportCannotEndPlaybackOrPublishReadinessFirst)
{
	namespace standby = pbd::replay_standby;
	pbd::test::release_on_exit clear_report([]
		{
			standby::current_report() = {};
		});
	const pbd::test::temporary_directory scratch;
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	check(standby::bind_presentation(scratch.path, {123, 456, {}, std::string(64, 'a')}, presentation));
	presentation.play(1234);
	check(standby::playback_publish_presentation(presentation));
	presentation.picture(true);
	presentation.audio(0.36f);
	presentation.submitted(true);
	bool first, second;
	{
		pbd::test::failing_allocations fail;
		first = standby::playback_publish_presentation(presentation);
		second = standby::playback_publish_presentation(presentation);
	}
	auto& report = standby::current_report();
	check(!first && second && !report.picture_published && !report.published && presentation.ready());
	check(standby::playback_publish_presentation(presentation) && report.picture_published && report.published);
}

PBD_TEST(PbdOutputGain, AFailedReportLaunchLeavesTheReplayBound)
{
	namespace standby = pbd::replay_standby;
	pbd::test::release_on_exit clear_report([]
		{
			standby::current_report() = {};
		});
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	check(standby::bind_presentation({}, {123, 456}, presentation, []() -> std::shared_ptr<standby::report_writer>
		{
			throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
		}));
	presentation.play(1234);
	presentation.picture(true);
	check(presentation.can_show() && !standby::current_report().delivery);
	check(!standby::playback_publish_presentation(presentation), "the owner logs the unavailable reporter");
	check(standby::playback_publish_presentation(presentation), "only once");
	check(!standby::bind_presentation({}, {123, 456}, presentation));
}

PBD_TEST(PbdOutputGain, ABindingWithoutMemoryIsToldOnceAndPlays)
{
	namespace standby = pbd::replay_standby;
	pbd::test::release_on_exit clear_report([]
		{
			standby::current_report() = {};
		});
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	const standby::bind_record binding{123, 456, {}, std::string(64, 'a')};
	const std::filesystem::path root(std::string(64, 'r'));
	bool bound;
	{
		pbd::test::failing_allocations fail;
		bound = standby::bind_presentation(root, binding, presentation);
	}
	presentation.play(1234);
	check(bound && presentation.can_show() && !standby::current_report().binding);
	check(!standby::playback_publish_presentation(presentation) && standby::playback_publish_presentation(presentation));
}

// The launcher's folder refusing a report is no playback failure: the report waits for the folder.
PBD_TEST(PbdOutputGain, APresentationReportThatCannotBeWrittenYetKeepsTheReplayPlayingAndArrivesLater)
{
	namespace standby = pbd::replay_standby;
	pbd::test::release_on_exit clear_report([]
		{
			standby::current_report() = {};
		});
	const pbd::test::temporary_directory scratch;
	const auto root = scratch.path / "session";
	const standby::bind_record binding{123, 456, {}, std::string(64, 'a'), std::string(64, 'b'),
		std::string(64, 'c'), std::string(64, 'd')};
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	check(standby::bind_presentation(root, binding, presentation));
	presentation.play(1234);
	presentation.picture(true);
	presentation.audio(0.36f);
	presentation.submitted(true);
	for (int frame = 0; frame < 3; ++frame)
		check(standby::playback_publish_presentation(presentation), "a report that could not be written yet ended playback");
	std::filesystem::create_directory(root);
	const auto shown = root / "replay-standby-presentation.json";
	for (int wait = 0; wait < 500 && !std::filesystem::exists(shown); ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	check(std::filesystem::exists(shown) && std::filesystem::exists(root / "replay-standby-picture.json"));
	check(standby::playback_publish_presentation(presentation));
}

PBD_TEST(PbdOutputGain, RestoringTheAppliedDeviceReplacesAPendingChange)
{
	using enum audio_backend_update;
	cell_audio_config::raw_config applied, pending;
	applied.audio_device = "A";
	auto other = applied;
	other.audio_device = "B";
	check(cell_audio_config::queue_update(applied, pending, applied, NONE, false) == NONE);
	auto queued = cell_audio_config::queue_update(applied, pending, other, NONE, true);
	check(queued == PARAM && pending.audio_device == "B");
	queued = cell_audio_config::queue_update(applied, pending, applied, queued, false);
	check(queued == PARAM && pending.audio_device == "A");
	check(cell_audio_config::queue_update(applied, pending, applied, NONE, true) == PARAM);
}
