#include "player_state.hh"
#include "log.hh"
#include "wallpaper.hh"

#include <Windows.h>
#include <algorithm>
#include <thread>
#include <unordered_map>

namespace pmp
{
	namespace
	{
		double NowSec()
		{
			return static_cast<double>(GetTickCount64()) / 1000.0;
		}
	}

	bool PlayerController::Init(const std::wstring& rootDir, AudioEngine* audio)
	{
		mRootDir = rootDir;
		mMusicRoot = rootDir + L"\\plugins\\PhoneMusic";
		mWallpapersDir = mMusicRoot + L"\\Wallpapers";
		mIniPath = mMusicRoot + L"\\settings.ini";
		mAudio = audio;

		EnsureDefaultMusicFolders(mMusicRoot);
		{
			std::lock_guard<std::mutex> lk(mMutex);
			mCfg = LoadConfig(mIniPath);
			mCustomPlaylists = LoadCustomPlaylists(mMusicRoot);
			mWallpapers = ScanWallpaperFiles(mWallpapersDir);
			mActivePlaylist = mCfg.lastFolder.empty() ? "All" : mCfg.lastFolder;
			RebuildTabsLocked();
		}
		if (mAudio)
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
		RescanLibrary();
		return true;
	}

	void PlayerController::Shutdown(bool processTerminating)
	{
		if (processTerminating)
		{
			std::unique_lock<std::mutex> lk(mMutex, std::try_to_lock);
			if (lk.owns_lock() && mConfigDirty)
			{
				SaveConfig(mIniPath, mCfg);
				mConfigDirty = false;
			}
			return;
		}
		std::lock_guard<std::mutex> lk(mMutex);
		if (mConfigDirty)
		{
			SaveConfig(mIniPath, mCfg);
			mConfigDirty = false;
		}
	}

	void PlayerController::RebuildTabsLocked()
	{
		mTabs.clear();
		mTabs.push_back({ "All", false });
		mTabs.push_back({ "Liked", true });
		for (const auto& kv : mCustomPlaylists)
		{
			if (kv.first != "Liked")
				mTabs.push_back({ kv.first, true });
		}
		for (const auto& folder : mLib.folderNames)
		{
			if (folder != "All" && folder != "Liked" && mCustomPlaylists.find(folder) == mCustomPlaylists.end())
				mTabs.push_back({ folder, false });
		}
	}

	bool PlayerController::IsCustomPlaylistLocked(const std::string& name) const
	{
		return mCustomPlaylists.find(name) != mCustomPlaylists.end();
	}

	std::vector<size_t> PlayerController::SubsetForPlaylistLocked(const std::string& name) const
	{
		std::vector<size_t> subset;
		if (name == "All")
		{
			subset.reserve(mLib.tracks.size());
			for (size_t i = 0; i < mLib.tracks.size(); ++i)
				subset.push_back(i);
			return subset;
		}
		auto it = mCustomPlaylists.find(name);
		if (it != mCustomPlaylists.end())
		{
			std::unordered_map<std::string, size_t> relToIdx;
			relToIdx.reserve(mLib.tracks.size());
			for (size_t i = 0; i < mLib.tracks.size(); ++i)
				relToIdx[mLib.tracks[i].relPathUtf8] = i;
			for (const auto& rel : it->second)
			{
				auto f = relToIdx.find(rel);
				if (f != relToIdx.end())
					subset.push_back(f->second);
			}
			return subset;
		}
		for (size_t i = 0; i < mLib.tracks.size(); ++i)
		{
			if (mLib.tracks[i].folder == name)
				subset.push_back(i);
		}
		return subset;
	}

	void PlayerController::RescanLibrary()
	{
		if (mScanning.exchange(true)) return;
		std::wstring musicRoot = mMusicRoot;
		std::wstring wallDir = mWallpapersDir;
		std::thread([this, musicRoot, wallDir]() {
			LibraryScanResult scanned = ScanMusicLibrary(musicRoot);
			CustomPlaylistMap custom = LoadCustomPlaylists(musicRoot);
			std::vector<std::string> walls = ScanWallpaperFiles(wallDir);
			std::lock_guard<std::mutex> lk(mMutex);
			mLib = std::move(scanned);
			mCustomPlaylists = std::move(custom);
			mWallpapers = std::move(walls);
			if (!mCfg.wallpaperFile.empty() &&
			    std::find(mWallpapers.begin(), mWallpapers.end(), mCfg.wallpaperFile) == mWallpapers.end())
			{
				mCfg.wallpaperFile.clear();
				mConfigDirty = true;
			}
			RebuildTabsLocked();
			bool foundTab = std::any_of(mTabs.begin(), mTabs.end(), [&](const PlaylistTab& t) { return t.name == mActivePlaylist; });
			if (!foundTab) mActivePlaylist = "All";
			RebuildActiveOrderLocked(GetTickCount());
			mScanning.store(false);
		}).detach();
	}

	void PlayerController::RebuildActiveOrderLocked(uint32_t seedOverride)
	{
		std::vector<size_t> subset = SubsetForPlaylistLocked(mActivePlaylist);
		if (mCfg.shuffle)
			mActiveOrder = BuildShuffledIndices(mLib.tracks, subset, seedOverride ? seedOverride : GetTickCount());
		else
			mActiveOrder = std::move(subset);

		mQueueCursor = 0;
		if (mCurrentGlobalIdx != static_cast<size_t>(-1))
		{
			auto it = std::find(mActiveOrder.begin(), mActiveOrder.end(), mCurrentGlobalIdx);
			if (it != mActiveOrder.end())
				mQueueCursor = static_cast<size_t>(it - mActiveOrder.begin());
		}
	}

	void PlayerController::PlayQueuePositionLocked(size_t pos)
	{
		if (mActiveOrder.empty()) return;
		pos %= mActiveOrder.size();
		mQueueCursor = pos;
		mCurrentGlobalIdx = mActiveOrder[pos];
		mMiniHudWakeTime = NowSec();
		// Switching/picking a song automatically turns ON Phone Music mode cleanly!
		if (!mCfg.usePhoneMusicApp)
		{
			mCfg.usePhoneMusicApp = true;
			mConfigDirty = true;
		}
		RefreshAudioPauseLocked();
		if (mAudio)
			mAudio->PlayTrack(mLib.tracks[mCurrentGlobalIdx]);
	}

	void PlayerController::RefreshAudioPauseLocked()
	{
		if (!mAudio) return;
		const bool blockedByMode = !mCfg.usePhoneMusicApp || mMissionActive || mFrontendActive;
		bool pauseAudio = false;
		bool duckAudio = false;
		float duckScale = 1.0f;

		if (mInCall && mCfg.duckDuringCalls)
		{
			duckAudio = true;
			duckScale = static_cast<float>(mCfg.duckPercent) / 100.0f;
		}
		if (mGamePaused && mCfg.pauseWithGame)
		{
			// Always pause custom phone music cleanly while ESC Pause Menu is open so native game pause behaves normally
			pauseAudio = true;
		}

		mAudio->SetGamePaused(blockedByMode || pauseAudio);
		mAudio->SetDucking(duckAudio, duckScale);
	}

	void PlayerController::Tick()
	{
		if (mAudio && mAudio->ConsumeNaturalFinish())
			NextTrack(true);

		std::lock_guard<std::mutex> lk(mMutex);
		if (mAudio)
		{
			PlaybackSnapshot ps = mAudio->GetSnapshot();
			if (ps.trackChangeCounter != mLastSeenTrackCounter)
			{
				mLastSeenTrackCounter = ps.trackChangeCounter;
				mMiniHudWakeTime = NowSec();
			}
		}
		if (mConfigDirty && (NowSec() - mLastConfigSaveTime) > 1.5)
		{
			SaveConfig(mIniPath, mCfg);
			mConfigDirty = false;
			mLastConfigSaveTime = NowSec();
		}
	}

	void PlayerController::SelectPlaylist(const std::string& name)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mActivePlaylist == name) return;
		mActivePlaylist = name;
		mCfg.lastFolder = name;
		mConfigDirty = true;
		RebuildActiveOrderLocked(GetTickCount());
	}

	void PlayerController::PlayIndexInActivePlaylist(size_t queuePos)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (queuePos < mActiveOrder.size())
			PlayQueuePositionLocked(queuePos);
	}

	void PlayerController::PlayTrackIndex(size_t globalIdx)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return;
		mCurrentGlobalIdx = globalIdx;
		auto it = std::find(mActiveOrder.begin(), mActiveOrder.end(), globalIdx);
		if (it != mActiveOrder.end())
			mQueueCursor = static_cast<size_t>(it - mActiveOrder.begin());
		mMiniHudWakeTime = NowSec();
		if (!mCfg.usePhoneMusicApp) { mCfg.usePhoneMusicApp = true; mConfigDirty = true; }
		RefreshAudioPauseLocked();
		if (mAudio) mAudio->PlayTrack(mLib.tracks[globalIdx]);
	}

	void PlayerController::NextTrack(bool fromAutoAdvance)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mActiveOrder.empty() || !mAudio) return;

		if (fromAutoAdvance && mCfg.repeat == RepeatMode::One && mCurrentGlobalIdx != static_cast<size_t>(-1))
		{
			mMiniHudWakeTime = NowSec();
			mAudio->PlayTrack(mLib.tracks[mCurrentGlobalIdx]);
			return;
		}
		if (fromAutoAdvance && mCfg.repeat == RepeatMode::Off && mQueueCursor + 1 >= mActiveOrder.size())
		{
			mAudio->Stop();
			mCurrentGlobalIdx = static_cast<size_t>(-1);
			return;
		}
		size_t next = (mQueueCursor + 1) % mActiveOrder.size();
		if (mCurrentGlobalIdx == static_cast<size_t>(-1)) next = 0;
		PlayQueuePositionLocked(next);
	}

	void PlayerController::PrevTrack()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mActiveOrder.empty() || !mAudio) return;
		PlaybackSnapshot ps = mAudio->GetSnapshot();
		if (ps.hasTrack && ps.positionSec > 3.5)
		{
			mAudio->SeekSeconds(0.0);
			return;
		}
		size_t prev = (mQueueCursor == 0) ? (mActiveOrder.size() - 1) : (mQueueCursor - 1);
		PlayQueuePositionLocked(prev);
	}

	void PlayerController::TogglePlayPause()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mCfg.usePhoneMusicApp)
		{
			mCfg.usePhoneMusicApp = true;
			mConfigDirty = true;
		}
		if (mAudio)
		{
			PlaybackSnapshot ps = mAudio->GetSnapshot();
			if (!ps.hasTrack && !mActiveOrder.empty())
			{
				PlayQueuePositionLocked(0);
				return;
			}
			mAudio->ToggleUserPaused();
		}
		RefreshAudioPauseLocked();
		mMiniHudWakeTime = NowSec();
	}

	void PlayerController::SetShuffle(bool enabled)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mCfg.shuffle == enabled) return;
		mCfg.shuffle = enabled;
		mConfigDirty = true;
		RebuildActiveOrderLocked(GetTickCount());
	}

	void PlayerController::ReshuffleNow()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.shuffle = true;
		mConfigDirty = true;
		RebuildActiveOrderLocked(GetTickCount() ^ static_cast<uint32_t>(mQueueCursor + 17));
	}

	void PlayerController::CycleRepeat()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		int r = (static_cast<int>(mCfg.repeat) + 1) % 3;
		mCfg.repeat = static_cast<RepeatMode>(r);
		mConfigDirty = true;
	}

	void PlayerController::SetVolume(int pct)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.volume = std::max(0, std::min(100, pct));
		mConfigDirty = true;
		if (mAudio)
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
	}

	void PlayerController::Seek(double sec)
	{
		if (mAudio) mAudio->SeekSeconds(sec);
	}

	bool PlayerController::IsTrackLiked(size_t globalIdx)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return false;
		const auto& liked = mCustomPlaylists["Liked"];
		return std::find(liked.begin(), liked.end(), mLib.tracks[globalIdx].relPathUtf8) != liked.end();
	}

	void PlayerController::ToggleLikeTrack(size_t globalIdx)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return;
		const std::string& rel = mLib.tracks[globalIdx].relPathUtf8;
		auto& liked = mCustomPlaylists["Liked"];
		auto it = std::find(liked.begin(), liked.end(), rel);
		if (it != liked.end())
			liked.erase(it);
		else
			liked.push_back(rel);
		SaveCustomPlaylist(mMusicRoot, "Liked", liked);
		if (mActivePlaylist == "Liked")
			RebuildActiveOrderLocked(GetTickCount());
	}

	bool PlayerController::CreateCustomPlaylist(const std::string& rawName)
	{
		return CreateCustomPlaylistWithTracks(rawName, {});
	}

	bool PlayerController::CreateCustomPlaylistWithTracks(const std::string& rawName, const std::vector<size_t>& globalIndices)
	{
		std::string name = SanitizePlaylistName(rawName);
		if (name.empty()) return false;
		std::lock_guard<std::mutex> lk(mMutex);
		if (mCustomPlaylists.find(name) != mCustomPlaylists.end())
			return false;
		std::vector<std::string> rels;
		for (size_t gi : globalIndices)
		{
			if (gi < mLib.tracks.size())
			{
				const auto& r = mLib.tracks[gi].relPathUtf8;
				if (std::find(rels.begin(), rels.end(), r) == rels.end())
					rels.push_back(r);
			}
		}
		mCustomPlaylists[name] = rels;
		SaveCustomPlaylist(mMusicRoot, name, rels);
		RebuildTabsLocked();
		return true;
	}

	void PlayerController::LikeTracksBatch(const std::vector<size_t>& globalIndices)
	{
		AddTracksBatchToCustomPlaylist("Liked", globalIndices);
	}

	void PlayerController::AddTrackToCustomPlaylist(const std::string& playlistName, size_t globalIdx)
	{
		AddTracksBatchToCustomPlaylist(playlistName, { globalIdx });
	}

	void PlayerController::AddTracksBatchToCustomPlaylist(const std::string& playlistName, const std::vector<size_t>& globalIndices)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		auto it = mCustomPlaylists.find(playlistName);
		if (it == mCustomPlaylists.end()) return;
		bool changed = false;
		for (size_t gi : globalIndices)
		{
			if (gi >= mLib.tracks.size()) continue;
			const std::string& rel = mLib.tracks[gi].relPathUtf8;
			if (std::find(it->second.begin(), it->second.end(), rel) == it->second.end())
			{
				it->second.push_back(rel);
				changed = true;
			}
		}
		if (changed)
		{
			SaveCustomPlaylist(mMusicRoot, playlistName, it->second);
			if (mActivePlaylist == playlistName)
				RebuildActiveOrderLocked(GetTickCount());
		}
	}

	void PlayerController::RemoveTrackFromCustomPlaylist(const std::string& playlistName, size_t globalIdx)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return;
		auto it = mCustomPlaylists.find(playlistName);
		if (it == mCustomPlaylists.end()) return;
		const std::string& rel = mLib.tracks[globalIdx].relPathUtf8;
		auto& vec = it->second;
		vec.erase(std::remove(vec.begin(), vec.end(), rel), vec.end());
		SaveCustomPlaylist(mMusicRoot, playlistName, vec);
		if (mActivePlaylist == playlistName)
			RebuildActiveOrderLocked(GetTickCount());
	}

	void PlayerController::MoveQueuePosition(size_t queuePos, int delta)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mActiveOrder.size() < 2 || queuePos >= mActiveOrder.size()) return;
		if ((delta < 0 && queuePos == 0) || (delta > 0 && queuePos + 1 >= mActiveOrder.size())) return;

		size_t targetPos = (delta < 0) ? (queuePos - 1) : (queuePos + 1);
		std::swap(mActiveOrder[queuePos], mActiveOrder[targetPos]);

		if (mCurrentGlobalIdx != static_cast<size_t>(-1))
		{
			auto curIt = std::find(mActiveOrder.begin(), mActiveOrder.end(), mCurrentGlobalIdx);
			if (curIt != mActiveOrder.end())
				mQueueCursor = static_cast<size_t>(curIt - mActiveOrder.begin());
		}

		// Persist order if editing a custom playlist cleanly!
		if (IsCustomPlaylistLocked(mActivePlaylist) && !mCfg.shuffle)
		{
			std::vector<std::string> rels;
			rels.reserve(mActiveOrder.size());
			for (size_t gi : mActiveOrder)
				rels.push_back(mLib.tracks[gi].relPathUtf8);
			mCustomPlaylists[mActivePlaylist] = rels;
			SaveCustomPlaylist(mMusicRoot, mActivePlaylist, rels);
		}
	}

	void PlayerController::QueuePlayNext(size_t globalIdx)
	{
		QueuePlayNextBatch({ globalIdx });
	}

	void PlayerController::QueuePlayNextBatch(const std::vector<size_t>& globalIndices)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		std::vector<size_t> batch;
		for (size_t gi : globalIndices)
		{
			if (gi < mLib.tracks.size() && gi != mCurrentGlobalIdx &&
			    std::find(batch.begin(), batch.end(), gi) == batch.end())
			{
				batch.push_back(gi);
			}
		}
		if (batch.empty()) return;

		if (mActiveOrder.empty() || mCurrentGlobalIdx == static_cast<size_t>(-1))
		{
			for (size_t gi : batch)
			{
				auto ex = std::find(mActiveOrder.begin(), mActiveOrder.end(), gi);
				if (ex != mActiveOrder.end()) mActiveOrder.erase(ex);
			}
			mActiveOrder.insert(mActiveOrder.begin(), batch.begin(), batch.end());
			PlayQueuePositionLocked(0);
			return;
		}

		for (size_t gi : batch)
		{
			auto ex = std::find(mActiveOrder.begin(), mActiveOrder.end(), gi);
			if (ex != mActiveOrder.end()) mActiveOrder.erase(ex);
		}
		auto curIt = std::find(mActiveOrder.begin(), mActiveOrder.end(), mCurrentGlobalIdx);
		size_t curPos = (curIt != mActiveOrder.end()) ? static_cast<size_t>(curIt - mActiveOrder.begin()) : 0;
		mActiveOrder.insert(mActiveOrder.begin() + static_cast<std::ptrdiff_t>(curPos + 1), batch.begin(), batch.end());
		mQueueCursor = curPos;
	}

	void PlayerController::ToggleMenu()
	{
		SetMenuOpen(!mMenuOpen.load(std::memory_order_acquire));
	}

	void PlayerController::SetMenuOpen(bool open)
	{
		mMenuOpen.store(open, std::memory_order_release);
		if (open)
		{
			std::lock_guard<std::mutex> lk(mMutex);
			mMiniHudWakeTime = NowSec();
		}
	}

	void PlayerController::SetPhoneState(bool phoneRootOpen, bool inCall)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneOpen = phoneRootOpen;
		if (mInCall != inCall)
		{
			mInCall = inCall;
			RefreshAudioPauseLocked();
		}
	}

	void PlayerController::SetAndroidTelemetry(bool smartphoneActive, bool inNativeSubApp, float phoneX, float phoneY, float phoneScale, int districtCode, int heatLevel, bool biosAlert, bool socialAlert, bool cameraAvail, const std::string& clockText, bool biosAvail, bool socialAvail)
	{
		const bool activeNow = smartphoneActive && !inNativeSubApp;
		mAndroidOsActive.store(activeNow, std::memory_order_release);
		if (!activeNow)
			mPointerMode.store(false, std::memory_order_release);

		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.smartphoneVisible = smartphoneActive;
		mPhoneHud.androidOsActive = activeNow;
		mPhoneHud.inNativeSubApp = inNativeSubApp;
		mPhoneHud.isLandscape = mCfg.phoneLandscape;
		mPhoneHud.pointerMode = mPointerMode.load(std::memory_order_acquire);
		mPhoneHud.phoneX = phoneX;
		mPhoneHud.phoneY = phoneY;
		mPhoneHud.phoneScale = phoneScale;
		if (districtCode > 0) mPhoneHud.districtCode = districtCode;
		mPhoneHud.heatLevel = heatLevel;
		mPhoneHud.biosAlert = biosAlert;
		mPhoneHud.socialAlert = socialAlert;
		mPhoneHud.biosAvailable = biosAvail;
		mPhoneHud.socialHubAvailable = socialAvail;
		mPhoneHud.cameraAvailable = cameraAvail;
		if (!clockText.empty()) mPhoneHud.clockText = clockText;
		if (!smartphoneActive)
		{
			mPhoneHud.screen = AndroidScreen::Home;
			mAndroidScreen.store(0, std::memory_order_release);
			mPhoneAppOpen.store(false, std::memory_order_release);
			mDockDrawerOpen.store(false, std::memory_order_release);
			mWantsBackToMenu.store(false, std::memory_order_release);
			mCapturePhoto.store(false, std::memory_order_release);
			mPhoneHud.phoneAppOpen = false;
			mPhoneHud.dockDrawerOpen = false;
		}
	}

	void PlayerController::SetPhoneNotice(const std::string& msg, double durationSec)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.phoneNoticeText = msg;
		mPhoneHud.phoneNoticeUntilSec = NowSec() + std::max(0.5, durationSec);
	}

	void PlayerController::RequestCapturePhoto()
	{
		mCapturePhoto.store(true, std::memory_order_release);
	}

	bool PlayerController::ConsumeCapturePhoto()
	{
		return mCapturePhoto.exchange(false, std::memory_order_acq_rel);
	}

	void PlayerController::NotifyPhotoCaptured(const std::string& fileNameUtf8)
	{
		RequestClickSfx();
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.shutterFlashUntilSec = NowSec() + 0.16;
		mPhoneHud.phoneNoticeText = "Saved: " + fileNameUtf8;
		mPhoneHud.phoneNoticeUntilSec = NowSec() + 4.5;
	}

	void PlayerController::SetAndroidScreen(AndroidScreen scr)
	{
		mAndroidScreen.store(static_cast<int>(scr), std::memory_order_release);
		mPhoneAppOpen.store(scr != AndroidScreen::Home, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.screen = scr;
		mPhoneHud.phoneAppOpen = (scr != AndroidScreen::Home);
		mMiniHudWakeTime = NowSec();
	}

	AndroidScreen PlayerController::GetAndroidScreen() const
	{
		return static_cast<AndroidScreen>(mAndroidScreen.load(std::memory_order_acquire));
	}

	void PlayerController::TogglePhoneLandscape()
	{
		SetPhoneLandscape(false);
	}

	void PlayerController::SetPhoneLandscape(bool)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.phoneLandscape = false;
		mPhoneHud.isLandscape = false;
	}

	void PlayerController::SetPointerMode(bool enabled)
	{
		mPointerMode.store(enabled, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.pointerMode = enabled;
	}

	void PlayerController::TogglePointerMode()
	{
		SetPointerMode(!mPointerMode.load(std::memory_order_acquire));
	}

	void PlayerController::RequestPhoneAction(PhoneActionRequest req)
	{
		mPhoneAction.store(static_cast<int>(req), std::memory_order_release);
	}

	PhoneActionRequest PlayerController::ConsumePhoneAction()
	{
		return static_cast<PhoneActionRequest>(mPhoneAction.exchange(0, std::memory_order_acq_rel));
	}

	void PlayerController::RequestClickSfx()
	{
		mClickSfx.store(true, std::memory_order_release);
	}

	bool PlayerController::ConsumeClickSfx()
	{
		return mClickSfx.exchange(false, std::memory_order_acq_rel);
	}

	void PlayerController::SetPhoneTheme(PhoneTheme theme)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.phoneTheme = theme;
		mConfigDirty = true;
	}

	void PlayerController::SetPauseBehavior(PauseBehavior mode)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.pauseBehavior = mode;
		mCfg.previewWhilePaused = (mode != PauseBehavior::Mute);
		mConfigDirty = true;
		RefreshAudioPauseLocked();
	}

	void PlayerController::SetPhoneVisualState(bool smartphoneVisible, bool rootMenuVisible, float phoneX, float phoneY, float phoneScale, int musicSlotIndex, int selectedMenuIndex, int menuItemCount)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.smartphoneVisible = smartphoneVisible;
		mPhoneHud.rootMenuVisible = rootMenuVisible;
		mPhoneHud.phoneX = phoneX;
		mPhoneHud.phoneY = phoneY;
		mPhoneHud.phoneScale = phoneScale;
		mPhoneHud.musicSlotIndex = musicSlotIndex;
		mPhoneHud.selectedMenuIndex = selectedMenuIndex;
		mPhoneHud.menuItemCount = menuItemCount;
		mPhoneHud.phoneAppOpen = mPhoneAppOpen.load(std::memory_order_acquire);
		mPhoneHud.dockDrawerOpen = mDockDrawerOpen.load(std::memory_order_acquire);
		if (!smartphoneVisible)
		{
			mPhoneAppOpen.store(false, std::memory_order_release);
			mDockDrawerOpen.store(false, std::memory_order_release);
			mWantsBackToMenu.store(false, std::memory_order_release);
			mPhoneHud.phoneAppOpen = false;
			mPhoneHud.dockDrawerOpen = false;
		}
	}

	void PlayerController::SetPhoneAppOpen(bool open)
	{
		mPhoneAppOpen.store(open, std::memory_order_release);
		if (!open)
			mDockDrawerOpen.store(false, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.phoneAppOpen = open;
		if (!open)
			mPhoneHud.dockDrawerOpen = false;
		else
			mMiniHudWakeTime = NowSec();
	}

	void PlayerController::RequestClosePhoneApp()
	{
		mWantsBackToMenu.store(true, std::memory_order_release);
	}

	bool PlayerController::ConsumeWantsBackToMenu()
	{
		return mWantsBackToMenu.exchange(false, std::memory_order_acq_rel);
	}

	void PlayerController::ToggleDockDrawer()
	{
		SetDockDrawerOpen(!mDockDrawerOpen.load(std::memory_order_acquire));
	}

	void PlayerController::SetDockDrawerOpen(bool open)
	{
		mDockDrawerOpen.store(open, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		mPhoneHud.dockDrawerOpen = open;
	}

	void PlayerController::SetGamePaused(bool paused)
	{
		if (!paused)
			mMenuOpen.store(false, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		mGamePaused = paused;
		RefreshAudioPauseLocked();
	}

	void PlayerController::SetMissionActive(bool active)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mMissionActive == active)
			return;
		mMissionActive = active;
		RefreshAudioPauseLocked();
	}

	void PlayerController::SetFrontendMenuActive(bool active)
	{
		mFrontendFlag.store(active, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		if (mFrontendActive == active)
			return;
		mFrontendActive = active;
		RefreshAudioPauseLocked();
	}

	void PlayerController::SetMusicSourcePhoneApp(bool usePhoneApp)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.usePhoneMusicApp = usePhoneApp;
		mConfigDirty = true;
		if (usePhoneApp && mAudio)
		{
			PlaybackSnapshot ps = mAudio->GetSnapshot();
			if (!ps.hasTrack && !mActiveOrder.empty())
				PlayQueuePositionLocked(0);
			else
				mAudio->SetUserPaused(false);
		}
		RefreshAudioPauseLocked();
	}

	void PlayerController::SetPreviewWhilePaused(bool enable)
	{
		SetPauseBehavior(enable ? PauseBehavior::KeepFull : PauseBehavior::Duck25);
	}

	void PlayerController::SetShowPausePanel(bool show)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.showPausePanel = show;
		mConfigDirty = true;
	}

	void PlayerController::SetMiniHudMode(MiniHudMode mode)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.miniHudMode = mode;
		mConfigDirty = true;
		mMiniHudWakeTime = NowSec();
	}

	void PlayerController::SetMiniHudCorner(MiniHudCorner corner)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.miniHudCorner = corner;
		mConfigDirty = true;
	}

	void PlayerController::SetShowPhonePrompt(bool show)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.showPhonePrompt = show;
		mConfigDirty = true;
	}

	void PlayerController::SetWallpaper(const std::string& filenameUtf8)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.wallpaperFile = filenameUtf8;
		mConfigDirty = true;
		mPhoneHud.phoneNoticeText = filenameUtf8.empty() ? "Wallpaper: Default / Mod 182" : ("Wallpaper: " + filenameUtf8);
		mPhoneHud.phoneNoticeUntilSec = NowSec() + 2.5;
	}

	void PlayerController::CycleWallpaper(int delta)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mWallpapers = ScanWallpaperFiles(mWallpapersDir);
		if (mWallpapers.empty())
		{
			mCfg.wallpaperFile.clear();
			mPhoneHud.phoneNoticeText = "No files in plugins\\PhoneMusic\\Wallpapers\\";
			mPhoneHud.phoneNoticeUntilSec = NowSec() + 3.0;
			return;
		}
		// Sequence: "" (Default / Mod 182), walls[0], ..., walls[n-1]
		const int total = static_cast<int>(mWallpapers.size()) + 1;
		int idx = 0;
		if (!mCfg.wallpaperFile.empty())
		{
			auto it = std::find(mWallpapers.begin(), mWallpapers.end(), mCfg.wallpaperFile);
			if (it != mWallpapers.end())
				idx = 1 + static_cast<int>(it - mWallpapers.begin());
		}
		const int step = (delta >= 0) ? 1 : -1;
		idx = ((idx + step) % total + total) % total;
		mCfg.wallpaperFile = (idx == 0) ? std::string() : mWallpapers[static_cast<size_t>(idx - 1)];
		mConfigDirty = true;
		mPhoneHud.phoneNoticeText = mCfg.wallpaperFile.empty() ? "Wallpaper: Default / Mod 182" : ("Wallpaper: " + mCfg.wallpaperFile);
		mPhoneHud.phoneNoticeUntilSec = NowSec() + 2.5;
	}

	PlayerController::UiSnapshot PlayerController::GetUiSnapshot()
	{
		UiSnapshot s;
		std::lock_guard<std::mutex> lk(mMutex);
		s.scanning = mScanning.load();
		s.menuOpen = mMenuOpen.load();
		s.phoneOpen = mPhoneOpen;
		s.inCall = mInCall;
		s.gamePaused = mGamePaused;
		s.missionActive = mMissionActive;
		s.frontendActive = mFrontendActive;
		s.phoneHud = mPhoneHud;
		s.phoneHud.isLandscape = false;
		s.phoneHud.screen = static_cast<AndroidScreen>(mAndroidScreen.load(std::memory_order_acquire));
		s.phoneHud.androidOsActive = mAndroidOsActive.load(std::memory_order_acquire);
		s.phoneHud.pointerMode = mPointerMode.load(std::memory_order_acquire);
		s.phoneHud.phoneAppOpen = mPhoneAppOpen.load(std::memory_order_acquire);
		s.phoneHud.dockDrawerOpen = mDockDrawerOpen.load(std::memory_order_acquire);
		if (NowSec() > s.phoneHud.phoneNoticeUntilSec)
			s.phoneHud.phoneNoticeText.clear();
		s.config = mCfg;
		s.tabs = mTabs;
		for (const auto& kv : mCustomPlaylists)
			s.customPlaylistNames.push_back(kv.first);
		s.activePlaylist = mActivePlaylist;
		s.activeIsCustom = IsCustomPlaylistLocked(mActivePlaylist);
		s.activeTrackIndices = mActiveOrder;
		s.tracks = mLib.tracks;
		const auto& liked = mCustomPlaylists["Liked"];
		s.likedRelPaths.insert(liked.begin(), liked.end());
		s.currentGlobalIndex = mCurrentGlobalIdx;
		s.queueCursor = mQueueCursor;
		s.playback = mAudio ? mAudio->GetSnapshot() : PlaybackSnapshot{};
		s.musicFolderPath = mMusicRoot;
		s.wallpapersDir = mWallpapersDir;
		s.wallpapers = mWallpapers;
		s.miniHudWakeTimeSec = mMiniHudWakeTime;
		return s;
	}
}
