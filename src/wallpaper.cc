#include "wallpaper.hh"
#include "log.hh"

#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

namespace pmp
{
	namespace
	{
		std::string WideToUtf8Wall(const std::wstring& w)
		{
			if (w.empty()) return {};
			int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
			if (len <= 0) return {};
			std::string out(len, '\0');
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
			return out;
		}

		std::string ToLowerExt(std::string s)
		{
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}

		bool IsSupportedWallpaperExt(const std::string& lowerExt)
		{
			return lowerExt == ".png" || lowerExt == ".jpg" || lowerExt == ".jpeg" || lowerExt == ".bmp";
		}
	}

	std::vector<std::string> ScanWallpaperFiles(const std::wstring& wallpapersDir)
	{
		std::vector<std::string> out;
		std::error_code ec;
		fs::path dir(wallpapersDir);
		if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
			return out;

		for (const auto& entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			const std::string ext = ToLowerExt(WideToUtf8Wall(entry.path().extension().wstring()));
			if (!IsSupportedWallpaperExt(ext)) continue;
			const std::string name = WideToUtf8Wall(entry.path().filename().wstring());
			if (!name.empty())
				out.push_back(name);
		}

		std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
			return ToLowerExt(a) < ToLowerExt(b);
		});
		return out;
	}

	bool DecodeWallpaperRgbaScaled(
		const std::wstring& fullPath,
		uint32_t maxDim,
		std::vector<uint8_t>& outRgba,
		uint32_t& outWidth,
		uint32_t& outHeight)
	{
		outRgba.clear();
		outWidth = 0;
		outHeight = 0;

		const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const bool needUninit = SUCCEEDED(hrCom);

		IWICImagingFactory* factory = nullptr;
		HRESULT hr = CoCreateInstance(
			CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
			__uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory));
		if (FAILED(hr) || !factory)
		{
			if (needUninit) CoUninitialize();
			return false;
		}

		IWICBitmapDecoder* decoder = nullptr;
		hr = factory->CreateDecoderFromFilename(fullPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
		IWICBitmapFrameDecode* frame = nullptr;
		if (SUCCEEDED(hr) && decoder)
			hr = decoder->GetFrame(0, &frame);

		UINT srcW = 0, srcH = 0;
		if (SUCCEEDED(hr) && frame)
			hr = frame->GetSize(&srcW, &srcH);

		if (FAILED(hr) || srcW == 0 || srcH == 0)
		{
			if (frame) frame->Release();
			if (decoder) decoder->Release();
			factory->Release();
			if (needUninit) CoUninitialize();
			return false;
		}

		UINT dstW = srcW;
		UINT dstH = srcH;
		if (maxDim > 0 && (srcW > maxDim || srcH > maxDim))
		{
			if (srcW >= srcH)
			{
				dstW = maxDim;
				dstH = std::max<UINT>(1, static_cast<UINT>((static_cast<uint64_t>(srcH) * maxDim) / srcW));
			}
			else
			{
				dstH = maxDim;
				dstW = std::max<UINT>(1, static_cast<UINT>((static_cast<uint64_t>(srcW) * maxDim) / srcH));
			}
		}

		IWICBitmapSource* source = frame;
		source->AddRef();

		if (dstW != srcW || dstH != srcH)
		{
			IWICBitmapScaler* scaler = nullptr;
			if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler)
			{
				if (SUCCEEDED(scaler->Initialize(source, dstW, dstH, WICBitmapInterpolationModeFant)))
				{
					source->Release();
					source = scaler;
				}
				else
				{
					scaler->Release();
				}
			}
		}

		IWICFormatConverter* conv = nullptr;
		bool ok = false;
		if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv)
		{
			if (SUCCEEDED(conv->Initialize(source, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
			{
				const UINT stride = dstW * 4;
				outRgba.resize(static_cast<size_t>(stride) * dstH);
				if (SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(outRgba.size()), outRgba.data())))
				{
					outWidth = dstW;
					outHeight = dstH;
					ok = true;
				}
				else
				{
					outRgba.clear();
				}
			}
			conv->Release();
		}

		source->Release();
		frame->Release();
		decoder->Release();
		factory->Release();
		if (needUninit) CoUninitialize();

		if (!ok)
			log::Warn("Failed decoding wallpaper image cleanly");
		return ok;
	}
}
