#include "Emu/PBD/core/match/pbd_match_settings.h"

#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <algorithm>
#include <utility>

namespace pbd::match_settings
{
	namespace
	{
		using u32 = std::uint32_t;

		// Reads switches by name. The first wrong one is the refusal.
		struct switch_reader
		{
			const configuration::environment& switches;
			const char* error = nullptr;

			bool require(bool condition, const char* refusal) noexcept
			{
				if (!condition && !error)
					error = refusal;
				return condition;
			}
			// A switch that is set to something, or null.
			const env::native_char* given(std::string_view name) const noexcept
			{
				const auto* value = switches.find_native(name);
				return value && *value ? value : nullptr;
			}
			bool is(std::string_view name, std::string_view expected) const noexcept
			{
				const auto* value = given(name);
				return value && env::is(value, expected);
			}
			bool on(std::string_view name) const noexcept
			{
				return is(name, "1");
			}
			std::optional<u32> optional_number(std::string_view name, const char* refusal)
			{
				const auto* text = given(name);
				u32 value = 0;
				if (!text || !require(env::parse_u32_decimal(text, value) && value <= 0x7fff0000u, refusal))
					return std::nullopt;
				return value;
			}
			u32 number(std::string_view name)
			{
				require(given(name) != nullptr, "peer_parameter_missing");
				return optional_number(name, "peer_parameter_invalid").value_or(0);
			}

			void match(settings& out)
			{
				out.role = number("PBD_PEER_ROLE");
				out.local_port = number("PBD_PEER_LOCAL_PORT");
				out.remote_port = number("PBD_PEER_REMOTE_PORT");
				if (const auto* session = given("PBD_PEER_SESSION"))
					require(env::parse_u32_decimal(session, out.session), "peer_session_invalid");
				if (const auto* address = given("PBD_PEER_ADDRESS"))
				{
					const env::native_string_view text(address);
					if (require(std::all_of(text.begin(), text.end(), [](env::native_char c)
									{
										return c > 0 && c <= 0x7e;
									}),
							"peer_address_not_ascii"))
						for (const auto c : text)
							out.address.push_back(static_cast<char>(c));
				}
				out.route = is("PBD_PEER_ROUTE", "relay") ? peer_endpoint::route::relay : is("PBD_PEER_ROUTE", "direct") ? peer_endpoint::route::direct :
				                                                                                                           peer_endpoint::route::unstated;
				require(!given("PBD_PEER_DELAY_LOCKED") || is("PBD_PEER_DELAY_LOCKED", "0") || on("PBD_PEER_DELAY_LOCKED"), "peer_delay_locked_invalid");
				out.delay_locked = on("PBD_PEER_DELAY_LOCKED");
				out.opponent_delay = optional_number("PBD_PEER_OPPONENT_DELAY", "peer_opponent_delay_invalid");
				const auto floor = optional_number("PBD_PEER_DELAY_FLOOR", "peer_delay_floor_invalid");
				require(!floor || out.opponent_delay, "peer_delay_floor_invalid");
				out.delay_floor = floor.value_or(0);
				const auto extra = optional_number("PBD_PEER_AUTO_EXTRA", "peer_auto_delay_invalid");
				const auto depth = optional_number("PBD_PEER_AUTO_DEPTH", "peer_auto_delay_invalid");
				if (extra || depth || given("PBD_PEER_AUTO_BOTH"))
				{
					require(extra && (is("PBD_PEER_AUTO_BOTH", "0") || on("PBD_PEER_AUTO_BOTH")), "peer_auto_delay_invalid");
					out.auto_delay = set_delay::auto_policy{extra.value_or(0), depth, on("PBD_PEER_AUTO_BOTH")};
				}
				const auto rule = throw_break::read_setting(switches.find("PBD_THROW_BREAK"));
				require(rule != throw_break::setting::invalid, "throw_break_switch_invalid");
				out.throw_break = rule == throw_break::setting::on;
			}

			void delay(settings& out)
			{
				out.max_prediction = optional_number("PBD_PEER_MAX_PREDICTION", "peer_parameter_invalid");
				out.automatic_delay = is("PBD_PEER_INPUT_DELAY", "auto");
				if (!out.automatic_delay)
					out.input_delay = optional_number("PBD_PEER_INPUT_DELAY", "peer_input_delay_invalid");
			}

			void process(settings& out)
			{
				out.arrival_delay = number("PBD_PEER_DELAY");
				// Only a scripted or measured run may defer arrived words.
				out.use_arrived = !is("PBD_PEER_USE_ARRIVED", "0");
				if (const auto* wait = given("PBD_PEER_WAIT_MS"))
				{
					env::native_char* end = nullptr;
					const double ms = env::to_double(wait, &end);
					if (require(end && !*end && ms >= 0 && ms <= 100, "peer_wait_ms_invalid"))
						out.wait_ns = static_cast<std::uint64_t>(ms * 1e6);
				}
				out.live = on("PBD_PEER_LIVE");
				out.scripted_pad = given("PBD_INPUT_TAPE") != nullptr;
				out.key_required = on("PBD_PEER_AUTH_REQUIRED");
				require(out.key_required || !given("PBD_PEER_AUTH_REQUIRED"), "peer_auth_contract_invalid");
				out.allow_auto_zero = on("PBD_PEER_ALLOW_AUTO_ZERO");
				if (const auto* start = given("PBD_PEER_FIGHT_START"))
					require(env::parse_u32_decimal(start, out.fight_start), "peer_fight_start_invalid");
				// Every package launch of a peer session names the readback: off for players, first4 for a measured run.
				out.read_back_restores = is("PBD_RESTORE_READBACK", "first4");
				require(out.read_back_restores || !given("PBD_RESTORE_READBACK") || is("PBD_RESTORE_READBACK", "off"), "restore_readback_invalid");
			}
		};

		void take(const match_bind::configuration& bound, settings& out)
		{
			out.role = bound.role;
			out.session = bound.session;
			out.local_port = bound.local_port;
			out.remote_port = bound.remote_port;
			out.address = bound.address;
			out.set_id = bound.set_id;
			out.route = bound.route;
			out.throw_break = bound.throw_break.value_or(false);
			out.auto_delay = bound.auto_delay;
			if (bound.delay_rules)
			{
				out.delay_locked = bound.delay_rules->locked;
				out.opponent_delay = bound.delay_rules->opponent;
				out.delay_floor = bound.delay_rules->floor;
			}
			if (bound.prediction_bound)
			{
				out.max_prediction = bound.prediction_bound;
				out.automatic_delay = !bound.input_delay;
				out.input_delay = bound.input_delay;
			}
		}

		// The limits of a match, whichever source named it. What the checkpoint ring allows is checked where the ring is.
		const char* refusal(const settings& value) noexcept
		{
			const auto port = [](u32 number)
			{
				return number >= 1024 && number <= 65535;
			};
			if (value.role > 1 || !value.arrival_delay || !port(value.local_port) || !port(value.remote_port))
				return "peer_parameters_invalid";
			if (value.address.size() > 62)
				return "peer_address_too_long";
			if (value.input_delay && *value.input_delay > set_delay::launch_top)
				return "peer_input_delay_invalid";
			if (value.auto_delay && !value.auto_delay->valid(value.input_delay.value_or(0)))
				return "peer_auto_delay_invalid";
			if (value.opponent_delay)
			{
				if (*value.opponent_delay > set_delay::max_delay)
					return "peer_opponent_delay_invalid";
				if (value.delay_floor > set_delay::max_delay)
					return "peer_delay_floor_invalid";
				// Each seat needs a number of its own, at or above its floor; a delay the game decides stays shared, and a locked
				// set keeps one shared delay.
				if (value.delay_locked || value.automatic_delay || value.delay_floor > value.input_delay.value_or(0))
					return "peer_seat_delay_invalid";
			}
			return nullptr;
		}
	} // namespace

	read_result read(const configuration::environment& switches, const match_bind::configuration* bound)
	{
		switch_reader from{switches};
		settings out;
		if (bound)
			take(*bound, out);
		else
			from.match(out);
		// A bind from before it named the delay leaves it to the switches of the boot.
		if (!bound || !bound->prediction_bound)
			from.delay(out);
		from.process(out);
		const char* error = from.error ? from.error : refusal(out);
		if (error)
			return {{}, error};
		return {std::move(out), nullptr};
	}
} // namespace pbd::match_settings
