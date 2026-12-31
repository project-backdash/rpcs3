// A whole spectate. The bytes become control files and input files in any order, and the game takes frames in between. The
// launcher's own files are right as they stand here, and the bytes say where one is wrong, so that the later games of a set
// are reached too.
#include "input_bytes.h"
#include "require.h"
#include "rpcs3/tests/pbd/custom_catalogue_fixture.h"
#include "rpcs3/tests/pbd/spectator_channel_fixture.h"
#include "Emu/PBD/core/match/pbd_spectator_mouse.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace watch_fixture;
using pbd::fuzz::input_bytes;
using pbd::fuzz::require;

namespace
{
	constexpr u32 owner = pbd::supported_game::main_ppu_id;
	const native_round witnessed{4, 1, {0x1234, 0xabcd}};
	constexpr std::array<u64, 3> state{11, 22, 33};

	// Whoever writes an input file also writes its hash, so every file counts as rightly hashed here.
	digest named_hash;
	digest take_named_hash(const std::uint8_t*, std::size_t)
	{
		return named_hash;
	}

	const std::filesystem::path& folder()
	{
		static const auto path = std::filesystem::temp_directory_path() / ("pbd-fuzz-spectator-" + std::to_string(std::random_device()()));
		return path;
	}
	void write(const std::string& name, const std::string& text)
	{
		std::ofstream output(folder() / name, std::ios::binary);
		output << text;
		output.close();
		require(output.good());
	}

	// The session's record of an update that ran on the frame's own words.
	row played(const frame& item)
	{
		row out;
		for (unsigned port = 0; port < 2; ++port)
		{
			out.ports[port].injected_r3 = item.applied[port];
			out.ports[port].latched->raw = out.ports[port].latched->effective = item.applied[port];
		}
		return out;
	}

	class watch
	{
		const manifest identity;
		local_channel channel;
		unsigned controls = 0, packets = 0;
		std::chrono::steady_clock::time_point now{std::chrono::hours{1}};
		// What the launcher wrote for the current game, and the next input boundary of the players' games.
		u32 written = 0, boundary, segment = 1;
		picks chosen{17, 12, 32};
		u64 epoch = 0;
		bool first_frame = true, begun = false;

		bool from_capsule() const
		{
			return !begun && !identity.start_capsule.empty();
		}
		void control(const std::string& fields)
		{
			++controls;
			write("spectator-control-" + std::to_string(controls) + ".json",
				R"({"schema":"pbd-spectator-control-1","generation":")" + std::to_string(identity.generation) + R"(","bindingDigest":")" +
					hex(identity.binding) + R"(","serial":)" + std::to_string(controls) + "," + fields + "}");
			const auto game = channel.game(), games = channel.games_begun();
			const bool could = channel.healthy();
			(void)channel.poll_control([](pbd::rematch::options& out)
				{
					out = {3, 2, {100, 100}};
					return true;
				},
				now);
			require(could || (channel.game() == game && channel.games_begun() == games));
			if (channel.games_begun() == games)
				return;
			begun = true;
			first_frame = true;
			written = from_capsule_first;
		}
		u32 from_capsule_first = 0;

		// The next game as the players' launchers would start it. The step's upper bits add its round, its rank screens and the
		// load of a Rematch.
		void begin(unsigned step)
		{
			const bool capsule = from_capsule();
			from_capsule_first = capsule ? identity.watch_first_frame : 0;
			const u32 number = capsule ? identity.capsule_game : channel.next_game();
			const u32 origin = capsule ? identity.watch_game_origin : begun ? boundary :
			                                                                  0;
			std::string fields = R"("type":"begin_game","gameNumber":)" + std::to_string(number) + R"(,"originBoundary":)" + std::to_string(origin) +
			                     R"(,"originCounter":2147483725,"kind":")" + (capsule ? "capsule_start" : begun ? "natural_vs" :
																												  "clean_character_select") +
			                     R"(","roundsPerGame":3)";
			if (step & 0x10)
				fields += R"(,"nativeRound":)" + serialize(witnessed.json());
			else if (step & 0x20)
				fields += R"(,"roundWitnessRequired":true)";
			if (step & 0x40 && begun)
			{
				const auto load = pbd::rematch::load_json({.previous_game = channel.game(), .next_game = number, .end_frame = written, .epoch = epoch + 1, .selected = {{chosen.left, chosen.right}, chosen.stage}, .rules = {3, 2, {100, 100}}});
				fields += R"(,"load":)" + serialize(load);
			}
			if (step & 0x80)
				fields += R"(,"rankScreens":{"stakeLeft":1,"stakeRight":2,"promoteLeft":11,"promoteRight":-1},"rankProfiles":{"left":{"rank":7},)"
						  R"("right":{"ranks":[{"rows":[12],"rank":9}]}})";
			if (capsule)
				fields += R"(,"throwBreakLookahead":{"version":3,"left":1,"right":1})";
			if (!identity.in_game || step & 0x40)
				fields += R"(,"stageId":)" + std::to_string(chosen.stage) + R"(,"leftCharacterRow":)" + std::to_string(chosen.left) +
				          R"(,"rightCharacterRow":)" + std::to_string(chosen.right);
			const auto games = channel.games_begun();
			control(fields);
			if (channel.games_begun() != games && step & 0x40)
				++epoch;
		}

		// One of the launcher's other controls, with some characters changed.
		void known_control(input_bytes& bytes)
		{
			const std::string game = std::to_string(channel.game());
			const std::array<std::string, 9> known{
				R"("type":"presentation","hidden":false,"catchUp":false,"mode":"watch","delayFrames":120,"score":{"left":1,"right":0},"leftName":"L","rightName":"R")",
				R"("type":"presentation","hidden":false,"catchUp":true,"mode":"analyze","delayFrames":0,"score":null,"leftName":"","rightName":"R")",
				R"("type":"chat","visible":true,"additions":[{"messageId":"1","authorName":"a","text":"hello"}])",
				R"("type":"waiting","phase":"between_games","gameNumber":)" + std::to_string(channel.next_game()),
				R"("type":"watch_ui","revision":)" + std::to_string(controls + 1) +
					R"(,"bar":true,"firstTo":3,"unread":2,"scoreStrip":true,"newLine":{"id":"a","author":"b","text":"c"},"notice":{"id":"a","text":"b"},)"
					R"("turn":{"id":"a","text":"b"},"chat":{"tabs":["All","Lobby"],"tab":0,"to":"To: Lobby","lines":[{"author":"a","text":"b","system":false}]})",
				R"("type":"game_picks","gameNumber":)" + game + R"(,"stageId":17,"leftCharacterRow":12,"rightCharacterRow":32)",
				R"("type":"game_witness","gameNumber":)" + game + R"(,"nativeRound":)" + serialize(witnessed.json()) +
					R"(,"throwBreakLookahead":{"version":3,"left":3,"right":2})",
				R"("type":"watch_ui","revision":)" + std::to_string(controls + 1) + R"(,"bar":true,"firstTo":3,"unread":0,"scoreStrip":false)",
				R"("type":"stop")"};
			auto fields = known[bytes.next() % known.size()];
			for (unsigned left = bytes.next() & 7; left; --left)
			{
				const auto at = bytes.number(2) % fields.size();
				fields[at] = static_cast<char>(bytes.next());
			}
			control(fields);
		}

		void input(std::string packet)
		{
			constexpr std::size_t hash_at = 64;
			if (packet.size() >= header_bytes)
				std::copy_n(reinterpret_cast<const std::uint8_t*>(packet.data()) + hash_at, named_hash.size(), named_hash.begin());
			write("spectator-input-" + std::to_string(++packets) + ".bin", packet);
			poll_input();
		}
		void poll_input()
		{
			(void)channel.poll_input(take_named_hash);
		}
		// The header names this spectate, the game and the next file, as the launcher that wrote it knows them. The fuzzer
		// would otherwise have to guess 52 bytes before a single frame is read.
		void address(std::string& packet, u32 game, u32 first) const
		{
			if (packet.size() < header_bytes)
				return;
			std::vector<std::uint8_t> head(header_bytes);
			const std::array<std::uint8_t, 8> magic{'P', 'B', 'D', 'S', 'P', 'C', '1', 0};
			std::copy(magic.begin(), magic.end(), head.begin());
			put(head, 8, identity.generation, 8);
			put(head, 16, game, 4);
			put(head, 20, first, 4);
			put(head, 28, packets + 1, 4);
			std::copy_n(head.begin(), 24, packet.begin());
			std::copy_n(head.begin() + 28, 4, packet.begin() + 28);
			std::copy(identity.binding.begin(), identity.binding.end(), packet.begin() + 32);
		}
		// Frames that follow the last ones, with some bytes changed. `next_game`: they are the next game's, sent early.
		void frames(input_bytes& bytes, bool next_game)
		{
			const auto count = static_cast<u32>(1 + bytes.next() % packet_frames);
			std::vector<std::uint8_t> packet(header_bytes + count * applied_frame_bytes);
			put(packet, 24, count, 2);
			put(packet, 26, 1, 2);
			const bool capsule = channel.games_begun() == 1 && !identity.start_capsule.empty() && written == identity.watch_first_frame;
			if (capsule)
				boundary = identity.source_origin + 1;
			for (u32 i = 0; i < count; ++i)
			{
				const auto at = header_bytes + i * applied_frame_bytes;
				put(packet, at, 0x40, 2);
				put(packet, at + 8, 0x20, 2);
				const auto facts = pbd::lobby_set::sync_record({boundary + i, capsule ? identity.input_segment : segment, 0x8000004du + boundary + i, 17, 7, 0, state, true});
				std::copy(facts.begin(), facts.end(), packet.begin() + static_cast<std::ptrdiff_t>(at) + 16);
				if (capsule && !i)
					std::copy(identity.pair_first.begin(), identity.pair_first.end(), packet.begin() + static_cast<std::ptrdiff_t>(at) + 16);
				put(packet, at + 64, 0x40, 2);
				put(packet, at + 72, 0x20, 2);
			}
			std::string text(packet.begin(), packet.end());
			address(text, next_game ? channel.next_game() : channel.game(), next_game ? 0 : written);
			for (unsigned left = bytes.next() & 7; left; --left)
			{
				const auto at = bytes.number(2) % text.size();
				text[at] = static_cast<char>(bytes.next());
			}
			boundary += count;
			written = next_game ? count : written + count;
			input(std::move(text));
		}

		void play(unsigned step)
		{
			const auto item = channel.reserve();
			if (!item)
				return;
			require(channel.healthy() && channel.game_active());
			require(item->boundary <= maximum_boundary && item->scene <= 32 && item->mask <= 7);
			require(item->look_slots[0] <= 10 && item->look_slots[1] <= 10);
			if (first_frame && !identity.start_capsule.empty())
				(void)channel.set_native_anchor(100);
			const u32 native = channel.watch_native_boundary(item->boundary);
			(void)channel.following_scene();
			require(channel.queued_pad(native, step >> 7) == item->pads[step >> 7] || !channel.healthy() || native == ~0u);
			auto combat = item->combat;
			combat[1] ^= step >> 5 & 1;
			(void)channel.verify_state(native, item->segment, item->scene, item->counter, item->mask, combat);
			(void)channel.take_hash_difference();
			if (first_frame && channel.await_round([](bool)
								   {
									   return false;
								   },
								   [&]
								   {
									   return now;
								   }))
				channel.expose(owner, native, chosen.stage, chosen.left, chosen.right, 3, true, channel.needs_round_state() ? &witnessed : nullptr);
			first_frame = false;
			const auto before = channel.consumed();
			(void)channel.commit(owner, pbd::supported_game::tick_complete, native, played(*item), item->applied);
			require(channel.consumed() == before + (channel.healthy() ? 1u : 0u) && channel.consumed() <= maximum_frames);
			finish(native, step >> 3 & 3);
		}
		void finish(u32 native, unsigned result)
		{
			if (!channel.awaiting_end())
				return;
			using score = local_channel::final_score;
			const std::array<std::optional<score>, 4> scores{score{{3, 1}, 0}, score{{3, 3}, std::nullopt}, std::nullopt, score{{1, 1}, 1}};
			if (channel.finish_game(native, result == 3 ? local_channel::exit_state::unread : local_channel::exit_state::left_battle, scores[result]))
				require(channel.between_games() && channel.may_follow(channel.next_game()));
		}

		void watcher(input_bytes& bytes, unsigned step)
		{
			namespace mouse = pbd::spectator::mouse;
			if (step & 0x80)
			{
				mouse::layout drawn;
				drawn.chat = step & 0x40;
				drawn.picture = step & 0x20;
				drawn.add({0, 0, 640, 720, static_cast<mouse::kind>(step >> 4 & 3), bytes.next()});
				mouse::publish(drawn);
				(void)mouse::pointer(static_cast<float>(bytes.next()) * 5.f, 5, 1280, 720, true);
			}
			channel.observe_phase(17, u32{bytes.next()} % 16);
			channel.read_pad(static_cast<std::uint16_t>(bytes.number(2)), step & 0x10, false);
		}

	public:
		explicit watch(manifest given)
			: identity(given), channel(folder(), std::move(given), false), boundary(0)
		{
			require(channel.prepare(9, owner, 0, 0x80000000u | (identity.seed & 0xffffffu), identity.checkpoint, identity.emulator));
		}
		void step(input_bytes& bytes)
		{
			const unsigned step = bytes.next();
			switch (step & 15)
			{
			case 0: control(bytes.take(bytes.next() * std::size_t{4})); break;
			case 1: begin(step); break;
			case 2:
			case 3:
			{
				auto packet = bytes.take(header_bytes + (1 + (step >> 4) % 4) * (step & 1 ? applied_frame_bytes : frame_bytes));
				if (!(step & 0x80))
					address(packet, channel.game(), written);
				input(std::move(packet));
				break;
			}
			case 4:
			case 5:
			case 6:
			case 7: play(step); break;
			case 8: frames(bytes, step >> 7); break;
			case 9:
				control(R"("type":"end_game","gameNumber":)" + std::to_string(channel.game()) + R"(,"finalFrame":)" + std::to_string(written + (step >> 4 & 1)));
				finish(boundary, step >> 5 & 3);
				break;
			case 10: known_control(bytes); break;
			case 11: watcher(bytes, step); break;
			case 12: now += std::chrono::seconds{bytes.next()}; [[fallthrough]];
			case 13:
				poll_input();
				(void)channel.poll_control(nullptr, now);
				(void)input_wait_outcome(now - std::chrono::seconds{100}, channel.alive_at(), now);
				break;
			case 14: // everything that can be played
				for (u32 left = packet_frames; left && channel.consumed() < written && channel.healthy(); --left)
				{
					const auto before = channel.consumed();
					poll_input();
					play(step);
					if (channel.consumed() == before)
						break;
				}
				break;
			default: ++segment; break;
			}
			require(channel.healthy() || (!channel.reserve() && !channel.visible() && (channel.stopped() || !channel.reason().empty())));
			(void)channel.player_ranks({12, 32});
		}
	};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	static const paired_environment switches;
	static const pbd::test::custom_catalogue_scope catalogue;
	std::filesystem::remove_all(folder());
	std::filesystem::create_directories(folder());
	input_bytes bytes(data, size);
	const unsigned kind = bytes.next();
	auto spectate = identity(kind & 1);
	spectate.custom_fields = kind & 4;
	spectate.exact_hashes = kind & 8;
	spectate.direct_start = kind & 16;
	if (kind & 2)
	{
		// Up to a zero byte, the file that names the spectate, with the start that both players recorded.
		write("spectator-session.json", bytes.take_until('\0'));
		auto read = read_manifest(folder());
		require(read.value.has_value() == read.error.empty());
		if (!read.value)
			return 0;
		spectate = std::move(*read.value);
		require(plausible(spectate.fixed()) || spectate.in_game);
	}
	watch channel(std::move(spectate));
	while (!bytes.empty())
		channel.step(bytes);
	return 0;
}
