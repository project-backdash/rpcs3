#include "Emu/PBD/core/customs/pbd_custom_files.h"

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_small_file.h"

namespace pbd::custom_files
{
	namespace
	{
		using wire_json = pbd::json::json_value;
		constexpr std::size_t picture_limit = 1024 * 1024;
	} // namespace

	bool commit_result(const std::filesystem::path& file, std::string_view text)
	{
		if (file.empty() || !file.is_absolute() || text.size() > 8192)
			return false;
		auto temporary = file;
		temporary += ".tmp";
		return pbd::file_host::publish_replacing(file, temporary, text, pbd::file_host::kept_through::process_end);
	}

	std::vector<u8> picture(const std::filesystem::path& path)
	{
		if (!path.is_absolute())
			return {};
		auto preferred = path;
		preferred.replace_extension(".jpg");
		auto data = pbd::small_file::read(preferred, 30 * 1024).value;
		if (data && data->size() >= 4 && static_cast<u8>((*data)[0]) == 0xff && static_cast<u8>((*data)[1]) == 0xd8 &&
			static_cast<u8>((*data)[data->size() - 2]) == 0xff && static_cast<u8>(data->back()) == 0xd9)
			return {data->begin(), data->end()};
		auto legacy = path;
		legacy.replace_extension(".png");
		data = pbd::small_file::read(legacy, picture_limit).value;
		constexpr std::array<u8, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
		if (!data || data->size() < 24 || !std::equal(signature.begin(), signature.end(), reinterpret_cast<const u8*>(data->data())))
			return {};
		const auto word = [&](std::size_t at)
		{
			return pbd::bytes::be32(reinterpret_cast<const u8*>(data->data() + at));
		};
		if (!word(16) || !word(20) || word(16) > 4096 || word(20) > 4096)
			return {};
		return {data->begin(), data->end()};
	}

	practice read_practice(const std::filesystem::path& path)
	{
		practice out;
		const auto text = pbd::json::read_text(path).value;
		if (!text)
			return out;
		const auto parsed = pbd::json::json_parser(*text, pbd::json::max_json_nodes, pbd::json::max_file_bytes, 16384).parse();
		if (!parsed.value || !pbd::json::is(parsed.value->find("schema"), "pbd-practice-looks-1"))
			return out;
		out.table = table_field(parsed.value->find("table"));
		const auto* labels = parsed.value->find("labels");
		if (!labels || labels->kind != pbd::json::json_kind::array || labels->items.size() > 350)
			return out;
		for (const auto& entry : labels->items)
		{
			label value;
			if (!pbd::json::number32(entry.find("row"), 0, pbd::supported_game::max_character_row, value.row) ||
				!pbd::json::number32(entry.find("slot"), 1, 10, value.slot) || !resolve({value.slot, out.table}, value.row))
				continue;
			if (const auto* name = entry.find("name"); pbd::json::plain_text(name, 1, 64) &&
													   std::count_if(name->text.begin(), name->text.end(), [](unsigned char byte)
														   {
															   return (byte & 0xc0) != 0x80;
														   }) <= 16)
				value.name = name->text;
			if (const auto* file = entry.find("picture"); file && file->kind == pbd::json::json_kind::string && file->text.size() <= 4096)
				value.picture = picture(pbd::env::from_utf8(file->text));
			out.labels.push_back(std::move(value));
		}
		if (const auto* root = parsed.value->find("costumePictures"); root && root->kind == pbd::json::json_kind::string && root->text.size() <= 4096)
			for (u32 row = 0; row < custom_look::selectable_rows; ++row)
			{
				const auto file = pbd::env::from_utf8(root->text) / ("costume-" + std::string(row < 10 ? "0" : "") + std::to_string(row) + ".png");
				out.labels.push_back({row, 0, {}, picture(file)});
			}
		return out;
	}

	std::vector<drawn> read_picture_looks(const std::filesystem::path& path)
	{
		std::vector<drawn> out;
		const auto text = pbd::json::read_text(path, 64 * 1024).value;
		if (!text)
			return out;
		const auto parsed = pbd::json::json_parser(*text, 4096).parse();
		if (!parsed.value || !pbd::json::is(parsed.value->find("schema"), "pbd-custom-pictures-1"))
			return out;
		const auto* looks = parsed.value->find("looks");
		if (!looks || looks->kind != pbd::json::json_kind::array || looks->items.size() > 350)
			return out;
		for (const auto& value : looks->items)
			for (u32 row = 0; row < custom_look::selectable_rows; ++row)
				if (auto look = read_drawn(&value, row))
				{
					out.push_back(*look);
					break;
				}
		if (const auto* defaults = parsed.value->find("captureDefaults"); defaults && defaults->kind == pbd::json::json_kind::boolean && defaults->truth)
			for (u32 row = 0; row < custom_look::selectable_rows; ++row)
				if (custom_look::normalise(custom_look::look{row}))
					out.push_back({0, pack(custom_look::look{row})});
		return out;
	}

	std::optional<customize> parse_customize(std::string_view text)
	{
		const auto parsed = pbd::json::json_parser(text, 128, 8192, 4096).parse();
		if (!parsed.value)
			return {};
		const auto& value = *parsed.value;
		customize out;
		const auto *id = value.find("id"), *character = value.find("characterId"), *bytes = value.find("bytes"),
				   *filled = value.find("filled"), *directory = value.find("pictureDir");
		if (!pbd::json::is(value.find("schema"), "pbd-customize-request-1") || value.fields.size() != 7 ||
			!id || id->kind != pbd::json::json_kind::string || id->text.size() != 36 ||
			!character || character->kind != pbd::json::json_kind::string ||
			!pbd::json::number32(value.find("slot"), 1, 10, out.slot) ||
			!bytes || bytes->kind != pbd::json::json_kind::string || bytes->text.size() != 24 ||
			!filled || filled->kind != pbd::json::json_kind::array || filled->items.size() > 10 ||
			!directory || directory->kind != pbd::json::json_kind::string || directory->text.size() > 4096)
			return {};
		for (std::size_t at = 0; at < id->text.size(); ++at)
			if ((at == 8 || at == 13 || at == 18 || at == 23) ? id->text[at] != '-' :
																std::string_view("0123456789abcdef").find(id->text[at]) == std::string_view::npos)
				return {};
		std::optional<drawn> packed;
		const auto shape = wire_json::object({{"slot", wire_json::number(out.slot)}, {"bytes", *bytes}});
		for (u32 row = 0; row < custom_look::selectable_rows && !packed; ++row)
			packed = read_drawn(&shape, row);
		if (!packed)
			return {};
		out.start = *unpack(packed->value);
		const auto* row = catalogue_row(out.start.row);
		if (!row || !row->dressable || row->fighter >= character_ids.size() ||
			(character->text != character_ids[row->fighter] && !(out.start.row == 31 && character->text == "panda")) || !shop_blocks(out.start))
			return {};
		u32 previous = 0;
		for (const auto& item : filled->items)
		{
			u32 slot = 0;
			if (!pbd::json::number32(&item, previous + 1, 10, slot))
				return {};
			previous = slot;
		}
		out.id = id->text;
		out.character = character->text;
		return pbd::env::from_utf8(directory->text).is_absolute() ? std::optional(std::move(out)) : std::nullopt;
	}

	std::string result(const customize& request, std::string state, u32 slot,
		const std::optional<look>& value)
	{
		auto out = wire_json::object(
			{{"schema", wire_json::string("pbd-customize-result-1")}, {"id", wire_json::string(request.id)}, {"state", wire_json::string(state)}});
		const auto* worn = value ? catalogue_row(value->row) : nullptr;
		const auto* start = catalogue_row(request.start.row);
		if (state == "saved" && worn && start && slot >= 1 && slot <= 10 && normalise(*value) && worn->fighter == start->fighter)
		{
			out.fields.emplace_back("slot", wire_json::number(slot));
			out.fields.emplace_back("bytes", wire_json::string(hex(pack(*value))));
		}
		else if (state == "saved")
			out.fields[2].second = wire_json::string("unavailable");
		return pbd::json::serialize(out) + "\n";
	}
} // namespace pbd::custom_files
