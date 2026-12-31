#pragma once

#include <string>

// Only one suffix is added by open and stat. Hide a numbered tail only if its first fragment exists.
namespace split_file
{
	template <class First>
	bool listed_name(std::string& name, First first)
	{
		if (name.size() <= 6 || name.compare(name.size() - 6, 4, ".666") != 0)
			return true;
		const auto i = name.size() - 2;
		if (name[i] == '0' && name[i + 1] == '0')
			name.resize(name.size() - 6);
		else if (name[i] >= '0' && name[i] <= '9' && name[i + 1] >= '0' && name[i + 1] <= '9')
			return !first(name.substr(0, i) + "00");
		return true;
	}
}
