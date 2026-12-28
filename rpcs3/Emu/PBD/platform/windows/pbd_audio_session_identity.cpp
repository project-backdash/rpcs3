#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_audio_session_identity.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <chrono>
#include <string>
#include <string_view>

namespace pbd::audio_session
{
	namespace
	{
		constexpr wchar_t display_name[] = L"Project Backdash";

		std::wstring icon_path()
		{
			if (const wchar_t* given = pbd::configuration::current().find_wide("PBD_AUDIO_ICON_PATH"); given && *given)
				return given;
			std::wstring path(32768, L'\0');
			const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
			if (!length || length >= path.size())
				return {};
			path.resize(length);
			return path;
		}

		// Gives one of this process's sessions the group, name and icon it does not have yet.
		void label(IAudioSessionControl& session, const std::wstring& icon)
		{
			GUID current{};
			if (SUCCEEDED(session.GetGroupingParam(&current)) && current != grouping)
				session.SetGroupingParam(&grouping, nullptr);
			LPWSTR value = nullptr;
			if (SUCCEEDED(session.GetDisplayName(&value)))
			{
				if (!value || std::wstring_view(value) != display_name)
					session.SetDisplayName(display_name, nullptr);
				CoTaskMemFree(value);
			}
			value = nullptr;
			if (!icon.empty() && SUCCEEDED(session.GetIconPath(&value)))
			{
				if (!value || std::wstring_view(value) != icon)
					session.SetIconPath(icon.c_str(), nullptr);
				CoTaskMemFree(value);
			}
		}

		// Labels every session this process has on any active output device.
		void label_sessions(const std::wstring& icon)
		{
			using Microsoft::WRL::ComPtr;
			ComPtr<IMMDeviceEnumerator> devices;
			if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))))
				return;
			ComPtr<IMMDeviceCollection> endpoints;
			if (FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &endpoints)))
				return;
			UINT count = 0;
			if (FAILED(endpoints->GetCount(&count)))
				return;
			for (UINT i = 0; i < count; ++i)
			{
				ComPtr<IMMDevice> endpoint;
				ComPtr<IAudioSessionManager2> manager;
				ComPtr<IAudioSessionEnumerator> sessions;
				if (FAILED(endpoints->Item(i, &endpoint)) ||
					FAILED(endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
					FAILED(manager->GetSessionEnumerator(&sessions)))
					continue;
				int size = 0;
				if (FAILED(sessions->GetCount(&size)))
					continue;
				for (int j = 0; j < size; ++j)
				{
					ComPtr<IAudioSessionControl> session;
					ComPtr<IAudioSessionControl2> identity;
					DWORD pid = 0;
					if (FAILED(sessions->GetSession(j, &session)) || FAILED(session.As(&identity)) ||
						identity->GetProcessId(&pid) != S_OK || pid != GetCurrentProcessId())
						continue;
					label(*session.Get(), icon);
				}
			}
		}
	} // namespace

	void identity_worker::keep_labelled()
	{
		const auto icon = icon_path();
		std::unique_lock lock(m_mutex);
		while (!m_stop)
		{
			lock.unlock();
			label_sessions(icon);
			lock.lock();
			m_wake.wait_for(lock, std::chrono::milliseconds(500), [this]
				{
					return m_stop;
				});
		}
	}

	void identity_worker::run() noexcept
	{
		if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
			return;
		try
		{
			keep_labelled();
		}
		catch (...)
		{
			// The mixer keeps showing the default name and icon; sound is unaffected.
		}
		CoUninitialize();
	}

	identity_worker::identity_worker()
		: m_thread([this]
			  {
				  run();
			  })
	{
	}

	identity_worker::~identity_worker()
	{
		{
			std::lock_guard lock(m_mutex);
			m_stop = true;
		}
		m_wake.notify_one();
		m_thread.join();
	}

	void start() noexcept
	{
		try
		{
			// One independent worker keeps metadata calls away from audio callbacks.
			static identity_worker worker;
		}
		catch (...)
		{
			// Without the worker the mixer shows the default name and icon; sound is unaffected.
		}
	}
} // namespace pbd::audio_session
#endif
