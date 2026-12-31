#include "Emu/PBD/core/peer/pbd_peer_message.h"

#include "Emu/PBD/core/util/pbd_bytes.h"

#include <algorithm>
#include <cstring>

namespace pbd::peer_message
{
	namespace
	{
		using pbd::bytes::load;
		using pbd::bytes::store;

		bool is_input(const void* data, std::size_t size) noexcept
		{
			return starts_with(data, size, input_magic);
		}

		bool is_end(const void* data, std::size_t size) noexcept
		{
			return starts_with(data, size, end_magic);
		}

		// How many bytes of custom slots follow the tail, by the message's version; nothing for a datagram that is no input
		// message of a version this build reads. Every reader takes the version from here.
		std::optional<std::size_t> input_slot_bytes(std::span<const std::uint8_t> in) noexcept
		{
			if (in.size() < input_fixed_bytes || !is_input(in.data(), in.size()))
				return std::nullopt;
			switch (load<std::uint32_t>(in, input_head::version))
			{
			case input_version: return std::size_t{0};
			case custom_input_version: return custom_slot_bytes;
			default: return std::nullopt;
			}
		}

		// Whether `in` is an input message of a version this build does not read. Only the magic and the version are looked at,
		// because another version may have another size.
		bool other_input_version(std::span<const std::uint8_t> in) noexcept
		{
			if (!is_input(in.data(), in.size()) || in.size() < input_head::version + sizeof(std::uint32_t))
				return false;
			const auto version = load<std::uint32_t>(in, input_head::version);
			return version != input_version && version != custom_input_version;
		}

		void store_tail(const input_message& m, std::span<std::uint8_t> out, std::size_t tail) noexcept
		{
			namespace at = input_tail;
			const auto put32 = [&](std::size_t offset, std::uint32_t value)
			{
				store(out, tail + offset, value);
			};
			put32(at::session, m.sync.session);
			store(out, tail + at::send_us, m.sync.send_us);
			store(out, tail + at::echo_us, m.sync.echo_us);
			put32(at::echo_held_us, m.sync.echo_held_us);
			put32(at::boundary, m.sync.boundary);
			put32(at::delay_announce, m.sync.delay_announce);
			put32(at::advantage, static_cast<std::uint32_t>(m.sync.advantage_milli));
			put32(at::advantage_valid, m.sync.advantage_valid);
			put32(at::segment, m.segment.number);
			put32(at::segment_first, m.segment.first_index);
			put32(at::segment_scene, m.segment.scene);
			put32(at::prev_first, m.segment.prev_first_index);
			put32(at::prev_scene, m.segment.prev_scene);
			put32(at::segment_counter, m.segment.counter);
			put32(at::prev_counter, m.segment.prev_counter);
			put32(at::gate_segment, m.gate.segment);
			put32(at::gate_ready, m.gate.ready);
			put32(at::gate_through, m.gate.through);
			put32(at::stage_match, m.digests.stage_match);
			put32(at::stage_digest, m.digests.stage);
			put32(at::options_seq, m.digests.options_seq);
			put32(at::options_digest, m.digests.options);
			put32(at::state_segment, m.digests.state_segment);
			put32(at::state_digest, m.digests.state);
			put32(at::rank_stakes, m.segment.rank_stakes);
			put32(at::prev_rank_stakes, m.segment.prev_rank_stakes);
			put32(at::records, m.segment.records);
			put32(at::prev_records, m.segment.prev_records);
		}

		void load_tail(std::span<const std::uint8_t> in, std::size_t tail, input_message& m) noexcept
		{
			namespace at = input_tail;
			const auto get32 = [&](std::size_t offset)
			{
				return load<std::uint32_t>(in, tail + offset);
			};
			m.sync = {.session = get32(at::session),
				.send_us = load<std::uint64_t>(in, tail + at::send_us),
				.echo_us = load<std::uint64_t>(in, tail + at::echo_us),
				.echo_held_us = get32(at::echo_held_us),
				.boundary = get32(at::boundary),
				.delay_announce = get32(at::delay_announce),
				.advantage_milli = static_cast<std::int32_t>(get32(at::advantage)),
				.advantage_valid = get32(at::advantage_valid)};
			m.segment = {.number = get32(at::segment),
				.first_index = get32(at::segment_first),
				.scene = get32(at::segment_scene),
				.prev_first_index = get32(at::prev_first),
				.prev_scene = get32(at::prev_scene),
				.counter = get32(at::segment_counter),
				.prev_counter = get32(at::prev_counter),
				.rank_stakes = get32(at::rank_stakes),
				.prev_rank_stakes = get32(at::prev_rank_stakes),
				.records = get32(at::records),
				.prev_records = get32(at::prev_records)};
			m.gate = {.segment = get32(at::gate_segment), .ready = get32(at::gate_ready), .through = get32(at::gate_through)};
			m.digests = {.stage_match = get32(at::stage_match),
				.stage = get32(at::stage_digest),
				.options_seq = get32(at::options_seq),
				.options = get32(at::options_digest),
				.state_segment = get32(at::state_segment),
				.state = get32(at::state_digest)};
		}
	} // namespace

	bool starts_with(const void* data, std::size_t size, const magic& expected) noexcept
	{
		return size >= expected.size() && !std::memcmp(data, expected.data(), expected.size());
	}

	std::size_t encode_input(const input_message& m, std::span<std::uint8_t, max_input_bytes> out) noexcept
	{
		if (m.count > max_inputs)
			return 0;
		const bool custom = m.segment.look_slot || m.segment.prev_look_slot;
		const std::size_t size = input_bytes(m.count) + (custom ? custom_slot_bytes : 0);
		std::memset(out.data(), 0, size);
		std::memcpy(out.data(), input_magic.data(), input_magic.size());
		store(out, input_head::version, custom ? custom_input_version : input_version);
		store(out, input_head::role, m.role);
		store(out, input_head::confirmed, static_cast<std::uint32_t>(m.confirmed));
		for (std::size_t k = 0; k < m.combat.size(); k++)
			store(out, input_head::combat + 8 * k, m.combat[k]);
		store(out, input_head::count, m.count);
		for (std::uint32_t k = 0; k < m.count; k++)
		{
			store(out, input_head::entries + entry_bytes * k, m.inputs[k].tick);
			store(out, input_head::entries + entry_bytes * k + 4, m.inputs[k].value);
		}
		store_tail(m, out, input_head::entries + entry_bytes * m.count);
		if (custom)
		{
			store(out, size - 8, m.segment.look_slot);
			store(out, size - 4, m.segment.prev_look_slot);
		}
		return size;
	}

	input_check check_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session) noexcept
	{
		if (other_input_version(in))
			return input_check::other_version;
		const auto slot_bytes = input_slot_bytes(in);
		if (!slot_bytes || load<std::uint32_t>(in, input_head::role) != 1 - receiver_role)
			return input_check::bad_message;
		const auto count = load<std::uint32_t>(in, input_head::count);
		if (count > max_inputs || in.size() != input_bytes(count) + *slot_bytes)
			return input_check::bad_length;
		if (load<std::uint32_t>(in, input_head::entries + entry_bytes * count + input_tail::session) != session)
			return input_check::other_session;
		return input_check::valid;
	}

	pbd::peer_diagnostics::rejection check_message_form(std::span<const std::uint8_t> in, std::uint32_t role, std::uint32_t session) noexcept
	{
		using pbd::peer_diagnostics::rejection;
		if (in.size() == end_bytes && is_end(in.data(), in.size()))
		{
			if (load<std::uint32_t>(in, end_field::format) != end_format)
				return rejection::format;
			if (load<std::uint32_t>(in, end_field::role) != 1 - role)
				return rejection::role;
			return load<std::uint32_t>(in, end_field::session) == session ? rejection::none : rejection::session;
		}
		const auto check = check_input(in, role, session);
		if (check == input_check::valid)
			return rejection::none;
		if (check == input_check::other_session)
			return rejection::session;
		if (check == input_check::other_version)
			return rejection::version;
		if (input_slot_bytes(in) && load<std::uint32_t>(in, input_head::role) != 1 - role)
			return rejection::role;
		return rejection::format;
	}

	std::uint64_t input_echo_us(std::span<const std::uint8_t> in) noexcept
	{
		const auto count = load<std::uint32_t>(in, input_head::count);
		return load<std::uint64_t>(in, input_head::entries + entry_bytes * count + input_tail::echo_us);
	}

	void renew_input(std::span<std::uint8_t> message, std::uint64_t send_us) noexcept
	{
		const auto tail = input_head::entries + entry_bytes * load<std::uint32_t>(message, input_head::count);
		store(message, tail + input_tail::send_us, send_us);
		store(message, tail + input_tail::echo_us, std::uint64_t{0});
		store(message, tail + input_tail::echo_held_us, std::uint32_t{0});
	}

	input_check read_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role, std::uint32_t session,
		input_message& out) noexcept
	{
		const auto result = check_input(in, receiver_role, session);
		if (result != input_check::valid)
			return result;
		input_message m;
		m.role = load<std::uint32_t>(in, input_head::role);
		m.confirmed = static_cast<std::int32_t>(load<std::uint32_t>(in, input_head::confirmed));
		for (std::size_t k = 0; k < m.combat.size(); k++)
			m.combat[k] = load<std::uint64_t>(in, input_head::combat + 8 * k);
		m.count = load<std::uint32_t>(in, input_head::count);
		for (std::uint32_t k = 0; k < m.count; k++)
		{
			const auto word = load<std::uint32_t>(in, input_head::entries + entry_bytes * k + 4);
			if (word > 0xffff)
				return input_check::bad_message;
			m.inputs[k] = {load<std::uint32_t>(in, input_head::entries + entry_bytes * k), static_cast<std::uint16_t>(word)};
		}
		load_tail(in, input_head::entries + entry_bytes * m.count, m);
		if (in.size() > input_bytes(m.count)) // the slot words, by the length check_input matched to the version
		{
			m.segment.look_slot = load<std::uint32_t>(in, in.size() - custom_slot_bytes);
			m.segment.prev_look_slot = load<std::uint32_t>(in, in.size() - 4);
			if (m.segment.look_slot > max_look_slot || m.segment.prev_look_slot > max_look_slot)
				return input_check::bad_message;
		}
		out = m;
		return result;
	}

	input_check read_session_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session, confirmed_window window, input_message& out) noexcept
	{
		input_message message;
		const auto status = read_input(in, receiver_role, session, message);
		if (status != input_check::valid)
			return status;
		if (message.confirmed != -1)
		{
			const auto tick = static_cast<std::uint32_t>(message.confirmed);
			// The peer may have started this segment at a later index than this side, which still waits at the segment's
			// barrier and will start there too. It may even have left the segment again: a loading scene can last one tick.
			// The limit is then counted from the start the peer announced for this segment.
			const bool left = message.segment.number == window.segment + 1;
			const auto start = left ? message.segment.prev_first_index : message.segment.first_index;
			const bool aligned = window.segment && (left || message.segment.number == window.segment) &&
			                     start >= window.first && start < window.end;
			const auto frontier = aligned ? std::max(window.boundary, start) : window.boundary;
			if (message.confirmed < 0 || tick >= window.end || !window.pending)
				return input_check::bad_confirmed;
			if (tick < window.first)
			{
				// Older than any tick this side keeps: nothing to compare those hashes with, and the inputs may still be new.
				message.confirmed = -1;
				message.combat = {};
			}
			else if (std::uint64_t{tick} >= std::uint64_t{frontier} + window.pending)
			{
				// While this side waits at a barrier, the other may still run the previous segment, a load, for longer.
				// This side has no tick to compare those hashes with, so it keeps the inputs and drops the confirmation.
				// Segment zero is the initial selection. It always starts at zero.
				if (!window.segment || message.segment.number != window.segment - 1 ||
					message.segment.first_index > (window.segment == 1 ? 0u : window.boundary))
					return input_check::bad_confirmed;
				message.confirmed = -1;
				message.combat = {};
			}
		}
		out = message;
		return input_check::valid;
	}

	std::array<std::uint8_t, end_bytes> encode_end(const end_message& m) noexcept
	{
		std::array<std::uint8_t, end_bytes> out{};
		std::memcpy(out.data(), end_magic.data(), end_magic.size());
		store(out, end_field::format, end_format);
		store(out, end_field::role, m.role);
		store(out, end_field::session, m.session);
		store(out, end_field::reason, m.reason);
		store(out, end_field::tick, m.tick);
		return out;
	}

	bool is_end_message(std::span<const std::uint8_t> in) noexcept
	{
		return in.size() == end_bytes && is_end(in.data(), in.size());
	}

	std::optional<end_message> read_end(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session) noexcept
	{
		if (!is_end_message(in) || load<std::uint32_t>(in, end_field::format) != end_format ||
			load<std::uint32_t>(in, end_field::role) != 1 - receiver_role ||
			load<std::uint32_t>(in, end_field::session) != session)
			return std::nullopt;
		return end_message{.role = load<std::uint32_t>(in, end_field::role),
			.session = load<std::uint32_t>(in, end_field::session),
			.reason = load<std::uint32_t>(in, end_field::reason),
			.tick = load<std::uint32_t>(in, end_field::tick)};
	}
} // namespace pbd::peer_message
