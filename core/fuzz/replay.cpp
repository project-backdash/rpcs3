// A replay file from a stranger, as far as core reads it.
#include "require.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"

using pbd::fuzz::require;

namespace
{
	void read_game_values(const pbd::json::json_value& value)
	{
		if (const auto read = pbd::replay_carry::decode_game_values(value); read.value)
			(void)pbd::replay_carry::encode_game_values(*read.value);
	}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	const std::string text(reinterpret_cast<const char*>(data), size);
	const auto file = pbd::replay_game_file::parse(text);
	(void)pbd::replay_game_file::playback_refusal(file);
	if (file.value)
	{
		const auto& game = *file.value;
		require(!game.inputs.empty() && game.inputs.size() <= pbd::replay_game_file::max_inputs);
		require(game.sync.empty() || game.sync.size() == game.inputs.size());
		for (const auto& round : game.rounds)
			require(round.ready.input_offset < game.inputs.size() && round.number >= 1 && round.number <= 32);
		if (const auto* values = game.capsule.find("carryOver"))
			read_game_values(*values);
	}
	// The values alone too, so that the fuzzer does not have to build a whole file around them.
	if (const auto root = pbd::json::json_parser(text).parse(); root.value)
		read_game_values(*root.value);
	return 0;
}
