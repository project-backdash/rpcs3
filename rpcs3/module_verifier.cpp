// Modified by Project Backdash, 2026-12-10 to 2026-12-30.
#include "stdafx.h"
#include "module_verifier.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <Shlwapi.h>

#include <util/types.hpp>
#include <util/logs.hpp>
#include <Utilities/StrUtil.h>
#include <Utilities/StrFmt.h>

LOG_CHANNEL(sys_log, "SYS");

[[noreturn]] void report_fatal_error(std::string_view text, bool is_html, bool include_help_text);

void WIN32_module_verifier::run_module_verification()
{
	struct module_info_t
	{
		std::wstring_view name;
		std::string_view package_name;
		std::string_view dl_link;
		// The package ships this DLL next to the executable (the build's own toolset version), so that copy is accepted too.
		bool app_local;
	};

	const std::vector<module_info_t> special_module_infos = {
		{L"vulkan-1.dll", "Vulkan Runtime", "https://sdk.lunarg.com/sdk/download/latest/windows/vulkan-runtime.exe", false},
		{L"msvcp140.dll", "Microsoft Visual C++ 2015-2022 Redistributable", "https://aka.ms/vs/17/release/VC_redist.x64.exe", true},
		{L"vcruntime140.dll", "Microsoft Visual C++ 2015-2022 Redistributable", "https://aka.ms/vs/17/release/VC_redist.x64.exe", true},
		{L"msvcp140_1.dll", "Microsoft Visual C++ 2015-2022 Redistributable", "https://aka.ms/vs/17/release/VC_redist.x64.exe", true},
		{L"vcruntime140_1.dll", "Microsoft Visual C++ 2015-2022 Redistributable", "https://aka.ms/vs/17/release/VC_redist.x64.exe", true}
	};

	// The folder part of a module path, without the trailing separator.
	const auto folder_of = [](std::wstring_view path)
	{
		const usz separator = path.find_last_of(L"\\/");
		return separator == std::wstring_view::npos ? std::wstring_view{} : path.substr(0, separator);
	};

	// The Vulkan loader belongs to the GPU driver and must always come from the Windows folder. A runtime DLL is accepted
	// from exactly the executable's folder (a whole-folder, case-insensitive comparison, not a prefix), where the package
	// puts it, and refused anywhere else.
	constexpr DWORD capacity = 32768;
	const auto module_path = [](HMODULE module)
	{
		std::wstring path(capacity, L'\0');
		const DWORD length = GetModuleFileNameW(module, path.data(), capacity);
		if (!length || length >= capacity)
			report_fatal_error("Could not read the full path of a loaded module.", false, true);
		path.resize(length);
		return path;
	};
	const auto exe_path = module_path(nullptr);
	const auto exe_folder = folder_of(exe_path);
	std::wstring windir(capacity, L'\0');
	const DWORD length = GetWindowsDirectoryW(windir.data(), capacity);
	if (!length || length >= capacity)
		report_fatal_error("Could not read the Windows directory.", false, true);
	windir.resize(length);

	for (const auto& module : special_module_infos)
	{
		const HMODULE hModule = GetModuleHandle(module.name.data());
		if (hModule == NULL)
		{
			continue;
		}

		const auto wpath = module_path(hModule);
		if (::StrStrIW(wpath.c_str(), windir.c_str()) != wpath.c_str())
		{
			if (module.app_local && !exe_folder.empty())
			{
				const auto module_folder = folder_of(wpath);
				if (!module_folder.empty() &&
					::CompareStringOrdinal(module_folder.data(), static_cast<int>(module_folder.size()), exe_folder.data(), static_cast<int>(exe_folder.size()), TRUE) == CSTR_EQUAL)
				{
					sys_log.notice("Module '%s' is loaded from the executable's folder: '%s'", wchar_to_utf8(module.name), wchar_to_utf8(wpath));
					continue;
				}
			}

			const std::string path = wchar_to_utf8(wpath);
			const std::string win_path = wchar_to_utf8(windir);
			const std::string module_name = wchar_to_utf8(module.name);
			const std::string error_message = fmt::format(
				"<p>"
				"The module <strong>%s</strong> was incorrectly installed at<br>"
				"'%s'<br>"
				"<br>"
				"This module is part of the <strong>%s</strong> package.<br>"
				"Install this package, then delete <strong>%s</strong> from rpcs3's installation directory.<br>"
				"<br>"
				"You can install this package from this URL:<br>"
				"<a href='%s'>%s</a>"
				"</p>",
				module_name,
				path,
				module.package_name,
				module_name,
				module.dl_link,
				module.dl_link
			);

			sys_log.error("Found incorrectly installed module: '%s' (path='%s', windows='%s')", module_name, path, win_path);

			report_fatal_error(error_message, true, false);
		}
	}
}

void WIN32_module_verifier::run()
{
	WIN32_module_verifier verifier{};
	verifier.run_module_verification();
}

#endif // _WIN32
