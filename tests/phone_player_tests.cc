#include <Windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "CHECK FAILED at line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#include "../src/audio.hh"
#include "../src/config.hh"
#include "../src/library.hh"
#include "../src/player_state.hh"
#include "../src/scan.hh"
#include "../src/wallpaper.hh"

namespace fs = std::filesystem;

namespace
{
	constexpr char kSigCreateAndPlayEvent[] =
		"40 53 48 83 EC 30 80 B9 28 01 00 00 00 49 8B D8 74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB";
	constexpr char kSigCreateAndPlayEventInterior[] =
		"74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB";

	void WriteMinimalBmp(const fs::path& p, uint32_t w = 4, uint32_t h = 4)
	{
		std::ofstream out(p, std::ios::binary);
		const uint32_t rowSize = w * 3;
		const uint32_t dataSize = rowSize * h;
		const uint32_t fileSize = 54 + dataSize;
		uint8_t hdr[54]{};
		hdr[0] = 'B'; hdr[1] = 'M';
		std::memcpy(hdr + 2, &fileSize, 4);
		uint32_t pixOff = 54; std::memcpy(hdr + 10, &pixOff, 4);
		uint32_t dibSz = 40; std::memcpy(hdr + 14, &dibSz, 4);
		std::memcpy(hdr + 18, &w, 4);
		std::memcpy(hdr + 22, &h, 4);
		uint16_t planes = 1, bpp = 24;
		std::memcpy(hdr + 26, &planes, 2);
		std::memcpy(hdr + 28, &bpp, 2);
		std::memcpy(hdr + 34, &dataSize, 4);
		out.write(reinterpret_cast<const char*>(hdr), 54);
		std::vector<uint8_t> pix(dataSize, 0xA0);
		out.write(reinterpret_cast<const char*>(pix.data()), static_cast<std::streamsize>(pix.size()));
	}

	void WriteMinimalWav(const fs::path& p, uint32_t sampleRate = 44100, uint32_t numSamples = 44100)
	{
		std::ofstream out(p, std::ios::binary);
		uint32_t dataSize = numSamples * 2 * 2;
		uint32_t chunkSize = 36 + dataSize;
		uint16_t audioFmt = 1, ch = 2, blockAlign = 4, bps = 16;
		uint32_t fmtLen = 16, byteRate = sampleRate * 4;
		out.write("RIFF", 4);
		out.write(reinterpret_cast<const char*>(&chunkSize), 4);
		out.write("WAVE", 4);
		out.write("fmt ", 4);
		out.write(reinterpret_cast<const char*>(&fmtLen), 4);
		out.write(reinterpret_cast<const char*>(&audioFmt), 2);
		out.write(reinterpret_cast<const char*>(&ch), 2);
		out.write(reinterpret_cast<const char*>(&sampleRate), 4);
		out.write(reinterpret_cast<const char*>(&byteRate), 4);
		out.write(reinterpret_cast<const char*>(&blockAlign), 2);
		out.write(reinterpret_cast<const char*>(&bps), 2);
		out.write("data", 4);
		out.write(reinterpret_cast<const char*>(&dataSize), 4);
		std::vector<int16_t> samples(numSamples * 2, 1200);
		out.write(reinterpret_cast<const char*>(samples.data()), dataSize);
	}
}

int main(int argc, char** argv)
{
	int passed = 0;

	// Test 1: PE & AOB/RTTI verification on live sdhdship.exe if path passed
	if (argc >= 2 && fs::exists(argv[1]))
	{
		std::ifstream f(argv[1], std::ios::binary | std::ios::ate);
		const auto sz = static_cast<size_t>(f.tellg());
		f.seekg(0);
		std::vector<uint8_t> exe(sz);
		f.read(reinterpret_cast<char*>(exe.data()), static_cast<std::streamsize>(sz));

		pmp::scan::ModuleView view{};
		CHECK(pmp::scan::InspectModule(exe.data(), exe.size(), true, view));
		size_t cnt = 0, intCnt = 0;
		uintptr_t ev = pmp::scan::FindUniqueInText(view, kSigCreateAndPlayEvent, &cnt);
		uintptr_t evInt = pmp::scan::FindUniqueInText(view, kSigCreateAndPlayEventInterior, &intCnt);
		std::printf("[PASS] InspectModule ok (.text=%zuB, .rdata=%zuB) | CreateAndPlayEvent prologue=%zu interior=%zu (match=%d)\n",
			view.textSize, view.rdataSize, cnt, intCnt, (evInt - 16 == ev) ? 1 : 0);
		CHECK(cnt == 1 && ev != 0 && intCnt == 1 && (evInt - 16 == ev));
		++passed;

		const uintptr_t* vt = pmp::scan::FindRttiVtable(view, ".?AVUIHK_PDAWidget@UFG@@", true);
		CHECK(vt != nullptr);
		std::printf("[PASS] UIHK_PDAWidget RTTI vtable resolved cleanly (update=0x%llX, handleMsg=0x%llX)\n",
			static_cast<unsigned long long>(vt[2]), static_cast<unsigned long long>(vt[3]));
		++passed;

		// Test dynamic mState offset detection on vt[3] inside file buffer
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe.data())->e_lfanew);
		const uint64_t handleRva = vt[3] - nt->OptionalHeader.ImageBase;
		const auto* sec = IMAGE_FIRST_SECTION(nt);
		size_t handleFo = 0;
		for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
		{
			if (handleRva >= sec[i].VirtualAddress && handleRva < sec[i].VirtualAddress + sec[i].Misc.VirtualSize)
			{
				handleFo = sec[i].PointerToRawData + (handleRva - sec[i].VirtualAddress);
				break;
			}
		}
		CHECK(handleFo > 0);
		size_t mStateOff = pmp::scan::DetectPdaStateOffset(exe.data() + handleFo);
		std::printf("[PASS] DetectPdaStateOffset dynamically found UIHK_PDAWidget::mState = 0x%zX\n", mStateOff);
		CHECK(mStateOff == 0x138);
		++passed;

		pmp::scan::PdaHookTargets pdaHooks{};
		CHECK(pmp::scan::ResolvePdaHooks(view, vt[3], pdaHooks, true, nt->OptionalHeader.ImageBase));
		CHECK(pdaHooks.fnFlashAnimateIntro != 0 && pdaHooks.fnFlashShowMenu != 0);
		CHECK(pdaHooks.pMsgExitOrBack != 0 && pdaHooks.pMsgAccept != 0);
		CHECK(pdaHooks.ppAudioMgr != 0 && pdaHooks.fnPlayAudioEvent != 0);
		CHECK(pdaHooks.fnGetUIScreenMgr != 0 && pdaHooks.fnPushUIScreen != 0);
		std::printf("[PASS] ResolvePdaHooks verified Intro=0x%llX ShowMenu=0x%llX PushScr=0x%llX Audio=(0x%llX, 0x%llX)\n",
			static_cast<unsigned long long>(pdaHooks.fnFlashAnimateIntro),
			static_cast<unsigned long long>(pdaHooks.fnFlashShowMenu),
			static_cast<unsigned long long>(pdaHooks.fnPushUIScreen),
			static_cast<unsigned long long>(pdaHooks.ppAudioMgr),
			static_cast<unsigned long long>(pdaHooks.fnPlayAudioEvent));
		++passed;

		pmp::scan::PdaExtraTargets extra{};
		CHECK(pmp::scan::ResolvePdaExtraTargets(view, vt[3], vt[2], extra, true, nt->OptionalHeader.ImageBase));
		CHECK(extra.pMsgShowPhone != 0 && extra.ppScaleformScreenMgr != 0 && extra.fnGetScaleformScreen != 0);
		std::printf("[PASS] ResolvePdaExtraTargets verified ShowPhone=0x%llX ScreenMgr=0x%llX GetScreen=0x%llX\n",
			static_cast<unsigned long long>(extra.pMsgShowPhone),
			static_cast<unsigned long long>(extra.ppScaleformScreenMgr),
			static_cast<unsigned long long>(extra.fnGetScaleformScreen));
		++passed;

		const uintptr_t* pauseVt = pmp::scan::FindRttiVtable(view, ".?AVUIHKScreenPauseMenu@UFG@@", true);
		CHECK(pauseVt != nullptr && pauseVt[1] != 0 && pauseVt[3] != 0);
		std::printf("[PASS] UIHKScreenPauseMenu RTTI vtable resolved cleanly (populate=0x%llX, update=0x%llX)\n",
			static_cast<unsigned long long>(pauseVt[1]),
			static_cast<unsigned long long>(pauseVt[3]));
		++passed;

		pmp::scan::ProgressionTargets prog{};
		CHECK(pmp::scan::ResolveProgressionTargets(view, pauseVt[1], prog, true, nt->OptionalHeader.ImageBase));
		CHECK(prog.fnGetProgressionTracker != 0 && prog.fnGetActiveGameSlice != 0 && prog.pendingOffset == 0x14B && prog.typeOffset == 0x10C);
		std::printf("[PASS] ResolveProgressionTargets verified Prog=0x%llX Slice=0x%llX pending=0x%zX type=0x%zX\n",
			static_cast<unsigned long long>(prog.fnGetProgressionTracker),
			static_cast<unsigned long long>(prog.fnGetActiveGameSlice),
			prog.pendingOffset, prog.typeOffset);
		++passed;

		pmp::scan::CameraTargets cam{};
		CHECK(pmp::scan::ResolveCameraTargets(view, cam, true, nt->OptionalHeader.ImageBase));
		CHECK(cam.fnCanShowCamera != 0 && cam.fnIsPhoneCameraHeld != 0 && cam.fnScreenCamShutter != 0);
		std::printf("[PASS] ResolveCameraTargets verified CanShow=0x%llX Held=0x%llX Shutter=0x%llX\n",
			static_cast<unsigned long long>(cam.fnCanShowCamera),
			static_cast<unsigned long long>(cam.fnIsPhoneCameraHeld),
			static_cast<unsigned long long>(cam.fnScreenCamShutter));
		++passed;
	}

	// Test 2: Library folder scanning, invalid container rejection, playlist grouping & shuffle
	fs::path tmpDir = fs::temp_directory_path() / "pmp_unit_test_music";
	std::error_code ec;
	fs::remove_all(tmpDir, ec);
	pmp::EnsureDefaultMusicFolders(tmpDir.wstring());
	CHECK(fs::exists(tmpDir / "My_Playlist"));
	CHECK(fs::exists(tmpDir / "playlists"));
	CHECK(fs::exists(tmpDir / "PUT-YOUR-SONGS-HERE.txt"));

	fs::create_directories(tmpDir / "Synthwave", ec);
	fs::create_directories(tmpDir / "Foreign", ec);
	WriteMinimalWav(tmpDir / "Synthwave" / "Test_Track_01.wav");
	WriteMinimalWav(tmpDir / "Synthwave" / "Test_Track_02.wav");
	WriteMinimalWav(tmpDir / "Foreign" / "Test_Foreign_01.wav");
	// Write fake MP4 disguised as .mp3 -> must be rejected cleanly
	{
		std::ofstream fakeMp3(tmpDir / "Foreign" / "broken_mp4.mp3", std::ios::binary);
		fakeMp3.write("\x00\x00\x00\x20" "ftypmp42" "\x00\x00\x00\x00", 16);
	}
	{
		std::ofstream mp4(tmpDir / "Foreign" / "video_skip.mp4", std::ios::binary);
		mp4.write("\x00\x00\x00\x20" "ftypisom" "\x00\x00\x00\x00", 16);
	}

	auto lib = pmp::ScanMusicLibrary(tmpDir.wstring());
	CHECK(lib.tracks.size() == 3);
	CHECK(lib.skippedIncompatible == 2);
	CHECK(lib.folderNames.size() == 2); // Foreign, Synthwave
	std::printf("[PASS] ScanMusicLibrary discovered %zu valid tracks across %zu user folders & rejected %zu broken/mp4 files cleanly\n",
		lib.tracks.size(), lib.folderNames.size(), lib.skippedIncompatible);
	++passed;

	// Test Liked & Custom Playlist persistence + Title sanitization
	CHECK(pmp::CleanDisplayTitle("[iSongs.info] 01 - Samajavaragamana :: SenSongsMp3.Co") == "Samajavaragamana");
	CHECK(pmp::CleanDisplayTitle("Y2meta.app - Blinding Lights (320 kbps)-mc") == "Blinding Lights");
	CHECK(pmp::CleanDisplayTitle("1-Nenokkadine 01 Who R U") == "1-Nenokkadine - Who R U");
	CHECK(pmp::CleanDisplayTitle("23 Theme (From AA23)") == "23 Theme (From AA23)");
	CHECK(pmp::CleanDisplayArtist("Naasongs.one").empty());
	CHECK(pmp::SanitizePlaylistName("Boss Fights!!") == "Boss Fights");
	CHECK(pmp::SaveCustomPlaylist(tmpDir.wstring(), "Liked", { lib.tracks[0].relPathUtf8 }));
	CHECK(pmp::SaveCustomPlaylist(tmpDir.wstring(), "Boss Fights", { lib.tracks[1].relPathUtf8, lib.tracks[2].relPathUtf8 }));
	// Verify helper/instruction .txt files are ignored and never pollute tabs!
	{
		std::ofstream infoTxt(tmpDir / "playlists" / "PUT-CUSTOM-PLAYLISTS-INFO.txt");
		infoTxt << "How to create custom playlists\n";
	}
	auto pls = pmp::LoadCustomPlaylists(tmpDir.wstring());
	CHECK(pls["Liked"].size() == 1 && pls["Boss Fights"].size() == 2 && pls.count("PUT-CUSTOM-PLAYLISTS-INFO") == 0);
	std::printf("[PASS] Liked & Custom Playlist persistence + helper .txt filtering verified cleanly\n");
	++passed;

	std::vector<size_t> allIdx = { 0, 1, 2 };
	auto shuf = pmp::BuildShuffledIndices(lib.tracks, allIdx, 12345);
	std::set<size_t> uniq(shuf.begin(), shuf.end());
	CHECK(shuf.size() == 3 && uniq.size() == 3);
	std::printf("[PASS] BuildShuffledIndices preserved 100%% track uniqueness cleanly\n");
	++passed;

	// Test 3: Decode head test
	CHECK(pmp::AudioEngine::TestDecodeFileHead(lib.tracks[0], 512));
	std::printf("[PASS] AudioEngine::TestDecodeFileHead decoded test PCM frames cleanly\n");
	++passed;

	// Test 4: Optional live MP3/FLAC/M4A + Wallpaper PNG/JPG validation using full Unicode Windows argv
	int wargc = 0;
	LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
	for (int i = 2; i < wargc; ++i)
	{
		std::wstring wp(wargv[i]);
		auto fmt = pmp::DetectAndValidateAudioFile(wp);
		if (fmt != pmp::AudioFormat::Unknown)
		{
			pmp::TrackInfo ti;
			ti.path = wp;
			ti.format = fmt;
			CHECK(pmp::AudioEngine::TestDecodeFileHead(ti, 1024));
			std::printf("[PASS] Live real track decoded cleanly: %ls\n", wp.c_str());
			++passed;
		}
		else
		{
			std::vector<uint8_t> rgba;
			uint32_t ww = 0, wh = 0;
			if (pmp::DecodeWallpaperRgbaScaled(wp, 1024, rgba, ww, wh))
			{
				CHECK(!rgba.empty() && ww > 0 && wh > 0 && ww <= 1024 && wh <= 1024);
				std::printf("[PASS] Live real wallpaper decoded & capped cleanly (%ux%u): %ls\n", ww, wh, wp.c_str());
				++passed;
			}
		}
	}
	if (wargv) LocalFree(wargv);

	// Test 5: Config roundtrip (TopRight + AlwaysOn defaults & zero duplicate INI sections)
	auto cfgPath = (tmpDir / "settings.ini").wstring();
	pmp::PlayerConfig cfg;
	CHECK(cfg.miniHudCorner == pmp::MiniHudCorner::TopRight && cfg.miniHudMode == pmp::MiniHudMode::AlwaysOn);
	cfg.volume = 62;
	cfg.shuffle = false;
	cfg.repeat = pmp::RepeatMode::One;
	cfg.lastFolder = "Foreign";
	cfg.wallpaperFile = "12205.jpg";
	CHECK(pmp::SaveConfig(cfgPath, cfg));
	CHECK(pmp::SaveConfig(cfgPath, cfg));
	auto cfg2 = pmp::LoadConfig(cfgPath);
	CHECK(cfg2.volume == 62 && cfg2.shuffle == false && cfg2.repeat == pmp::RepeatMode::One && cfg2.lastFolder == "Foreign" && cfg2.wallpaperFile == "12205.jpg");
	CHECK(cfg2.miniHudCorner == pmp::MiniHudCorner::TopRight && cfg2.miniHudMode == pmp::MiniHudMode::AlwaysOn);
	{
		std::ifstream iniIn(tmpDir / "settings.ini");
		std::string iniStr((std::istreambuf_iterator<char>(iniIn)), std::istreambuf_iterator<char>());
		size_t firstHdr = iniStr.find("[PhoneMusic]");
		size_t secondHdr = (firstHdr == std::string::npos) ? std::string::npos : iniStr.find("[PhoneMusic]", firstHdr + 12);
		CHECK(firstHdr != std::string::npos && secondHdr == std::string::npos);
	}
	std::printf("[PASS] Config SaveConfig/LoadConfig TopRight+AlwaysOn defaults & clean rewrite passed\n");
	++passed;

	// Test 6: Headless PlayerController multi-select playlist creation, Like batch, Play Next batch, and Queue Reorder
	{
		fs::path fakeRoot = tmpDir / "controller_game_root";
		fs::create_directories(fakeRoot / "plugins" / "PhoneMusic" / "Rock", ec);
		fs::create_directories(fakeRoot / "plugins" / "PhoneMusic" / "Wallpapers", ec);
		WriteMinimalWav(fakeRoot / "plugins" / "PhoneMusic" / "Rock" / "Alpha.wav");
		WriteMinimalWav(fakeRoot / "plugins" / "PhoneMusic" / "Rock" / "Beta.wav");
		WriteMinimalWav(fakeRoot / "plugins" / "PhoneMusic" / "Rock" / "Gamma.wav");
		WriteMinimalBmp(fakeRoot / "plugins" / "PhoneMusic" / "Wallpapers" / "TestWall.bmp");

		{
			std::vector<uint8_t> rgba;
			uint32_t ww = 0, wh = 0;
			CHECK(pmp::DecodeWallpaperRgbaScaled((fakeRoot / "plugins" / "PhoneMusic" / "Wallpapers" / "TestWall.bmp").wstring(), 1024, rgba, ww, wh));
			CHECK(ww == 4 && wh == 4 && rgba.size() == 64);
		}

		pmp::PlayerController ctrl;
		ctrl.Init(fakeRoot.wstring(), nullptr);
		// Wait briefly for detached background scan to populate tracks
		for (int w = 0; w < 60 && ctrl.GetUiSnapshot().scanning; ++w) Sleep(20);
		ctrl.SetShuffle(false);
		auto snap = ctrl.GetUiSnapshot();
		CHECK(snap.tracks.size() == 3);
		CHECK(snap.wallpapers.size() == 1 && snap.wallpapers[0] == "TestWall.bmp");

		ctrl.CycleWallpaper(+1);
		CHECK(ctrl.GetUiSnapshot().config.wallpaperFile == "TestWall.bmp");
		ctrl.CycleWallpaper(+1);
		CHECK(ctrl.GetUiSnapshot().config.wallpaperFile.empty());

		ctrl.SetVolume(0); CHECK(ctrl.GetUiSnapshot().config.volume == 0);
		ctrl.SetVolume(105); CHECK(ctrl.GetUiSnapshot().config.volume == 100);
		ctrl.SetVolume(50); CHECK(ctrl.GetUiSnapshot().config.volume == 50);

		CHECK(ctrl.CreateCustomPlaylistWithTracks("My Night Mix!", { 0, 2 }));
		ctrl.SelectPlaylist("My Night Mix");
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.activePlaylist == "My Night Mix" && snap.activeTrackIndices.size() == 2);

		// Play first track (idx 0) in All, then queue PlayNextBatch [2, 1] -> order becomes [0, 2, 1]
		ctrl.SelectPlaylist("All");
		ctrl.PlayIndexInActivePlaylist(0);
		ctrl.QueuePlayNextBatch({ 2, 1 });
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.activeTrackIndices.size() == 3 && snap.activeTrackIndices[0] == 0 && snap.activeTrackIndices[1] == 2 && snap.activeTrackIndices[2] == 1);

		ctrl.MoveQueuePosition(2, -1); // Move idx 1 up -> [0, 1, 2]
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.activeTrackIndices[1] == 1 && snap.activeTrackIndices[2] == 2);

		ctrl.LikeTracksBatch({ 1, 2 });
		CHECK(ctrl.IsTrackLiked(1) && ctrl.IsTrackLiked(2));

		ctrl.SetAndroidTelemetry(true, false, 1594.0f, 578.4f, 1.10f, 2, 1, true, false, true, "7:24 PM");
		ctrl.SetAndroidScreen(pmp::AndroidScreen::Music);
		ctrl.TogglePhoneLandscape();
		ctrl.SetPhoneTheme(pmp::PhoneTheme::DedSecDark);
		ctrl.SetPauseBehavior(pmp::PauseBehavior::Duck25);
		ctrl.RequestPhoneAction(pmp::PhoneActionRequest::Reports);
		CHECK(ctrl.ConsumePhoneAction() == pmp::PhoneActionRequest::Reports);
		ctrl.RequestPhoneAction(pmp::PhoneActionRequest::Camera);
		CHECK(ctrl.IsAndroidOsActive() && ctrl.GetAndroidScreen() == pmp::AndroidScreen::Music);
		CHECK(ctrl.ConsumePhoneAction() == pmp::PhoneActionRequest::Camera);
		snap = ctrl.GetUiSnapshot();
		CHECK(!snap.phoneHud.isLandscape && snap.phoneHud.districtCode == 2 && snap.phoneHud.heatLevel == 1 && snap.phoneHud.clockText == "7:24 PM");
		CHECK(snap.config.pauseBehavior == pmp::PauseBehavior::Duck25 && snap.config.phoneTheme == pmp::PhoneTheme::DedSecDark);
		ctrl.SetAndroidScreen(pmp::AndroidScreen::Home);
		CHECK(!ctrl.IsPhoneAppOpen() && ctrl.GetAndroidScreen() == pmp::AndroidScreen::Home);
		ctrl.SetAndroidScreen(pmp::AndroidScreen::Camera);
		ctrl.RequestCapturePhoto();
		CHECK(ctrl.GetAndroidScreen() == pmp::AndroidScreen::Camera && ctrl.ConsumeCapturePhoto());
		ctrl.NotifyPhotoCaptured("SDDE_Photo_Test.png");
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.phoneHud.phoneNoticeText == "Saved: SDDE_Photo_Test.png");

		// Verify MainMenu / Frontend Screen mutes custom audio cleanly until Hud gameplay is active
		CHECK(ctrl.IsFrontendMenuActive() && snap.frontendActive);
		ctrl.SetFrontendMenuActive(false);
		snap = ctrl.GetUiSnapshot();
		CHECK(!ctrl.IsFrontendMenuActive() && !snap.frontendActive);
		ctrl.SetFrontendMenuActive(true);
		snap = ctrl.GetUiSnapshot();
		CHECK(ctrl.IsFrontendMenuActive() && snap.frontendActive);
		ctrl.SetFrontendMenuActive(false);

		ctrl.SetMissionActive(true);
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.missionActive);
		ctrl.SetMissionActive(false);
		snap = ctrl.GetUiSnapshot();
		CHECK(!snap.missionActive);
		ctrl.SetGamePaused(true);
		snap = ctrl.GetUiSnapshot();
		CHECK(snap.gamePaused && !snap.config.showPausePanel);
		ctrl.SetGamePaused(false);

		ctrl.Shutdown(true);
		{
			pmp::AudioEngine termEng;
			termEng.PrepareProcessTermination();
		}
		std::printf("[PASS] PlayerController multi-select, QueuePlayNextBatch, Reorder, LikeBatch, HK 3G Phone & Mission/Pause state passed\n");
		++passed;
	}

	fs::remove_all(tmpDir, ec);
	std::printf("ALL %d UNIT & BINARY TESTS PASSED.\n", passed);
	return 0;
}
