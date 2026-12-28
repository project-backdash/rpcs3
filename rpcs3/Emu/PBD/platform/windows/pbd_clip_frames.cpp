#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_clip_frames.h"

namespace pbd::clips
{
	HRESULT h264_encoders(ID3D11Device* device, IMFActivate*** list, UINT32* count, bool& on_card)
	{
		*list = nullptr;
		*count = 0;
		on_card = false;
		const MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
		constexpr UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
		// Looked up at run time: the headers declare MFTEnum2 and MFT_ENUM_ADAPTER_LUID only for Windows 10 1607 and later.
		using enum_for_card = HRESULT(STDAPICALLTYPE*)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
			IMFAttributes*, IMFActivate***, UINT32*);
		static constexpr GUID adapter_luid{0x1d39518c, 0xe220, 0x4da8, {0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1}};
		const HMODULE platform = GetModuleHandleW(L"mfplat.dll");
		const auto for_card = platform ? reinterpret_cast<enum_for_card>(GetProcAddress(platform, "MFTEnum2")) : nullptr;
		Microsoft::WRL::ComPtr<IDXGIDevice> graphics;
		Microsoft::WRL::ComPtr<IDXGIAdapter> card;
		Microsoft::WRL::ComPtr<IMFAttributes> attributes;
		DXGI_ADAPTER_DESC desc{};
		if (for_card && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&graphics))) && SUCCEEDED(graphics->GetAdapter(&card)) &&
			SUCCEEDED(card->GetDesc(&desc)) && SUCCEEDED(MFCreateAttributes(&attributes, 1)) &&
			SUCCEEDED(attributes->SetBlob(adapter_luid, reinterpret_cast<const UINT8*>(&desc.AdapterLuid), sizeof(desc.AdapterLuid))) &&
			SUCCEEDED(for_card(MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &output, attributes.Get(), list, count)))
		{
			if (*count)
			{
				on_card = true;
				return S_OK;
			}
			CoTaskMemFree(*list);
			*list = nullptr;
		}
		return MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &output, list, count);
	}

	HRESULT input_frames::open(IMFDXGIDeviceManager* manager, ID3D11Device* device, IMFMediaType* type)
	{
		close();
		UINT32 width = 0;
		HRESULT result = MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &m_height);
		ptr<IMFAttributes> textures;
		if (SUCCEEDED(result))
			result = MFCreateAttributes(&textures, 2);
		if (SUCCEEDED(result))
			result = textures->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_RENDER_TARGET);
		if (SUCCEEDED(result))
			result = textures->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT);
		if (SUCCEEDED(result))
			result = MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&m_pool));
		if (SUCCEEDED(result))
			result = m_pool->SetDirectXManager(manager);
		if (SUCCEEDED(result))
			result = m_pool->InitializeSampleAllocatorEx(4, most, textures.Get(), type);
		D3D11_TEXTURE2D_DESC upload{};
		upload.Width = width;
		upload.Height = m_height;
		upload.MipLevels = 1;
		upload.ArraySize = 1;
		upload.Format = DXGI_FORMAT_NV12;
		upload.SampleDesc.Count = 1;
		upload.Usage = D3D11_USAGE_STAGING;
		upload.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		for (auto& texture : m_uploads)
		{
			if (SUCCEEDED(result))
				result = device->CreateTexture2D(&upload, nullptr, &texture);
		}
		if (FAILED(result))
		{
			close();
			return result;
		}
		device->GetImmediateContext(&m_context);
		return S_OK;
	}

	void input_frames::close()
	{
		if (m_pool)
			m_pool->UninitializeSampleAllocator();
		m_pool.Reset();
		m_context.Reset();
		for (auto& texture : m_uploads)
			texture.Reset();
		m_upload = 0;
	}
} // namespace pbd::clips
#endif
