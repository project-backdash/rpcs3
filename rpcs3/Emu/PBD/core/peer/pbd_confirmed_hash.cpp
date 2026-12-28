#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"

#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::confirmed_hash
{
	std::string mismatch_row(std::uint32_t session, std::uint32_t role, const comparison& compared, std::string_view cpu)
	{
		return pbd::json::object_writer{}
		    .string("type", "hash_mismatch")
		    .integer("session", session)
		    .integer("role", role)
		    .integer("tick", compared.tick)
		    .integer("mask", compared.mask)
		    .hex_array("local_hashes", compared.local)
		    .hex_array("peer_hashes", compared.remote)
		    .string("cpu_model", cpu)
		    .line();
	}
	std::string passing_difference_row(const comparison& compared)
	{
		return pbd::json::object_writer{}
		    .string("type", "passing_state_difference")
		    .integer("boundary", compared.boundary)
		    .integer("tick", compared.tick)
		    .integer("mask", compared.mask)
		    .hex_array("local_hashes", compared.local)
		    .hex_array("peer_hashes", compared.remote)
		    .line();
	}
} // namespace pbd::confirmed_hash
