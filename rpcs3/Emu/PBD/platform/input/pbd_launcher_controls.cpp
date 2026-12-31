#include "stdafx.h"
#include "Emu/PBD/platform/input/pbd_launcher_controls.h"
#include "Emu/PBD/platform/input/pbd_controller_keyboard.h"
#include "Emu/PBD/core/input/pbd_physical_key.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

#include <charconv>

namespace pbd::controllers
{
	namespace
	{
		// The default keys are places on the keyboard ("Scan:<place>:<letter there>"), so they lie the same under every layout.
		constexpr std::array<std::string_view, count> default_keys{
			"Scan:36:4a", "Scan:37:4b", "Scan:22:55", "Scan:23:49", "Scan:24:4f", "Scan:25:50", "Scan:38:4c",
			"Scan:39:3b", "Backspace", "Return", "Scan:33:46", "Scan:19:52", "", "", "Scan:17:57", "Scan:31:53",
			"Scan:30:41", "Scan:32:44"};
		// An action missing from saved keys keeps the letter that was its default when keys were first saved.
		constexpr std::array<std::string_view, count> legacy_keys{
			"J", "K", "U", "I", "O", "P", "L", ";", "Backspace", "Return", "F", "R", "", "", "W", "S", "A", "D"};

		// A key as the prompts name it: the letter its place had when it was bound, else its own name.
		std::string keyboard_label(std::string_view key)
		{
			if (!pbd::physical_key::scan(key))
				return std::string(key);
			const auto suffix = key.find(':', 5);
			if (suffix != std::string_view::npos)
			{
				unsigned label = 0;
				const auto end = key.data() + key.size();
				const auto parsed = std::from_chars(key.data() + suffix + 1, end, label, 16);
				if (parsed.ec == std::errc{} && parsed.ptr == end && label <= 0x10ffff)
				{
					const auto glyph = static_cast<char32_t>(label);
					return QString::fromUcs4(&glyph, 1).toStdString();
				}
			}
			return std::string(key);
		}

		std::optional<binding> read_binding(QJsonObject b)
		{
			const auto index = [&](const char* key)
			{
				return b.value(key).toInt(-1);
			};
			if (b.contains("button") && index("button") >= 0 && index("button") < 128)
				return binding{binding::button, static_cast<unsigned>(index("button"))};
			if (b.contains("hat") && index("hat") >= 0 && index("hat") < 16 && index("mask") > 0 && index("mask") <= 15)
				return binding{binding::hat, static_cast<unsigned>(index("hat")), index("mask")};
			if (b.contains("axis") && index("axis") >= 0 && index("axis") < 64 && (index("sign") == 1 || index("sign") == -1))
				return binding{binding::axis, static_cast<unsigned>(index("axis")), index("sign"), static_cast<float>(b.value("rest").toDouble())};
			return {};
		}

		QString name_of(std::string_view name)
		{
			return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
		}
	} // namespace

	launcher_controls::launcher_controls(const std::string& path) : m_path(QString::fromStdString(path))
	{
		read_keys();
	}

	QJsonObject launcher_controls::controls() const
	{
		return m_file.value("gameSettings").toObject().value("controls").toObject();
	}

	launcher_controls::found launcher_controls::refresh()
	{
		const auto now = steady_ms();
		if (now - m_looked_ms < 500)
			return found::nothing;
		m_looked_ms = now;
		const QFileInfo info(m_path);
		const auto written = info.lastModified().toMSecsSinceEpoch();
		if (m_revision == written)
			return found::nothing;
		QFile file(info.filePath());
		if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
			return found::nothing;
		const auto document = QJsonDocument::fromJson(file.readAll());
		if (!document.isObject())
			return found::nothing;
		m_revision = written;

		const auto old_buttons = controls().value("buttonMapping").toObject();
		const auto old_last_used = m_file.value("controllerLastUsed");
		m_file = document.object();
		m_lock = m_file.value("controllerLock").toBool(false);
		// Old On/Off choices keep their movement; absent or invalid values use both.
		const auto saved_movement = controls().value("analogSticks");
		m_movement = read_movement_mode(saved_movement.toString().toStdString(), saved_movement.toBool(true));
		read_keys();
		const bool same = old_buttons == controls().value("buttonMapping").toObject() && old_last_used == m_file.value("controllerLastUsed");
		return same ? found::other_settings : found::controls;
	}

	// An action the file leaves out has its default key; a direction has its arrow key as well.
	void launcher_controls::read_keys()
	{
		constexpr std::array<std::string_view, 4> arrows{"Up", "Down", "Left", "Right"};
		const auto keyboard_keys = controls().value("keyboardKeys");
		const auto saved = keyboard_keys.toObject();
		const auto& defaults = keyboard_keys.isObject() ? legacy_keys : default_keys;
		platform::saved_actions specified{};
		for (unsigned i = 0; i < count; ++i)
		{
			auto& keys = m_keys[i];
			keys.clear();
			const auto name = name_of(names[i]);
			specified[i] = saved.contains(name);
			if (specified[i])
			{
				for (const auto& key : saved.value(name).toArray())
					keys.push_back(key.toString().toStdString());
			}
			else
			{
				if (!defaults[i].empty())
					keys.push_back(std::string(defaults[i]));
				if (i >= up)
					keys.push_back(std::string(arrows[i - up]));
			}
		}
#ifdef _WIN32
		if (keyboard_keys.isObject())
			platform::controller_keyboard::resolve_keys(m_keys, specified);
#endif
		for (unsigned i = 0; i < count; ++i)
			m_key_labels[i] = m_keys[i].empty() ? std::string() : keyboard_label(m_keys[i].front());
	}

	settings::layout launcher_controls::buttons() const
	{
		const auto saved = controls().value("buttonMapping").toObject();
		auto result = settings::values{}.mapping;
		for (unsigned i = 0; i < settings::button_slots.size(); ++i)
			result[i] = saved.value(name_of(settings::button_slots[i])).toString(QString::fromStdString(result[i])).toStdString();
		return result;
	}

	std::string launcher_controls::last_used() const
	{
		return m_file.value("controllerLastUsed").toString().toStdString();
	}

	std::string launcher_controls::saved_pad() const
	{
		return m_file.value("savedPad").toObject().value("deviceName").toString().toStdString();
	}

	pad_preferences launcher_controls::preferences(const std::string& key, const std::string& family) const
	{
		pad_preferences result;
		const auto pad = QString::fromStdString(key);
		const auto taught = m_file.value("padLayouts").toObject().value(pad).toObject();
		for (unsigned i = 0; i < count; ++i)
			result.taught[i] = read_binding(taught.value(name_of(names[i])).toObject());
		const auto glyphs = m_file.value("controllerGlyphs").toObject();
		result.family = glyphs.value(pad).toString(QString::fromStdString(family)).toStdString();
		const auto button = m_file.value("clips").toObject().value("padButton").toString();
		result.clip = pbd::clips::parse_pad_button(button.toStdString());
		const auto touchpad_click = controls().value("touchpadClick").toString("split");
		result.touch = pbd::practice::controls::parse_touchpad_mode(touchpad_click.toStdString());
		return result;
	}
} // namespace pbd::controllers
