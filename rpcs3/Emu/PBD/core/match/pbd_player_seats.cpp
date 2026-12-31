#include "Emu/PBD/core/match/pbd_player_seats.h"

#include <iterator>
#include <mutex>

namespace pbd::controllers::seats
{
	namespace
	{
		std::mutex mutex;
		view shown;
	} // namespace

	int table::seat_of(std::string_view id) const
	{
		for (unsigned i = 0; i < players; ++i)
			if (!m_seat[i].empty() && m_seat[i] == id)
				return static_cast<int>(i);
		return -1;
	}

	void table::ask(const std::string& id, unsigned seat)
	{
		m_prompt = {true, id, m_names[id], seat, false};
		++m_revision;
	}

	void table::close()
	{
		m_release.insert(m_prompt.device);
		m_prompt = {};
		++m_revision;
	}

	void table::seat(unsigned player, const std::string& id)
	{
		const unsigned other = 1 - player;
		if (m_seat[player] == id)
			return;
		if (m_seat[other] == id)
			m_seat[other] = m_seat[player];
		m_seat[player] = id;
		++m_revision;
	}

	outcome table::answer(std::uint32_t pressed)
	{
		if (pressed & (bit(circle) | bit(select) | bit(start)))
		{
			close();
			return outcome::none;
		}
		if (pressed & (bit(up) | bit(down)))
		{
			const bool focus = (pressed & bit(down)) != 0;
			if (focus != m_prompt.setup_focused)
			{
				m_prompt.setup_focused = focus;
				++m_revision;
			}
		}
		if (!m_prompt.setup_focused && (pressed & (bit(left) | bit(right))))
		{
			const unsigned player = (pressed & bit(right)) ? 1u : 0u;
			if (player != m_prompt.player)
			{
				m_prompt.player = player;
				++m_revision;
			}
		}
		if (!(pressed & bit(cross)))
			return outcome::none;
		m_answered = m_prompt.device;
		m_answered_player = m_prompt.player;
		if (m_prompt.setup_focused)
		{
			close();
			return outcome::setup;
		}
		seat(m_prompt.player, m_prompt.device);
		close();
		return outcome::seated;
	}

	outcome table::update(std::span<const pad> pads)
	{
		outcome result = outcome::none;
		std::set<std::string, std::less<>> present;
		for (const auto& p : pads)
		{
			present.insert(p.id);
			m_names[p.id] = p.name;
			const auto last = m_last.find(p.id);
			// A controller's first report is its starting state, never a press.
			const std::uint32_t before = last == m_last.end() ? p.buttons : last->second;
			m_last[p.id] = p.buttons;
			if (!p.buttons)
				m_release.erase(p.id);
			const std::uint32_t pressed = p.buttons & ~before;
			if (m_prompt.open && p.id == m_prompt.device)
			{
				// Start added to a held Select is the hold that leaves Versus, so the pair stays with the game.
				if ((pressed & bit(start)) && (p.buttons & bit(select)))
				{
					m_prompt = {};
					++m_revision;
				}
				else if (pressed)
					result = answer(pressed);
			}
			else if (const int seat = seat_of(p.id);
				!m_prompt.open && seat >= 0 && (pressed & bit(select)) && !(p.buttons & bit(start)) && !m_release.contains(p.id))
				ask(p.id, static_cast<unsigned>(seat));
		}
		for (auto it = m_last.begin(); it != m_last.end();)
			it = present.contains(it->first) ? std::next(it) : m_last.erase(it);
		// An unplugged controller leaves its player free for the next Start.
		for (auto& seated : m_seat)
			if (!seated.empty() && !present.contains(seated))
			{
				seated.clear();
				++m_revision;
			}
		if (m_prompt.open && !present.contains(m_prompt.device))
		{
			m_prompt = {};
			++m_revision;
		}
		return result;
	}

	bool table::claim(unsigned player, const std::string& id)
	{
		if (player >= players || id.empty() || !m_seat[player].empty() || seat_of(id) >= 0 || m_release.contains(id))
			return false;
		m_seat[player] = id;
		m_release.insert(id);
		++m_revision;
		return true;
	}

	void table::reset()
	{
		m_answered.clear();
		m_answered_player = 0;
		for (auto& seated : m_seat)
			seated.clear();
		m_prompt = {};
		for (const auto& [id, buttons] : m_last)
			if (buttons)
				m_release.insert(id);
		++m_revision;
	}

	view table::snapshot() const
	{
		view out;
		out.question = m_prompt;
		for (unsigned i = 0; i < players; ++i)
		{
			const auto name = m_names.find(m_seat[i]);
			out.ids[i] = m_seat[i];
			out.names[i] = m_seat[i].empty() ? std::string() : name == m_names.end() ? m_seat[i] :
			                                                                           name->second;
		}
		out.revision = m_revision;
		return out;
	}

	void publish(const view& value)
	{
		std::lock_guard lock(mutex);
		shown = value;
	}

	view read()
	{
		std::lock_guard lock(mutex);
		return shown;
	}
} // namespace pbd::controllers::seats
