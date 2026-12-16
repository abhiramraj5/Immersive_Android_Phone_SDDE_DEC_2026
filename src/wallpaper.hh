#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pmp
{
	// Scans plugins\PhoneMusic\Wallpapers\ for supported image files (.png, .jpg, .jpeg, .bmp)
	std::vector<std::string> ScanWallpaperFiles(const std::wstring& wallpapersDir);

	// Decodes an image via built-in Windows Imaging Component (WIC) into tight RGBA8 pixels,
	// preserving aspect ratio and capping the longest side at maxDim (for laptop VRAM safety).
	bool DecodeWallpaperRgbaScaled(
		const std::wstring& fullPath,
		uint32_t maxDim,
		std::vector<uint8_t>& outRgba,
		uint32_t& outWidth,
		uint32_t& outHeight);
}
