// Writes the inputs a fuzzer starts from, made with the tests' own fixtures: pbd_fuzz_seeds <folder>
#include "seed_record.h"
#include "text_readers.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/replay/pbd_replay_projection.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "rpcs3/tests/pbd/replay_game_file_fixture.h"
#include "rpcs3/tests/pbd/pbd_test_directory.h"
#include "rpcs3/tests/pbd/custom_catalogue_fixture.h"
#include "rpcs3/tests/pbd/set_channel_fixture.h"
#include "rpcs3/tests/pbd/spectator_channel_fixture.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
	using pbd::fuzz::reader;

	class seed_writer
	{
		std::filesystem::path root;
		unsigned written = 0;
		struct manifest
		{
			std::set<std::string> earlier;
			std::string records;
		};
		std::map<std::string, manifest> manifests;

		// Only a numbered file still matching its complete old record belongs to this writer.
		void read_previous(const std::string& target, manifest& out) const
		{
			const auto path = root / (target + ".manifest");
			const auto status = std::filesystem::symlink_status(path);
			if (!std::filesystem::exists(status))
				return;
			if (!std::filesystem::is_regular_file(status))
				throw std::runtime_error("Invalid seed manifest " + path.string());
			std::ifstream records(path, std::ios::binary);
			for (std::string line; std::getline(records, line);)
			{
				const auto name = line.substr(0, line.find(' '));
				if (!name.starts_with("seed-") || name.size() <= 5 || name.find_first_not_of("0123456789", 5) != std::string::npos)
					continue;
				const auto seed = root / target / name;
				if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(seed)))
					continue;
				const auto bytes = pbd::small_file::read(seed, 64 * 1024 * 1024);
				if (bytes.value && pbd::fuzz::seed_record(name, *bytes.value) == line)
					out.earlier.insert(name);
			}
			if (!records.eof())
				throw std::runtime_error("Could not read " + path.string());
		}

		static void write(const std::filesystem::path& path, const std::string& bytes)
		{
			const auto status = std::filesystem::symlink_status(path);
			if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status))
				throw std::runtime_error("Invalid seed destination " + path.string());
			std::ofstream file(path, std::ios::binary);
			file << bytes;
			file.close();
			if (!file)
				throw std::runtime_error("Could not write " + path.string());
		}

	public:
		explicit seed_writer(std::filesystem::path folder)
			: root(std::move(folder))
		{
		}
		void put(const char* target, const std::string& bytes)
		{
			std::filesystem::create_directories(root / target);
			auto [it, fresh] = manifests.try_emplace(target);
			auto& state = it->second;
			if (fresh)
				read_previous(target, state);
			const auto name = "seed-" + std::to_string(++written);
			const auto path = root / target / name;
			if (!state.earlier.erase(name) && std::filesystem::exists(std::filesystem::symlink_status(path)))
				throw std::runtime_error("Unowned seed destination " + path.string());
			write(path, bytes);
			state.records += pbd::fuzz::seed_record(name, bytes) + '\n';
		}
		void finish() const
		{
			for (const auto& [target, state] : manifests)
			{
				for (const auto& name : state.earlier)
				{
					const auto path = root / target / name;
					if (std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))
						std::filesystem::remove(path);
				}
				write(root / (target + ".manifest"), state.records);
			}
		}
		void text(reader first, const std::string& bytes)
		{
			put("text", std::string(1, static_cast<char>(first)) + bytes);
		}
	};

	int check_reuse()
	{
		const pbd::test::temporary_directory folder;
		seed_writer first(folder.path);
		first.put("text", "old");
		first.put("text", "retired");
		first.finish();
		const auto directory = folder.path / "text";
		std::ofstream(directory / "seed-99") << "mine";
		seed_writer second(folder.path);
		second.put("text", "new");
		second.finish();
		if (std::filesystem::exists(directory / "seed-2") || pbd::small_file::read(directory / "seed-99", 4).value != "mine")
			return 1;
		std::ofstream(directory / "seed-1") << "edited";
		try
		{
			seed_writer third(folder.path);
			third.put("text", "replacement");
		}
		catch (const std::runtime_error&)
		{
			return pbd::small_file::read(directory / "seed-1", 6).value == "edited" ? 0 : 1;
		}
		return 1;
	}

	void peer_seeds(seed_writer& seeds)
	{
		// The boundary and the segment of the receiver come before the packet (peer.cpp).
		const std::string receiver("\x05\0\0\0\x01\0\0\0", 8);
		for (const std::uint32_t slot : {0u, 1u})
		{
			pbd::peer_message::input_message m;
			m.role = 1;
			m.count = 3;
			m.confirmed = 4;
			m.sync.session = 7;
			m.segment.number = 1;
			m.segment.look_slot = slot;
			std::array<std::uint8_t, pbd::peer_message::max_input_bytes> bytes;
			const auto size = pbd::peer_message::encode_input(m, bytes);
			seeds.put("peer", receiver + std::string(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size)));
		}
		const auto end = pbd::peer_message::encode_end({1, 7, 2, 3});
		seeds.put("peer", receiver + std::string(end.begin(), end.end()));
	}

	void link_seeds(seed_writer& seeds)
	{
		// Steps of link.cpp: 3 sends a right message from the opponent, 7 goes on by a boundary, 8 waits.
		const auto frames = [](unsigned count)
		{
			std::string out;
			for (unsigned k = 0; k < count; ++k)
				out += std::string("\x03\x01\x07\0\x08\x64", 6);
			return out;
		};
		const std::string next_segment("\x0a\x60", 2), round("\x0b", 1), ready = "\x1c" + frames(10) + "\x2c" + frames(10) + "\x2c";
		for (const char start : {'\0', '\x03', '\x04', '\x06', '\x0c'})
			seeds.put("link", start + frames(4) + round + frames(100) + ready + next_segment + frames(20));
		// The path command stages an address, the opponent answers from there, and the path is committed.
		seeds.put("link", std::string("\0", 1) + frames(2) + "\x0d\x03\x05\x1d" + frames(2) + "\x0d\x2d" + frames(2));
		// One word of a message changed: the confirmed tick's hashes, then the delay word, then the segment.
		seeds.put("link", std::string("\0\x01\x01\x28", 4) + std::string("\1\2\3\4\5\6\7\x08\1", 9) +
							  std::string("\x01\x01\x07\xff\xff\xff\xff\1", 8) + std::string("\x01\x01\x0a\2\0\0\0\1", 8));
		seeds.put("link", std::string("\0", 1) + frames(1) + std::string("\x06\0\0\0\0\0\0\0\0", 9));
	}

	void replay_seeds(seed_writer& seeds)
	{
		using namespace pbd::test;
		seeds.put("replay", closed_game);
		seeds.put("replay", with_sync_facts(closed_game));
		seeds.put("replay", pbd::json::serialize(pbd::replay_carry::encode_game_values({})));
		seeds.put("replay", replace(closed_game, R"("capsule":{"qualified":false,"selection":{"roundsToWin":1,"stage":17}})",
								"\"capsule\":" + pbd::json::serialize(open_game_capsule())));
		// A start captured in the middle of a set holds every value that a file can carry.
		const auto capsule = watch_fixture::paired_capsule(watch_fixture::identity(), 13, 440, 4);
		seeds.put("replay", pbd::json::serialize(*capsule.find("carryOver")));
		seeds.put("replay", replace(closed_game, R"("capsule":{"qualified":false,"selection":{"roundsToWin":1,"stage":17}})",
								"\"capsule\":" + pbd::json::serialize(capsule)));
	}

	void text_seeds(seed_writer& seeds)
	{
		using namespace set_fixture;
		seeds.text(reader::json, pbd::test::closed_game);
		seeds.text(reader::paired_start,
			R"({"type":"game_start","capsule":)" + pbd::json::serialize(pbd::test::open_game_capsule()) + "}");
		for (const auto& text : {sample_document, in_game_manifest_text, next_fixed_game, next_selected_game, envelope(next_set_fields)})
			seeds.text(reader::set_channel, text);
		seeds.text(reader::watch_screen,
			R"({"revision":1,"bar":true,"firstTo":3,"unread":2,"scoreStrip":true,"newLine":{"id":"a","author":"b","text":"c"},)"
			R"("notice":{"id":"a","text":"b"},"turn":{"id":"a","text":"b"},"chat":{"tabs":["All","Lobby"],"tab":0,"to":"To: Lobby",)"
			R"("lines":[{"author":"a","text":"b","system":false}]}})");
		seeds.text(reader::chat, R"([{"messageId":"1","authorName":"a","text":"hello"},{"messageId":"2","authorName":"b","text":"\u00e9\u4e2d"}])");
		seeds.text(reader::network_path,
			R"({"schema":"pbd-network-path-1","sessionId":"s","setId":"t","peerSession":1,"keyEpoch":1,"serial":1,"operation":"stage",)"
			R"("proposalSerial":1,"address":"1.2.3.4","port":5})");

		const pbd::rematch::sealed_state played{1, 5700, 0, {{12, 32}, 17}, {3, 2, {100, 100}}};
		seeds.text(reader::rematch, pbd::json::serialize(pbd::rematch::state_json(played)));
		seeds.text(reader::rematch, pbd::json::serialize(pbd::rematch::load_json({.previous_game = 1, .next_game = 2, .end_frame = 5700, .epoch = 1, .selected = played.selected, .rules = played.rules})));
		seeds.text(reader::costumes, pbd::test::custom_table_text(std::vector<std::uint8_t>(pbd::custom_wire::block_bytes, 0xff)));
		seeds.text(reader::drawn_costume, R"({"slot":10,"bytes":"0c00ffffffffffffffffffff"})");
		seeds.text(reader::player_plates, R"({"schema":"pbd-player-plates-1","left":{"name":"a","ranks":[]},"right":{"name":"b"}})");
		seeds.text(reader::base64, "AAEC_-8");
		seeds.text(reader::menu_panel, "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=post_set\ntitle=YOU%20WIN\nrow=1|REMATCH|\nscore=2|LL|A|B\n");
		const std::string bind = R"({"schema":"pbd-match-bind-1","nativeGeneration":"1","checkpointSha256":")" + std::string(64, 'a') +
		                         R"(","emulatorSha256":")" + std::string(64, 'b') + R"(","recipeSha256":")" + std::string(64, 'c') +
		                         R"(","setId":"set-1","seed":1,"spectatorFromStart":false,"peer":{"role":0,"session":7,"localPort":5000,)"
		                         R"("remotePort":5001,"address":"127.0.0.1","throwBreak":{"version":3,"enabled":true}}})";
		seeds.text(reader::match_bind, bind);
		seeds.text(reader::search_badge, "PBD-SEARCH-1\ngeneration=1\nactive=1\nmode=ranked\nstarted=5\n");
		seeds.text(reader::replay_set, R"({"schema":"pbd-replay-set-1","firstTo":2,"left":1,"right":1})");
	}

	// Every value that a game can leave to the next one.
	pbd::json::json_value everything_carried()
	{
		auto saved = *pbd::replay_carry::decode_game_values(*watch_fixture::paired_capsule(watch_fixture::identity(), 13, 440, 4).find("carryOver")).value;
		saved.camera.emplace();
		saved.effects.emplace();
		saved.projection = pbd::replay_carry::stage_projection{0x44000000};
		return pbd::replay_carry::encode_game_values(saved);
	}

	// A recording of three rounds, twelve seconds long, as the launcher saves it.
	std::string three_rounds()
	{
		using json = pbd::json::json_value;
		constexpr std::uint32_t ticks = 720, round_ticks = 240, load_ticks = 20;
		std::vector<std::uint8_t> facts;
		for (std::uint32_t k = 0; k < ticks; ++k)
		{
			const auto record = pbd::lobby_set::sync_record({100 + k, 0, k, k < load_ticks ? 8u : 17u, k < load_ticks ? 0u : 7u, 0, {1, 2, 3}, true});
			facts.insert(facts.end(), record.begin(), record.end());
		}
		const auto pair = [](json left, json right)
		{
			return json::array({std::move(left), std::move(right)});
		};
		const auto carry = everything_carried();
		const auto point = [&](std::uint32_t kind, std::uint32_t ordinal, std::uint32_t offset)
		{
			const auto score = pair(json::number(0), json::number(0));
			return json::object({{"initializer", json::number(kind)}, {"nativeOrdinal", json::number(ordinal)}, {"frameCounter", json::number(offset)},
				{"inputOffset", json::number(offset)}, {"sourceSegment", json::number(0)}, {"generatorContext", json::object()},
				{"scoreResult", pair(score, score)}, {"carryOver", ordinal ? json::object() : carry}});
		};
		std::vector<json> rounds;
		namespace kind = pbd::replay_memory::match_kind;
		for (std::uint32_t k = 0; k < 3; ++k)
			rounds.push_back(json::object({{"schema", json::string(k ? "pbd-round-start-capsule-draft-1" : "pbd-round-start-capsule-draft-2")},
				{"anchor", json::string("before-native-round-initializer")}, {"round", json::number(k + 1)}, {"qualified", json::boolean(false)},
				{"cleanup", k ? point(kind::round_cleanup, k, k * round_ticks - 5) : json{}},
				{"ready", point(k ? kind::later_round : kind::first_round, k, k * round_ticks)}}));
		auto file = pbd::test::replace(pbd::test::closed_game, "\"ticks\":1,\"endTick\":1", "\"ticks\":720,\"endTick\":720");
		file = pbd::test::replace(file, "{\"ticks\":1,", "{\"ticks\":720,");
		file = pbd::test::replace(file, "[[0,0,0]]", "[[0,0,0],[30,64,0],[300,0,32],[600,5,5]]");
		// The second game of its set, which starts from what the first one left.
		file = pbd::test::replace(file, "{\"number\":1,\"capsule\"", "{\"number\":2,\"capsule\"");
		file = pbd::test::replace(file, "\"match\":{\"number\":1,", "\"match\":{\"players\":{\"left\":{\"name\":\"Left\"},\"right\":{\"name\":\"Right\"}},\"number\":2,");
		file = pbd::test::replace(file, "\"stage\":17}}", "\"stage\":17},\"placements\":[{\"done\":1,\"total\":5},null],\"carryOver\":" + pbd::json::serialize(carry) + "}");
		return pbd::test::replace(file, "\"roundCapsules\":[]",
			"\"syncFacts\":{\"encoding\":\"pbd-sync-facts-v1\",\"definition\":\"pbd-peer-sync-v3\",\"data\":\"" +
				pbd::base64::encode(facts, pbd::base64::alphabet::url) + "\"},\"roundCapsules\":" + pbd::json::serialize(json::array(std::move(rounds))));
	}

	void more_text_seeds(seed_writer& seeds)
	{
		using namespace pbd::test;
		seeds.text(reader::costumes, custom_table_text(custom_table()));
		const std::string look = R"("look":{"slot":3,"bytes":"4d0068006500670066ff0308"})";
		seeds.text(reader::drawn_costume, R"({"slot":3,"bytes":"4d0068006500670066ff0308"})");
		seeds.text(reader::capsule_looks, R"({"players":[{)" + look + R"(},{}],"selection":{"leftRow":77,"rightRow":78}})");
		seeds.text(reader::placements, R"([{"done":1,"total":5},null])");
		seeds.text(reader::rank_values, R"({"stakeLeft":1,"stakeRight":2,"promoteLeft":11,"promoteRight":-1})");
		seeds.text(reader::rank_table, R"([{"rank":3,"rows":[12,13]},{"rank":4,"rows":[1]}])");
		seeds.text(reader::stakes_word, std::string("\x09\x11\x09\x11", 4));
		seeds.text(reader::menu_panel, "PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=Set%20complete\nsubtitle=A%20wins\nscore=2|LRL|A|B\n"
									   "fighters=X|Y\nyou=L\ntimer=5|10|T||0\nstatus=S\nnext=N|M\ngame=1|L|3|0|S\ndialog=Q|D\nrow=1|Yes|Play%20again\nbase=1|B|\n");
		const std::string over = "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=post_set\ntitle=YOU%20WIN\nrow=1|REMATCH|\nscore=2|LL|A|B\nyou=L\n";
		seeds.text(reader::menu_panel, over + "rank=up|11|1216|+11\nrival=Koi%20left\nlink=4|Smooth\n");
		seeds.text(reader::menu_panel, over + "placing=2|3|5\nopponent=p2/5|-\ntimer=5|10|T||0\ncountdown_row=0\n");
		seeds.text(reader::menu_panel, "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=challenger\ntitle=A%20NEW%20CHALLENGER\nrow=1|JOIN|\n"
									   "card=BRAVO|Ant|r1\nping=3|96\npill=ranked\n");
		seeds.text(reader::player_plates, R"({"schema":"pbd-player-plates-1","left":{"name":"Left","ranks":[{"rank":3,"rows":[12]}]},"right":{"name":"Right"}})");
		using set_fixture::envelope, set_fixture::envelope_in_game;
		const std::string load = R"("load":)" + pbd::json::serialize(pbd::rematch::load_json({.previous_game = 1, .next_game = 2, .end_frame = 5700, .epoch = 1, .selected = {{12, 32}, 17}, .rules = {3, 2, {100, 100}}}));
		const std::string second_game = R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},)";
		const std::string side = R"({"win":"promote","loss":"demote","winRank":12,"lossRank":10,"placement":{"done":1,"total":5}})";
		for (const auto& fields : {second_game + load, second_game + R"("stage":"random")",
				 std::string(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw")"),
				 set_fixture::next_set_fields + R"(,"left":{"memberId":"left-member","rank":3,"ranks":[{"rank":3,"rows":[12]}]},"stage":{"rule":"fixed","id":17})",
				 set_fixture::next_set_fields + "," + load,
				 std::string(R"("type":"show_post_set","role":"loser","allowedActions":["rematch_same","random_other","leave_seat"],"challengerWaiting":false)"),
				 std::string(R"("type":"choice_rejected","reason":"taken")"), std::string(R"("type":"end_set","reason":"service_lost")"),
				 std::string(R"("type":"stream_status","status":"paused_slow")"),
				 std::string(R"("type":"chat_overlay","visible":true,"additions":[{"messageId":"c","authorName":"Left","text":"GGs"}])"),
				 std::string(R"("type":"vs_cards","visible":true,"mode":"ranked","left":{"character":"Nina"},"right":{"character":"Bryan"})"),
				 R"("type":"rank_stakes","left":)" + side + R"(,"right":)" + side})
		{
			seeds.text(reader::set_channel, envelope(fields));
			seeds.text(reader::set_channel, envelope_in_game(fields));
		}
		const std::string bind = R"({"schema":"pbd-match-bind-1","nativeGeneration":"1","checkpointSha256":")" + std::string(64, 'a') +
		                         R"(","emulatorSha256":")" + std::string(64, 'b') + R"(","recipeSha256":")" + std::string(64, 'c') +
		                         R"(","setId":"set-1","seed":1,"spectatorFromStart":false,"peer":{"role":1,"session":7,"localPort":5000,)"
		                         R"("remotePort":5001,"address":"::1","inputDelay":1,"predictionBound":8,)";
		seeds.text(reader::match_bind, bind + R"("delayRules":{"locked":false,"opponentDelay":3,"floor":1}}})");
		seeds.text(reader::match_bind, bind + R"("autoDelay":{"extra":0,"depth":2,"bothMeasured":true}}})");
		seeds.text(reader::customize, R"({"schema":"pbd-customize-request-1","id":"01234567-89ab-cdef-0123-456789abcdef","characterId":"armor_king",)"
									  R"("slot":3,"bytes":"4d0068006500670066ff0308","filled":[],"pictureDir":"/tmp"})");
		seeds.text(reader::match_return, R"({"schema":"pbd-match-return-1","nativeGeneration":"1","checkpointSha256":")" + std::string(64, 'a') +
											 R"(","checkpoint":"/checkpoint","config":"/c","channel":"/d","environment":{"PBD_CUSTOM_LOOKS":"1"}})");
	}

	void viewer_seeds(seed_writer& seeds)
	{
		seeds.put("replay", three_rounds());
		// Steps of viewer.cpp: 0 plays on, 2 presses the pad, 3 clicks a row.
		namespace pad = pbd::pad_bits;
		const auto press = [](unsigned word)
		{
			return std::string{'\2', static_cast<char>(word), static_cast<char>(word >> 8), '\2', '\0', '\0'};
		};
		const auto file = three_rounds() + std::string(1, '\0') + press(0) + std::string("\0\x40", 2);
		seeds.put("viewer", file + press(pad::left) + press(pad::right) + press(pad::l1) + press(pad::r1) + press(pad::l2) + press(pad::r2));
		seeds.put("viewer", file + press(pad::start) + press(pad::down) + press(pad::cross) + press(pad::circle) + press(pad::triangle) + press(pad::cross));
		seeds.put("viewer", file + press(pad::l3) + press(pad::square) + press(pad::start) + press(pad::circle) + "\1" + press(pad::down) + press(pad::cross));
		// Every page behind Options, the modifier of a taken fighter and its dialog.
		std::string pages;
		for (const unsigned row : {3u, 4u, 5u})
		{
			pages += press(pad::start);
			for (unsigned k = 0; k < row; ++k)
				pages += press(pad::down);
			pages += press(pad::cross) + press(pad::down) + press(pad::cross) + press(pad::circle) + press(pad::circle);
		}
		seeds.put("viewer", file + pages);
		seeds.put("viewer", file + press(pad::r3) + press(pad::square) + press(pad::select) + press(pad::circle) + press(pad::select | pad::circle) +
								press(pad::r3) + press(pad::square) + "\1" + press(pad::up) + press(pad::cross) + press(pad::start) + press(pad::up) + press(pad::cross));
		seeds.put("viewer", file + "\3\1" + std::string("\x83\0\x83\1\x83\2\x83\3\x83\4", 10));
	}

	void spectator_seeds(seed_writer& seeds)
	{
		// The first byte says what follows (spectator.cpp), then come its steps: 1 begins a game, 8 brings frames, 0x0e plays
		// them, 9 ends the game, 0x0a sends another control and 0x0b is the watcher's own pad.
		using namespace watch_fixture;
		const auto other = [](char which)
		{
			return std::string{'\x0a', which, '\0'};
		};
		const std::string frames("\x08\x05\0", 3), early("\x88\x05\0", 3), play = "\x0e";
		const std::string fixed(1, '\0'), select(1, '\x05');
		const std::string pad("\x0b\0\x40\0\x9b\0\0\0\0\0", 10);
		std::string shown;
		for (char which = 0; which < 8; ++which)
			shown += which == 6 ? "" : other(which);
		// Two games, the second one's frames sent before the first has ended, and then its start.
		seeds.put("spectator", fixed + '\1' + shown + frames + play + pad + early + '\x09' + play + '\1' + frames + '\x0d' + play + '\x09');
		// A Rematch, which names its round and loads straight in. Then a drawn game and its replay.
		seeds.put("spectator", fixed + '\x11' + frames + play + '\x09' + '\xd1' + frames + play + '\x09');
		seeds.put("spectator", fixed + '\x11' + frames + play + '\x29' + '\x51' + frames + play + '\x09');
		// Players who pick in the game: the round is named only later.
		seeds.put("spectator", select + '\x21' + frames + other('\6') + other('\5') + play + '\x09' + '\x61' + frames + other('\6') + play);
		// An input file byte by byte, as the fuzzer can change it.
		sample_document f;
		f.packet(1, 1, 0, 0);
		constexpr auto size = header_bytes + 2 * applied_frame_bytes;
		const auto packet = pbd::small_file::read(f.directory / "spectator-input-1.bin", size);
		if (!packet.value || packet.value->size() != size)
			throw std::runtime_error("Incomplete spectator seed packet");
		seeds.put("spectator", fixed + '\1' + '\x13' + *packet.value + "\x04\x04");
		for (const std::uint32_t variant : {0u, 1u})
			seeds.put("spectator", '\x02' + paired_fixture(variant) + std::string(1, '\0') + '\1' + frames + play + '\x09' + '\1' + frames + play);
	}
} // namespace

int main(int count, char** arguments)
try
{
	if (count != 2)
		return 2;
	if (std::string_view(arguments[1]) == "--check-reuse")
		return check_reuse();
	seed_writer seeds(arguments[1]);
	peer_seeds(seeds);
	link_seeds(seeds);
	replay_seeds(seeds);
	viewer_seeds(seeds);
	text_seeds(seeds);
	more_text_seeds(seeds);
	spectator_seeds(seeds);
	seeds.finish();
	return 0;
}
catch (const std::exception& error)
{
	std::fprintf(stderr, "%s\n", error.what());
	return 1;
}
