#include "spectator_channel_fixture.h"
#include "failing_allocations.h"
#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#endif

using namespace watch_fixture;

PBD_TEST(PbdSpectatorChannel, ARoundWitnessStillToComeHoldsTheLargestLookahead)
{
	// An in-game select's begin_game cannot name the rule; its round witness may name an L from the round's first tick. Until
	// it comes the watched game holds the largest L, so the frame running when it arrives already has the frames it reads.
	sample_document f;
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
	check(!f.input.throw_break_setting().any());
	check(f.input.lookahead_frames() == pbd::throw_break::max_lookahead, "the largest L while the witness may name one");
	const native_round round{4, 1, {0x1234, 0xabcd}};
	f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json()));
	check(f.input.lookahead_frames() == 0, "a witness that names no L leaves none held");
	sample_document g;
	g.prepare();
	g.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":2,"left":2,"right":1},)");
	check(g.input.lookahead_frames() == 2, "a named L holds only that many");
	sample_document h;
	h.prepare();
	h.begin();
	check(h.input.lookahead_frames() == 0, "a fixed set without the rule holds none");
}

PBD_TEST(PbdSpectatorChannel, AFrameBeforeTheLoadWaitsForTheNextOne)
{
	// The watched game may leave mode_init only when the next frame is a load. That frame can be the first of the next file.
	namespace scene = pbd::supported_game::scene;
	sample_document f;
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 1, false, 0x40, {}, 1, scene::mode_init);
	check(f.input.poll_input(test_hash));
	check(!f.input.reserve(), "its successor is not here yet");
	f.packet(2, 1, 1, 1, 1, false, 0x40, {}, 1, scene::resource_load);
	check(f.input.poll_input(test_hash));
	check(f.input.reserve() && f.input.following_scene() == scene::resource_load);
}

PBD_TEST(PbdSpectatorChannel, ASkippedFighterKeepsItsComparisonAfterTheStreamRetiresIt)
{
	namespace rule = pbd::throw_break;
	sample_document f;
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":3,"left":2,"right":2},)");
	f.packet(1, 1, 0, 0, 21);
	check(f.input.poll_input(test_hash));
	rule::port_record last;
	for (u32 tick = 0; tick <= 18; ++tick)
	{
		f.play(tick);
		rule::port_record record;
		rule::carry(record, &last, tick);
		rule::retain_comparison(record, tick, [&](u32 source)
			{
				return f.input.queued_pad(source, 1);
			});
		record.stepped = tick == 15;
		record.ahead = 2;
		last = record;
	}
	check(!f.input.queued_pad(17, 1));
	rule::lookahead_use use;
	const auto next = rule::read_word_ahead(use, rule::escape_view{0x20}, last, 1, 18, 2,
		[&](std::uint16_t port, u32 source)
		{
			return f.input.queued_pad(source, port);
		});
	check(next && next->held == 0x20 && !next->pressed && use.previous_source == 17 && use.previous_word == 0x20);
}

PBD_TEST(PbdSpectatorChannel, TheThrowBreakRuleHoldsFramesAheadAndKeepsEachPacketsReport)
{
	// A watched game that reads ahead (its begin_game's throwBreakLookahead) runs a tick only once the stream holds the frames
	// L past it, so the next packet is read before the current one is consumed; each packet still gets its own consumed
	// report when its last frame runs. The game's last frames run without frames after them.
	sample_document f;
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":3,"left":3,"right":2},)");
	check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 2}});
	f.packet(1, 1, 0, 0, 2);
	check(f.input.poll_input(test_hash));
	check(!f.input.reserve(), "two frames are not enough to run the first with L 3");
	f.packet(2, 1, 2, 2, 2);
	check(f.input.poll_input(test_hash));
	check(!f.input.queued_pad(0, 0), "nothing is read before a frame is reserved");
	const auto first = f.input.reserve();
	check(first && first->boundary == 0, "the first frame, with three more held");
	check(f.input.queued_pad(3, 0) == std::uint16_t{0x40} && f.input.queued_pad(2, 1) == std::uint16_t{0x20} && !f.input.queued_pad(4, 0),
		"the pads of the frames held, and none past them");
	check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}) && f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
	check(f.input.queued_pad(0, 0) == std::uint16_t{0x40} && f.input.queued_pad(3, 1) == std::uint16_t{0x20},
		"the battle's throw read follows the two-port post and still needs that tick and its queued lookahead");
	check(!f.input.reserve(), "the second frame waits for the frame L past it");
	f.packet(3, 1, 4, 4, 3);
	check(f.input.poll_input(test_hash));
	f.play(1);
	check(!f.input.queued_pad(0, 0), "only the most recent posted tick is retained behind the queue");
	// The consumed report of packet `chunk`, as many as there are.
	const auto consumed = [&](u32 chunk, u32 through)
	{
		u32 found = 0;
		for (u32 serial = 1; std::filesystem::exists(f.directory / ("spectator-native-" + std::to_string(serial) + ".json")); ++serial)
		{
			const auto text = f.report(serial);
			found += text.find("\"consumed\"") != std::string::npos && text.find("\"chunkSerial\":" + std::to_string(chunk) + ",") != std::string::npos &&
			         text.find("\"through\":" + std::to_string(through) + ",") != std::string::npos;
		}
		return found;
	};
	check(consumed(1, 2) == 1 && !consumed(2, 4), "packet 1's report when its last frame runs, and not yet packet 2's");
	f.play(2);
	f.play(3);
	check(consumed(2, 4) == 1, "packet 2's report");
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":7");
	f.play(4);
	f.play(5);
	f.play(6);
	check(consumed(3, 7) == 1 && consumed(1, 2) == 1 && f.input.consumed() == 7, "the last frames run once the game's end is known");
	// Without the rule, a packet is read only once the one before is consumed, as before.
	sample_document plain;
	plain.prepare();
	plain.begin();
	plain.packet(1, 1, 0, 0, 2);
	plain.packet(2, 1, 2, 2, 2);
	check(plain.input.poll_input(test_hash) && plain.input.poll_input(test_hash));
	plain.play(0);
	plain.play(1);
	check(!plain.input.reserve(), "the second packet waits until the first is consumed");
	check(plain.input.poll_input(test_hash));
	plain.play(2);
}

PBD_TEST(PbdSpectatorChannel, TheBackgroundWritesTheSameReportsInOrder)
{
	const auto reports = [](bool background)
	{
		sample_document f(false, {}, background);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0);
		f.play(1);
		check(!f.input.close("window_closed") && f.input.flush());
		std::vector<std::string> out;
		for (u32 serial = 1; std::filesystem::exists(f.directory / ("spectator-native-" + std::to_string(serial) + ".json")); ++serial)
			out.push_back(f.report(serial));
		return out;
	};
	const auto written = reports(true);
	check(written.size() == 4 && written == reports(false), "prepared, received, consumed and stopped, all on disk after the wait");
}

PBD_TEST(PbdSpectatorChannel, AFailedReportThreadStartsAtSerialOneOnTheOwner)
{
	sample_document f;
	bool attempted = false;
	auto reports = report_writer::open_reports(f.directory, true, [&](const auto&) -> pbd::numbered_files::outgoing_series
		{
			attempted = true;
			throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
		});
	check(attempted && !reports.send("prepared") && !reports.send("received") && !reports.send("consumed"));
	check(f.report(1) == "prepared" && f.report(2) == "received" && f.report(3) == "consumed");
	check(reports.flush());
}

PBD_TEST(PbdSpectatorChannel, TheOwnerKeepsADeniedReceiptWhileServicingControls)
{
	sample_document f;
	auto reports = report_writer::open_reports(f.directory, true, [](const auto&) -> pbd::numbered_files::outgoing_series
		{
			throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
		});
	check(!reports.send("prepared"));
	f.write("spectator-native-2.json", "Occupied serial");
	check(!reports.send("received") && !reports.send("consumed"));
	reports.poll();
	check(!reports.error() && reports.sent() == 3 && f.report(2) == "Occupied serial");
	check(!std::filesystem::exists(f.directory / "spectator-native-3.json"));
	check(std::filesystem::remove(f.directory / "spectator-native-2.json"));
	reports.poll();
	check(f.report(2) == "received");
	check(!reports.send("stopped") && reports.flush());
	check(f.report(3) == "consumed" && f.report(4) == "stopped");
}

PBD_TEST(PbdSpectatorChannel, AReportThatCannotBeWrittenYetWaitsAndTheWatchGoesOn)
{
	sample_document f(false, {}, true);
	f.write("spectator-native-2.json", "Occupied serial");
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0);
	f.play(1);
	check(f.input.healthy() && f.input.consumed() == 2 && f.report(2) == "Occupied serial");
	check(!std::filesystem::exists(f.directory / "spectator-native-3.json"));
	check(std::filesystem::remove(f.directory / "spectator-native-2.json"));
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!std::filesystem::exists(f.directory / "spectator-native-3.json") && std::chrono::steady_clock::now() < until)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	check(f.input.flush() && f.report(2).find("\"received\"") != std::string::npos && f.report(3).find("\"consumed\"") != std::string::npos,
		"the reports that waited, in their order");
}

PBD_TEST(PbdSpectatorChannel, ABlockedReceiptPausesIntakeAndResumesAtTheSamePacket)
{
	sample_document f(false, {}, true);
	f.prepare();
	check(f.input.flush());
	f.begin();
	f.write("spectator-native-2.json", "Occupied serial");
	constexpr u32 packets = 650;
	for (u32 i = 0; i < packets; ++i)
		f.packet(i + 1, 1, i * 2, i * 2);
	// Each packet takes two places, with ready, ended and the final close still to come.
	constexpr u32 before_pause = (pbd::numbered_files::queued_files - 3) / 2;
	for (u32 i = 0; i < packets; ++i)
	{
		if (i == before_pause)
		{
			check(f.input.poll_input(test_hash) && f.input.healthy() && !f.input.reserve());
			check(f.input.consumed() == i * 2);
			check(std::filesystem::remove(f.directory / "spectator-native-2.json"));
			check(f.input.flush());
		}
		check(f.input.poll_input(test_hash));
		f.play(i * 2);
		f.play(i * 2 + 1);
	}
	check(!f.input.close("window_closed") && f.input.flush());
	for (u32 serial = 2; serial < packets * 2 + 2; ++serial)
	{
		const auto proof = f.report(serial);
		check(proof.find(serial % 2 ? "\"consumed\"" : "\"received\"") != std::string::npos);
		check(proof.find("\"chunkSerial\":" + std::to_string(serial / 2) + ",") != std::string::npos);
	}
	check(f.report(packets * 2 + 2).find("window_closed") != std::string::npos);
}

PBD_TEST(PbdSpectatorChannel, ReportNumbersBelongToTheWholeSession)
{
	using intake = report_writer::intake;
	const auto limit = report_writer::maximum_reports;
	check(report_writer::packet_room(limit - 7, 7, 3) == intake::ready);
	check(report_writer::packet_room(limit - 7, 6, 3) == intake::wait);
	check(report_writer::packet_room(limit - 6, 1280, 3) == intake::failed);
}

PBD_TEST(PbdSpectatorChannel, ARejectedLastReportFailsTheFlushEvenWithAnEmptyQueue)
{
	for (const bool closed : {false, true})
	{
		sample_document f;
		f.prepare();
		check(f.input.flush());
		const std::string too_large(4096, 'x');
		if (closed)
			f.input.close(too_large);
		else
			f.input.refuse(too_large);
		check(!f.input.flush() && f.input.reason() == too_large);
		check(!std::filesystem::exists(f.directory / "spectator-native-2.json"));
	}
}

PBD_TEST(PbdSpectatorChannel, LosingTheLastReportStillCoversTheWatch)
{
	for (const bool closed : {false, true})
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.control(R"("type":"presentation","hidden":false,"catchUp":false,"mode":"watch","leftName":"Left","rightName":"Right",)"
				  R"("score":{"left":0,"right":0},"delayFrames":180)");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true);
		f.control(R"("type":"watch_ui","revision":1,"bar":true,"firstTo":2,"unread":0,"notice":{"id":"n","text":"A notice longer than a short string"})");
		check(!load_presentation(9).hidden && pbd::spectator_ui::load(9).notice && f.input.flush());
		check(f.report(3).find("\"ready\"") != std::string::npos);
		const auto reason = closed ? "window_closed" : "guard_failed";
		{
			const pbd::test::failing_allocations fail;
			if (closed)
				f.input.close(reason);
			else
				f.input.refuse(reason);
		}
		check(!f.input.healthy() && f.input.stopped() == closed && f.input.reason() == reason);
		check(!f.input.flush() && load_presentation(9).hidden && !pbd::spectator_ui::load(9).notice);
		check(!f.input.refuse("late") && f.input.reason() == reason);
		check(!std::filesystem::exists(f.directory / "spectator-native-4.json"));
	}
}

PBD_TEST(PbdSpectatorChannel, AnExpiredReportIsNoticedWithoutAnotherInputPacket)
{
	sample_document f(false, {}, true);
	f.write("spectator-native-1.json", "Occupied serial");
	f.prepare();
	check(!f.input.flush());
	check(!f.input.poll_control() && f.input.reason() == "report_publish_failed");
	check(!f.input.reserve());
}

PBD_TEST(PbdSpectatorChannel, NoReportFollowsOneThatTheBackgroundCouldNotWrite)
{
	sample_document f(false, {}, true);
	f.write("spectator-native-2.json", "Occupied serial");
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash) && !f.input.flush(), "the missing report is known once it was tried");
	f.play(0);
	check(f.input.reserve() && f.input.verify_state(1, 1, 17, 0x8000004e, 7, {11, 22, 33}));
	check(!f.input.commit(0x01000000, 0x12efc, 1, f.completed(), {0x40, 0x20}) && f.input.reason() == "report_publish_failed");
	check(f.report(2) == "Occupied serial" && !std::filesystem::exists(f.directory / "spectator-native-3.json"));
}

PBD_TEST(PbdSpectatorChannel, AControlAnotherProgramHoldsKeepsTheWatch)
{
	sample_document f;
	f.prepare();
	const std::chrono::steady_clock::time_point start{};
	// A folder under the file's name is denied to the reader on every system.
	const auto denied = f.directory / "spectator-control-1.json";
	check(std::filesystem::create_directory(denied));
	check(f.input.poll_control(nullptr, start) && f.input.poll_control(nullptr, start + std::chrono::seconds(30)));
	check(f.input.healthy() && !f.input.game_active());
	check(std::filesystem::remove(denied));
	f.begin();
	check(f.input.game_active(), "the control is read once its writer lets it go");
}

PBD_TEST(PbdSpectatorChannel, CountdownPacketsAndSyncFacts)
{
	{
		// Two 99 s countdowns and a 3,600-frame margin: bounded packets, not one giant start record.
		constexpr u32 intro = 15480;
		sample_document f;
		f.prepare();
		f.begin();
		u32 serial = 0;
		for (u32 first = 0; first <= intro;)
		{
			const u32 count = std::min<u32>(static_cast<u32>(packet_frames), intro + 1 - first);
			f.packet(++serial, 1, first, first, count);
			check(f.input.poll_input(test_hash));
			for (u32 i = 0; i < count; ++i)
			{
				if (first + i < intro)
					check(!f.input.visible());
				f.play(first + i, first + i == intro);
			}
			first += count;
			check(f.input.healthy() && f.input.consumed() == first);
		}
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":" + std::to_string(intro + 1));
		check(f.finish(intro + 1));
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, ~0u, 1);
		check(!f.input.poll_input(test_hash) && f.input.reason() == "sync_facts_invalid");
	}
	{
		sample_document f;
		const auto session = [&](const std::string& keyed, const std::string& ban = "", const std::string& direct = "")
		{
			const std::string policy = "\"sessionStartSkip\":true,\"exitGate\":true,\"phaseDelay\":false,\"battleClockVersion\":2,\"menuHashMask\":0" +
			                           (keyed.empty() ? "" : ",\"keyedDraws\":" + keyed) +
			                           (ban.empty() ? "" : ",\"banJinpachi\":" + ban) +
			                           (direct.empty() ? "" : ",\"directStart\":" + direct);
			f.write("spectator-session.json", "{\"schema\":\"pbd-spectator-session-1\",\"generation\":\"123\",\"bindingDigest\":\"" + hex(identity().binding) +
												  "\",\"build\":\"test-build\",\"compat\":\"test-compat\",\"titleId\":\"NPUB30009\",\"emulatorSha256\":\"" +
												  identity().emulator + "\",\"checkpointSha256\":\"" + identity().checkpoint + "\",\"recipeSha256\":\"" +
												  identity().recipe +
												  "\",\"seed\":77,\"stageId\":17,\"leftCharacterRow\":12,\"rightCharacterRow\":32,\"roundsPerGame\":3,"
												  "\"syncEncoding\":\"pbd-sync-facts-v1\",\"syncDefinition\":\"pbd-peer-sync-v3\","
												  "\"appliedEncoding\":\"pbd-applied-pad-v1\",\"inputPolicy\":{" +
												  policy + "}}");
			return read_manifest(f.directory);
		};
		for (const auto& keyed : {std::string("false"), std::string("true")})
		{
			const auto parsed = session(keyed);
			check(parsed.value && parsed.value->policy_present, keyed);
			check(parsed.value->keyed_draws == (keyed == "true"), keyed);
		}
		for (const auto& keyed : {std::string(), std::string("0"), std::string("\"false\"")})
			check(session(keyed).error == "spectator_input_policy_invalid: keyedDraws", keyed);
		check(session("false", "true").value->ban_jinpachi);
		check(!session("false", "false").value->ban_jinpachi);
		for (const auto& ban : {std::string("null"), std::string("1"), std::string("\"true\"")})
			check(session("false", ban).error == "spectator_input_policy_invalid: banJinpachi", ban);
		check(session("false", "false", "true").value->direct_start);
		check(!session("false", "false", "false").value->direct_start);
		for (const auto& direct : {std::string("null"), std::string("1"), std::string("\"true\"")})
			check(session("false", "false", direct).error == "spectator_input_policy_invalid: directStart", direct);
	}
}

PBD_TEST(PbdSpectatorChannel, TheNextGameCanCrossSegment255)
{
	sample_document f;
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true);
	f.play(1);
	f.control(R"("type":"end_game","gameNumber":1,"finalFrame":2)");
	check(f.finish(2));
	f.begin(2, 2, nullptr, true, fixed_picks + R"("segmentBase":240,)");
	f.packet(2, 2, 0, 2, 2, false, 0x40, {}, 16);
	check(f.input.poll_input(test_hash));
	const auto frame = f.input.reserve();
	check(frame && frame->segment == 256, "the watcher must compare the players' segment, not the stream offset");
	check(f.input.verify_state(2, 256, 17, 0x8000004f, 7, {11, 22, 33}));

	sample_document raw;
	raw.prepare();
	raw.begin();
	raw.packet(1, 1, 0, 0, 2, false, 0x40, {}, 256);
	check(!raw.input.poll_input(test_hash) && raw.input.reason() == "sync_facts_invalid");
}

PBD_TEST(PbdSpectatorChannel, SourceCoordinatesAndInputFaults)
{
	{
		sample_document f;
		check(f.input.healthy() && !f.input.reserve());
		f.prepare();
		f.begin();
		check(!f.input.reserve());
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.consumed() == 0); // Receiving does not establish execution.
		f.play(0, true);
		f.play(1);
		check(f.input.consumed() == 2);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.awaiting_end() && f.finish(2));
		check(!f.input.awaiting_end()); // The next owner poll waits for game 2 instead of proving game 1's end twice.
		f.begin(2, 2);
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2, true);
		f.play(3);
		check(f.input.consumed() == 2 && f.input.healthy()); // Same process/token, monotonically increasing packet serial.
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0, 2, true);
		check(!f.input.poll_input(test_hash) && f.input.consumed() == 0 && !f.input.healthy());
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {pbd::confirmed_hash::unread_region, 22, 33}), "a region that was not read");
		check(!f.input.take_hash_difference());
		check(!f.input.verify_state(0, 1, 17, 0x8000004e, 7, {11, 22, 33}));
		check(f.input.reason() == "native_coordinate_mismatch" && f.input.consumed() == 0);
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		auto row = f.completed();
		row.ports[1].posted = false;
		check(!f.input.commit(0x01000000, 0x12efc, 0, row, {0x40, 0x20}) && f.input.consumed() == 0);
	}
}

PBD_TEST(PbdSpectatorChannel, ComparesOnlySharedRegionsWithoutChangingTheSourceRecord)
{
	const auto facts = pbd::lobby_set::sync_record({.segment = 1, .counter = 0x8000004d, .scene = 17, .mask = 3, .combat = {11, 22, 33}});
	for (const bool exact : {false, true})
	{
		auto binding = identity();
		binding.exact_hashes = exact;
		sample_document f(false, binding);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0, 2, false, 0x40, {}, 1, 17, &facts);
		check(f.input.poll_input(test_hash));
		const auto first = f.input.reserve();
		check(first && first->mask == 3);
		// Only the middle region is common to masks 011 and 110.
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 6, {98, 22, 99}) == !exact);
		check(!f.input.take_hash_difference());
		if (exact)
		{
			check(f.input.reason() == "native_coordinate_mismatch" && f.input.consumed() == 0);
			continue;
		}
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		check(f.input.reserve() && f.input.verify_state(1, 1, 17, 0x8000004e, 2, {98, 23, 99}));
		check(f.input.take_hash_difference() == 1u);
		check(f.input.commit(0x01000000, 0x12efc, 1, f.completed(), {0x40, 0x20}) && f.input.consumed() == 2);
	}
}

PBD_TEST(PbdSpectatorChannel, PostsBothWordsEvenWhenTheInputCounterWasUnread)
{
	sample_document f;
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash) && f.input.reserve());
	check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
	auto row = f.completed();
	row.before_read = false;
	check(f.input.commit(0x01000000, 0x12efc, 0, row, {0x40, 0x20}) && f.input.consumed() == 1);
}

PBD_TEST(PbdSpectatorChannel, TheNextGameWaitsForTheLastPostAndTheLocalExit)
{
	for (const bool valid : {true, false})
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":2,"left":1,"right":1},)");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true);
		f.control(R"("type":"end_game","gameNumber":1,"finalFrame":2)");
		f.begin(valid ? 2 : 3, 2);
		check(f.input.game() == 1 && f.input.games_begun() == 1 && f.input.healthy());
		// The channel already read and bound this immutable serial. It need not open it again on every frame.
		std::filesystem::rename(f.directory / "spectator-control-3.json", f.directory / "held.json");
		f.packet(2, 2, 0, 2);
		check(f.input.lookahead_frames() == 1 && f.input.poll_input(test_hash));
		check(!f.input.queued_pad(2, 0));
		f.play(1);
		check(f.input.poll_control() && f.input.awaiting_end());
		check(f.finish(2));
		const auto ended = json_parser(f.report(5)).parse();
		check(ended.value && is(ended.value->find("proof"), "natural-match-end-v1") && !ended.value->find("localObservation"));
		check(f.input.poll_control() == valid);
		if (valid)
		{
			check(f.input.game() == 2 && f.input.games_begun() == 2 && f.input.consumed() == 0);
			check(f.input.poll_input(test_hash));
			f.play(2, true);
		}
		else
			check(f.input.reason() == "game_control_unverified" && f.input.games_begun() == 1);
	}
}

PBD_TEST(PbdSpectatorChannel, ANewPacketCanArriveBeforeTheEndControlIsRead)
{
	for (const bool complete : {true, false})
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":2,"left":1,"right":1},)");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true);
		f.control(R"("type":"chat","visible":false,"additions":[])");
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash) && !f.input.reserve() && !f.input.queued_pad(2, 0));
		if (!complete)
		{
			f.control(R"("type":"end_game","gameNumber":1,"finalFrame":3)", false);
			check(f.input.reason() == "end_watermark_mismatch");
			continue;
		}
		f.control(R"("type":"end_game","gameNumber":1,"finalFrame":2)");
		f.play(1);
		check(f.finish(2));
		f.begin(2, 2);
		check(f.input.poll_input(test_hash));
		f.play(2, true);
	}
}

PBD_TEST(PbdSpectatorChannel, EndWatermarkAndIntegrity)
{
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Left\",\"rightName\":\"Right\",\"score\":{"
				  "\"left\":0,\"right\":0},\"delayFrames\":180");
		check(load_presentation(9).hidden); // Host presentation cannot expose a game before actual native intro readback.
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true);
		check(!load_presentation(9).hidden);
		f.control("\"type\":\"chat\",\"visible\":true,\"additions\":[{\"messageId\":\"one\",\"authorName\":\"Player\",\"text\":\"GGs\"}]");
		check(pbd::corner_chat::load().count == 1);
		f.control("\"type\":\"chat\",\"visible\":false,\"additions\":[]");
		check(!pbd::corner_chat::load().count);
		f.control("\"type\":\"stop\"");
		check(f.input.stopped() && load_presentation(9).hidden);
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		auto row = f.completed();
		row.ports[0].injected_r3 = 0x80;
		row.ports[0].latched->raw = row.ports[0].latched->effective = 0x80;
		check(!f.input.commit(0x01000000, 0x12efc, 0, row, {0x80, 0x20}));
		check(f.input.reason() == "source_applied_input_mismatch" && f.input.consumed() == 0);
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"analyze\",\"leftName\":\"Left\",\"rightName\":\"Right\",\"score\":{"
				  "\"left\":0,\"right\":0},\"delayFrames\":180");
		f.packet(1, 1, 0, 0, 2, false, 0x840);
		check(f.input.poll_input(test_hash));
		check(load_presentation(9).native_through == 0 && load_presentation(9).history_count[0] == 0);
		f.play(0, true);
		const auto first = load_presentation(9);
		check(first.mode == view_mode::analyze && !first.hidden && first.native_through == 1 && first.history[0][0].held == 0x840 &&
			  first.history[0][0].applied == 0x40);
		f.play(1);
		check(load_presentation(9).history[0][0].frames == 2 && load_presentation(9).native_through == 2);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		f.begin(2, 2);
		check(load_presentation(9).hidden && load_presentation(9).native_game == 2 && load_presentation(9).history_count[0] == 0);
	}
}

PBD_TEST(PbdSpectatorChannel, AFrameThatDiffersIsNotShownAsCombatVerified)
{
	sample_document f;
	f.prepare();
	f.begin();
	f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"analyze\",\"leftName\":\"Left\",\"rightName\":\"Right\",\"score\":{"
			  "\"left\":0,\"right\":0},\"delayFrames\":180");
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash) && f.input.reserve());
	check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {98, 22, 33}), "playback goes on");
	check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
	check(load_presentation(9).native_through == 1 && load_presentation(9).sync_mask == 6);
}

PBD_TEST(PbdSpectatorChannel, InputDeadlineAndWaitControls)
{
	{
		// Input and the awaited game's waiting control each give the players 130 seconds to recover.
		using clock = std::chrono::steady_clock;
		const auto from = clock::time_point{} + std::chrono::hours(1);
		const auto at = [&](int seconds)
		{
			return from + std::chrono::seconds(seconds);
		};
		check(input_wait_outcome(from, std::nullopt, at(129)) == wait_outcome::waiting);
		check(input_wait_outcome(from, std::nullopt, at(130)) == wait_outcome::buffer_timeout);
		check(input_wait_outcome(from, at(50), at(179)) == wait_outcome::waiting);
		check(input_wait_outcome(from, at(50), at(180)) == wait_outcome::source_stalled);
		// A marker from before this wait does not count.
		check(input_wait_outcome(from, from - std::chrono::seconds(1), at(130)) == wait_outcome::buffer_timeout);
		check(input_wait_outcome(from, at(3590), at(3600)) == wait_outcome::waiting);
		check(std::string_view(wait_reason(wait_outcome::buffer_timeout)) == "spectator_buffer_timeout" &&
			  std::string_view(wait_reason(wait_outcome::source_stalled)) == "spectator_source_stalled");
	}
	{
		// The waiting control counts only for the game the watch waits for, while it waits; the cover says what it waits for, and
		// that game's begin_game clears it.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		check(!f.input.between_games());
		f.control("\"type\":\"waiting\",\"gameNumber\":2,\"phase\":\"between_games\"");
		check(!f.input.alive_at() && load_presentation(9).waiting_title.empty());
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		check(f.input.between_games());
		f.control("\"type\":\"waiting\",\"gameNumber\":3,\"phase\":\"next_game\"");
		check(!f.input.alive_at());
		f.control("\"type\":\"waiting\",\"gameNumber\":2,\"phase\":\"between_games\"");
		const auto between = load_presentation(9);
		check(f.input.alive_at() && between.hidden && !between.waiting_title.empty() && between.waiting_text.find("2") != std::string::npos);
		const auto first = *f.input.alive_at();
		f.control("\"type\":\"waiting\",\"gameNumber\":2,\"phase\":\"next_game\"");
		const auto loading = load_presentation(9);
		check(*f.input.alive_at() >= first && loading.hidden && !loading.waiting_title.empty() && loading.waiting_text == "Game 2 is loading.");
		f.begin(2, 2, nullptr, true, "");
		check(!f.input.alive_at() && load_presentation(9).waiting_title.empty() && load_presentation(9).waiting_text.empty() && !f.input.between_games());
		// A malformed marker refuses.
		f.control("\"type\":\"waiting\",\"gameNumber\":3,\"phase\":\"lunch\"", false);
		check(f.input.reason() == "waiting_invalid");
	}
}

PBD_TEST(PbdSpectatorChannel, AFailedAnswerRetriesOnlyForTheSameTurn)
{
	for (const bool replaced : {false, true})
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		const auto turn = [&](int revision)
		{
			const auto id = std::to_string(revision);
			f.control("\"type\":\"watch_ui\",\"revision\":" + id + ",\"bar\":true,\"firstTo\":2,\"unread\":0,\"turn\":{\"id\":\"turn:" +
					  id + "\",\"text\":\"Join Battle\"}");
		};
		turn(1);
		const auto name = "spectator-pad-1.json";
		f.write(name, "Occupied serial");
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::cross);
		check(f.input.healthy() && !f.input.pad_events());
		check(std::filesystem::remove(f.directory / name));
		if (replaced)
			turn(2);
		f.input.read_pad(pbd::pad_bits::cross);
		f.input.read_pad(0);
		if (replaced)
		{
			check(!f.input.pad_events() && !std::filesystem::exists(f.directory / name));
			f.input.read_pad(pbd::pad_bits::cross);
		}
		check(f.input.pad_events() == 1);
		std::ifstream file(f.directory / name, std::ios::binary);
		const std::string text(std::istreambuf_iterator<char>(file), {});
		const auto report = json_parser(text).parse();
		check(report.value && is(report.value->find("button"), "cross") && is(report.value->find("turn"), replaced ? "turn:2" : "turn:1"));
	}
}

PBD_TEST(PbdSpectatorChannel, AFailedPressExpiresAtTheNextReadEvenInAMenu)
{
	for (const bool menu : {false, true})
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		const auto path = f.directory / "spectator-pad-1.json";
		f.write("spectator-pad-1.json", "Occupied serial");
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::circle);
		if (menu)
			check(std::filesystem::remove(path));
		f.input.read_pad(pbd::pad_bits::circle, menu);
		if (!menu)
			check(std::filesystem::remove(path));
		f.input.read_pad(pbd::pad_bits::circle);
		f.input.read_pad(0);
		check(!f.input.pad_events() && !std::filesystem::exists(path));
		f.input.read_pad(pbd::pad_bits::circle);
		check(f.input.pad_events() == 1 && std::filesystem::exists(path));
	}
}

PBD_TEST(PbdSpectatorChannel, PublicationAndReceiptCollisions)
{
	{
		// Complete publication refuses an occupied serial; a held display press retries the same serial once.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		const auto name = "spectator-pad-1.json";
		f.write(name, "Occupied serial");
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::start);
		check(f.input.healthy() && f.input.pad_events() == 0);
		std::ifstream old(f.directory / name, std::ios::binary);
		check(std::string(std::istreambuf_iterator<char>(old), std::istreambuf_iterator<char>()) == "Occupied serial");
		old.close();
		check(std::filesystem::remove(f.directory / name));
		f.input.read_pad(pbd::pad_bits::start);
		check(f.input.pad_events() == 1);
		std::ifstream published(f.directory / name, std::ios::binary);
		const std::string text(std::istreambuf_iterator<char>(published), {});
		const auto report = json_parser(text).parse();
		bool shown = true;
		check(report.value && is(report.value->find("button"), "start") && pbd::json::boolean(report.value->find("shown"), shown) && !shown &&
			  is(report.value->find("generation"), "123") && is(report.value->find("bindingDigest"), hex(identity().binding)));
		f.input.read_pad(pbd::pad_bits::start);
		check(f.input.pad_events() == 1);
	}
	{
		// An occupied native receipt cannot be replaced or advance the actual consumption cursor.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.write("spectator-native-2.json", "Occupied serial");
		f.packet(1, 1, 0, 0);
		check(!f.input.poll_input(test_hash) && !f.input.healthy() && f.input.consumed() == 0);
		check(f.report(2) == "Occupied serial");
	}
	{
		// What a game that crashed while it wrote a report left behind does not stop the next game's report.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.write(".spectator-native-2.tmp", "Half a report");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash) && f.input.healthy());
		check(!f.report(2).empty() && f.report(2) != "Half a report");
	}
}

#ifdef _WIN32
namespace
{
	class pbd_packet_lock
	{
		int m_handle = -1;

	public:
		explicit pbd_packet_lock(const std::filesystem::path& path)
		{
			check(_wsopen_s(&m_handle, path.c_str(), _O_RDWR | _O_BINARY, _SH_DENYRW, 0) == 0);
		}
		~pbd_packet_lock()
		{
			if (m_handle != -1)
				_close(m_handle);
		}
		pbd_packet_lock(const pbd_packet_lock&) = delete;
		pbd_packet_lock& operator=(const pbd_packet_lock&) = delete;
	};
} // namespace

PBD_TEST(PbdSpectatorChannel, AnInputLockKeepsTheReceiptUntilThePacketCanBeChecked)
{
	sample_document f;
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	{
		pbd_packet_lock locked(f.directory / "spectator-input-1.bin");
		check(f.input.poll_input(test_hash) && f.input.poll_input(test_hash));
		check(f.input.healthy() && f.input.consumed() == 0 && !f.input.reserve());
	}
	check(f.input.poll_input(test_hash));
	f.play(0);
	f.play(1);
	check(f.input.healthy() && f.input.consumed() == 2);
}

#endif
