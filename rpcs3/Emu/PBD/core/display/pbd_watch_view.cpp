#include "Emu/PBD/core/display/pbd_watch_view.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::watch_view
{
	namespace
	{
		constexpr std::string_view file_schema = "pbd-watch-view-1";
	} // namespace

	view saved(std::string_view settings)
	{
		const auto parsed = pbd::json::json_parser(settings).parse();
		const auto* game = parsed.value ? parsed.value->find("game") : nullptr;
		const auto* choice = game && game->kind == pbd::json::json_kind::object ? game->find("watchView") : nullptr;
		return choice && choice->kind == pbd::json::json_kind::string ? parse(choice->text) : view::full;
	}

	std::optional<view> handed(std::string_view text)
	{
		if (text.empty() || text.size() > 256)
			return std::nullopt;
		const auto parsed = pbd::json::json_parser(text, 8, 256).parse();
		if (!parsed.value || parsed.value->kind != pbd::json::json_kind::object || parsed.value->fields.size() != 2 ||
			!pbd::json::is(parsed.value->find("schema"), file_schema))
			return std::nullopt;
		const auto* choice = parsed.value->find("view");
		if (!choice || choice->kind != pbd::json::json_kind::string)
			return std::nullopt;
		const auto picked = parse(choice->text);
		if (name(picked) != choice->text)
			return std::nullopt;
		return picked;
	}

	namespace detail
	{
		void store(state& s, view v) noexcept
		{
			if (s.value.exchange(static_cast<std::uint8_t>(v), std::memory_order_acq_rel) != static_cast<std::uint8_t>(v))
				s.revision.fetch_add(1, std::memory_order_acq_rel);
		}
	} // namespace detail

	view current(const state& s) noexcept
	{
		const auto value = s.value.load(std::memory_order_acquire);
		return value < view_count ? static_cast<view>(value) : view::full;
	}

	std::uint64_t revision(const state& s) noexcept
	{
		return s.revision.load(std::memory_order_acquire);
	}

	bool changed(const state& s) noexcept
	{
		return s.changed.load(std::memory_order_acquire);
	}

	void start(view saved_view, state& s) noexcept
	{
		if (s.started.exchange(true, std::memory_order_acq_rel) || changed(s))
			return;
		detail::store(s, saved_view);
	}

	void start_from_environment(state& s)
	{
		const char* settings = pbd::configuration::current().find("PBD_GAME_SETTINGS_JSON");
		view initial = view::full;
		if (settings)
			pbd::try_optional([&] { initial = saved(settings); });
		start(initial, s);
	}

	void bind_view(const std::filesystem::path& root, state& s) noexcept
	{
		pbd::try_optional([&]
			{
				start_from_environment(s);
				if (const auto text = pbd::json::read_text(root / file_name, 256); text.value)
					if (const auto picked = handed(*text.value))
						hand(*picked, s);
			});
	}

	void next_game(state& s) noexcept
	{
		s.changed.store(false, std::memory_order_release);
	}

	void hand(view v, state& s) noexcept
	{
		s.started.store(true, std::memory_order_release);
		if (!changed(s))
			detail::store(s, v);
	}

	void cycle(state& s) noexcept
	{
		s.started.store(true, std::memory_order_release);
		s.changed.store(true, std::memory_order_release);
		auto value = s.value.load(std::memory_order_acquire);
		while (!s.value.compare_exchange_weak(value, static_cast<std::uint8_t>(next(value < view_count ? static_cast<view>(value) : view::full)),
			std::memory_order_acq_rel))
		{
		}
		s.revision.fetch_add(1, std::memory_order_acq_rel);
	}

	void show_all(state& s) noexcept
	{
		s.started.store(true, std::memory_order_release);
		s.changed.store(true, std::memory_order_release);
		detail::store(s, view::full);
	}

	bool focus_clicks::pointer(bool press, bool focused) noexcept
	{
		const bool counted = press && m_focused;
		m_focused = focused;
		return counted;
	}
} // namespace pbd::watch_view
