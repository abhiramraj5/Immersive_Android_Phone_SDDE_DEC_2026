#pragma once

#include "audio.hh"
#include "config.hh"
#include "library.hh"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace pmp
{
	struct PlaylistTab
	{
		std::string name;
		bool isCustom = false; // true for "Liked" and user-created in-game playlists
	};

	enum class AndroidScreen : int
	{
		Home = 0,
		Music = 1,
		Settings = 2,
		Camera = 3
	};

	enum class PhoneActionRequest : int
	{
		None = 0,
		Contacts = 1,
		Messages = 2,
		Reports = 3,
		Camera = 5,
		ClosePhone = 10
	};

	struct PhoneHudVisualState
	{
		bool smartphoneVisible = false;
		bool androidOsActive = false;
		bool inNativeSubApp = false;
		bool rootMenuVisible = false;
		bool phoneAppOpen = false;
		bool dockDrawerOpen = false;
		bool pointerMode = false;
		bool isLandscape = false;
		AndroidScreen screen = AndroidScreen::Home;
		float phoneX = 1594.0f;
		float phoneY = 578.4f;
		float phoneScale = 1.10f;
		int heatLevel = 0;
		int districtCode = 0; // 0=HK Island, 1=North Point, 2=Central, 3=Aberdeen, 4=Kennedy Town
		bool biosAlert = false;
		bool socialAlert = false;
		bool biosAvailable = true;
		bool socialHubAvailable = true;
		bool cameraAvailable = false;
		std::string clockText;
		std::string phoneNoticeText;
		double phoneNoticeUntilSec = 0.0;
		double shutterFlashUntilSec = 0.0;
		int musicSlotIndex = -1;
		int selectedMenuIndex = -1;
		int menuItemCount = 0;
	};

	class PlayerController
	{
	public:
		bool Init(const std::wstring& rootDir, AudioEngine* audio);
		void Shutdown(bool processTerminating = false);

		void RescanLibrary();
		void Tick();

		// Playlist selection & playback controls
		void SelectPlaylist(const std::string& name);
		void PlayIndexInActivePlaylist(size_t queuePos);
		void PlayTrackIndex(size_t globalTrackIdx);
		void NextTrack(bool fromAutoAdvance = false);
		void PrevTrack();
		void TogglePlayPause();
		void SetShuffle(bool enabled);
		void ReshuffleNow();
		void CycleRepeat();
		void SetVolume(int pct0to100);
		void Seek(double sec);

		// Liked, Custom Playlists, Multi-Select Batch Actions, Play Next & Reorder controls
		bool IsTrackLiked(size_t globalTrackIdx);
		void ToggleLikeTrack(size_t globalTrackIdx);
		void LikeTracksBatch(const std::vector<size_t>& globalIndices);
		bool CreateCustomPlaylist(const std::string& rawName);
		bool CreateCustomPlaylistWithTracks(const std::string& rawName, const std::vector<size_t>& globalIndices);
		void AddTrackToCustomPlaylist(const std::string& playlistName, size_t globalTrackIdx);
		void AddTracksBatchToCustomPlaylist(const std::string& playlistName, const std::vector<size_t>& globalIndices);
		void RemoveTrackFromCustomPlaylist(const std::string& playlistName, size_t globalTrackIdx);
		void MoveQueuePosition(size_t queuePos, int delta); // delta = -1 (Up) or +1 (Down)
		void QueuePlayNext(size_t globalTrackIdx);
		void QueuePlayNextBatch(const std::vector<size_t>& globalIndices);

		struct UiSnapshot
		{
			bool scanning = false;
			bool menuOpen = false;
			bool phoneOpen = false;
			bool inCall = false;
			bool gamePaused = false;
			bool missionActive = false;
			bool frontendActive = false;
			PhoneHudVisualState phoneHud;
			PlayerConfig config;
			std::vector<PlaylistTab> tabs;
			std::vector<std::string> customPlaylistNames; // excludes "All"
			std::string activePlaylist;
			bool activeIsCustom = false;
			std::vector<size_t> activeTrackIndices;
			std::vector<TrackInfo> tracks;
			std::set<std::string> likedRelPaths;
			size_t currentGlobalIndex = static_cast<size_t>(-1);
			size_t queueCursor = 0;
			PlaybackSnapshot playback;
			std::wstring musicFolderPath;
			std::wstring wallpapersDir;
			std::vector<std::string> wallpapers;
			double miniHudWakeTimeSec = -100.0;
		};

		UiSnapshot GetUiSnapshot();
		void ToggleMenu();
		void SetMenuOpen(bool open);
		bool IsMenuOpen() const { return mMenuOpen.load(std::memory_order_acquire); }

		void SetPhoneState(bool phoneRootOpen, bool inCall);
		void SetPhoneVisualState(bool smartphoneVisible, bool rootMenuVisible, float phoneX, float phoneY, float phoneScale, int musicSlotIndex, int selectedMenuIndex, int menuItemCount);
		void SetAndroidTelemetry(bool smartphoneActive, bool inNativeSubApp, float phoneX, float phoneY, float phoneScale, int districtCode, int heatLevel, bool biosAlert, bool socialAlert, bool cameraAvail, const std::string& clockText, bool biosAvail = true, bool socialAvail = true);
		void SetPhoneNotice(const std::string& msg, double durationSec = 4.0);
		void RequestCapturePhoto();
		bool ConsumeCapturePhoto();
		void NotifyPhotoCaptured(const std::string& fileNameUtf8);
		bool IsAndroidOsActive() const { return mAndroidOsActive.load(std::memory_order_acquire); }
		void SetAndroidScreen(AndroidScreen scr);
		AndroidScreen GetAndroidScreen() const;
		void TogglePhoneLandscape();
		void SetPhoneLandscape(bool landscape);
		bool IsPointerMode() const { return mPointerMode.load(std::memory_order_acquire); }
		void SetPointerMode(bool enabled);
		void TogglePointerMode();
		void RequestPhoneAction(PhoneActionRequest req);
		PhoneActionRequest ConsumePhoneAction();
		void RequestClickSfx();
		bool ConsumeClickSfx();
		void SetPhoneTheme(PhoneTheme theme);
		void SetPauseBehavior(PauseBehavior mode);

		void SetPhoneAppOpen(bool open);
		bool IsPhoneAppOpen() const { return mPhoneAppOpen.load(std::memory_order_acquire); }
		void RequestClosePhoneApp();
		bool ConsumeWantsBackToMenu();
		void ToggleDockDrawer();
		void SetDockDrawerOpen(bool open);
		bool IsDockDrawerOpen() const { return mDockDrawerOpen.load(std::memory_order_acquire); }
		void SetGamePaused(bool paused);
		void SetMissionActive(bool active);
		void SetFrontendMenuActive(bool active);
		bool IsFrontendMenuActive() const { return mFrontendFlag.load(std::memory_order_acquire); }
		void SetMusicSourcePhoneApp(bool usePhoneApp); // true = Phone App Music, false = Default Game Music
		void SetPreviewWhilePaused(bool enable);
		void SetShowPausePanel(bool show);
		void SetMiniHudMode(MiniHudMode mode);
		void SetMiniHudCorner(MiniHudCorner corner);
		void SetShowPhonePrompt(bool show);
		void SetWallpaper(const std::string& filenameUtf8);
		void CycleWallpaper(int delta);

	private:
		void RebuildTabsLocked();
		void RebuildActiveOrderLocked(uint32_t seedOverride = 0);
		void PlayQueuePositionLocked(size_t pos);
		void RefreshAudioPauseLocked();
		bool IsCustomPlaylistLocked(const std::string& name) const;
		std::vector<size_t> SubsetForPlaylistLocked(const std::string& name) const;

		std::wstring mRootDir;
		std::wstring mIniPath;
		std::wstring mMusicRoot;
		std::wstring mWallpapersDir;
		AudioEngine* mAudio = nullptr;

		std::mutex mMutex;
		PlayerConfig mCfg;
		LibraryScanResult mLib;
		CustomPlaylistMap mCustomPlaylists;
		std::vector<std::string> mWallpapers;
		std::vector<PlaylistTab> mTabs;
		std::string mActivePlaylist = "All";
		std::vector<size_t> mActiveOrder;
		size_t mQueueCursor = 0;
		size_t mCurrentGlobalIdx = static_cast<size_t>(-1);

		std::atomic<bool> mScanning{ false };
		std::atomic<bool> mMenuOpen{ false };
		std::atomic<bool> mAndroidOsActive{ false };
		std::atomic<int> mAndroidScreen{ 0 };
		std::atomic<bool> mPointerMode{ false };
		std::atomic<int> mPhoneAction{ 0 };
		std::atomic<bool> mClickSfx{ false };
		std::atomic<bool> mPhoneAppOpen{ false };
		std::atomic<bool> mDockDrawerOpen{ false };
		std::atomic<bool> mWantsBackToMenu{ false };
		std::atomic<bool> mCapturePhoto{ false };
		PhoneHudVisualState mPhoneHud{};
		bool mPhoneOpen = false;
		bool mInCall = false;
		bool mGamePaused = false;
		bool mMissionActive = false;
		bool mFrontendActive = true; // default blocked until live gameplay Hud confirms
		std::atomic<bool> mFrontendFlag{ true };
		bool mConfigDirty = false;
		double mLastConfigSaveTime = 0.0;
		double mMiniHudWakeTime = -100.0;
		uint64_t mLastSeenTrackCounter = 0;
	};
}
