// A whole spectate. The bytes become control files and input files in any order, and the game takes frames in between.
#include "require.h"
#include "rpcs3/tests/pbd/spectator_channel_fixture.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace watch_fixture;
using pbd::fuzz::require;

namespace
{
	// Whoever writes an input file also writes its hash, so every file counts as rightly hashed here.
	digest named_hash;
	digest take_named_hash(const std::uint8_t*, std::size_t)
	{
		return named_hash;
	}

	class input_bytes
	{
		std::string_view rest;

	public:
		input_bytes(const std::uint8_t* data, std::size_t size)
			: rest(reinterpret_cast<const char*>(data), size)
		{
		}
		bool empty() const
		{
			return rest.empty();
		}
		std::string take(std::size_t count)
		{
			std::string taken(rest.substr(0, count));
			rest.remove_prefix(taken.size());
			return taken;
		}
		unsigned next()
		{
			const auto one = take(1);
			return one.empty() ? 0 : static_cast<unsigned char>(one[0]);
		}
	};

	const std::filesystem::path& folder()
	{
		static const auto path = std::filesystem::temp_directory_path() / ("pbd-fuzz-spectator-" + std::to_string(std::random_device()()));
		return path;
	}

	// The files the launcher would write for one spectate.
	class launcher
	{
		unsigned controls = 0, packets = 0;

		static void write(const std::string& name, const std::string& text)
		{
			std::ofstream(folder() / name, std::ios::binary) << text;
		}

	public:
		void control(const std::string& fields)
		{
			++controls;
			write("spectator-control-" + std::to_string(controls) + ".json",
				R"({"schema":"pbd-spectator-control-1","generation":"123","bindingDigest":")" + hex(identity().binding) + R"(","serial":)" +
					std::to_string(controls) + "," + fields + "}");
		}
		void inputs(const std::string& bytes)
		{
			constexpr std::size_t hash_at = 64;
			if (bytes.size() >= header_bytes)
				std::copy_n(reinterpret_cast<const std::uint8_t*>(bytes.data()) + hash_at, named_hash.size(), named_hash.begin());
			write("spectator-input-" + std::to_string(++packets) + ".bin", bytes);
		}
	};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	std::filesystem::remove_all(folder());
	std::filesystem::create_directories(folder());
	input_bytes bytes(data, size);
	const bool in_game = bytes.next() & 1;
	launcher files;
	local_channel channel(folder(), identity(in_game), false);
	channel.prepare(9, 0x01000000, 0, 0x8000004d, identity().checkpoint, identity().emulator);
	while (!bytes.empty())
	{
		const unsigned step = bytes.next();
		switch (step & 7)
		{
		case 0:
			files.control(bytes.take(bytes.next() * std::size_t{4}));
			channel.poll_control();
			break;
		case 1:
			files.control(R"("type":"begin_game","gameNumber":1,"originBoundary":0,"originCounter":2147483725,"kind":"clean_character_select",)" +
						  (in_game ? std::string{} : fixed_picks) + R"("roundsPerGame":3)");
			channel.poll_control();
			break;
		case 2:
		case 3:
			files.inputs(bytes.take(header_bytes + (1 + (step >> 3) % 4) * (step & 1 ? applied_frame_bytes : frame_bytes)));
			channel.poll_input(take_named_hash);
			break;
		default:
			if (const auto frame = channel.reserve())
			{
				require(frame->boundary <= maximum_boundary && frame->segment <= 255 && frame->scene <= 32 && frame->mask <= 7);
				(void)channel.following_scene();
				(void)channel.queued_pad(frame->boundary, step >> 7);
				channel.verify_state(frame->boundary, frame->segment, frame->scene, frame->counter, frame->mask, frame->combat);
			}
		}
	}
	return 0;
}
