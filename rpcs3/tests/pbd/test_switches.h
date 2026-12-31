#pragma once

#include "pbd_test.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pbd::test
{
	// The PBD_ switches that a test sets, in UTF-8. When the test ends, each is again as the process had it.
	class test_switches
	{
	public:
		// Nothing for a switch that is not set at all.
		using value = std::optional<std::string>;

		using setter = bool (*)(const char*, const value&);

		test_switches() = default;
		explicit test_switches(std::initializer_list<std::pair<const char*, value>> values, setter store = put)
			: test_switches()
		{
			// Delegation completes the guard before any process change can throw.
			m_store = store;
			set(values);
		}
		~test_switches()
		{
			for (auto former = m_former.rbegin(); former != m_former.rend(); ++former)
				try_optional([&] { m_store(former->first, former->second); });
		}
		test_switches(const test_switches&) = delete;
		test_switches& operator=(const test_switches&) = delete;

		void set(const char* name, const value& text)
		{
			m_former.emplace_back(name, env::read_utf8(name));
			check(m_store(name, text), name);
		}
		void set(std::initializer_list<std::pair<const char*, value>> values)
		{
			for (const auto& [name, text] : values)
				set(name, text);
		}

	private:
		static bool put(const char* name, const value& text)
		{
#ifndef _WIN32
			// Windows has no empty variables. Elsewhere set_utf8 removes the switch, as Windows does.
			if (text && text->empty())
			{
				const bool done = !::setenv(name, "", 1);
				configuration::capture();
				return done;
			}
#endif
			return env::set_utf8(name, text.value_or(""));
		}

		setter m_store = put;
		std::vector<std::pair<const char*, value>> m_former;
	};
} // namespace pbd::test
