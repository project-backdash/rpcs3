#include "Emu/PBD/core/session/pbd_diagnostic_budget.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <algorithm>

namespace pbd::diagnostics
{
	std::array<std::uint64_t, 5> configured_limits() noexcept
	{
		auto limits = player_limits;
#ifdef PBD_DIAGNOSTIC_BUILD
		const auto* mode = pbd::configuration::current().find("PBD_DIAGNOSTIC_TEST_MODE");
		const auto* text = pbd::configuration::current().find("PBD_DIAGNOSTIC_TEST_SCALE");
		if (!mode || std::string_view(mode) != "1" || !text)
			return limits;
		std::uint64_t scale = 0;
		// Only PBD_DIAGNOSTIC_TEST_MODE=1 with PBD_DIAGNOSTIC_TEST_SCALE may raise both the aggregate and per-file ceilings.
		if (pbd::env::parse_unsigned(std::string_view(text), scale, 64, 10) && scale >= 1)
			for (auto& limit : limits)
				limit *= scale;
#endif
		return limits;
	}

	std::size_t category(std::string_view name) noexcept
	{
		if (name == "update-inputs.jsonl")
			return 0;
		if (name == "tick-boundary.jsonl")
			return 1;
		if (name == "stall-metrics.csv")
			return 2;
		if (name == "tick-correction.jsonl")
			return 3;
		return 4;
	}

	pool pool_of(std::string_view name) noexcept
	{
		if (name == "session-health.snapshot")
			return pool::health;
		if (name == "peer-transport.jsonl")
			return pool::peer;
		if (name == "freeze-probe.txt")
			return pool::freeze;
		if (name.starts_with("mismatch-") && name.ends_with(".bin"))
			return pool::mismatch;
		return pool::shared;
	}

	budget::budget(std::array<std::uint64_t, 5> values, bool with_reserves)
		: limits(values)
	{
		if (!with_reserves)
			return;
		// The peer share is one category-4 file's whole extent (start, both tails and marker), so peer-transport.jsonl
		// keeps wrapping to the end of a run.
		const decltype(reserved) wanted{health_reserve, values[4] / 4, mismatch_reserve, freeze_reserve};
		for (std::size_t index = 0; index < wanted.size(); ++index)
		{
			reserved[index] = std::min(wanted[index], limits[4]);
			limits[4] -= reserved[index];
		}
	}

	bool budget::grow(const std::string& path, std::size_t group, std::uint64_t end, pool kind)
	{
		std::lock_guard lock(mutex);
		auto& extent = extents[path];
		if (end <= extent)
			return true;
		const auto extra = end - extent;
		const bool own = group == 4 && reserve(kind);
		auto& charged = own ? reserve_used[static_cast<std::size_t>(kind)] : used[group];
		const auto allowed = own ? reserve(kind) : limits[group];
		if (extra > allowed - charged)
			return false;
		charged += extra;
		extent = end;
		return true;
	}

	std::shared_ptr<budget> run_budget(const std::filesystem::path& directory)
	{
		static std::mutex mutex;
		static std::map<std::filesystem::path, std::shared_ptr<budget>> runs;
		std::lock_guard lock(mutex);
		auto root = directory;
		const auto* configured = pbd::configuration::current().find_native("PBD_ORDINARY_OUTPUT");
		if (configured && *configured && std::filesystem::path(configured).is_absolute())
			root = configured;
		auto& value = runs[root.lexically_normal()];
		if (!value)
			value = std::make_shared<budget>(configured_limits());
		return value;
	}
} // namespace pbd::diagnostics
