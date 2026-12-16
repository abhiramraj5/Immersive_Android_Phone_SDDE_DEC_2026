#include "config.hh"

#include <Windows.h>
#include <algorithm>
#include <cstdio>

namespace pmp
{
	namespace
	{
		int ClampInt(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
	}

	PlayerConfig LoadConfig(const std::wstring& iniPath)
	{
		PlayerConfig c;
		c.volume = ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"Volume", c.volume, iniPath.c_str()), 0, 100);
		c.shuffle = GetPrivateProfileIntW(L"PhoneMusic", L"Shuffle", c.shuffle ? 1 : 0, iniPath.c_str()) != 0;
		c.repeat = static_cast<RepeatMode>(ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"RepeatMode", static_cast<int>(c.repeat), iniPath.c_str()), 0, 2));
		c.usePhoneMusicApp = GetPrivateProfileIntW(L"PhoneMusic", L"UsePhoneMusicApp", 1, iniPath.c_str()) != 0;
		c.showPausePanel = GetPrivateProfileIntW(L"PhoneMusic", L"ShowPausePanel", 0, iniPath.c_str()) != 0;
		c.previewWhilePaused = GetPrivateProfileIntW(L"PhoneMusic", L"PreviewWhilePaused", 0, iniPath.c_str()) != 0;
		c.pauseBehavior = static_cast<PauseBehavior>(ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"PauseBehavior", 1, iniPath.c_str()), 0, 2));
		c.phoneTheme = static_cast<PhoneTheme>(ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"PhoneTheme", 0, iniPath.c_str()), 0, 2));
		c.phoneLandscape = GetPrivateProfileIntW(L"PhoneMusic", L"PhoneLandscape", 0, iniPath.c_str()) != 0;
		c.showPhonePrompt = GetPrivateProfileIntW(L"PhoneMusic", L"ShowPhonePrompt", 1, iniPath.c_str()) != 0;
		c.duckDuringCalls = GetPrivateProfileIntW(L"PhoneMusic", L"DuckDuringCalls", 1, iniPath.c_str()) != 0;
		c.pauseWithGame = GetPrivateProfileIntW(L"PhoneMusic", L"PauseWithGame", 1, iniPath.c_str()) != 0;
		c.miniHudMode = static_cast<MiniHudMode>(ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"MiniHudMode", static_cast<int>(c.miniHudMode), iniPath.c_str()), 0, 2));
		c.miniHudCorner = static_cast<MiniHudCorner>(ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"MiniHudCorner", static_cast<int>(c.miniHudCorner), iniPath.c_str()), 0, 1));
		c.duckPercent = ClampInt(GetPrivateProfileIntW(L"PhoneMusic", L"DuckPercent", 25, iniPath.c_str()), 0, 100);
		c.toggleKeyVk = GetPrivateProfileIntW(L"PhoneMusic", L"ToggleKeyVK", 0x77, iniPath.c_str());

		wchar_t folderBuf[128]{};
		GetPrivateProfileStringW(L"PhoneMusic", L"LastPlaylist", L"All", folderBuf, 128, iniPath.c_str());
		int needed = WideCharToMultiByte(CP_UTF8, 0, folderBuf, -1, nullptr, 0, nullptr, nullptr);
		if (needed > 1)
		{
			std::string s(needed - 1, '\0');
			WideCharToMultiByte(CP_UTF8, 0, folderBuf, -1, s.data(), needed, nullptr, nullptr);
			c.lastFolder = s;
		}

		wchar_t wallBuf[260]{};
		GetPrivateProfileStringW(L"PhoneMusic", L"Wallpaper", L"", wallBuf, 260, iniPath.c_str());
		int wNeed = WideCharToMultiByte(CP_UTF8, 0, wallBuf, -1, nullptr, 0, nullptr, nullptr);
		if (wNeed > 1)
		{
			std::string ws(wNeed - 1, '\0');
			WideCharToMultiByte(CP_UTF8, 0, wallBuf, -1, ws.data(), wNeed, nullptr, nullptr);
			c.wallpaperFile = ws;
		}
		return c;
	}

	bool SaveConfig(const std::wstring& iniPath, const PlayerConfig& cfg)
	{
		// Rewrite cleanly from scratch so duplicate [PhoneMusic] sections can never accumulate
		char buf[1536]{};
		int len = std::snprintf(buf, sizeof(buf),
			"[PhoneMusic]\r\n"
			"Volume=%d\r\n"
			"Shuffle=%d\r\n"
			"RepeatMode=%d\r\n"
			"UsePhoneMusicApp=%d\r\n"
			"ShowPausePanel=%d\r\n"
			"PreviewWhilePaused=%d\r\n"
			"PauseBehavior=%d\r\n"
			"PhoneTheme=%d\r\n"
			"PhoneLandscape=%d\r\n"
			"ShowPhonePrompt=%d\r\n"
			"DuckDuringCalls=%d\r\n"
			"PauseWithGame=%d\r\n"
			"MiniHudMode=%d\r\n"
			"MiniHudCorner=%d\r\n"
			"DuckPercent=%d\r\n"
			"ToggleKeyVK=%d\r\n"
			"LastPlaylist=%s\r\n"
			"Wallpaper=%s\r\n",
			ClampInt(cfg.volume, 0, 100),
			cfg.shuffle ? 1 : 0,
			static_cast<int>(cfg.repeat),
			cfg.usePhoneMusicApp ? 1 : 0,
			cfg.showPausePanel ? 1 : 0,
			cfg.previewWhilePaused ? 1 : 0,
			static_cast<int>(cfg.pauseBehavior),
			static_cast<int>(cfg.phoneTheme),
			cfg.phoneLandscape ? 1 : 0,
			cfg.showPhonePrompt ? 1 : 0,
			cfg.duckDuringCalls ? 1 : 0,
			cfg.pauseWithGame ? 1 : 0,
			static_cast<int>(cfg.miniHudMode),
			static_cast<int>(cfg.miniHudCorner),
			ClampInt(cfg.duckPercent, 0, 100),
			cfg.toggleKeyVk,
			cfg.lastFolder.empty() ? "All" : cfg.lastFolder.c_str(),
			cfg.wallpaperFile.c_str());
		if (len <= 0 || static_cast<size_t>(len) >= sizeof(buf))
			return false;

		HANDLE hf = CreateFileW(iniPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (hf == INVALID_HANDLE_VALUE)
			return false;
		DWORD written = 0;
		const BOOL ok = WriteFile(hf, buf, static_cast<DWORD>(len), &written, nullptr);
		CloseHandle(hf);
		return ok != FALSE && written == static_cast<DWORD>(len);
	}
}
