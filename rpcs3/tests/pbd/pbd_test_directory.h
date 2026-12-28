#pragma once

#include "pbd_test.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>

namespace pbd::test
{
	// Another copy of a test may be running under the same account. Only a successful create gives us ownership.
	class temporary_directory
	{
		static std::filesystem::path create()
		{
			const auto parent = std::filesystem::canonical(std::filesystem::temp_directory_path());
			const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
			const auto prefix = "pbd-test-" + std::to_string(stamp) + "-";
			for (unsigned i = 0; i < 64; ++i)
			{
				auto child = parent / (prefix + std::to_string(i));
				if (std::filesystem::create_directory(child))
					return child;
			}
			ADD_FAILURE() << "Could not reserve a test directory";
			throw stop{};
		}

	public:
		const std::filesystem::path path = create();

		temporary_directory() = default;
		temporary_directory(const temporary_directory&) = delete;
		temporary_directory& operator=(const temporary_directory&) = delete;

		~temporary_directory()
		{
			std::error_code error;
			if (std::filesystem::canonical(path, error) != path || error)
			{
				ADD_FAILURE() << "Test directory changed before cleanup";
				return;
			}
			std::filesystem::remove_all(path, error);
			if (error)
				ADD_FAILURE() << "Could not remove test directory. " << error.message();
		}
	};
} // namespace pbd::test
