#include "pbd_test.h"

#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_clip_frames.h"
#include "Emu/PBD/core/display/pbd_clip_buffer.h"

#include <d3d10.h>
#include <algorithm>
#include <cstdint>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	bool media_available()
	{
		static const auto module = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		return module != nullptr;
	}

	void media_unavailable()
	{
#ifdef GTEST_SKIP
		GTEST_SKIP() << "Media Foundation is unavailable";
#else
		testing::Test::RecordProperty("not_run", "Media Foundation is unavailable");
#endif
	}

	template <class T>
	using ptr = Microsoft::WRL::ComPtr<T>;
	constexpr UINT32 width = 1280, height = 720;

	std::uint8_t luma_at(unsigned frame, unsigned x, unsigned y)
	{
		return static_cast<std::uint8_t>(frame * 7 + x + y * 3);
	}
	std::uint8_t chroma_at(unsigned frame, unsigned x, unsigned y)
	{
		return static_cast<std::uint8_t>(frame * 11 + x * 5 + y);
	}

	auto picture(unsigned frame)
	{
		return [frame](std::uint8_t* luma, std::uint8_t* chroma, std::size_t pitch)
		{
			for (unsigned y = 0; y < height; ++y)
				for (unsigned x = 0; x < width; ++x)
					luma[y * pitch + x] = luma_at(frame, x, y);
			for (unsigned y = 0; y < height / 2; ++y)
				for (unsigned x = 0; x < width; ++x)
					chroma[y * pitch + x] = chroma_at(frame, x, y);
			return true;
		};
	}

	// The texture and subresource behind a frame: a pool may hand out slices of one texture array.
	std::pair<ID3D11Texture2D*, UINT> where(IMFSample* sample)
	{
		ptr<IMFMediaBuffer> buffer;
		ptr<IMFDXGIBuffer> surface;
		ptr<ID3D11Texture2D> texture;
		UINT index = 0;
		check(SUCCEEDED(sample->GetBufferByIndex(0, &buffer)) && SUCCEEDED(buffer.As(&surface)) &&
				  SUCCEEDED(surface->GetResource(IID_PPV_ARGS(&texture))) && SUCCEEDED(surface->GetSubresourceIndex(&index)),
			"a frame is a texture the encoder can read");
		return {texture.Get(), index};
	}

	// A released frame returns to its pool from a Media Foundation work queue, a moment after the release.
	template <typename Write>
	HRESULT next_soon(pbd::clips::input_frames& frames, ptr<IMFSample>& sample, Write write)
	{
		for (unsigned tries = 0;; ++tries)
		{
			const HRESULT result = frames.next(sample, write);
			if (result != MF_E_SAMPLEALLOCATOR_EMPTY || tries == 1000)
				return result;
			Sleep(1);
		}
	}

	bool shows(ID3D11Device* device, ID3D11DeviceContext* context, IMFSample* sample, unsigned frame)
	{
		const auto [texture, index] = where(sample);
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = width;
		desc.Height = height;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_NV12;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ptr<ID3D11Texture2D> readback;
		check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &readback)), "a readback texture");
		context->CopySubresourceRegion(readback.Get(), 0, 0, 0, 0, texture, index, nullptr);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		check(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "the readback maps");
		const auto* luma = static_cast<const std::uint8_t*>(mapped.pData);
		const auto* chroma = luma + std::size_t{mapped.RowPitch} * height;
		bool same = true;
		for (unsigned y = 0; y < height && same; ++y)
			for (unsigned x = 0; x < width && same; ++x)
				same = luma[y * mapped.RowPitch + x] == luma_at(frame, x, y);
		for (unsigned y = 0; y < height / 2 && same; ++y)
			for (unsigned x = 0; x < width && same; ++x)
				same = chroma[y * mapped.RowPitch + x] == chroma_at(frame, x, y);
		context->Unmap(readback.Get(), 0);
		return same;
	}

	struct encoder_list
	{
		IMFActivate** items = nullptr;
		UINT32 count = 0;
		encoder_list() = default;
		encoder_list(const encoder_list&) = delete;
		encoder_list& operator=(const encoder_list&) = delete;
		~encoder_list()
		{
			for (UINT32 i = 0; i < count; ++i)
				items[i]->Release();
			CoTaskMemFree(items);
		}
		// "VEN_1002" and the like, as a hardware encoder names its maker.
		std::vector<std::wstring> vendors() const
		{
			std::vector<std::wstring> out;
			for (UINT32 i = 0; i < count; ++i)
			{
				WCHAR* value = nullptr;
				UINT32 length = 0;
				out.emplace_back(SUCCEEDED(items[i]->GetAllocatedString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, &value, &length)) ? value : L"");
				CoTaskMemFree(value);
			}
			return out;
		}
	};

	DXGI_ADAPTER_DESC adapter_of(ID3D11Device* device)
	{
		ptr<IDXGIDevice> graphics;
		ptr<IDXGIAdapter> card;
		DXGI_ADAPTER_DESC desc{};
		check(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&graphics))) && SUCCEEDED(graphics->GetAdapter(&card)) && SUCCEEDED(card->GetDesc(&desc)),
			"the device names its card");
		return desc;
	}

	using vendors = std::vector<std::wstring>;

	// The machine list can contain another card from the same maker. Ask Windows for this adapter alone.
	vendors encoders_on(LUID id)
	{
		using enumerate = HRESULT(STDAPICALLTYPE*)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
			IMFAttributes*, IMFActivate***, UINT32*);
		const auto platform = GetModuleHandleW(L"mfplat.dll");
		const auto query = platform ? reinterpret_cast<enumerate>(GetProcAddress(platform, "MFTEnum2")) : nullptr;
		if (!query)
			return {};
		ptr<IMFAttributes> attributes;
		check(SUCCEEDED(MFCreateAttributes(&attributes, 1)));
		static constexpr GUID adapter_luid{0x1d39518c, 0xe220, 0x4da8, {0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1}};
		check(SUCCEEDED(attributes->SetBlob(adapter_luid, reinterpret_cast<const BYTE*>(&id), sizeof(id))));
		const MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
		encoder_list found;
		if (FAILED(query(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &output,
				attributes.Get(), &found.items, &found.count)))
			return {};
		return found.vendors();
	}

	bool matches_card(const DXGI_ADAPTER_DESC& card, const auto& query, const vendors& every, bool on_card, const vendors& listed)
	{
		const auto local = query(card.AdapterLuid);
		return local.empty() ? !on_card && listed == every : on_card && listed == local;
	}
} // namespace

namespace
{
	// Keep the WARP device and real attribute store. Substitute only the card description and the OS enumeration.
	struct card_query
	{
		DXGI_ADAPTER_DESC card{};
		LUID asked{};
		unsigned calls = 0;
	};
	thread_local card_query* probing = nullptr;

	struct adapter_pointer : ptr<IDXGIAdapter>
	{
		adapter_pointer* operator->() { return this; }
		HRESULT GetDesc(DXGI_ADAPTER_DESC* out)
		{
			if (!probing)
				return Get()->GetDesc(out);
			*out = probing->card;
			return S_OK;
		}
	};

	HRESULT STDAPICALLTYPE enumerate_card(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
		IMFAttributes* attributes, IMFActivate***, UINT32* count)
	{
		static constexpr GUID adapter_luid{0x1d39518c, 0xe220, 0x4da8, {0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1}};
		UINT32 bytes = 0;
		check(SUCCEEDED(attributes->GetBlob(adapter_luid, reinterpret_cast<UINT8*>(&probing->asked), sizeof(LUID), &bytes)) && bytes == sizeof(LUID));
		++probing->calls;
		*count = 1;
		return S_OK;
	}

	FARPROC encoder_proc(HMODULE module, LPCSTR name)
	{
		return probing && std::string_view(name) == "MFTEnum2" ? reinterpret_cast<FARPROC>(&enumerate_card) : GetProcAddress(module, name);
	}
} // namespace

// Compile the recorder's selector here in place of its library object. Outside the probe both calls go to Windows.
namespace pbd::clips::Microsoft::WRL
{
	template <class T>
	using ComPtr = std::conditional_t<std::is_same_v<T, IDXGIAdapter>, adapter_pointer, ::Microsoft::WRL::ComPtr<T>>;
} // namespace pbd::clips::Microsoft::WRL

#define GetProcAddress encoder_proc
#include "Emu/PBD/platform/windows/pbd_clip_frames.cpp"
#undef GetProcAddress

PBD_TEST(PbdClipFrames, TwoCardsFromOneMakerDoNotShareAnEncoder)
{
	if (!media_available())
	{
#ifdef GTEST_SKIP
		GTEST_SKIP() << "Media Foundation is unavailable";
#else
		FAIL() << "Media Foundation is required for the adapter query";
#endif
	}
	struct media_session
	{
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const HRESULT started = MFStartup(MF_VERSION, MFSTARTUP_LITE);
		~media_session()
		{
			probing = nullptr;
			if (SUCCEEDED(started))
				MFShutdown();
			if (SUCCEEDED(com))
				CoUninitialize();
		}
	} media;
	check(SUCCEEDED(media.started));
	ptr<ID3D11Device> software;
	check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &software, nullptr, nullptr)));
	for (const LUID id : {LUID{1, 7}, LUID{1, 8}, LUID{2, 8}})
	{
		card_query query;
		query.card.VendorId = 0x1002;
		query.card.AdapterLuid = id;
		probing = &query;
		IMFActivate** items = nullptr;
		UINT32 count = 0;
		bool local = false;
		check(SUCCEEDED(pbd::clips::h264_encoders(software.Get(), &items, &count, local)));
		probing = nullptr;
		check(local && count == 1 && query.calls == 1);
		check(query.asked.HighPart == id.HighPart && query.asked.LowPart == id.LowPart);
	}
}

PBD_TEST(PbdClipFrames, AChangingEncoderCannotKeepTheRecorderInOneRead)
{
	struct changing_encoder
	{
		unsigned changes = 0;
		HRESULT response = S_OK;

		HRESULT GetOutputAvailableType(DWORD, DWORD, IMFMediaType** type)
		{
			*type = nullptr;
			return S_OK;
		}
		HRESULT SetOutputType(DWORD, IMFMediaType*, DWORD)
		{
			++changes;
			return response;
		}
	} encoder;

	bool changed = true;
	const auto read = [&](unsigned changes)
	{
		encoder.changes = 0;
		return pbd::clips::read_video_frame(encoder, changed, [&]
			{
				return encoder.changes < changes ? MF_E_TRANSFORM_STREAM_CHANGE : S_OK;
			});
	};
	check(read(0) == S_OK && !changed && encoder.changes == 0);
	check(read(2) == S_OK && changed && encoder.changes == 2);
	encoder.response = E_INVALIDARG;
	check(read(2) == E_INVALIDARG && encoder.changes == 1);
	encoder.response = S_OK;
	check(read(128) == MF_E_TRANSFORM_STREAM_CHANGE && encoder.changes < 128,
		"format negotiation must give the recorder a chance to stop");
}

PBD_TEST(PbdClipFrames, ANewSequenceStartsItsOwnRecordingAndHistory)
{
	using namespace pbd::clips;
	struct part
	{
		unsigned header;
		void append(const packet_ptr& value) { check(value->bytes.front() == header); }
	};
	buffer recent;
	live_recording<part> recording;
	recording.start();
	std::vector<std::uint8_t> header;
	std::vector<unsigned> opened, finished;
	const auto send = [&](std::uint8_t configuration, bool key)
	{
		video_header(header, {configuration}, recent, recording, 0, [&](auto file) { finished.push_back(file->header); });
		auto value = std::make_shared<packet>();
		value->keyframe = key;
		value->bytes = {configuration};
		recent.push(value);
		recording.append(value, [&](auto)
			{
				opened.push_back(header.front());
				return std::make_unique<part>(part{header.front()});
			}, [](auto) { check(false); });
	};
	send(1, true);
	send(1, false);
	check(finished.empty() && recent.snapshot().size() == 2);
	send(2, false);
	check(finished == std::vector<unsigned>{1} && recent.snapshot().empty() && recording.active());
	send(2, true);
	check(opened == std::vector<unsigned>{1, 2} && recording.stop()->header == 2);
	check(recent.snapshot().back()->bytes == header);
}

PBD_TEST(PbdClipFrames, AFailedPacketCopyUnlocksTheVideoBuffer)
{
	struct output_buffer
	{
		BYTE bytes[2]{17, 29};
		HRESULT result = S_OK;
		unsigned unlocks = 0;

		HRESULT Lock(BYTE** source, DWORD*, DWORD* size)
		{
			*source = bytes;
			*size = 2;
			return result;
		}
		HRESULT Unlock()
		{
			++unlocks;
			return S_OK;
		}
	} buffer;

	std::vector<BYTE> packet;
	const auto copy = [&](const BYTE* source, DWORD size)
	{
		packet.assign(source, source + size);
	};
	buffer.result = E_FAIL;
	check(pbd::clips::copy_video_packet(buffer, copy) == E_FAIL);
	check(packet.empty() && buffer.unlocks == 0);
	buffer.result = S_OK;
	check(pbd::clips::copy_video_packet(buffer, copy) == S_OK);
	check(packet == std::vector<BYTE>{17, 29} && buffer.unlocks == 1);

	bool failed = false;
	try
	{
		pbd::clips::copy_video_packet(buffer, [](const BYTE*, DWORD)
			{
				throw std::bad_alloc{};
			});
	}
	catch (const std::bad_alloc&)
	{
		failed = true;
	}
	check(failed && buffer.unlocks == 2, "the failed copy left the video buffer locked");
}

PBD_TEST(PbdClipFrames, EncoderFramesComeFromAFixedPool)
{
	if (!media_available())
		return media_unavailable();

	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	check(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)), "Media Foundation starts");
	{
		// WARP stands in for the graphics card, so this needs none.
		ptr<ID3D11Device> device;
		ptr<ID3D11DeviceContext> context;
		check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				  nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)),
			"a WARP device");
		ptr<ID3D10Multithread> multithread;
		if (SUCCEEDED(device.As(&multithread)))
			multithread->SetMultithreadProtected(TRUE);
		UINT token = 0;
		ptr<IMFDXGIDeviceManager> manager;
		check(SUCCEEDED(MFCreateDXGIDeviceManager(&token, &manager)) && SUCCEEDED(manager->ResetDevice(device.Get(), token)), "a device manager");
		ptr<IMFMediaType> type;
		check(SUCCEEDED(MFCreateMediaType(&type)) && SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
				  SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12)) &&
				  SUCCEEDED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) &&
				  SUCCEEDED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height)) &&
				  SUCCEEDED(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, 60, 1)) &&
				  SUCCEEDED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1)),
			"the encoder's input type");

		pbd::clips::input_frames frames;
		check(SUCCEEDED(frames.open(manager.Get(), device.Get(), type.Get())), "the frame pool opens");
		constexpr unsigned most = pbd::clips::input_frames::most;
		std::vector<ptr<IMFSample>> held;
		std::set<std::pair<ID3D11Texture2D*, UINT>> textures;
		for (unsigned frame = 0; frame < most; ++frame)
		{
			ptr<IMFSample> sample;
			check(SUCCEEDED(frames.next(sample, picture(frame))) && sample, "the pool grows to what the encoder holds");
			textures.insert(where(sample.Get()));
			held.push_back(std::move(sample));
		}
		check(textures.size() == most, "every frame the encoder holds has its own texture");
		ptr<IMFMediaBuffer> buffer;
		ptr<IMF2DBuffer> planes;
		DWORD current = 0, contiguous = 0;
		check(SUCCEEDED(held[0]->GetBufferByIndex(0, &buffer)) && SUCCEEDED(buffer->GetCurrentLength(&current)) &&
				  SUCCEEDED(buffer.As(&planes)) && SUCCEEDED(planes->GetContiguousLength(&contiguous)),
			"a frame reports its length");
		check(current == contiguous && current >= width * height * 3 / 2, "a frame reports a full NV12 picture to the encoder");

		bool written = false;
		ptr<IMFSample> extra;
		const HRESULT full = frames.next(extra, [&](std::uint8_t*, std::uint8_t*, std::size_t)
			{
				written = true;
				return true;
			});
		check(full == MF_E_SAMPLEALLOCATOR_EMPTY && !extra && !written, "with every frame held, a new one is dropped before any work");

		check(shows(device.Get(), context.Get(), held[0].Get(), 0) && shows(device.Get(), context.Get(), held[most - 1].Get(), most - 1),
			"each frame holds the picture written into it, luma and chroma");

		held.erase(held.begin() + 3);
		ptr<IMFSample> again;
		check(SUCCEEDED(next_soon(frames, again, picture(100))) && again, "a frame the encoder released is free again");
		check(textures.count(where(again.Get())) == 1, "a free frame reuses a pooled texture");
		check(shows(device.Get(), context.Get(), again.Get(), 100), "a reused frame shows the new picture");
		again.Reset();
		held.clear();

		// Ten seconds at 60 frames a second, each released as an encoder would. The pictures were checked above.
		const auto blank = [](std::uint8_t*, std::uint8_t*, std::size_t)
		{
			return true;
		};
		for (unsigned frame = 0; frame < 600; ++frame)
		{
			ptr<IMFSample> sample;
			check(SUCCEEDED(next_soon(frames, sample, blank)) && sample, "a steady stream always finds a free frame");
			textures.insert(where(sample.Get()));
		}
		check(textures.size() == most, "a steady stream creates no new textures");

		ptr<IMFSample> failed;
		const auto refuse = [](std::uint8_t*, std::uint8_t*, std::size_t)
		{
			return false;
		};
		check(next_soon(frames, failed, refuse) == E_FAIL && !failed, "a failed write hands out no frame");
		frames.close();
	}
	MFShutdown();
	if (SUCCEEDED(com))
		CoUninitialize();
}

PBD_TEST(PbdClipFrames, EncoderSitsOnTheRecordersCard)
{
	if (!media_available())
		return media_unavailable();

	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	check(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)), "Media Foundation starts");
	{
		const MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
		encoder_list every;
		check(SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &output,
				  &every.items, &every.count)),
			"every hardware encoder is listed");

		// WARP has no encoder of its own: every hardware encoder is listed instead, as before.
		ptr<ID3D11Device> software;
		check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &software, nullptr, nullptr)),
			"a WARP device");
		encoder_list fallback;
		bool on_card = true;
		check(SUCCEEDED(pbd::clips::h264_encoders(software.Get(), &fallback.items, &fallback.count, on_card)), "a card without an encoder lists encoders");
		check(!on_card && fallback.vendors() == every.vendors(), "a card without an encoder gets every hardware encoder");

		// On a real card, its own encoder is found by the card's identity, and no other card's encoder is listed.
		ptr<ID3D11Device> hardware;
		if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
				D3D11_SDK_VERSION, &hardware, nullptr, nullptr)))
		{
			encoder_list mine;
			check(SUCCEEDED(pbd::clips::h264_encoders(hardware.Get(), &mine.items, &mine.count, on_card)), "a card lists encoders");
			check(matches_card(adapter_of(hardware.Get()), encoders_on, every.vendors(), on_card, mine.vendors()),
				"the list matches this adapter's encoders or falls back to every encoder when it has none");
		}
	}
	MFShutdown();
	if (SUCCEEDED(com))
		CoUninitialize();
}
#endif
