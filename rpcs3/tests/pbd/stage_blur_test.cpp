#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_stage_blur.h"
#include "Emu/RSX/Program/ProgramStateCache.h"

#include <array>
#include <utility>
#include <vector>

namespace
{
	using pbd::test::check;
	using namespace pbd::stage_blur;

	draw_facts resolve(const std::vector<std::uint8_t>& ucode)
	{
		draw_facts draw;
		draw.fragment_hash = resolve_fragment_hash;
		draw.vertex_hash = resolve_vertex_hash;
		draw.fragment_ucode = ucode;
		draw.elements = 4;
		draw.triangle_strip = true;
		draw.target_width = 1920;
		draw.target_height = 1080;
		draw.texture_units = 1;
		draw.samples_render_target = true;
		return draw;
	}

	frame_gate gate_at(std::uint32_t stage_id, std::uint32_t scene, bool enabled = true)
	{
		frame_gate gate;
		gate.frame_end(enabled, {stage_id, scene});
		gate.frame_end(enabled, {stage_id, scene});
		return gate;
	}

	std::vector<std::uint8_t> with_weights(std::vector<std::uint8_t> ucode, const constant& weights)
	{
		for (const auto offset : weight_offsets)
			std::copy(weights.begin(), weights.end(), ucode.begin() + offset);
		return ucode;
	}

	// A synthetic instruction buffer for the host program-cache checksum, not executable shader code.
	// The second source word's constant tag makes the hasher skip the following 16-byte data slot.
	std::vector<std::uint8_t> synthetic_kernel(float outer, std::uint8_t salt = 7)
	{
		std::vector<std::uint8_t> data(resolve_ucode_length);
		for (std::size_t i = 0; i < data.size(); i += 16)
			data[i] = static_cast<std::uint8_t>(salt + i / 16);
		for (const auto offset : weight_offsets)
			data[offset - 16 + 5] = 2;
		return with_weights(std::move(data), encode(outer, 1.f - 3.f * outer, outer, outer));
	}

	std::size_t checksum(std::vector<std::uint8_t>& bytes)
	{
		RSXFragmentProgram program;
		program.data = RSXFragmentProgram::data_storage_helper(bytes.data());
		program.ucode_length = static_cast<u32>(bytes.size());
		program.total_length = program.ucode_length;
		return program_hash_util::fragment_program_utils::get_fragment_program_ucode_hash(program);
	}
} // namespace

PBD_TEST(PbdStageBlur, WeightChangesKeepTheSyntheticProgramIdentity)
{
	auto a = synthetic_kernel(3.f / 64.f);
	auto b = synthetic_kernel(11.f / 64.f);
	const auto identity = checksum(a);
	check(a != b && identity == checksum(b), "only the constants changed");
	b[0] ^= 1;
	check(identity != checksum(b), "changing an instruction changes the program identity");
	check(identity != resolve_fragment_hash, "a synthetic checksum is not the real program's identity");
	auto draw = resolve(a);
	draw.fragment_hash = identity;
	check(!matches(draw), "a plausible kernel with the wrong program is not the pass");
}

PBD_TEST(PbdStageBlur, EveryListedStageAcceptsAValidKernel)
{
	// These kernel strengths are independent examples, not constants taken from the game.
	std::uint32_t index = 0;
	for (const std::uint32_t id : {5u, 7u, 9u, 24u, 26u, 28u, 34u})
	{
		check(blurred_stage(id));
		const float outer = static_cast<float>(++index) / 32.f;
		const auto data = synthetic_kernel(outer);
		check(matches(resolve(data)));
		check(decode(std::span<const std::uint8_t, 16>(data.data() + weight_offsets[0], 16))[1] == 1.f - 3.f * outer);
	}
	for (const std::uint32_t id : {0u, 1u, 4u, 10u, 11u, 17u, 33u, 37u})
		check(!blurred_stage(id), "unlisted stages keep the original draw");
}

PBD_TEST(PbdStageBlur, OptionOffAndOtherScenesOrStagesKeepTheOriginal)
{
	check(!gate_at(5, 17, false).active(), "the explicit Original control never opens the gate");
	check(gate_at(5, 17).active_stage() == 5);
	check(gate_at(24, 16).active_stage() == 24);
	check(gate_at(28, 17).active_stage() == 28 && gate_at(34, 17).active_stage() == 34);
	for (const std::uint32_t id : {0u, 11u, 17u, 33u, ~0u})
		check(!gate_at(id, 17).active() && gate_at(id, 17).active_stage() == ~0u);
	for (const std::uint32_t scene : {3u, 15u, 18u, ~0u})
		check(!gate_at(5, scene).active(), "menus, results and unreadable words keep the original picture");
}

PBD_TEST(PbdStageBlur, GateOpensOnlyAfterTwoFightFrameEndsAndClosesAtOnce)
{
	frame_gate gate;
	gate.frame_end(true, {5, 17});
	check(!gate.active(), "one reading may belong to the frame the game builds next");
	gate.frame_end(true, {5, 17});
	check(gate.active());
	gate.frame_end(true, {5, 18});
	check(!gate.active(), "leaving the fight ends it at once");
	gate.frame_end(true, {24, 17});
	check(!gate.active(), "a new stage needs its own two readings");
	gate.frame_end(true, {24, 17});
	check(gate.active_stage() == 24);
	gate.frame_end(false, {24, 17});
	check(!gate.active(), "turning the option off ends it at once");
	gate.frame_end(true, {24, 17});
	check(!gate.active(), "and turning it on again waits for two readings");
	gate.frame_end(true, {24, 17});
	gate.reset();
	check(!gate.active());
}

PBD_TEST(PbdStageBlur, FirstSharpenedDrawIsReportedOnceEachTimeTheGateOpens)
{
	frame_gate gate;
	check(!gate.first_sharpened_draw(), "nothing is reported while the gate is closed");
	gate.frame_end(true, {28, 17});
	check(!gate.first_sharpened_draw());
	gate.frame_end(true, {28, 17});
	check(gate.first_sharpened_draw(), "the fight's first sharpened draw");
	check(!gate.first_sharpened_draw(), "and no other draw of that frame");
	gate.frame_end(true, {28, 16});
	check(!gate.first_sharpened_draw(), "or of later frames of the same fight");
	gate.frame_end(true, {28, 18});
	check(!gate.first_sharpened_draw());
	gate.frame_end(true, {34, 17});
	gate.frame_end(true, {34, 17});
	check(gate.first_sharpened_draw(), "the next fight reports its own");
	gate.frame_end(false, {34, 17});
	gate.frame_end(true, {34, 17});
	gate.frame_end(true, {34, 17});
	check(gate.first_sharpened_draw(), "turning the option off and on again reports again");
	gate.reset();
	check(!gate.first_sharpened_draw());
}

PBD_TEST(PbdStageBlur, OnlyTheExactResolveDrawMatches)
{
	const auto ucode = synthetic_kernel(9.f / 64.f);
	check(matches(resolve(ucode)));
	const auto rejected = [&](auto change)
	{
		auto draw = resolve(ucode);
		change(draw);
		return !matches(draw);
	};
	check(rejected([](draw_facts& d)
		{
			d.fragment_hash ^= 1;
		}));
	check(rejected([](draw_facts& d)
		{
			d.vertex_hash ^= 1;
		}));
	check(rejected([](draw_facts& d)
		{
			d.elements = 6;
		}));
	check(rejected([](draw_facts& d)
		{
			d.triangle_strip = false;
		}));
	check(rejected([](draw_facts& d)
		{
			d.target_width = 2048;
		}));
	check(rejected([](draw_facts& d)
			  {
				  d.target_height = 1792;
			  }),
		"a draw into the offscreen scene target is not the pass");
	check(rejected([](draw_facts& d)
		{
			d.depth_target = true;
		}));
	check(rejected([](draw_facts& d)
		{
			d.depth_test = true;
		}));
	check(rejected([](draw_facts& d)
			  {
				  d.blend = true;
			  }),
		"a blended full-screen quad with the same programs is not the pass");
	check(rejected([](draw_facts& d)
		{
			d.texture_units = 3;
		}));
	check(rejected([](draw_facts& d)
			  {
				  d.samples_render_target = false;
			  }),
		"a quad sampling a plain texture is not the pass");
	check(rejected([](draw_facts& d)
		{
			d.fragment_ucode = d.fragment_ucode.first(512);
		}));

	// Weights that are not one blur kernel keep the original draw.
	auto edited = ucode;
	edited[weight_offsets[3] + 3] ^= 1;
	check(!matches(resolve(edited)), "all four constants must hold the same weights");
	check(!matches(resolve(with_weights(ucode, encode(0.3125f, 0.0625f, 0.25f, 0.375f)))), "uneven outer samples");
	check(!matches(resolve(with_weights(ucode, encode(0.5f, 0.5f, 0.5f, 0.5f)))), "weights adding up to more than one");
	check(!matches(resolve(with_weights(ucode, encode(-0.25f, 1.75f, -0.25f, -0.25f)))), "a sharpening kernel");
	check(matches(resolve(with_weights(ucode, centre_only))), "the sharpened weights are still the pass");
}

PBD_TEST(PbdStageBlur, SharpenedUcodeKeepsEverythingButTheWeights)
{
	for (const auto salt : {std::uint8_t{23}, std::uint8_t{101}})
	{
		const auto original = synthetic_kernel(7.f / 64.f, salt);
		const auto copy = original;
		const auto out = sharpened(original);
		check(original == copy, "the guest's ucode is never changed");
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			const auto weight = std::find_if(weight_offsets.begin(), weight_offsets.end(), [&](std::uint32_t offset)
				{
					return i >= offset && i < offset + 16;
				});
			if (weight == weight_offsets.end())
				check(out[i] == original[i], "instructions and colour curve constants stay");
			else
				check(out[i] == centre_only[i - *weight]);
		}
		// The centre sample alone: weight 1 at the pixel and 0 for the three samples two texels away.
		check(centre_only == encode(0.f, 1.f, 0.f, 0.f));
		const auto at = [&](std::size_t offset)
		{
			return std::vector<std::uint8_t>(out.begin() + offset, out.begin() + offset + 4);
		};
		check(at(weight_offsets[0] + 4) == std::vector<std::uint8_t>{0x00, 0x00, 0x3f, 0x80});
		check(at(weight_offsets[0]) == std::vector<std::uint8_t>{0, 0, 0, 0});
	}
}
