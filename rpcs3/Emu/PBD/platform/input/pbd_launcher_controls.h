#pragma once

#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/platform/input/pbd_controller_profile.h"

#include <QtCore/QJsonObject>
#include <QtCore/QString>

namespace pbd::controllers
{
	// What the launcher's settings file says about controllers. The file is looked at twice a second and read again when it
	// changed, so a change made in the launcher works without a restart of the game.
	class launcher_controls
	{
		QString m_path;
		QJsonObject m_file;
		std::int64_t m_revision = -1;
		std::uint64_t m_looked_ms = 0;
		bool m_lock = false;
		movement_mode m_movement = movement_mode::both;
		std::array<std::vector<std::string>, count> m_keys;
		std::array<std::string, count> m_key_labels;

		QJsonObject controls() const;
		void read_keys();

	public:
		enum class found
		{
			nothing,
			other_settings,
			controls // another button layout or another last used controller
		};

		explicit launcher_controls(const std::string& path);

		found refresh();
		// The next refresh() looks at the file however short ago the last one did.
		void look_now()
		{
			m_looked_ms = 0;
		}

		// The version of the file these answers come from.
		std::int64_t revision() const
		{
			return m_revision;
		}
		bool lock() const
		{
			return m_lock;
		}
		movement_mode movement() const
		{
			return m_movement;
		}
		const std::array<std::vector<std::string>, count>& keys() const
		{
			return m_keys;
		}
		// Each action's first key, as the prompts name it.
		const std::array<std::string, count>& key_labels() const
		{
			return m_key_labels;
		}
		settings::layout buttons() const;
		std::string last_used() const;
		std::string saved_pad() const;
		// `key` names the kind of controller; `family` is the one its glyphs show unless the player chose another.
		pad_preferences preferences(const std::string& key, const std::string& family) const;
	};
} // namespace pbd::controllers
