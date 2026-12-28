#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

namespace pbd::mismatch_bundle
{
	// Guest fields retain their memory order. Only the host counters and validity mask are native-endian.
	using word = std::array<std::uint8_t, 4>;

	using pbd::bytes::be32;

	struct resource
	{
		word group{};
		std::uint8_t slot = 200, flags = 0, retry = 0, job_status = 0;
		std::array<std::uint8_t, 8> handle{};
		word table{}, serial{}, state{}, frames{}, substate{}, detail{}, job{}, job_detail{};

		template <typename Read>
		bool sample(Read& read, unsigned side, unsigned method)
		{
			// The two readiness methods select groups independently. Negative groups mean no slot.
			if (!read((method ? game_address::readiness_groups_alternate : game_address::readiness_groups) + 4 * side, group.data(), 4))
				return false;
			flags |= 1;
			const auto n = be32(group.data());
			if (n > 32)
				return false;
			slot = static_cast<std::uint8_t>(6 * n + 3 + method);
			if (!read(game_address::resource_handles + 8 * slot, handle.data(), 8))
				return false;
			flags |= 2;
			const auto entry = be32(handle.data());
			std::array<std::uint8_t, 0x50> head;
			if (!entry || entry > 0xffffff4b || !read(entry, head.data(), 0x50))
				return false;
			std::memcpy(table.data(), head.data(), 4);
			std::memcpy(serial.data(), head.data() + 0xc, 4);
			flags |= 4;
			// Never follow a recycled entry or clear a stale handle as the guest does.
			if (be32(serial.data()) != be32(handle.data() + 4))
				return false;
			flags |= 8;
			std::memcpy(state.data(), head.data() + 0x48, 4);
			std::memcpy(frames.data(), head.data() + 0x4c, 4);
			std::array<std::uint8_t, 13> tail;
			if (read(entry + 0xa8, tail.data(), 13))
			{
				flags |= 16;
				std::memcpy(substate.data(), tail.data(), 4);
				std::memcpy(detail.data(), tail.data() + 4, 4);
				std::memcpy(job.data(), tail.data() + 8, 4);
				retry = tail[12];
				const auto address = be32(job.data());
				std::array<std::uint8_t, 20> decoder;
				if (be32(state.data()) == 4 && address && address <= 0xffffffec && read(address, decoder.data(), 20))
				{
					flags |= 32;
					job_status = decoder[1];
					std::memcpy(job_detail.data(), decoder.data() + 0x10, 4);
				}
			}
			return be32(state.data()) == 7;
		}
	};

	struct worker
	{
		// A negative LV2 count is a blocked waiter. INT32_MIN means no observed semaphore.
		std::int32_t count = INT32_MIN;
		std::uint32_t finished = UINT32_MAX;
	};

	// Keep the first results in call order and always retain the final return on overflow.
	struct poll_results
	{
		std::uint32_t reader_count = 0, decoder_count = 0;
		std::array<std::uint32_t, 6> reads{};
		std::array<std::uint8_t, 16> statuses{};

		void reader(std::uint32_t result)
		{
			reads[reader_count < reads.size() ? reader_count : reads.size() - 1] = result;
			++reader_count;
		}

		void decoder(std::uint8_t result)
		{
			statuses[decoder_count < statuses.size() ? decoder_count : statuses.size() - 1] = result;
			++decoder_count;
		}
	};

	// What the game and the host held at one boundary, beside the combat memory: the loads, the screens and the clocks that
	// can explain why two games went apart.
	struct transition
	{
		std::uint64_t reads = 0, posted = 0, frame_start = 0, update_ns = 0, flip = 0;
		std::array<worker, 2> workers{};
		std::uint32_t valid = 0;
		std::array<std::uint8_t, 8> phases{};
		std::array<std::uint8_t, 18> styles{};
		std::array<std::uint8_t, 8> eligibility{};
		word post_ko{}, round{}, resource_word{}, inhibit{}, mask_mode{};
		std::array<std::array<std::uint8_t, 2>, 2> lengths{};
		std::array<std::uint8_t, 32> vblank{};
		std::array<std::uint8_t, 8> keyread{};
		std::array<std::uint8_t, 20> request{};
		std::array<std::uint8_t, 8> result{};
		word handshake{};
		std::uint8_t ready = 0, reserved = 0;
		std::array<resource, 4> resources{};
		poll_results polls{};

		template <typename Read, typename Actors>
		void capture(Read read, const Actors& actors)
		{
			*this = {};
			const auto copy = [&](unsigned bit, std::uint32_t address, auto& field)
			{
				if (read(address, field.data(), static_cast<unsigned>(field.size())))
					valid |= 1u << bit;
			};
			copy(0, game_address::current_phase, phases);
			copy(1, game_address::generated_styles, styles);
			copy(2, game_address::character_unlocks, eligibility);
			copy(3, game_address::post_ko_state, post_ko);
			copy(4, game_address::round_state, round);
			copy(5, pbd::replay_memory::descriptor_pointer, resource_word);
			copy(6, game_address::input_blocked, inhibit);
			copy(7, game_address::replay_mode_flag, mask_mode);
			copy(8, game_address::vblank_count, vblank);
			copy(9, game_address::input_ring_written, keyread);
			copy(10, game_address::stream_request, request);
			copy(11, game_address::stream_result, result);
			copy(12, game_address::rsx_handshake, handshake);
			for (unsigned side = 0; side < 2; ++side)
			{
				const auto animation = be32(actors.data() + side * 0x8d0 + 0xc4);
				if (animation && animation <= 0xffffffda)
					copy(13 + side, animation + 0x24, lengths[side]);
				for (unsigned method = 0; method < 2; ++method)
				{
					const unsigned i = 2 * side + method;
					if (resources[i].sample(read, side, method))
						ready |= static_cast<std::uint8_t>(1u << i);
				}
			}
		}
	};

	static_assert(sizeof(resource) == 48 && sizeof(transition) == 432);
	static_assert(std::is_trivially_copyable_v<transition> && std::has_unique_object_representations_v<transition>);
} // namespace pbd::mismatch_bundle
