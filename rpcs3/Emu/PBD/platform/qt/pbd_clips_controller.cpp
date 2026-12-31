#include "stdafx.h"
#include "Emu/PBD/platform/display/pbd_clip_controls.h"
#include "rpcs3qt/pbd_clips_controller.h"
#include "rpcs3qt/gs_frame.h"
#include "util/pbd_clips.h"
#include "util/video_provider.h"
#include "Emu/Cell/Modules/cellAudio.h"
#include "Emu/Cell/lv2/sys_rsxaudio.h"
#include "Emu/IdManager.h"
#include "Emu/system_config.h"
#include "Emu/RSX/Overlays/overlay_message.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/platform/display/pbd_clip_checks.h"
#include "Emu/PBD/core/display/pbd_clip_button.h"
#include "Emu/PBD/core/display/pbd_clip_hud.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include <QFile>
#include <QDebug>
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>
#include <QWindow>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

extern atomic_t<recording_mode> g_recording_mode;

namespace pbd::clips
{
	namespace
	{
		QString environment(const char* key)
		{
			return QString::fromStdString(pbd::configuration::current().utf8_path(key));
		}
		struct updates
		{
			std::mutex mutex;
			status latest;
			bool changed = false;
		};
#ifdef _WIN32
		std::pair<UINT, UINT> shortcut(QString text)
		{
			UINT modifiers = MOD_NOREPEAT;
			const auto parts = text.split('+');
			for (int i = 0; i + 1 < parts.size(); ++i)
			{
				if (parts[i] == "Ctrl")
					modifiers |= MOD_CONTROL;
				else if (parts[i] == "Alt")
					modifiers |= MOD_ALT;
				else if (parts[i] == "Shift")
					modifiers |= MOD_SHIFT;
				else
					return {};
			}
			const auto key = parts.back();
			if (key.startsWith('F'))
			{
				bool ok = false;
				const auto number = key.mid(1).toUInt(&ok);
				if (ok && number >= 1 && number <= 24)
					return {modifiers, VK_F1 + number - 1};
			}
			if (key.size() == 1 && ((key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= '0' && key[0] <= '9')))
				return {modifiers, key[0].unicode()};
			return {};
		}
#endif
	} // namespace

	struct controller::impl
	{
		gs_frame* window;
		QTimer timer;
		QString configuration = environment("PBD_CLIPS_CONFIG_FILE"), output = environment("PBD_CLIPS_STATUS_FILE");
		settings_file config_file;
		std::shared_ptr<updates> update = std::make_shared<updates>();
		std::shared_ptr<recorder> capture;
		std::shared_ptr<atomic_t<u32>> red_dot;
		QString saved;
		bool status_failed = false;
		QByteArray status_text; // what the status file should hold
		u64 errors_told = 0;
		bool worked = false; // the recorder ran in this game; one that never could says so in the Clips settings alone
		options config;
		// The keys the pause menus name and what the clip toast reports (pbd_clip_hud.h).
		QString save_key = hud::default_save_key, record_key = hud::default_record_key;
		hud::events toast_events;
		unsigned sequence = 0;
#ifdef _WIN32
		static constexpr int save_id = 0x5042, record_id = 0x5043;
		HWND registered_window = nullptr;
		bool save_registered = false, record_registered = false, keys_warned = false, keys_held = false;
		QJsonObject key_settings;
		// Delivery stays on Qt's thread, but visibility and foreground ownership belong to the actual render HWND.
		// A parked game or another program in front must never lose keys to a background recorder.
		bool window_shown() const
		{
			const auto handle = static_cast<GSFrameBase*>(window)->handle();
			return window_visible() && GetForegroundWindow() == GetAncestor(handle, GA_ROOT);
		}
		// Without a working recorder the keys stay with whatever else uses them.
		bool keys_wanted() const
		{
			{
				std::lock_guard lock(update->mutex);
				if (!update->latest.available)
					return false;
			}
			return window_shown();
		}
		void release_keys()
		{
			if (std::exchange(save_registered, false))
				UnregisterHotKey(registered_window, save_id);
			if (std::exchange(record_registered, false))
				UnregisterHotKey(registered_window, record_id);
			registered_window = nullptr;
		}
		// Both keys anew: after a change of the settings, when the game comes to the front or leaves it, and when the recorder
		// starts or stops working.
		void hotkeys(const QJsonObject& settings)
		{
			key_settings = settings;
			release_keys();
			keys_held = keys_wanted();
			if (keys_held)
				register_missing_keys();
		}
		// Only the keys that another program had last time. One that is registered stays so, and no press of it is lost.
		void register_missing_keys()
		{
			const auto handle = reinterpret_cast<HWND>(window->winId());
			if (registered_window != handle)
				release_keys();
			registered_window = handle;
			const auto take = [&](int id, const QString& key)
			{
				const auto [modifiers, code] = shortcut(key);
				return code && RegisterHotKey(handle, id, modifiers, code);
			};
			save_registered = sync_save_key(config.background, save_registered, [&]
				{
					return take(save_id, key_settings.value("saveKey").toString(hud::default_save_key));
				},
				[&]
				{
					UnregisterHotKey(handle, save_id);
				});
			record_registered = record_registered || take(record_id, key_settings.value("recordKey").toString(hud::default_record_key));
			const bool missing = (config.background && !save_registered) || !record_registered;
			if (missing && !keys_warned)
				rsx::overlays::queue_message(std::string("A Clips key is already in use. Choose another in Settings."), 2'000'000);
			keys_warned = missing;
		}
#endif
		// Shown to the player, whatever has the focus: controllers work while another program is in front.
		bool window_visible() const
		{
#ifdef _WIN32
			const auto handle = static_cast<GSFrameBase*>(window)->handle();
			return handle && IsWindowVisible(handle) && !IsIconic(GetAncestor(handle, GA_ROOT));
#else
			return window->isVisible() && !(window->windowStates() & Qt::WindowMinimized);
#endif
		}
		std::optional<std::string> read_settings(QJsonObject& result)
		{
			QFile file(configuration);
			if (configuration.isEmpty() || !file.open(QIODevice::ReadOnly))
				return {};
			const auto bytes = file.read(16385);
			if (file.error() != QFileDevice::NoError || bytes.size() > 16384)
				return {};
			const auto document = QJsonDocument::fromJson(bytes);
			if (!document.isObject())
				return {};
			result = document.object();
			return bytes.toStdString();
		}
		void configure(const QJsonObject& settings)
		{
			// A settings file that is named but missing or unreadable may be one that turned recording off.
			config.background = settings.value("background").toBool(configuration.isEmpty());
			const auto seconds = settings.value("seconds").toInt(30);
			config.seconds = seconds == 15 || seconds == 30 || seconds == 60 || seconds == 120 || seconds == 300 ? seconds : 30;
			const auto selected = settings.value("folder").toString();
			config.folder = !selected.isEmpty() && QFileInfo(selected).isAbsolute() ? selected.toUtf8().toStdString() : std::string{};
			// What the player is doing, as the launcher last wrote it ("Ranked Fighter A vs Fighter B"): it follows the date
			// in the next file's name (file_label keeps it to safe characters).
			config.label = settings.value("label").toString().toUtf8().toStdString();
			save_key = settings.value("saveKey").toString(hud::default_save_key);
			record_key = settings.value("recordKey").toString(hud::default_record_key);
			if (capture)
			{
				publish_controls(settings);
				capture->configure(config);
			}
		}
		void publish_controls(const QJsonObject& settings)
		{
			{
				std::lock_guard lock(update->mutex);
				publish_hud(update->latest.available);
			}
#ifdef _WIN32
			// The launcher writes this file again whenever the label changes. Registering the same keys again would drop them for a
			// moment, so they are registered again only when they change.
			if (!registered_window || settings.value("saveKey") != key_settings.value("saveKey") ||
				settings.value("recordKey") != key_settings.value("recordKey"))
				hotkeys(settings);
			else if (keys_held && config.background != save_registered)
				register_missing_keys();
#endif
		}
		void publish_hud(bool available) const
		{
			hud::publish({available, config.background, config.seconds, save_key.toStdString(), record_key.toStdString()});
		}
		explicit impl(gs_frame* parent) : window(parent)
		{
			// A press left over from the game before this one asks nothing of it.
			take_requests();
			switch (g_cfg.audio.provider)
			{
			case audio_provider::none: config.channels = 0; break;
			case audio_provider::cell_audio:
				config.sample_rate = g_fxo->get<cell_audio>().cfg.audio_sampling_rate;
				config.channels = g_fxo->get<cell_audio>().cfg.audio_channels;
				break;
			case audio_provider::rsxaudio:
				config.sample_rate = g_fxo->get<rsx_audio_backend>().get_sample_rate();
				config.channels = g_fxo->get<rsx_audio_backend>().get_channel_count();
				break;
			}
			QJsonObject initial;
			config_file.changed(read_settings(initial));
			configure(initial);
			const auto state = update;
			if (!start_capture([&]
					{
						capture = std::make_shared<recorder>(config, [state](status value)
							{
								std::lock_guard lock(state->mutex);
								state->latest = std::move(value);
								state->changed = true;
							});
					},
					[&]
					{
						publish_controls(initial);
					}))
				return;
			auto& provider = g_fxo->get<utils::video_provider>();
			if (provider.set_video_sink(capture, recording_mode::rpcs3))
			{
				provider.set_pause_time_us(0);
				g_recording_mode = recording_mode::rpcs3;
			}
			QObject::connect(&timer, &QTimer::timeout, window, [this]
				{
					tick();
				});
			timer.start(100);
		}
		~impl()
		{
			if (!capture)
				return;
			timer.stop();
#ifdef _WIN32
			release_keys();
#endif
			if (red_dot)
				*red_dot = 0;
			// Report only completed saves. A slow writer can outlive the window.
			capture->stop();
			hud::publish({});
			std::lock_guard lock(update->mutex);
			report(update->latest);
		}
		bool ready()
		{
			std::lock_guard lock(update->mutex);
			if (update->latest.available)
				return true;
			rsx::overlays::queue_message(update->latest.error.empty() ? std::string("The clip buffer is getting ready.") : update->latest.error, 2'000'000);
			return false;
		}
		void save()
		{
			if (ready())
				capture->save_clip();
		}
		void record()
		{
			if (ready())
				capture->toggle_recording();
		}
		void set_recording(bool on)
		{
			if (ready())
				capture->set_recording(on);
		}
		// Writes the status file only when it does not hold the status: after a change, and again when the launcher had the
		// file open at that moment or another game has written over it.
		void write_status()
		{
			if (output.isEmpty() || status_text.isEmpty())
				return;
			if (QFile held(output); held.open(QIODevice::ReadOnly) && held.read(status_text.size() + 1) == status_text)
				return;
			QSaveFile file(output);
			if (file.open(QIODevice::WriteOnly) && file.write(status_text) == status_text.size() && file.commit())
				status_failed = false;
			else if (!std::exchange(status_failed, true))
				qWarning() << "Could not save clip status" << file.errorString();
		}
		void report(const status& state)
		{
			if (!state.saved.empty())
				saved = QString::fromUtf8(state.saved.c_str());
			const QJsonObject value{{"schema", "pbd-clips-1"}, {"pid", static_cast<qint64>(QCoreApplication::applicationPid())},
				{"available", state.available}, {"background", state.background}, {"recording", state.recording},
				{"encoder", QString::fromUtf8(state.encoder.c_str())}, {"saved", saved}, {"error", QString::fromUtf8(state.error.c_str())},
				{"dropped", static_cast<qint64>(state.dropped)}};
			status_text = QJsonDocument(value).toJson(QJsonDocument::Compact);
			write_status();
		}
		// The launcher's settings, looked at once a second, and the keys once more where another program had them.
		void follow_settings()
		{
			QJsonObject latest;
			auto bytes = read_settings(latest);
			const bool unreadable = !bytes && QFileInfo::exists(configuration);
			if (config_file.changed(std::move(bytes), unreadable))
				configure(latest);
#ifdef _WIN32
			else if (keys_held)
				register_missing_keys();
#endif
			write_status();
		}
		void take_pad_requests()
		{
			// Taken either way, so a held or hidden game drops them instead of acting on them later.
			const auto asked = take_requests();
			const auto& presentation = pbd::held_presentation::output();
			if (!pad_press_counts(presentation.can_show(), presentation.parked(), window_visible()))
				return;
			if (asked.save)
				save();
			if (asked.record)
				record();
		}
		void show_red_dot(bool recording)
		{
			if (recording && !red_dot)
			{
				red_dot = std::make_shared<atomic_t<u32>>(1);
				auto icon = std::make_shared<rsx::overlays::rounded_rect>();
				icon->set_size(10, 10);
				icon->back_color = {1.f, 0.f, 0.f, 1.f};
				// Screen only: the indicator reports on the recording, so the recorded frames leave it out.
				rsx::overlays::queue_message(std::string("Recording"), umax, red_dot, rsx::overlays::message_pin_location::top_right, icon, false, false, true);
			}
			if (!recording && red_dot)
			{
				*red_dot = 0;
				red_dot.reset();
			}
		}
		// Tells the player and the launcher what the recorder reported.
		void show_status(const status& state)
		{
			publish_hud(state.available);
			const auto now_ms = steady_ms();
			const auto happened = toast_events.update(state.recording, state.recorded, state.saved, now_ms);
			hud::show(happened.kind, now_ms, happened.length_ms);
			show_red_dot(state.recording);
			worked |= state.available;
			if (worked && errors_told != state.errors)
				rsx::overlays::queue_message(state.last_error, 2'000'000, {}, rsx::overlays::message_pin_location::top_right);
			errors_told = state.errors;
			report(state);
		}
		void tick()
		{
#ifdef _WIN32
			if (keys_wanted() != keys_held)
				hotkeys(key_settings);
#endif
			static constexpr unsigned reload_interval = 10;
			if (++sequence % reload_interval == 0)
				follow_settings();
			take_pad_requests();
			status state;
			{
				std::lock_guard lock(update->mutex);
				if (!std::exchange(update->changed, false))
					return;
				state = update->latest;
			}
			show_status(state);
		}
	};
	controller::controller(gs_frame* window) : m(std::make_unique<impl>(window)) {}
	controller::~controller() = default;
	void controller::save()
	{
		m->save();
	}
	void controller::record()
	{
		m->record();
	}
	void controller::set_recording(bool on)
	{
		m->set_recording(on);
	}
	bool controller::available() const
	{
		std::lock_guard lock(m->update->mutex);
		return m->update->latest.available;
	}
	bool controller::recording() const
	{
		std::lock_guard lock(m->update->mutex);
		return m->update->latest.recording;
	}
	bool controller::native_event(void* message)
	{
#ifdef _WIN32
		const auto* event = static_cast<MSG*>(message);
		if (event->message == WM_HOTKEY && event->wParam == impl::save_id)
		{
			if (m->save_registered && m->config.background && m->window_shown())
				save();
			return true;
		}
		if (event->message == WM_HOTKEY && event->wParam == impl::record_id)
		{
			if (m->window_shown())
				record();
			return true;
		}
#endif
		return false;
	}
} // namespace pbd::clips
