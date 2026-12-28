// Writes the inputs a fuzzer starts from, made with the tests' own fixtures: pbd_fuzz_seeds <folder>
#include "text_readers.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "rpcs3/tests/pbd/replay_game_file_fixture.h"
#include "rpcs3/tests/pbd/set_channel_fixture.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
	using pbd::fuzz::reader;

	class seed_writer
	{
		std::filesystem::path root;
		unsigned written = 0;

	public:
		explicit seed_writer(std::filesystem::path folder)
			: root(std::move(folder))
		{
		}
		void put(const char* target, const std::string& bytes)
		{
			std::filesystem::create_directories(root / target);
			std::ofstream(root / target / ("seed-" + std::to_string(++written)), std::ios::binary) << bytes;
		}
		void text(reader first, const std::string& bytes)
		{
			put("text", std::string(1, static_cast<char>(first)) + bytes);
		}
	};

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

	void replay_seeds(seed_writer& seeds)
	{
		using namespace pbd::test;
		seeds.put("replay", closed_game);
		seeds.put("replay", with_sync_facts(closed_game));
		seeds.put("replay", pbd::json::serialize(pbd::replay_carry::encode_game_values({})));
		seeds.put("replay", replace(closed_game, R"("capsule":{"qualified":false,"selection":{"roundsToWin":1,"stage":17}})",
								"\"capsule\":" + pbd::json::serialize(open_game_capsule())));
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
		seeds.text(reader::chat, R"([{"id":"1","author":"a","text":"hello"},{"id":"2","author":"b","text":"\u00e9\u4e2d"}])");
		seeds.text(reader::network_path,
			R"({"schema":"pbd-network-path-1","sessionId":"s","setId":"t","peerSession":1,"keyEpoch":1,"serial":1,"operation":"stage",)"
			R"("proposalSerial":1,"address":"1.2.3.4","port":5})");
	}
} // namespace

int main(int count, char** arguments)
{
	if (count != 2)
		return 2;
	seed_writer seeds(arguments[1]);
	peer_seeds(seeds);
	replay_seeds(seeds);
	text_seeds(seeds);
	seeds.put("spectator", std::string("\0\x01\x04", 3));
	return 0;
}
