#include "hooks.hh"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "audio.hh"
#include "log.hh"
#include "overlay_ui.hh"
#include "player_state.hh"
#include "scan.hh"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace pmp::hooks
{
	namespace
	{
		// Exact AOB proven across Sleeping Dogs DE Steam/GOG builds (+ interior fallback immune to SDRadio JMP hook at byte 0)
		constexpr char kSigCreateAndPlayEvent[] =
			"40 53 48 83 EC 30 80 B9 28 01 00 00 00 49 8B D8 74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB";
		constexpr char kSigCreateAndPlayEventInterior[] =
			"74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB";
		constexpr size_t kCreateAndPlayInteriorOffset = 16;

		constexpr uint32_t kEventPauseGame  = 528278262;   // "pause_game"
		constexpr uint32_t kEventResumeGame = 1565052233;  // "resume_game"
		constexpr uint32_t kEventPauseMenu  = 3422541661u; // "pause_menu"
		constexpr uint32_t kEventResumeMenu = 229034578u;  // "resume_menu"
		constexpr uint32_t kEventPauseAll   = 3864097025u; // "pause_all"
		constexpr uint32_t kEventResumeAll  = 3679762312u; // "resume_all"

		using CreateAndPlayEventFn = bool(__fastcall*)(void* entity, uint32_t eventId, void* controller, const void* params, uint32_t fadeMs, void* externalSources);
		using PdaUpdateFn = void(__fastcall*)(void* self, void* screen, float elapsed);
		using PauseMenuUpdateFn = void(__fastcall*)(void* self, float elapsed);
		using PdaHandleMessageFn = bool(__fastcall*)(void* self, void* screen, uint32_t msgId);
		using FlashSmartphoneFn = void(__fastcall*)(void* rootMenuWidget, void* screen);
		using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
		using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags);
		using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader);
		using SetCursorPosFn = BOOL(WINAPI*)(int X, int Y);

		CreateAndPlayEventFn oCreateAndPlayEvent = nullptr;
		PdaUpdateFn oPdaUpdate = nullptr;
		PauseMenuUpdateFn oPauseMenuUpdate = nullptr;
		PdaHandleMessageFn oPdaHandleMessage = nullptr;
		FlashSmartphoneFn oFlashAnimateIntro = nullptr;
		FlashSmartphoneFn oFlashShowMenu = nullptr;
		PresentFn oPresent = nullptr;
		ResizeBuffersFn oResizeBuffers = nullptr;
		GetRawInputDataFn oGetRawInputData = nullptr;
		SetCursorPosFn oSetCursorPos = nullptr;

		AudioEngine gAudio;
		PlayerController gController;

		HWND gHwnd = nullptr;
		WNDPROC oWndProc = nullptr;
		ID3D11Device* gDevice = nullptr;
		ID3D11DeviceContext* gContext = nullptr;
		ID3D11RenderTargetView* gRtv = nullptr;
		bool gImguiReady = false;
		size_t gPdaStateOffset = 0x138;
		scan::PdaHookTargets gPdaTargets{};
		scan::PdaExtraTargets gPdaExtra{};
		scan::ProgressionTargets gProgTargets{};
		std::wstring gPhotosDir;
		std::atomic<bool> gUnloading{ false };
		std::atomic<bool> gEventPauseFlag{ false };
		std::atomic<uint64_t> gLastPauseMenuTickMs{ 0 };
		std::atomic<bool> gLastEffectivePaused{ false };
		std::atomic<bool> gLastFrontendActive{ true };
		bool gBypassSubAppMsgHook = false;
		std::mutex gDxMutex;

		// Matches Scaleform::GFx::Value (48-byte ABI verified in sdhdship.exe)
		struct alignas(8) GfxVal
		{
			void* next = nullptr;     // +0x00
			void* prev = nullptr;     // +0x08
			void* pObjIntf = nullptr; // +0x10
			uint32_t type = 0;        // +0x18 (0=Undef, 2=Bool, 5=Number, 6=ConstCharPtr, 0x40=Managed)
			uint32_t pad = 0;         // +0x1C
			union
			{
				uint64_t raw;
				bool b;
				double d;
				const char* s;
				void* p;
			} u{ 0 };                 // +0x20
			uint64_t aux = 0;         // +0x28

			GfxVal() = default;
			GfxVal(const GfxVal&) = delete;
			GfxVal& operator=(const GfxVal&) = delete;
			~GfxVal() { Release(); }

			void Release()
			{
				if ((type & 0x40u) && pObjIntf)
				{
					using RelFn = void(__fastcall*)(void* objIntf, GfxVal* self, void* valPtr);
					void** vt = *reinterpret_cast<void***>(pObjIntf);
					if (vt && vt[2])
						reinterpret_cast<RelFn>(vt[2])(pObjIntf, this, u.p);
				}
				pObjIntf = nullptr;
				type = 0;
				u.p = nullptr;
			}

			void SetBool(bool v)
			{
				Release();
				type = 2;
				u.b = v;
			}

			void SetString(const char* s)
			{
				Release();
				type = 6;
				u.s = s;
			}

			bool AsBool(bool fallback = false) const
			{
				const uint32_t base = type & 0x0Fu;
				if (base == 2) return u.b;
				if (base == 5) return u.d != 0.0;
				return fallback;
			}

			double AsDouble(double fallback = 0.0) const
			{
				const uint32_t base = type & 0x0Fu;
				if (base == 5) return u.d;
				if (base == 2) return u.b ? 1.0 : 0.0;
				return fallback;
			}

			int AsInt(int fallback = -1) const
			{
				const uint32_t base = type & 0x0Fu;
				if (base == 5) return static_cast<int>(u.d);
				if (base == 2) return u.b ? 1 : 0;
				return fallback;
			}

			std::string AsString() const
			{
				if ((type & 0x0Fu) != 6)
					return {};
				const char* str = (type & 0x40u)
					? (u.p ? *reinterpret_cast<const char* const*>(u.p) : nullptr)
					: u.s;
				return str ? std::string(str) : std::string();
			}
		};
		static_assert(sizeof(GfxVal) == 0x30, "GfxVal must match 48-byte Scaleform GFxValue layout");

		void* GetMovieFromUIScreen(void* screen)
		{
			if (!screen) return nullptr;
			void* renderable = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(screen) + 0x60);
			if (!renderable) return nullptr;
			void* movie = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(renderable) + 0x140);
			if (!movie) return nullptr;
			void* pRoot = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(movie) + 0x18);
			if (!pRoot || !*reinterpret_cast<void* const*>(pRoot))
				return nullptr;
			return movie;
		}

		bool MovieGetVariable(void* movie, const char* path, GfxVal& outVal)
		{
			if (!movie) return false;
			void* pRoot = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(movie) + 0x18);
			if (!pRoot) return false;
			void** vt = *reinterpret_cast<void***>(pRoot);
			if (!vt || !vt[0x188 / 8]) return false;
			using GetVarFn = bool(__fastcall*)(void*, GfxVal*, const char*);
			return reinterpret_cast<GetVarFn>(vt[0x188 / 8])(pRoot, &outVal, path);
		}

		bool MovieSetBool(void* movie, const char* path, bool value)
		{
			if (!movie) return false;
			void* pRoot = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(movie) + 0x18);
			if (!pRoot) return false;
			void** vt = *reinterpret_cast<void***>(pRoot);
			if (!vt || !vt[0x180 / 8]) return false;
			GfxVal v;
			v.SetBool(value);
			using SetVarFn = bool(__fastcall*)(void*, const char*, const GfxVal*, int);
			return reinterpret_cast<SetVarFn>(vt[0x180 / 8])(pRoot, path, &v, 1);
		}

		void PlayPdaClickSound()
		{
			if (!gPdaTargets.ppAudioMgr || !gPdaTargets.fnPlayAudioEvent)
				return;
			void* mgr = *reinterpret_cast<void* const*>(gPdaTargets.ppAudioMgr);
			if (!mgr) return;
			using PlayAudioEventFn = void(__fastcall*)(void* audioMgr, uint32_t eventHash, void*, void*, uint64_t);
			reinterpret_cast<PlayAudioEventFn>(gPdaTargets.fnPlayAudioEvent)(mgr, 0x9e75334eu, nullptr, nullptr, 0);
		}

		bool IsPhoneNavVirtualKey(WPARAM vk)
		{
			switch (vk)
			{
			case VK_UP:
			case VK_DOWN:
			case VK_LEFT:
			case VK_RIGHT:
			case VK_RETURN:
			case VK_BACK:
			case VK_ESCAPE:
			case VK_SPACE:
			case VK_TAB:
			case VK_PRIOR:
			case VK_NEXT:
			case 'F':
			case 'H':
			case 'N':
			case 'M':
			case VK_OEM_2:
			case VK_OEM_PLUS:
			case VK_OEM_MINUS:
			case VK_ADD:
			case VK_SUBTRACT:
				return true;
			default:
				return false;
			}
		}

		bool IsRepeatableNavKey(WPARAM vk)
		{
			switch (vk)
			{
			case VK_UP:
			case VK_DOWN:
			case VK_LEFT:
			case VK_RIGHT:
			case VK_OEM_PLUS:
			case VK_OEM_MINUS:
			case VK_ADD:
			case VK_SUBTRACT:
				return true;
			default:
				return false;
			}
		}

		bool ShouldLockGameCamera()
		{
			if (!gImguiReady || gUnloading.load(std::memory_order_acquire))
				return false;
			if (gController.IsAndroidOsActive() && (gController.IsPointerMode() || ImGui::GetIO().WantTextInput))
				return true;
			return false;
		}

		UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader)
		{
			UINT ret = oGetRawInputData(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
			if (ret != static_cast<UINT>(-1) && pData && uiCommand == RID_INPUT &&
			    ret >= sizeof(RAWINPUTHEADER))
			{
				auto* raw = reinterpret_cast<RAWINPUT*>(pData);
				if (raw->header.dwType == RIM_TYPEMOUSE)
				{
					if (ShouldLockGameCamera())
					{
						raw->data.mouse.lLastX = 0;
						raw->data.mouse.lLastY = 0;
						raw->data.mouse.usButtonFlags = 0;
						raw->data.mouse.usButtonData = 0;
					}
					else if (gImguiReady && !gUnloading.load(std::memory_order_acquire) &&
					         gController.IsAndroidOsActive() && !ImGui::GetIO().WantTextInput &&
					         gController.GetAndroidScreen() == AndroidScreen::Camera)
					{
						// Keep mouse look/orbit free around Wei while stopping Left/Right clicks from punching/aiming!
						raw->data.mouse.usButtonFlags = 0;
						raw->data.mouse.usButtonData = 0;
					}
				}
				else if (raw->header.dwType == RIM_TYPEKEYBOARD && gImguiReady &&
				         !gUnloading.load(std::memory_order_acquire) &&
				         gController.IsAndroidOsActive() && !ImGui::GetIO().WantTextInput)
				{
					if (IsPhoneNavVirtualKey(raw->data.keyboard.VKey))
					{
						raw->data.keyboard.VKey = 0;
						raw->data.keyboard.MakeCode = 0;
						raw->data.keyboard.Flags = 0;
						raw->data.keyboard.Message = 0;
					}
				}
			}
			return ret;
		}

		BOOL WINAPI hkSetCursorPos(int X, int Y)
		{
			if (ShouldLockGameCamera())
				return TRUE;
			return oSetCursorPos(X, Y);
		}

		void PushNativeUIScreen(void* self, void* screen, const char* screenName)
		{
			if (!gPdaTargets.fnGetUIScreenMgr || !gPdaTargets.fnPushUIScreen || !screenName)
				return;
			using GetMgrFn = void*(__fastcall*)();
			using PushScrFn = void(__fastcall*)(void* mgr, const char* name, uint32_t flags);
			void* mgr = reinterpret_cast<GetMgrFn>(gPdaTargets.fnGetUIScreenMgr)();
			if (!mgr) return;

			PlayPdaClickSound();
			if (self)
			{
				*reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(self) + gPdaStateOffset) = 0;
				*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 0x148) = 0;
			}
			// Do NOT invoke Smartphone_HideAll here (it resets sub-widgets like Contacts/Messages); hide visibility cleanly instead
			if (void* movie = GetMovieFromUIScreen(screen))
			{
				MovieSetBool(movie, "_root.mc_smartphone._visible", false);
				MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
			}
			gController.SetAndroidTelemetry(false, false, 1594.0f, 578.4f, 1.10f, 0, 0, false, false, false, "");
			reinterpret_cast<PushScrFn>(gPdaTargets.fnPushUIScreen)(mgr, screenName, 0);
		}

		const char* FindOpenScreenName(const char* const* names, size_t count)
		{
			if (!gPdaExtra.ppScaleformScreenMgr || !gPdaExtra.fnGetScaleformScreen)
				return nullptr;
			void* mgr = *reinterpret_cast<void* const*>(gPdaExtra.ppScaleformScreenMgr);
			if (!mgr)
				return nullptr;
			using GetScreenFn = void*(__fastcall*)(void* mgr, const char* name);
			auto getScreen = reinterpret_cast<GetScreenFn>(gPdaExtra.fnGetScaleformScreen);
			for (size_t i = 0; i < count; ++i)
			{
				if (getScreen(mgr, names[i]) != nullptr)
					return names[i];
			}
			return nullptr;
		}

		const char* GetBlockingModalScreenName()
		{
			if (gLastEffectivePaused.load(std::memory_order_acquire))
				return "Pause";
			static const char* const kModalScreens[] = {
				"PauseMenu", "GameTracker", "Stats", "WorldMap", "Upgrades",
				"CaseComplete", "SocialHub", "Wardrobe", "GarageBrowser",
				"PhotoBrowser", "MissionRewards", "NISPause", "Camera",
				"Options", "Options_Audio", "Options_Display", "Options_DisplayAdvanced",
				"Options_Game", "Options_ButtonMapping",
				"PhoneTraceMinigame", "PhoneSignalMinigame", "BugPlantingMinigame",
				"PokerDiceMinigame", "CockFight", "FightClub", "MartialArts",
				"SpyCam", "SpyPC"
			};
			return FindOpenScreenName(kModalScreens, sizeof(kModalScreens) / sizeof(kModalScreens[0]));
		}

		bool IsFrontendMenuActive()
		{
			if (!gPdaExtra.ppScaleformScreenMgr || !gPdaExtra.fnGetScaleformScreen)
				return true;
			void* mgr = *reinterpret_cast<void* const*>(gPdaExtra.ppScaleformScreenMgr);
			if (!mgr)
				return true;
			using GetScreenFn = void*(__fastcall*)(void* mgr, const char* name);
			auto getScreen = reinterpret_cast<GetScreenFn>(gPdaExtra.fnGetScaleformScreen);
			static const char* const kFrontendScreens[] = {
				"MainMenu", "Splash", "StartMenu", "LoadScreen", "Credits"
			};
			for (const char* s : kFrontendScreens)
			{
				if (getScreen(mgr, s) != nullptr)
					return true;
			}
			if (getScreen(mgr, "Hud") != nullptr)
				return false;
			// Do not treat camera / pause / mission / overlay screen transitions as Main Menu!
			return GetBlockingModalScreenName() == nullptr;
		}

		bool IsNonHudScreenOpen()
		{
			return GetBlockingModalScreenName() != nullptr;
		}

		bool IsActiveMissionOrMinigame()
		{
			if (gProgTargets.fnGetProgressionTracker && gProgTargets.fnGetActiveGameSlice)
			{
				using GetProgFn = void*(__fastcall*)();
				using GetSliceFn = void*(__fastcall*)(void*);
				void* prog = reinterpret_cast<GetProgFn>(gProgTargets.fnGetProgressionTracker)();
				if (prog)
				{
					void* slice = reinterpret_cast<GetSliceFn>(gProgTargets.fnGetActiveGameSlice)(prog);
					if (slice)
					{
						const uint8_t pending = *reinterpret_cast<const uint8_t*>(
							reinterpret_cast<const uint8_t*>(slice) + gProgTargets.pendingOffset);
						const uint32_t mType = *reinterpret_cast<const uint32_t*>(
							reinterpret_cast<const uint8_t*>(slice) + gProgTargets.typeOffset);
						if (pending == 0 && (mType >= 6 && mType <= 11))
							return true;
					}
				}
			}
			static const char* const kMissionMinigames[] = {
				"PhoneTraceMinigame", "PhoneSignalMinigame", "BugPlantingMinigame",
				"PokerDiceMinigame", "CockFight", "FightClub", "MartialArts",
				"SpyCam", "SpyPC", "NISPause"
			};
			return FindOpenScreenName(kMissionMinigames, sizeof(kMissionMinigames) / sizeof(kMissionMinigames[0])) != nullptr;
		}

		void LaunchVanillaPhoneSubApp(void* self, void* screen, PhoneActionRequest req)
		{
			if (!self) return;

			if (req == PhoneActionRequest::ClosePhone)
			{
				const uint32_t msgBack = gPdaTargets.pMsgExitOrBack ? *reinterpret_cast<const uint32_t*>(gPdaTargets.pMsgExitOrBack) : 0;
				if (msgBack)
				{
					PlayPdaClickSound();
					gBypassSubAppMsgHook = true;
					oPdaHandleMessage(self, screen, msgBack);
					gBypassSubAppMsgHook = false;
				}
				return;
			}

			void* movie = GetMovieFromUIScreen(screen);

			if (req == PhoneActionRequest::Camera)
			{
				bool nativeCamAvailable = false;
				if (movie)
				{
					GfxVal vCam;
					if (MovieGetVariable(movie, "_root.gCameraAvailable", vCam))
						nativeCamAvailable = vCam.AsBool(false);
				}
				// Mission Camera Untouched Rule: never override or mod game camera settings during any mission!
				if (IsActiveMissionOrMinigame() || nativeCamAvailable)
				{
					PushNativeUIScreen(self, screen, "Camera");
				}
				else
				{
					PlayPdaClickSound();
					gController.SetPointerMode(false);
					gController.SetAndroidScreen(AndroidScreen::Camera);
					gController.SetPhoneNotice("Viewfinder Ready -> Snap: Click / Space / Enter | Mouse: Orbit | Esc: Back", 4.0);
				}
				return;
			}

			const char* token = nullptr;
			if (req == PhoneActionRequest::Contacts) token = "$HUD_SMARTPHONE_CONTACTS";
			else if (req == PhoneActionRequest::Messages) token = "$HUD_SMARTPHONE_MESSAGES";
			else if (req == PhoneActionRequest::Reports) token = "$HUD_SMARTPHONE_BIOS";
			if (!token) return;

			const uint32_t msgAccept = gPdaTargets.pMsgAccept ? *reinterpret_cast<const uint32_t*>(gPdaTargets.pMsgAccept) : 0;
			if (!msgAccept) return;

			// Never turn on mc_rootMenu (causes CONTACTS / MESSAGES / REPORTS text to overlap Tran's SMS & Contacts!)
			if (movie)
			{
				MovieSetBool(movie, "_root.mc_smartphone._visible", true);
				MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);
				MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
			}

			auto* pMenuState = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 0x148);
			*pMenuState = 2; // ActiveRootMenu so oPdaHandleMessage accepts dispatch

			char** pSelStr = reinterpret_cast<char**>(reinterpret_cast<uint8_t*>(self) + 0x178);
			char* savedPtr = *pSelStr;
			*pSelStr = const_cast<char*>(token);

			gBypassSubAppMsgHook = true;
			oPdaHandleMessage(self, screen, msgAccept);
			gBypassSubAppMsgHook = false;

			*pSelStr = savedPtr;

			if (req == PhoneActionRequest::Reports)
			{
				static const char* const kCaseScr = "CaseComplete";
				if (FindOpenScreenName(&kCaseScr, 1) == nullptr)
					gController.SetPhoneNotice("Reports not unlocked yet.", 3.5);
				return;
			}

			if (movie)
				MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);

			const int32_t stateNow = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + gPdaStateOffset);
			if (stateNow == 1)
			{
				gController.SetPhoneNotice(req == PhoneActionRequest::Contacts ? "Contacts currently unavailable." : "Messages currently unavailable.", 3.5);
			}
		}

		void SyncPhoneVisualSnapshot(void* self, void* screen, int32_t state)
		{
			const bool phoneActive = (state >= 1 && state <= 5);
			const bool inNativeSub = (state >= 2 && state <= 12);
			static bool sLastPhoneActive = false;
			if (phoneActive != sLastPhoneActive)
			{
				sLastPhoneActive = phoneActive;
				log::Info("Phone telemetry changed: active=%d mState=%d inSubApp=%d", phoneActive ? 1 : 0, state, inNativeSub ? 1 : 0);
			}
			void* movie = GetMovieFromUIScreen(screen);

			float px = 1594.0f;
			float py = 578.4f;
			float pscale = 1.10f;
			int districtCode = 0;
			int heatLevel = 0;
			bool biosAlert = false;
			bool socialAlert = false;
			bool biosAvail = true;
			bool socialAvail = true;
			bool cameraAvail = false;
			std::string clockText;

			if (movie && state == 0)
			{
				// Guarantee legacy 2012 dragon phone stays hidden whenever holstered
				MovieSetBool(movie, "_root.mc_smartphone._visible", false);
				MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
			}

			if (movie && phoneActive)
			{
				GfxVal vX, vY, vScale, vClock, vReg, vHeat, vBios, vSoc, vBiosAvail, vSocAvail, vCam;
				if (MovieGetVariable(movie, "_root.mc_smartphone._x", vX))
				{
					const double dx = vX.AsDouble(1594.0);
					if (dx > 50.0 && dx < 3800.0) px = static_cast<float>(dx);
				}
				if (MovieGetVariable(movie, "_root.mc_smartphone._y", vY))
				{
					const double dy = vY.AsDouble(578.4);
					if (dy > 50.0 && dy < 2200.0) py = static_cast<float>(dy);
				}
				if (MovieGetVariable(movie, "_root.mc_smartphone._xscale", vScale))
				{
					const double ds = vScale.AsDouble(110.0);
					if (ds > 20.0 && ds < 400.0) pscale = static_cast<float>(ds / 100.0);
				}
				if (MovieGetVariable(movie, "_root.mc_smartphone.mc_smartphoneStatus.tf_time.text", vClock))
					clockText = vClock.AsString();
				if (MovieGetVariable(movie, "_root.mc_regionIndicator.RegionName._currentframe", vReg))
					districtCode = vReg.AsInt(0);
				if (MovieGetVariable(movie, "_root.gHeatLevel", vHeat))
					heatLevel = std::max(0, vHeat.AsInt(0));
				if (MovieGetVariable(movie, "_root.gBiosAlert", vBios))
					biosAlert = vBios.AsBool(false);
				if (MovieGetVariable(movie, "_root.gSocialHubAlert", vSoc))
					socialAlert = vSoc.AsBool(false);
				if (MovieGetVariable(movie, "_root.gBiosAvailable", vBiosAvail))
					biosAvail = vBiosAvail.AsBool(true);
				if (MovieGetVariable(movie, "_root.gSocialHubAvailable", vSocAvail))
					socialAvail = vSocAvail.AsBool(true);
				if (MovieGetVariable(movie, "_root.gCameraAvailable", vCam))
					cameraAvail = vCam.AsBool(false);

				if (state == 1)
				{
					// Hide Flash phone shell during Free-Roam Viewfinder so viewfinder stays clear; keep frame visible otherwise
					const bool hideForViewfinder = (gController.GetAndroidScreen() == AndroidScreen::Camera);
					MovieSetBool(movie, "_root.mc_smartphone._visible", !hideForViewfinder);
					MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);
					MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
				}
				else
				{
					// Preserve phone frame ONLY for Contacts/Messages — keep mc_rootMenu hidden so it never overlaps SMS text!
					MovieSetBool(movie, "_root.mc_smartphone._visible", true);
					MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);
					MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
				}
			}

			gController.SetAndroidTelemetry(phoneActive, inNativeSub, px, py, pscale, districtCode, heatLevel, biosAlert, socialAlert, cameraAvail, clockText, biosAvail, socialAvail);
			(void)self;
		}

		std::wstring GetGameRootDir()
		{
			wchar_t buf[MAX_PATH]{};
			GetModuleFileNameW(nullptr, buf, MAX_PATH);
			wchar_t* slash = wcsrchr(buf, L'\\');
			if (slash) *slash = L'\0';
			return std::wstring(buf);
		}

		void CleanupRtv()
		{
			if (gRtv) { gRtv->Release(); gRtv = nullptr; }
		}

		void CreateRtv(IDXGISwapChain* sc)
		{
			ID3D11Texture2D* backBuf = nullptr;
			if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) && backBuf)
			{
				gDevice->CreateRenderTargetView(backBuf, nullptr, &gRtv);
				backBuf->Release();
			}
		}

		LRESULT CALLBACK hkWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
		{
			const bool modalOpen = gImguiReady && IsNonHudScreenOpen();
			const bool androidOpen = gImguiReady && gController.IsAndroidOsActive() && !modalOpen;

			if (androidOpen && !gLastEffectivePaused.load(std::memory_order_acquire) &&
			    gController.GetAndroidScreen() == AndroidScreen::Camera && !ImGui::GetIO().WantTextInput)
			{
				if (msg == WM_LBUTTONDOWN)
				{
					ui::PushPhoneNavKey(VK_RETURN);
					return 1;
				}
				if (msg == WM_RBUTTONDOWN)
				{
					ui::PushPhoneNavKey(VK_ESCAPE);
					return 1;
				}
			}

			if (androidOpen)
			{
				const bool wantText = ImGui::GetIO().WantTextInput;
				const bool ptrMode = gController.IsPointerMode();

				if (wantText)
				{
					if (msg == WM_KEYDOWN && (wParam == VK_ESCAPE || wParam == VK_RETURN) && (lParam & (1LL << 30)) == 0)
					{
						ui::PushPhoneNavKey(static_cast<uint32_t>(wParam));
						return 1;
					}
					if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
						return 1;
					if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)
						return 1;
				}
				else if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP || msg == WM_CHAR)
				{
					const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
					const bool isCtrlFind = (ctrlDown && (wParam == 'F' || wParam == 'f' || wParam == 6));
					if (IsPhoneNavVirtualKey(wParam) || isCtrlFind)
					{
						const bool firstPress = (lParam & (1LL << 30)) == 0;
						if (msg == WM_KEYDOWN && (firstPress || IsRepeatableNavKey(wParam)))
							ui::PushPhoneNavKey(isCtrlFind ? VK_OEM_2 : static_cast<uint32_t>(wParam));
						// Swallow repeat keydowns, keyups, syskeys & chars so game/settings never double-respond
						return 1;
					}
				}

				if (ptrMode)
				{
					if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
						return 1;
					switch (msg)
					{
					case WM_MOUSEMOVE:
					case WM_LBUTTONDOWN:
					case WM_LBUTTONUP:
					case WM_RBUTTONDOWN:
					case WM_RBUTTONUP:
					case WM_MBUTTONDOWN:
					case WM_MBUTTONUP:
					case WM_MOUSEWHEEL:
					case WM_CHAR:
						return 1;
					default:
						break;
					}
				}
			}

			return CallWindowProcW(oWndProc, hWnd, msg, wParam, lParam);
		}

		bool __fastcall hkCreateAndPlayEvent(void* entity, uint32_t eventId, void* controller, const void* params, uint32_t fadeMs, void* externalSources)
		{
			if (eventId == kEventPauseGame || eventId == kEventPauseMenu || eventId == kEventPauseAll)
				gEventPauseFlag.store(true, std::memory_order_release);
			else if (eventId == kEventResumeGame || eventId == kEventResumeMenu || eventId == kEventResumeAll)
				gEventPauseFlag.store(false, std::memory_order_release);
			return oCreateAndPlayEvent(entity, eventId, controller, params, fadeMs, externalSources);
		}

		void __fastcall hkPauseMenuUpdate(void* self, float elapsed)
		{
			gLastPauseMenuTickMs.store(GetTickCount64(), std::memory_order_release);
			oPauseMenuUpdate(self, elapsed);
		}

		void __fastcall hkFlashAnimateIntro(void* rootMenuWidget, void* screen)
		{
			oFlashAnimateIntro(rootMenuWidget, screen);
			if (void* movie = GetMovieFromUIScreen(screen))
			{
				MovieSetBool(movie, "_root.mc_smartphone._visible", true);
				MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);
				MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
			}
		}

		void __fastcall hkFlashShowMenu(void* rootMenuWidget, void* screen)
		{
			oFlashShowMenu(rootMenuWidget, screen);
			if (void* movie = GetMovieFromUIScreen(screen))
			{
				MovieSetBool(movie, "_root.mc_smartphone._visible", true);
				MovieSetBool(movie, "_root.mc_smartphone.mc_rootMenu._visible", false);
				MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
			}
		}

		bool __fastcall hkPdaHandleMessage(void* self, void* screen, uint32_t msgId)
		{
			if (!self || gBypassSubAppMsgHook)
				return oPdaHandleMessage(self, screen, msgId);

			const int32_t state = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + gPdaStateOffset);
			const uint32_t msgBack = gPdaTargets.pMsgExitOrBack ? *reinterpret_cast<const uint32_t*>(gPdaTargets.pMsgExitOrBack) : 0;
			const uint32_t msgShow = gPdaExtra.pMsgShowPhone ? *reinterpret_cast<const uint32_t*>(gPdaExtra.pMsgShowPhone) : 0;

			// Never allow Up Arrow inside GameTracker/Stats/WorldMap/Upgrades/PauseMenu/etc. to open Wei's phone
			if (const char* blocker = GetBlockingModalScreenName())
			{
				if (state == 0 && msgShow && msgId == msgShow)
				{
					log::Info("PDA Up Arrow ignored cleanly while modal screen '%s' is open", blocker);
					return false;
				}
				if (state == 1)
				{
					log::Info("Holstering phone cleanly due to modal screen '%s'", blocker);
					*reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(self) + gPdaStateOffset) = 0;
					*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 0x148) = 0;
					gController.SetAndroidTelemetry(false, false, 1594.0f, 578.4f, 1.10f, 0, 0, false, false, false, "");
					return false;
				}
			}

			if (state == 0 && msgShow && msgId == msgShow)
			{
				const bool ok = oPdaHandleMessage(self, screen, msgId);
				const int32_t nextState = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + gPdaStateOffset);
				log::Info("PDA Up Arrow handled: mState 0 -> %d (oRet=%d)", nextState, ok ? 1 : 0);
				return ok;
			}

			// While HK Android OS Home / Music / Settings / Camera owns state == 1:
			if (state == 1)
			{
				if (msgBack && msgId == msgBack)
				{
					if (gController.GetAndroidScreen() != AndroidScreen::Home)
					{
						PlayPdaClickSound();
						gController.SetAndroidScreen(AndroidScreen::Home);
						return true;
					}
					// Already on Home Screen -> let Wei put his phone away naturally
					return oPdaHandleMessage(self, screen, msgId);
				}
				// Swallow vanilla Flash menu scrolling / Contacts launch so background list never triggers accidentally
				return true;
			}

			return oPdaHandleMessage(self, screen, msgId);
		}

		void __fastcall hkPdaUpdate(void* self, void* screen, float elapsed)
		{
			gController.SetMissionActive(IsActiveMissionOrMinigame());

			if (self)
			{
				int32_t state = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + gPdaStateOffset);
				if (const char* blocker = (state == 1) ? GetBlockingModalScreenName() : nullptr)
				{
					log::Info("Holstered open phone cleanly before Update because modal screen '%s' is active", blocker);
					*reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(self) + gPdaStateOffset) = 0;
					*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 0x148) = 0;
					state = 0;
					if (void* movie = GetMovieFromUIScreen(screen))
					{
						MovieSetBool(movie, "_root.mc_smartphone._visible", false);
						MovieSetBool(movie, "_root.mc_smartphone_anim._visible", false);
					}
					gController.SetAndroidTelemetry(false, false, 1594.0f, 578.4f, 1.10f, 0, 0, false, false, false, "");
				}

				const bool phoneRoot = (state == 1 || state == 2 || state == 3);
				const bool inCall = (state == 4 || state == 5);
				gController.SetPhoneState(phoneRoot, inCall);

				// Dispatch any queued Android phone action safely on game UI thread
				if (state == 1)
				{
					if (gController.ConsumeClickSfx())
						PlayPdaClickSound();
					const PhoneActionRequest req = gController.ConsumePhoneAction();
					if (req != PhoneActionRequest::None)
						LaunchVanillaPhoneSubApp(self, screen, req);
					if (gController.ConsumeWantsBackToMenu())
					{
						PlayPdaClickSound();
						gController.SetAndroidScreen(AndroidScreen::Home);
					}
				}
			}

			oPdaUpdate(self, screen, elapsed);

			if (self)
			{
				const int32_t stateAfter = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + gPdaStateOffset);
				if (const char* blockerAfter = (stateAfter == 1) ? GetBlockingModalScreenName() : nullptr)
				{
					log::Info("Holstered open phone cleanly after Update because modal screen '%s' is active", blockerAfter);
					*reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(self) + gPdaStateOffset) = 0;
					*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 0x148) = 0;
					gController.SetAndroidTelemetry(false, false, 1594.0f, 578.4f, 1.10f, 0, 0, false, false, false, "");
				}
				else
				{
					SyncPhoneVisualSnapshot(self, screen, stateAfter);
				}
			}
		}

		void InitImguiOnce(IDXGISwapChain* pSwapChain)
		{
			if (gImguiReady) return;
			if (FAILED(pSwapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&gDevice))) || !gDevice)
				return;
			gDevice->GetImmediateContext(&gContext);

			DXGI_SWAP_CHAIN_DESC desc{};
			pSwapChain->GetDesc(&desc);
			gHwnd = desc.OutputWindow;
			CreateRtv(pSwapChain);

			ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			// Disabled ImGui's own NavEnableKeyboard so only DrainPhoneNavKeys() drives single-target phone controls
			io.IniFilename = nullptr; // keep game directory clean

			// Load crisp Segoe UI + merge symbols (♥, ★, ♪) + Telugu script if Windows fonts exist
			wchar_t winDir[MAX_PATH]{};
			GetWindowsDirectoryW(winDir, MAX_PATH);
			auto toUtf8 = [](const std::wstring& ws) {
				char buf[MAX_PATH * 2]{};
				WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, buf, sizeof(buf), nullptr, nullptr);
				return std::string(buf);
			};

			static const ImWchar kMainRanges[] = {
				0x0020, 0x00FF, // Basic Latin + Latin Supplement
				0x0400, 0x052F, // Cyrillic (supports international tracks)
				0
			};
			static const ImWchar kSymbolRanges[] = {
				0x2000, 0x27BF, // Punctuation, Arrows (↑↓←→↕↔), Blocks/Shapes (▶ █), Symbols (♥ ♡ ★ ♪)
				0
			};
			static const ImWchar kTeluguRanges[] = {
				0x0C00, 0x0C7F, // Telugu Unicode block
				0
			};
			static const ImWchar kHkCarrierRanges[] = {
				0x53E3, 0x53E3, // 口
				0x624B, 0x624B, // 手
				0x6A5F, 0x6A5F, // 機
				0x9032, 0x9032, // 進
				0
			};

			std::wstring segoePath = std::wstring(winDir) + L"\\Fonts\\segoeui.ttf";
			std::wstring bahnPath = std::wstring(winDir) + L"\\Fonts\\bahnschrift.ttf";
			std::wstring symPath = std::wstring(winDir) + L"\\Fonts\\seguisym.ttf";
			std::wstring nirmalaPath = std::wstring(winDir) + L"\\Fonts\\Nirmala.ttc";
			std::wstring yaheiPath = std::wstring(winDir) + L"\\Fonts\\msyh.ttc";
			bool baseLoaded = false;
			if (GetFileAttributesW(segoePath.c_str()) != INVALID_FILE_ATTRIBUTES)
				baseLoaded = (io.Fonts->AddFontFromFileTTF(toUtf8(segoePath).c_str(), 16.5f, nullptr, kMainRanges) != nullptr);
			if (!baseLoaded)
				io.Fonts->AddFontDefault();

			ImFontConfig mergeCfg;
			mergeCfg.MergeMode = true;
			mergeCfg.PixelSnapH = true;
			if (GetFileAttributesW(symPath.c_str()) != INVALID_FILE_ATTRIBUTES)
				io.Fonts->AddFontFromFileTTF(toUtf8(symPath).c_str(), 16.5f, &mergeCfg, kSymbolRanges);
			if (GetFileAttributesW(nirmalaPath.c_str()) != INVALID_FILE_ATTRIBUTES)
				io.Fonts->AddFontFromFileTTF(toUtf8(nirmalaPath).c_str(), 17.5f, &mergeCfg, kTeluguRanges);
			if (GetFileAttributesW(yaheiPath.c_str()) != INVALID_FILE_ATTRIBUTES)
				io.Fonts->AddFontFromFileTTF(toUtf8(yaheiPath).c_str(), 16.0f, &mergeCfg, kHkCarrierRanges);

			ImFont* titleFont = nullptr;
			if (GetFileAttributesW(bahnPath.c_str()) != INVALID_FILE_ATTRIBUTES)
			{
				titleFont = io.Fonts->AddFontFromFileTTF(toUtf8(bahnPath).c_str(), 21.0f, nullptr, kMainRanges);
				if (titleFont && GetFileAttributesW(symPath.c_str()) != INVALID_FILE_ATTRIBUTES)
					io.Fonts->AddFontFromFileTTF(toUtf8(symPath).c_str(), 20.0f, &mergeCfg, kSymbolRanges);
			}
			ui::SetTitleFont(titleFont);
			ui::SetD3D11Device(gDevice);

			ui::ApplyHongKongNeonTheme();
			ImGui_ImplWin32_Init(gHwnd);
			ImGui_ImplDX11_Init(gDevice, gContext);

			oWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(gHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc)));
			gImguiReady = true;
			log::Info("DirectX 11 + Dear ImGui initialized cleanly on game HWND");
		}

		bool CaptureBackbufferPng(IDXGISwapChain* pSwapChain, std::string& outShortName)
		{
			if (!pSwapChain || !gDevice || !gContext || gPhotosDir.empty())
				return false;

			ID3D11Texture2D* backBuf = nullptr;
			if (FAILED(pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) || !backBuf)
				return false;

			D3D11_TEXTURE2D_DESC desc{};
			backBuf->GetDesc(&desc);
			desc.BindFlags = 0;
			desc.MiscFlags = 0;
			desc.Usage = D3D11_USAGE_STAGING;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

			ID3D11Texture2D* staging = nullptr;
			if (FAILED(gDevice->CreateTexture2D(&desc, nullptr, &staging)) || !staging)
			{
				backBuf->Release();
				return false;
			}
			gContext->CopyResource(staging, backBuf);
			backBuf->Release();

			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(gContext->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData)
			{
				staging->Release();
				return false;
			}

			const uint32_t w = desc.Width;
			const uint32_t h = desc.Height;
			const bool isBgra = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
			const bool isRgba = (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
			const bool is10Bit = (desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM);
			if (!isBgra && !isRgba && !is10Bit)
			{
				gContext->Unmap(staging, 0);
				staging->Release();
				return false;
			}

			// Encode raw RGB scanlines wrapped in uncompressed stored zlib blocks (0 external libraries!)
			const size_t stride = 1 + static_cast<size_t>(w) * 3;
			std::vector<uint8_t> raw(stride * h, 0);
			const auto* srcBytes = reinterpret_cast<const uint8_t*>(mapped.pData);
			for (uint32_t y = 0; y < h; ++y)
			{
				const uint8_t* sRow = srcBytes + static_cast<size_t>(y) * mapped.RowPitch;
				uint8_t* dRow = raw.data() + static_cast<size_t>(y) * stride;
				dRow[0] = 0; // filter None
				if (isBgra)
				{
					for (uint32_t x = 0; x < w; ++x)
					{
						dRow[1 + x * 3 + 0] = sRow[x * 4 + 2];
						dRow[1 + x * 3 + 1] = sRow[x * 4 + 1];
						dRow[1 + x * 3 + 2] = sRow[x * 4 + 0];
					}
				}
				else if (isRgba)
				{
					for (uint32_t x = 0; x < w; ++x)
					{
						dRow[1 + x * 3 + 0] = sRow[x * 4 + 0];
						dRow[1 + x * 3 + 1] = sRow[x * 4 + 1];
						dRow[1 + x * 3 + 2] = sRow[x * 4 + 2];
					}
				}
				else
				{
					for (uint32_t x = 0; x < w; ++x)
					{
						uint32_t px = 0;
						std::memcpy(&px, sRow + x * 4, 4);
						dRow[1 + x * 3 + 0] = static_cast<uint8_t>(((px >> 0) & 0x3FFu) >> 2);
						dRow[1 + x * 3 + 1] = static_cast<uint8_t>(((px >> 10) & 0x3FFu) >> 2);
						dRow[1 + x * 3 + 2] = static_cast<uint8_t>(((px >> 20) & 0x3FFu) >> 2);
					}
				}
			}
			gContext->Unmap(staging, 0);
			staging->Release();

			auto crc32 = [](const uint8_t* p, size_t len) -> uint32_t {
				uint32_t c = 0xFFFFFFFFu;
				for (size_t i = 0; i < len; ++i)
				{
					c ^= p[i];
					for (int k = 0; k < 8; ++k)
						c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
				}
				return c ^ 0xFFFFFFFFu;
			};

			std::vector<uint8_t> png;
			png.reserve(raw.size() + (raw.size() / 65535 + 4) * 5 + 128);
			const uint8_t kSig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
			png.insert(png.end(), kSig, kSig + 8);

			auto pushBe32 = [&](uint32_t v) {
				png.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
				png.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
				png.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
				png.push_back(static_cast<uint8_t>(v & 0xFF));
			};
			auto pushChunk = [&](const char tag[4], const uint8_t* data, size_t len) {
				pushBe32(static_cast<uint32_t>(len));
				const size_t crcStart = png.size();
				png.insert(png.end(), tag, tag + 4);
				if (len > 0) png.insert(png.end(), data, data + len);
				pushBe32(crc32(png.data() + crcStart, 4 + len));
			};

			uint8_t ihdr[13]{
				static_cast<uint8_t>((w >> 24) & 0xFF), static_cast<uint8_t>((w >> 16) & 0xFF),
				static_cast<uint8_t>((w >> 8) & 0xFF), static_cast<uint8_t>(w & 0xFF),
				static_cast<uint8_t>((h >> 24) & 0xFF), static_cast<uint8_t>((h >> 16) & 0xFF),
				static_cast<uint8_t>((h >> 8) & 0xFF), static_cast<uint8_t>(h & 0xFF),
				8, 2, 0, 0, 0
			};
			pushChunk("IHDR", ihdr, 13);

			// Build uncompressed zlib stream for IDAT
			std::vector<uint8_t> zstream;
			zstream.reserve(raw.size() + 64);
			zstream.push_back(0x78);
			zstream.push_back(0x01);
			uint32_t s1 = 1, s2 = 0;
			size_t offset = 0;
			while (offset < raw.size())
			{
				const size_t blk = std::min<size_t>(65535, raw.size() - offset);
				const bool last = (offset + blk == raw.size());
				zstream.push_back(last ? 0x01 : 0x00);
				zstream.push_back(static_cast<uint8_t>(blk & 0xFF));
				zstream.push_back(static_cast<uint8_t>((blk >> 8) & 0xFF));
				const uint16_t nlen = static_cast<uint16_t>(~static_cast<uint16_t>(blk));
				zstream.push_back(static_cast<uint8_t>(nlen & 0xFF));
				zstream.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFF));
				for (size_t k = 0; k < blk; ++k)
				{
					const uint8_t b = raw[offset + k];
					zstream.push_back(b);
					s1 = (s1 + b) % 65521u;
					s2 = (s2 + s1) % 65521u;
				}
				offset += blk;
			}
			const uint32_t adler = (s2 << 16) | s1;
			zstream.push_back(static_cast<uint8_t>((adler >> 24) & 0xFF));
			zstream.push_back(static_cast<uint8_t>((adler >> 16) & 0xFF));
			zstream.push_back(static_cast<uint8_t>((adler >> 8) & 0xFF));
			zstream.push_back(static_cast<uint8_t>(adler & 0xFF));
			pushChunk("IDAT", zstream.data(), zstream.size());
			pushChunk("IEND", nullptr, 0);

			CreateDirectoryW(gPhotosDir.c_str(), nullptr);
			SYSTEMTIME st{};
			GetLocalTime(&st);
			wchar_t fileName[64]{};
			swprintf_s(fileName, L"SDDE_Photo_%04u%02u%02u_%02u%02u%02u.png",
				st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
			const std::wstring fullPath = gPhotosDir + L"\\" + fileName;

			HANDLE hf = CreateFileW(fullPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (hf == INVALID_HANDLE_VALUE)
				return false;
			DWORD written = 0;
			const BOOL ok = WriteFile(hf, png.data(), static_cast<DWORD>(png.size()), &written, nullptr);
			CloseHandle(hf);
			if (!ok || written != png.size())
				return false;

			char utf8Name[128]{};
			WideCharToMultiByte(CP_UTF8, 0, fileName, -1, utf8Name, sizeof(utf8Name), nullptr, nullptr);
			outShortName = utf8Name;
			return true;
		}

		HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags)
		{
			if (gUnloading.load())
				return oPresent(pSwapChain, SyncInterval, Flags);

			std::lock_guard<std::mutex> lk(gDxMutex);
			if (!gImguiReady)
				InitImguiOnce(pSwapChain);

			// Combine audio pause events + UIHKScreenPauseMenu frame heartbeat so ESC Pause ducking never misses
			const uint64_t nowMs = GetTickCount64();
			const bool pauseMenuHeartbeat = (nowMs - gLastPauseMenuTickMs.load(std::memory_order_acquire)) < 180;
			const bool effectivePaused = gEventPauseFlag.load(std::memory_order_acquire) || pauseMenuHeartbeat;
			if (effectivePaused != gLastEffectivePaused.load(std::memory_order_relaxed))
			{
				gLastEffectivePaused.store(effectivePaused, std::memory_order_release);
				gController.SetGamePaused(effectivePaused);
			}

			// Detect MainMenu / Splash / Loading screens with sustained non-Hud debounce so 90ms screen transitions never blip audio
			static uint64_t sLastFrontendPollMs = 0;
			static uint64_t sFrontendCandidateSinceMs = 0;
			if (nowMs - sLastFrontendPollMs >= 80)
			{
				sLastFrontendPollMs = nowMs;
				bool frontendRaw = IsFrontendMenuActive();
				bool confirmImmediate = false;
				if (frontendRaw && gPdaExtra.ppScaleformScreenMgr && gPdaExtra.fnGetScaleformScreen)
				{
					void* mgr = *reinterpret_cast<void* const*>(gPdaExtra.ppScaleformScreenMgr);
					if (mgr)
					{
						using GetScreenFn = void*(__fastcall*)(void* mgr, const char* name);
						auto getScreen = reinterpret_cast<GetScreenFn>(gPdaExtra.fnGetScaleformScreen);
						static const char* const kKnownFrontend[] = { "MainMenu", "Splash", "StartMenu", "LoadScreen", "Credits" };
						for (const char* s : kKnownFrontend)
						{
							if (getScreen(mgr, s) != nullptr) { confirmImmediate = true; break; }
						}
					}
				}
				if (frontendRaw && !confirmImmediate && !gLastFrontendActive.load(std::memory_order_relaxed))
				{
					if (sFrontendCandidateSinceMs == 0)
						sFrontendCandidateSinceMs = nowMs;
					if ((nowMs - sFrontendCandidateSinceMs) < 420)
						frontendRaw = false;
				}
				else if (!frontendRaw)
				{
					sFrontendCandidateSinceMs = 0;
				}

				if (frontendRaw != gLastFrontendActive.load(std::memory_order_relaxed))
				{
					gLastFrontendActive.store(frontendRaw, std::memory_order_release);
					gController.SetFrontendMenuActive(frontendRaw);
					if (frontendRaw)
					{
						gController.SetPhoneState(false, false);
						gController.SetAndroidTelemetry(false, false, 1594.0f, 578.4f, 1.10f, 0, 0, false, false, false, "");
					}
					log::Info("Screen mode changed: frontendActive=%d", frontendRaw ? 1 : 0);
				}
			}

			// Capture raw clean world image BEFORE ImGui viewfinder draws
			if (gImguiReady && gController.ConsumeCapturePhoto())
			{
				std::string savedName;
				if (CaptureBackbufferPng(pSwapChain, savedName))
				{
					gController.NotifyPhotoCaptured(savedName);
					log::Info("Saved viewfinder photo: %s", savedName.c_str());
				}
				else
				{
					gController.SetPhoneNotice("Photo capture failed (unsupported format).", 3.5);
					log::Warn("CaptureBackbufferPng failed for current swapchain format");
				}
			}

			gController.Tick();
			ui::HandleGamepadInput(gController);

			if (gImguiReady)
			{
				if (!gRtv) CreateRtv(pSwapChain);
				if (gRtv)
				{
					ImGuiIO& io = ImGui::GetIO();
					auto stSnap = gController.GetUiSnapshot();
					const bool showCursor = stSnap.phoneHud.androidOsActive && (stSnap.phoneHud.pointerMode || io.WantTextInput);
					io.MouseDrawCursor = showCursor;
					if (showCursor) ClipCursor(nullptr);

					ImGui_ImplDX11_NewFrame();
					ImGui_ImplWin32_NewFrame();
					ImGui::NewFrame();

					ui::RenderOverlay(gController, io.DisplaySize);

					ImGui::Render();
					ID3D11RenderTargetView* prevRtv = nullptr;
					ID3D11DepthStencilView* prevDsv = nullptr;
					gContext->OMGetRenderTargets(1, &prevRtv, &prevDsv);
					gContext->OMSetRenderTargets(1, &gRtv, nullptr);
					ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
					gContext->OMSetRenderTargets(1, &prevRtv, prevDsv);
					if (prevRtv) prevRtv->Release();
					if (prevDsv) prevDsv->Release();

					static bool sFirstFrameLogged = false;
					if (!sFirstFrameLogged)
					{
						sFirstFrameLogged = true;
						log::Info("First DX11 Present overlay frame rendered cleanly");
					}
				}
			}
			return oPresent(pSwapChain, SyncInterval, Flags);
		}

		HRESULT STDMETHODCALLTYPE hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags)
		{
			std::lock_guard<std::mutex> lk(gDxMutex);
			CleanupRtv();
			return oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
		}

		bool ResolveSwapChainMethods(void*& outPresent, void*& outResizeBuffers)
		{
			WNDCLASSEXW wc{};
			wc.cbSize = sizeof(wc);
			wc.lpfnWndProc = DefWindowProcW;
			wc.hInstance = GetModuleHandleW(nullptr);
			wc.lpszClassName = L"PMPDummyDX11Wnd";
			RegisterClassExW(&wc);

			HWND dummy = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
			if (!dummy)
			{
				UnregisterClassW(wc.lpszClassName, wc.hInstance);
				return false;
			}

			DXGI_SWAP_CHAIN_DESC sd{};
			sd.BufferCount = 1;
			sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			sd.OutputWindow = dummy;
			sd.SampleDesc.Count = 1;
			sd.Windowed = TRUE;

			IDXGISwapChain* sc = nullptr;
			ID3D11Device* dev = nullptr;
			ID3D11DeviceContext* ctx = nullptr;
			D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
			HRESULT hr = D3D11CreateDeviceAndSwapChain(
				nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1,
				D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);

			bool ok = false;
			if (SUCCEEDED(hr) && sc)
			{
				void** vtable = *reinterpret_cast<void***>(sc);
				outPresent = vtable[8];
				outResizeBuffers = vtable[13];
				ok = true;
			}
			if (sc) sc->Release();
			if (ctx) ctx->Release();
			if (dev) dev->Release();
			DestroyWindow(dummy);
			UnregisterClassW(wc.lpszClassName, wc.hInstance);
			return ok;
		}
	}

	bool Install()
	{
		const std::wstring root = GetGameRootDir();
		const std::wstring logPath = root + L"\\plugins\\PhoneMusicPlayer.log";
		gPhotosDir = root + L"\\plugins\\PhoneMusic\\Photos";
		log::Init(logPath.c_str());

		if (MH_Initialize() != MH_OK)
		{
			log::Error("MH_Initialize failed");
			return false;
		}

		if (!gAudio.Init())
		{
			log::Error("AudioEngine initialization failed");
			return false;
		}
		gController.Init(root, &gAudio);

		// Wait until DX11 & game window are ready (also avoids fighting ReShade early init)
		HMODULE gameMod = GetModuleHandleW(nullptr);
		const auto* gameBytes = reinterpret_cast<const uint8_t*>(gameMod);
		scan::ModuleView modView{};
		if (scan::InspectModule(gameBytes, 0x10000000, false, modView))
		{
			log::Info("sdhdship.exe PE Timestamp=0x%08X .text=%zu .rdata=%zu",
				modView.peTimestamp, modView.textSize, modView.rdataSize);

			// 1. Pause/Resume hook (prologue AOB, or interior AOB -16 if another mod like SDRadio hooked prologue first!)
			size_t matchCnt = 0;
			uintptr_t addrEvent = scan::FindUniqueInText(modView, kSigCreateAndPlayEvent, &matchCnt);
			if (!addrEvent)
			{
				size_t intCnt = 0;
				uintptr_t intAddr = scan::FindUniqueInText(modView, kSigCreateAndPlayEventInterior, &intCnt);
				if (intAddr > kCreateAndPlayInteriorOffset)
				{
					addrEvent = intAddr - kCreateAndPlayInteriorOffset;
					log::Info("CreateAndPlayEvent resolved via interior AOB (another mod hooked prologue)");
				}
			}
			if (addrEvent)
			{
				if (MH_CreateHook(reinterpret_cast<void*>(addrEvent), reinterpret_cast<void*>(&hkCreateAndPlayEvent),
					reinterpret_cast<void**>(&oCreateAndPlayEvent)) == MH_OK)
				{
					MH_EnableHook(reinterpret_cast<void*>(addrEvent));
					log::Info("Hooked CreateAndPlayEvent (pause/resume sync) cleanly");
				}
			}
			else
			{
				log::Warn("CreateAndPlayEvent AOB not found (matches=%zu)", matchCnt);
			}

			// 2. Wei Shen Phone RTTI vtable + Scaleform injection + PDA click audio hooks
			const uintptr_t* pdaVtable = scan::FindRttiVtable(modView, ".?AVUIHK_PDAWidget@UFG@@", false);
			if (pdaVtable && pdaVtable[2] && pdaVtable[3])
			{
				scan::PdaHookTargets targets{};
				scan::ResolvePdaHooks(modView, pdaVtable[3], targets, false, 0);
				gPdaStateOffset = targets.mStateOffset;
				gPdaTargets = targets;
				scan::ResolvePdaExtraTargets(modView, pdaVtable[3], pdaVtable[2], gPdaExtra, false, 0);

				void* pUpdate = reinterpret_cast<void*>(pdaVtable[2]);
				if (MH_CreateHook(pUpdate, reinterpret_cast<void*>(&hkPdaUpdate), reinterpret_cast<void**>(&oPdaUpdate)) == MH_OK)
					MH_EnableHook(pUpdate);

				void* pHandleMsg = reinterpret_cast<void*>(pdaVtable[3]);
				if (MH_CreateHook(pHandleMsg, reinterpret_cast<void*>(&hkPdaHandleMessage), reinterpret_cast<void**>(&oPdaHandleMessage)) == MH_OK)
					MH_EnableHook(pHandleMsg);

				if (targets.fnFlashAnimateIntro &&
					MH_CreateHook(reinterpret_cast<void*>(targets.fnFlashAnimateIntro), reinterpret_cast<void*>(&hkFlashAnimateIntro),
						reinterpret_cast<void**>(&oFlashAnimateIntro)) == MH_OK)
				{
					MH_EnableHook(reinterpret_cast<void*>(targets.fnFlashAnimateIntro));
				}

				if (targets.fnFlashShowMenu &&
					MH_CreateHook(reinterpret_cast<void*>(targets.fnFlashShowMenu), reinterpret_cast<void*>(&hkFlashShowMenu),
						reinterpret_cast<void**>(&oFlashShowMenu)) == MH_OK)
				{
					MH_EnableHook(reinterpret_cast<void*>(targets.fnFlashShowMenu));
				}

				log::Info("Hooked UIHK_PDAWidget (mState=0x%zX, Intro=0x%llX, ShowMenu=0x%llX, Audio=0x%llX, PushScr=0x%llX, ShowPh=0x%llX, Mgr=0x%llX)",
					gPdaStateOffset,
					static_cast<unsigned long long>(targets.fnFlashAnimateIntro),
					static_cast<unsigned long long>(targets.fnFlashShowMenu),
					static_cast<unsigned long long>(targets.fnPlayAudioEvent),
					static_cast<unsigned long long>(targets.fnPushUIScreen),
					static_cast<unsigned long long>(gPdaExtra.pMsgShowPhone),
					static_cast<unsigned long long>(gPdaExtra.ppScaleformScreenMgr));
			}
			else
			{
				log::Warn("UIHK_PDAWidget RTTI not found; Android Phone launcher unavailable (Pause menu Music controls still active)");
			}

			// 3. UIHKScreenPauseMenu heartbeat + ProgressionTracker mission scanner (Pause & Mission auto-yield)
			const uintptr_t* pauseVtable = scan::FindRttiVtable(modView, ".?AVUIHKScreenPauseMenu@UFG@@", false);
			if (pauseVtable)
			{
				if (pauseVtable[3])
				{
					void* pPauseUpdate = reinterpret_cast<void*>(pauseVtable[3]);
					if (MH_CreateHook(pPauseUpdate, reinterpret_cast<void*>(&hkPauseMenuUpdate), reinterpret_cast<void**>(&oPauseMenuUpdate)) == MH_OK)
					{
						MH_EnableHook(pPauseUpdate);
						log::Info("Hooked UIHKScreenPauseMenu::update via RTTI (ESC Pause auto-pause active)");
					}
				}
				if (pauseVtable[1] && scan::ResolveProgressionTargets(modView, pauseVtable[1], gProgTargets, false, 0))
				{
					log::Info("Resolved ProgressionTracker mission detector (GetProg=0x%llX, GetSlice=0x%llX, pending=0x%zX, type=0x%zX)",
						static_cast<unsigned long long>(gProgTargets.fnGetProgressionTracker),
						static_cast<unsigned long long>(gProgTargets.fnGetActiveGameSlice),
						gProgTargets.pendingOffset, gProgTargets.typeOffset);
				}
			}

			// 4. Keep vanilla game Camera hooks completely untouched so Camera missions run 100% stock!
			log::Info("Vanilla mission Camera behavior preserved (zero Camera function hooks installed)");

			// 5. RawInput + SetCursorPos guard (stops camera spin when Phone pointer/search is active)
			if (MH_CreateHookApi(L"user32.dll", "GetRawInputData", reinterpret_cast<void*>(&hkGetRawInputData),
				reinterpret_cast<void**>(&oGetRawInputData)) == MH_OK)
			{
				MH_EnableHook(MH_ALL_HOOKS);
			}
			if (MH_CreateHookApi(L"user32.dll", "SetCursorPos", reinterpret_cast<void*>(&hkSetCursorPos),
				reinterpret_cast<void**>(&oSetCursorPos)) == MH_OK)
			{
				MH_EnableHook(MH_ALL_HOOKS);
			}
			log::Info("Armed RawInput & SetCursorPos camera-lock hooks cleanly");
		}

		// Wait up to 15s for DX11 to load before creating dummy swapchain
		for (int i = 0; i < 150 && !GetModuleHandleW(L"d3d11.dll"); ++i)
			Sleep(100);

		void* pPresent = nullptr;
		void* pResize = nullptr;
		if (ResolveSwapChainMethods(pPresent, pResize))
		{
			if (MH_CreateHook(pPresent, reinterpret_cast<void*>(&hkPresent), reinterpret_cast<void**>(&oPresent)) == MH_OK)
				MH_EnableHook(pPresent);
			if (MH_CreateHook(pResize, reinterpret_cast<void*>(&hkResizeBuffers), reinterpret_cast<void**>(&oResizeBuffers)) == MH_OK)
				MH_EnableHook(pResize);
			log::Info("Hooked DX11 Present & ResizeBuffers cleanly");
		}
		else
		{
			log::Error("Failed to resolve DX11 SwapChain methods");
			return false;
		}
		return true;
	}

	void Uninstall(bool processTerminating)
	{
		gUnloading.store(true);
		if (processTerminating)
		{
			// Never join worker threads, call ma_device_uninit, or block on mutexes under OS Loader Lock during ExitProcess.
			gAudio.PrepareProcessTermination();
			gController.Shutdown(true);
			log::Shutdown(true);
			return;
		}
		MH_DisableHook(MH_ALL_HOOKS);
		if (gHwnd && oWndProc)
		{
			SetWindowLongPtrW(gHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oWndProc));
			oWndProc = nullptr;
		}
		if (gImguiReady)
		{
			ui::ReleaseGpuResources();
			CleanupRtv();
			ImGui_ImplDX11_Shutdown();
			ImGui_ImplWin32_Shutdown();
			ImGui::DestroyContext();
			gImguiReady = false;
		}
		gController.Shutdown();
		gAudio.Shutdown();
		MH_Uninitialize();
		log::Shutdown();
	}
}
