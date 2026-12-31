#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::match_bind
{
	namespace
	{
		// The fields that name the waiting game, in every record it writes about its match.
		json::object_writer& identify(json::object_writer& out, const identity& value)
		{
			return out.string("nativeGeneration", std::to_string(value.generation))
			    .string("checkpointSha256", value.checkpoint)
			    .string("emulatorSha256", value.emulator)
			    .string("recipeSha256", value.recipe);
		}
	} // namespace

	json::result<configuration> parse(std::string_view text, const identity& expected)
	{
		using namespace json;
		if (text.size() > 8192)
			return {{}, "match_bind_too_large"};
		auto parsed = json_parser(text).parse();
		if (!parsed.value)
			return {{}, "match_bind_invalid_json"};
		const auto& value = *parsed.value;
		const auto* peer = value.find("peer");
		const auto optional = [peer](std::string_view name)
		{
			return peer ? peer->find(name) : nullptr;
		};
		const auto* stream = value.find("spectatorFromStart");
		const auto* route = optional("route");
		const auto* delay = optional("inputDelay");
		const auto* prediction = optional("predictionBound");
		const auto* rule = optional("throwBreak");
		const auto* rules = optional("delayRules");
		const auto* automatic = optional("autoDelay");
		const auto invalid = [](std::string_view field) -> json::result<configuration>
		{
			return {{}, refused_field("match_bind_identity_or_peer_invalid", field)};
		};
		configuration out;
		out.route = is(route, "relay") ? peer_endpoint::route::relay : is(route, "direct") ? peer_endpoint::route::direct :
		                                                                                     peer_endpoint::route::unstated;
		out.activate = stream != nullptr;
		if (value.kind != json_kind::object || value.fields.size() != (stream ? 9u : 8u))
			return invalid("number of fields");
		if (stream && stream->kind != json_kind::boolean)
			return invalid("spectatorFromStart");
		if (!is(value.find("schema"), automatic ? "pbd-match-bind-2" : "pbd-match-bind-1"))
			return invalid("schema");
		if (!is(value.find("nativeGeneration"), std::to_string(expected.generation)))
			return invalid("nativeGeneration");
		if (!is(value.find("checkpointSha256"), expected.checkpoint))
			return invalid("checkpointSha256");
		if (!is(value.find("emulatorSha256"), expected.emulator))
			return invalid("emulatorSha256");
		if (!is(value.find("recipeSha256"), expected.recipe))
			return invalid("recipeSha256");
		if (!identifier(value.find("setId")))
			return invalid("setId");
		if (!number32(value.find("seed"), 1, 0xffffffffu, out.seed))
			return invalid("seed");
		if (!peer || peer->kind != json_kind::object)
			return invalid("peer");
		if (peer->fields.size() != 5u + (route ? 1u : 0u) + (delay || prediction ? 2u : 0u) + (rule ? 1u : 0u) + (rules ? 1u : 0u) + (automatic ? 1u : 0u))
			return invalid("number of peer fields");
		if (route && out.route == peer_endpoint::route::unstated)
			return invalid("peer.route");
		if (!number32(peer->find("role"), 0, 1, out.role))
			return invalid("peer.role");
		if (!number32(peer->find("session"), 1, 0xffffffffu, out.session))
			return invalid("peer.session");
		if (!number32(peer->find("localPort"), 1024, 65535, out.local_port))
			return invalid("peer.localPort");
		if (!number32(peer->find("remotePort"), 1024, 65535, out.remote_port))
			return invalid("peer.remotePort");
		if (!plain_text(peer->find("address"), 2, 63))
			return invalid("peer.address");
		if (rule)
		{
			std::uint32_t version = 0;
			const auto* enabled = rule->find("enabled");
			if (!stream || rule->kind != json_kind::object || rule->fields.size() != 2 ||
				!number32(rule->find("version"), throw_break::rule_version, throw_break::rule_version, version) ||
				!enabled || enabled->kind != json_kind::boolean)
				return {{}, "match_bind_throw_break_invalid"};
			out.throw_break = enabled->truth;
		}
		if (rules)
		{
			configuration::delay_rule_set rule_set;
			const auto* locked = rules->find("locked");
			const auto* opponent = rules->find("opponentDelay");
			const auto* floor = rules->find("floor");
			std::uint32_t frames = 0;
			if (!delay || !prediction || rules->kind != json_kind::object || rules->fields.size() != (opponent ? 3u : 1u) || !locked ||
				locked->kind != json_kind::boolean ||
				(opponent && (!number32(opponent, 0, set_delay::max_delay, frames) || !number32(floor, 0, set_delay::max_delay, rule_set.floor))))
				return {{}, "match_bind_delay_rules_invalid"};
			rule_set.locked = locked->truth;
			if (opponent)
				rule_set.opponent = frames;
			out.delay_rules = rule_set;
		}
		if (delay || prediction)
		{
			std::uint32_t limit = 0, frames = 0;
			if (!stream || !number32(prediction, 2, 8, limit) ||
				(!is(delay, "auto") && !number32(delay, 0, set_delay::max_delay, frames)))
				return {{}, "match_bind_delay_invalid"};
			out.prediction_bound = limit;
			if (!is(delay, "auto"))
				out.input_delay = frames;
		}
		if (automatic)
		{
			set_delay::auto_policy policy;
			const auto* depth = automatic->find("depth");
			const auto* both = automatic->find("bothMeasured");
			std::uint32_t frames = 0;
			if (automatic->kind != json_kind::object || automatic->fields.size() != (depth ? 3u : 2u) ||
				!number32(automatic->find("extra"), 0, 2, policy.extra) || !both || both->kind != json_kind::boolean ||
				(depth && !number32(depth, 0, 8, frames)))
				return invalid("peer.autoDelay");
			if (depth)
				policy.depth = frames;
			policy.both_measured = both->truth;
			if (!policy.valid(out.input_delay.value_or(0)))
				return invalid("peer.autoDelay");
			out.auto_delay = policy;
		}
		out.set_id = value.find("setId")->text;
		out.spectator_from_start = stream && stream->truth;
		out.address = peer->find("address")->text;
		// Only a literal address reaches the socket parser. Names, scope IDs and control text have no interpretation here.
		if (out.address.find_first_not_of("0123456789abcdefABCDEF:.") != out.address.npos)
			return {{}, "match_bind_address_invalid"};
		return {std::move(out), {}};
	}

	std::string ready_text(const identity& value, bool assigned_side_at_bind)
	{
		json::object_writer out;
		out.string("schema", standby_schema);
		return identify(out, value)
		    .integer("origin", 0)
		    .integer("scene", supported_game::scene::character_select)
		    .integer("subscene", supported_game::scene::nothing_pending)
		    .boolean("assignedSideAtBind", assigned_side_at_bind)
		    .boolean("routeAtBind", true)
		    .boolean("activationAtBind", true)
		    .boolean("delayAtBind", true)
		    .integer("throwBreakAtBind", throw_break::rule_version)
		    .integer("delayRulesAtBind", 1)
		    .integer("autoDelayAtBind", 1)
		    .boolean("returnAtEnd", true)
		    .boolean("watchAtBind", true)
		    .line();
	}

	std::string bound_text(const identity& value, std::string_view set, const configuration* peer)
	{
		json::object_writer out;
		out.string("schema", "pbd-match-bound-1").string("setId", set);
		identify(out, value);
		if (peer && peer->prediction_bound)
		{
			if (peer->input_delay)
				out.integer("inputDelay", *peer->input_delay);
			else
				out.string("inputDelay", "auto");
			out.integer("predictionBound", *peer->prediction_bound);
		}
		if (peer && peer->throw_break)
			out.value("throwBreak", json::object_writer{}.integer("version", throw_break::rule_version).boolean("enabled", *peer->throw_break).text());
		if (peer && peer->delay_rules)
		{
			json::object_writer rules;
			rules.boolean("locked", peer->delay_rules->locked);
			if (peer->delay_rules->opponent)
				rules.integer("opponentDelay", *peer->delay_rules->opponent).integer("floor", peer->delay_rules->floor);
			out.value("delayRules", rules.text());
		}
		if (peer && peer->auto_delay)
		{
			const auto& policy = *peer->auto_delay;
			json::object_writer automatic;
			automatic.integer("extra", policy.extra).boolean("bothMeasured", policy.both_measured);
			if (policy.depth)
				automatic.integer("depth", *policy.depth);
			out.value("autoDelay", automatic.text());
		}
		return out.line();
	}

	bool activates(std::string_view text, const identity& expected, std::string_view set)
	{
		if (text.size() > 2048)
			return false;
		const auto parsed = json::json_parser(text).parse();
		if (!parsed.value)
			return false;
		const auto& value = *parsed.value;
		return value.kind == json::json_kind::object && value.fields.size() == 4 &&
		       json::is(value.find("schema"), "pbd-match-activate-1") &&
		       json::is(value.find("setId"), set) &&
		       json::is(value.find("nativeGeneration"), std::to_string(expected.generation)) &&
		       json::is(value.find("checkpointSha256"), expected.checkpoint);
	}
} // namespace pbd::match_bind
