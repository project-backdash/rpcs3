#pragma once

#ifdef _WIN32
#include <windows.h>
#include <memory>
#include <string>
#include <vector>

namespace pbd::process
{
	inline std::wstring quote_argument(const std::wstring& value)
	{
		std::wstring result = L"\"";
		std::size_t slashes = 0;
		for (const wchar_t character : value)
		{
			if (character == L'\\')
			{
				++slashes;
				continue;
			}
			result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
			result += character;
			slashes = 0;
		}
		result.append(slashes * 2, L'\\');
		return result + L'"';
	}

	// A fatal report runs in a fresh process because the game's Qt state may be unusable.
	class owned_child
	{
		HANDLE m_process = nullptr;
		HANDLE m_job = nullptr;

	public:
		owned_child() = default;
		owned_child(const owned_child&) = delete;
		owned_child& operator=(const owned_child&) = delete;
		~owned_child()
		{
			if (m_process)
				CloseHandle(m_process);
			if (m_job)
				CloseHandle(m_job);
		}

		bool start(const wchar_t* executable, std::wstring command)
		{
			if (m_process)
				return false;

			// Only the owner holds this unnamed, non-inheritable job handle, including during creation.
			std::unique_ptr<void, decltype(&CloseHandle)> job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
			if (!job)
				return false;
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
				return false;

			SIZE_T bytes = 0;
			InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
			if (!bytes)
				return false;
			std::vector<BYTE> storage(bytes);
			STARTUPINFOEXW startup{};
			startup.StartupInfo.cb = sizeof(startup);
			startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
			if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes))
				return false;

			// Assign at creation so killing the owner cannot leave an uncontained child, even before its first instruction.
			HANDLE job_handle = job.get();
			PROCESS_INFORMATION process{};
			const bool created = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
									 &job_handle, sizeof(job_handle), nullptr, nullptr) &&
			                     CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE,
									 EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr, &startup.StartupInfo, &process);
			DeleteProcThreadAttributeList(startup.lpAttributeList);
			if (!created)
				return false;
			m_process = process.hProcess;
			m_job = job.release();
			CloseHandle(process.hThread);
			return true;
		}

		HANDLE handle() const
		{
			return m_process;
		}
		void wait() const
		{
			WaitForSingleObject(m_process, INFINITE);
		}
	};
} // namespace pbd::process
#endif
