#pragma once

#include <cstdint>
#include <string>

namespace pmp
{
	enum class RepeatMode : int
	{
		All = 0,
		One = 1,
		Off = 2
	};

	enum class MiniHudMode : int
	{
		AutoFade = 0,
		AlwaysOn = 1,
		Hidden = 2
	};

	enum class MiniHudCorner : int
	{
		BottomLeft = 0,
		TopRight = 1
	};

	enum class PauseBehavior : int
	{
		Duck25 = 0,
		Mute = 1,
		KeepFull = 2
	};

	enum class PhoneTheme : int
	{
		KowloonCyber = 0,
		DedSecDark = 1,
		IFruitSlate = 2
	};

	struct PlayerConfig
	{
		int volume = 75;               // 0..100
		bool shuffle = true;
		RepeatMode repeat = RepeatMode::All;
		bool usePhoneMusicApp = true;  // true = Custom Phone App Music, false = Default Game Music
		bool showPausePanel = false;   // Pause Menu kept 100% vanilla per player design
		bool previewWhilePaused = false;// legacy compat synced with PauseBehavior
		bool showPhonePrompt = true;   // legacy INI field
		bool duckDuringCalls = true;   // reduce volume cleanly during incoming/outgoing phone calls
		bool pauseWithGame = true;     // cleanly pause custom music while ESC pause menu is open
		PauseBehavior pauseBehavior = PauseBehavior::Mute;
		PhoneTheme phoneTheme = PhoneTheme::KowloonCyber;
		bool phoneLandscape = false;   // Portrait default, toggleable to Horizontal [R]
		MiniHudMode miniHudMode = MiniHudMode::AlwaysOn;
		MiniHudCorner miniHudCorner = MiniHudCorner::TopRight;
		int duckPercent = 25;          // 0..100
		int toggleKeyVk = 0;           // legacy unused field
		std::string lastFolder = "All";
		std::string wallpaperFile;     // empty = Game / Mod 182 default glass; otherwise filename in plugins/PhoneMusic/Wallpapers
		float overlayScale = 1.0f;
	};

	PlayerConfig LoadConfig(const std::wstring& iniPath);
	bool SaveConfig(const std::wstring& iniPath, const PlayerConfig& cfg);
}
