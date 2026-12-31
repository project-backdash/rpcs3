#pragma once

// How much a run's diagnostic files may write together.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace pbd::diagnostics
{
	inline constexpr std::uint64_t mib = 1024 * 1024;
	inline constexpr std::uint64_t health_reserve = 4096 + 128;
	// These five independent ceilings include the start, both tails and stopped markers: 128 MiB per run. The reserves
	// below come out of the last one.
	inline constexpr std::array<std::uint64_t, 5> player_limits{16 * mib, 32 * mib, 32 * mib, 32 * mib, 16 * mib};
	std::array<std::uint64_t, 5> configured_limits() noexcept;
	std::size_t category(std::string_view name) noexcept;

	// Category-4 files with their own share, so the records that explain a failure at a long session's end are not
	// starved by earlier logs.
	enum class pool : std::size_t
	{
		health,
		peer,
		mismatch,
		freeze,
		shared
	};
	// Reserves for the mismatch bundle and the freeze records.
	inline constexpr std::uint64_t mismatch_reserve = 160 * 1024, freeze_reserve = 512 * 1024;
	pool pool_of(std::string_view name) noexcept;

	// A run keeps its high-water charges after a file closes or reopens. Otherwise distinct probes and rewrites
	// could each consume the same allowance. No simulation or transport state is reachable through this object.
	class budget
	{
		std::mutex mutex;
		std::array<std::uint64_t, 5> limits, used{};
		std::array<std::uint64_t, static_cast<std::size_t>(pool::shared)> reserved{}, reserve_used{};
		std::map<std::string, std::uint64_t> extents;

	public:
		explicit budget(std::array<std::uint64_t, 5> values = player_limits, bool with_reserves = true);
		// The bytes a pool's files may write together; 0 when they draw on their category's shared allowance.
		std::uint64_t reserve(pool kind) const noexcept
		{
			return kind == pool::shared ? 0 : reserved[static_cast<std::size_t>(kind)];
		}
		// The shared allowance of a category, after the reserves.
		std::uint64_t ceiling(std::size_t group) const noexcept
		{
			return limits[group];
		}
		// A preflight for expensive producers. Only grow charges the actual write.
		std::uint64_t remaining(std::size_t group) noexcept
		{
			std::lock_guard lock(mutex);
			return limits[group] - used[group];
		}
		bool grow(const std::string& path, std::size_t group, std::uint64_t end, pool kind = pool::shared);
	};
	std::shared_ptr<budget> run_budget(const std::filesystem::path& directory);
} // namespace pbd::diagnostics
