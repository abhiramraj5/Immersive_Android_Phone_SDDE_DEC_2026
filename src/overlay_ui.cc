#include "imgui.h"
#include "overlay_ui.hh"
#include "wallpaper.hh"

#include <Windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace pmp::ui
{
	namespace
	{
		ImFont* gTitleFont = nullptr;

		char gSearchBuf[128]{};

		enum MusicFocusZone : int
		{
			MZ_TopBar = 0,
			MZ_Transport = 1,
			MZ_TrackList = 2
		};

		int gHomeCursor = 0;       // 0=Music, 1=Contacts, 2=Messages, 3=Reports, 4=Camera, 5=Settings
		int gMusicZone = MZ_Transport;
		int gMusicTopBtn = 1;      // 0=< Home, 1=Playlist, 2=Heart / Find
		int gMusicTransBtn = 2;    // 0=SHF, 1=|<, 2=Play, 3=>|, 4=List/NowPlaying
		int gSelectedListRow = 0;  // highlighted song row in Tracklist
		int gSettingsRow = 0;      // highlighted row in Settings (0..6)
		bool gMusicShowTracklist = false;
		bool gShowSearchBar = false;
		bool gScrollToSelected = false;
		bool gFocusSearchBox = false;
		bool gUnfocusSearchBox = false;

		ID3D11Device* gD3DDevice = nullptr;
		ID3D11ShaderResourceView* gWallpaperSrv = nullptr;
		uint32_t gWallpaperW = 0;
		uint32_t gWallpaperH = 0;
		std::string gLoadedWallpaperKey;

		void ReleaseWallpaperTexture()
		{
			if (gWallpaperSrv)
			{
				gWallpaperSrv->Release();
				gWallpaperSrv = nullptr;
			}
			gWallpaperW = 0;
			gWallpaperH = 0;
			gLoadedWallpaperKey.clear();
		}

		void EnsureWallpaperTextureLoaded(const PlayerController::UiSnapshot& snap)
		{
			const std::string& want = snap.config.wallpaperFile;
			if (want == gLoadedWallpaperKey)
				return;

			ReleaseWallpaperTexture();
			gLoadedWallpaperKey = want;
			if (want.empty() || !gD3DDevice || snap.wallpapersDir.empty())
				return;

			const int wLen = MultiByteToWideChar(CP_UTF8, 0, want.c_str(), static_cast<int>(want.size()), nullptr, 0);
			if (wLen <= 0) return;
			std::wstring wideName(static_cast<size_t>(wLen), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, want.c_str(), static_cast<int>(want.size()), wideName.data(), wLen);
			const std::wstring fullPath = snap.wallpapersDir + L"\\" + wideName;

			std::vector<uint8_t> rgba;
			uint32_t w = 0, h = 0;
			if (!DecodeWallpaperRgbaScaled(fullPath, 1024, rgba, w, h) || rgba.empty() || w == 0 || h == 0)
				return;

			D3D11_TEXTURE2D_DESC td{};
			td.Width = w;
			td.Height = h;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_IMMUTABLE;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			D3D11_SUBRESOURCE_DATA init{};
			init.pSysMem = rgba.data();
			init.SysMemPitch = w * 4;

			ID3D11Texture2D* tex = nullptr;
			if (SUCCEEDED(gD3DDevice->CreateTexture2D(&td, &init, &tex)) && tex)
			{
				D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
				srvd.Format = td.Format;
				srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				srvd.Texture2D.MipLevels = 1;
				if (SUCCEEDED(gD3DDevice->CreateShaderResourceView(tex, &srvd, &gWallpaperSrv)))
				{
					gWallpaperW = w;
					gWallpaperH = h;
				}
				tex->Release();
			}
		}

		std::mutex gKeyMutex;
		std::vector<uint32_t> gPendingNavKeys;

		struct ThemePalette
		{
			const char* label;
			ImU32 chassisOuter;
			ImU32 chassisRim;
			ImU32 glassTop;
			ImU32 glassBot;
			ImU32 cardBg;
			ImU32 cardActiveBg;
			ImU32 accentPrimary;
			ImU32 accentGold;
			ImU32 accentCoral;
			ImVec4 accentVec;
			ImVec4 goldVec;
			ImVec4 coralVec;
			ImVec4 textPrimary;
			ImVec4 textMuted;
		};

		ThemePalette GetPalette(PhoneTheme theme)
		{
			switch (theme)
			{
			case PhoneTheme::DedSecDark:
				return {
					"Triad Dragon Ink",
					IM_COL32(12, 12, 14, 255),
					IM_COL32(94, 60, 58, 225),
					IM_COL32(14, 11, 12, 238),
					IM_COL32(18, 12, 14, 246),
					IM_COL32(24, 19, 20, 220),
					IM_COL32(72, 28, 26, 236),
					IM_COL32(217, 83, 79, 255),
					IM_COL32(242, 179, 99, 255),
					IM_COL32(236, 98, 88, 255),
					ImVec4(0.85f, 0.33f, 0.31f, 1.0f),
					ImVec4(0.95f, 0.70f, 0.39f, 1.0f),
					ImVec4(0.93f, 0.38f, 0.35f, 1.0f),
					ImVec4(0.95f, 0.94f, 0.91f, 1.0f),
					ImVec4(0.62f, 0.59f, 0.57f, 1.0f)
				};
			case PhoneTheme::IFruitSlate:
				return {
					"Kowloon Graphite",
					IM_COL32(18, 20, 24, 255),
					IM_COL32(96, 102, 110, 225),
					IM_COL32(18, 22, 28, 236),
					IM_COL32(16, 19, 24, 246),
					IM_COL32(28, 32, 39, 218),
					IM_COL32(58, 50, 32, 236),
					IM_COL32(229, 178, 99, 255),
					IM_COL32(255, 226, 152, 255),
					IM_COL32(217, 83, 79, 255),
					ImVec4(0.90f, 0.70f, 0.39f, 1.0f),
					ImVec4(1.00f, 0.89f, 0.60f, 1.0f),
					ImVec4(0.85f, 0.33f, 0.31f, 1.0f),
					ImVec4(0.95f, 0.95f, 0.93f, 1.0f),
					ImVec4(0.63f, 0.64f, 0.66f, 1.0f)
				};
			case PhoneTheme::KowloonCyber:
			default:
				// Authentic 2012 Hong Kong Espresso-Obsidian & Sand-Gold (#E5B263 / #F2B33D)
				return {
					"SDDE Noir Gold",
					IM_COL32(13, 13, 15, 255),
					IM_COL32(94, 94, 98, 222),
					IM_COL32(28, 23, 17, 236),
					IM_COL32(11, 10, 10, 246),
					IM_COL32(24, 21, 18, 222),
					IM_COL32(68, 52, 24, 238),
					IM_COL32(229, 178, 99, 255),
					IM_COL32(246, 209, 128, 255),
					IM_COL32(217, 83, 79, 255),
					ImVec4(0.90f, 0.70f, 0.39f, 1.0f),
					ImVec4(0.96f, 0.82f, 0.50f, 1.0f),
					ImVec4(0.85f, 0.33f, 0.31f, 1.0f),
					ImVec4(0.96f, 0.95f, 0.92f, 1.0f),
					ImVec4(0.61f, 0.58f, 0.53f, 1.0f)
				};
			}
		}

		struct XInputGamepadState
		{
			uint32_t dwPacketNumber;
			uint16_t wButtons;
			uint8_t  bLeftTrigger;
			uint8_t  bRightTrigger;
			int16_t  sThumbLX;
			int16_t  sThumbLY;
			int16_t  sThumbRX;
			int16_t  sThumbRY;
		};
		using XInputGetStateFn = DWORD(WINAPI*)(DWORD dwUserIndex, XInputGamepadState* pState);
		XInputGetStateFn gXInputGetState = nullptr;
		bool gXInputSearched = false;
		uint16_t gPrevButtons = 0;

		void EnsureXInput()
		{
			if (gXInputSearched) return;
			gXInputSearched = true;
			const wchar_t* dlls[] = { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" };
			for (const wchar_t* d : dlls)
			{
				HMODULE m = GetModuleHandleW(d);
				if (!m) m = LoadLibraryW(d);
				if (m)
				{
					gXInputGetState = reinterpret_cast<XInputGetStateFn>(GetProcAddress(m, "XInputGetState"));
					if (gXInputGetState) break;
				}
			}
		}

		bool ContainsCaseInsensitive(const std::string& hay, const char* needle)
		{
			if (!needle || !*needle) return true;
			size_t nLen = std::strlen(needle);
			if (nLen > hay.size()) return false;
			for (size_t i = 0; i <= hay.size() - nLen; ++i)
			{
				bool match = true;
				for (size_t j = 0; j < nLen; ++j)
				{
					if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
					    std::tolower(static_cast<unsigned char>(needle[j])))
					{
						match = false;
						break;
					}
				}
				if (match) return true;
			}
			return false;
		}

		void FormatTime(double sec, char* out, size_t outSize)
		{
			if (sec < 0.0) sec = 0.0;
			int total = static_cast<int>(sec);
			std::snprintf(out, outSize, "%d:%02d", total / 60, total % 60);
		}

		const char* DistrictLabel(int code)
		{
			switch (code)
			{
			case 1:  return "North Point · HK";
			case 2:  return "Central · HK";
			case 3:  return "Aberdeen · HK";
			case 4:  return "Kennedy Town · HK";
			default: return "Hong Kong";
			}
		}

		void PushTitleFont()
		{
			if (gTitleFont) ImGui::PushFont(gTitleFont);
		}

		void PopTitleFont()
		{
			if (gTitleFont) ImGui::PopFont();
		}

		std::vector<size_t> FilterVisibleQueue(const PlayerController::UiSnapshot& snap)
		{
			std::vector<size_t> out;
			out.reserve(snap.activeTrackIndices.size());
			for (size_t qPos = 0; qPos < snap.activeTrackIndices.size(); ++qPos)
			{
				const TrackInfo& t = snap.tracks[snap.activeTrackIndices[qPos]];
				if (ContainsCaseInsensitive(t.title, gSearchBuf) ||
				    ContainsCaseInsensitive(t.artist, gSearchBuf) ||
				    ContainsCaseInsensitive(t.folder, gSearchBuf))
				{
					out.push_back(qPos);
				}
			}
			return out;
		}

		void CyclePlaylistTab(PlayerController& controller, const PlayerController::UiSnapshot& snap, int delta)
		{
			if (snap.tabs.empty()) return;
			int idx = 0;
			for (size_t i = 0; i < snap.tabs.size(); ++i)
			{
				if (snap.tabs[i].name == snap.activePlaylist) { idx = static_cast<int>(i); break; }
			}
			const int count = static_cast<int>(snap.tabs.size());
			idx = ((idx + delta) % count + count) % count;
			controller.SelectPlaylist(snap.tabs[static_cast<size_t>(idx)].name);
			controller.RequestClickSfx();
			gSelectedListRow = 0;
			gScrollToSelected = true;
		}

		void DrawEllipsizedText(ImDrawList* dl, const ImVec2& pos, float maxW, ImU32 col, const char* text)
		{
			if (!text || !*text || maxW <= 6.0f) return;
			const ImVec2 fullSz = ImGui::CalcTextSize(text);
			if (fullSz.x <= maxW)
			{
				dl->AddText(pos, col, text);
				return;
			}
			const float ellipW = ImGui::CalcTextSize("...").x;
			const float targetW = std::max(0.0f, maxW - ellipW);
			std::string s(text);
			while (!s.empty())
			{
				// Step back across UTF-8 continuation bytes so non-ASCII titles never split mid-codepoint
				s.pop_back();
				while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0u) == 0x80u)
					s.pop_back();
				if (ImGui::CalcTextSize(s.c_str()).x <= targetW)
					break;
			}
			s += "...";
			dl->AddText(pos, col, s.c_str());
		}

		void RenderCenteredClampedText(const char* text, float availW, const ImVec4& col, bool titleFont = false)
		{
			if (!text || !*text) return;
			if (titleFont) PushTitleFont();
			const ImVec2 ts = ImGui::CalcTextSize(text);
			float scale = 1.0f;
			if (ts.x > availW && ts.x > 1.0f)
				scale = std::clamp((availW - 6.0f) / ts.x, 0.78f, 1.0f);
			std::string displayBuf(text);
			if (ts.x * scale > availW - 2.0f)
			{
				const float ellipW = ImGui::CalcTextSize("...").x * scale;
				const float targetW = std::max(8.0f, (availW - 4.0f) / scale - ellipW / scale);
				while (!displayBuf.empty())
				{
					displayBuf.pop_back();
					while (!displayBuf.empty() && (static_cast<unsigned char>(displayBuf.back()) & 0xC0u) == 0x80u)
						displayBuf.pop_back();
					if (ImGui::CalcTextSize(displayBuf.c_str()).x <= targetW)
						break;
				}
				displayBuf += "...";
			}
			if (scale < 0.99f) ImGui::SetWindowFontScale(scale);
			const float drawW = ImGui::CalcTextSize(displayBuf.c_str()).x * scale;
			if (drawW < availW)
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availW - drawW) * 0.5f);
			ImGui::TextColored(col, "%s", displayBuf.c_str());
			if (scale < 0.99f) ImGui::SetWindowFontScale(1.0f);
			if (titleFont) PopTitleFont();
		}

		void DrawFocusFrame(ImDrawList* dl, const ImVec2& a, const ImVec2& b, bool focused, float r, float uis)
		{
			if (!focused) return;
			dl->AddRectFilled(a, b, IM_COL32(255, 200, 64, 42), r);
			dl->AddRect(a, b, IM_COL32(255, 204, 68, 255), r, 0, std::max(2.0f, 2.3f * uis));
		}

		// Authentic Sleeping Dogs HK Smartphone Vector App Icons (6 core apps: Music, Contacts, Messages, Reports, Camera, Settings)
		void DrawVectorAppIcon(ImDrawList* dl, int appId, const ImVec2& c, float r, ImU32 accentCol, bool badgeDot)
		{
			const ImU32 ivory = IM_COL32(244, 240, 232, 248);
			switch (appId)
			{
			case 0: // Music: Beamed 8th note
			{
				const float rr = r * 0.24f;
				const float sw = std::max(1.8f, r * 0.14f);
				ImVec2 hL(c.x - r * 0.28f, c.y + r * 0.34f);
				ImVec2 hR(c.x + r * 0.28f, c.y + r * 0.22f);
				ImVec2 tL(hL.x + rr * 0.45f, c.y - r * 0.42f);
				ImVec2 tR(hR.x + rr * 0.45f, c.y - r * 0.54f);
				dl->AddQuadFilled(tL, ImVec2(tR.x + sw, tR.y), ImVec2(tR.x + sw, tR.y + sw * 1.4f), ImVec2(tL.x, tL.y + sw * 1.4f), ivory);
				dl->AddRectFilled(tL, ImVec2(tL.x + sw, hL.y), ivory);
				dl->AddRectFilled(tR, ImVec2(tR.x + sw, hR.y), ivory);
				dl->AddCircleFilled(hL, rr, ivory, 14);
				dl->AddCircleFilled(hR, rr, ivory, 14);
				if (badgeDot)
					dl->AddCircleFilled(ImVec2(c.x + r * 0.72f, c.y - r * 0.72f), r * 0.18f, IM_COL32(82, 224, 132, 255), 10);
				break;
			}
			case 1: // Contacts
				dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.26f), r * 0.26f, ivory, 14);
				dl->AddRectFilled(ImVec2(c.x - r * 0.46f, c.y + r * 0.12f), ImVec2(c.x + r * 0.46f, c.y + r * 0.56f), ivory, r * 0.25f, ImDrawFlags_RoundCornersTop);
				break;
			case 2: // Messages
				dl->AddRectFilled(ImVec2(c.x - r * 0.62f, c.y - r * 0.45f), ImVec2(c.x + r * 0.62f, c.y + r * 0.34f), ivory, r * 0.24f);
				dl->AddTriangleFilled(ImVec2(c.x - r * 0.34f, c.y + r * 0.30f), ImVec2(c.x - r * 0.08f, c.y + r * 0.30f), ImVec2(c.x - r * 0.38f, c.y + r * 0.62f), ivory);
				dl->AddCircleFilled(ImVec2(c.x - r * 0.26f, c.y - r * 0.06f), r * 0.08f, IM_COL32(20, 18, 16, 255));
				dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.06f), r * 0.08f, IM_COL32(20, 18, 16, 255));
				dl->AddCircleFilled(ImVec2(c.x + r * 0.26f, c.y - r * 0.06f), r * 0.08f, IM_COL32(20, 18, 16, 255));
				if (badgeDot)
					dl->AddCircleFilled(ImVec2(c.x + r * 0.72f, c.y - r * 0.64f), r * 0.18f, accentCol, 10);
				break;
			case 3: // Reports / Police Case Files
			{
				const float sw = std::max(1.4f, r * 0.10f);
				dl->AddRect(ImVec2(c.x - r * 0.48f, c.y - r * 0.58f), ImVec2(c.x + r * 0.48f, c.y + r * 0.58f), ivory, r * 0.12f, 0, sw);
				dl->AddRectFilled(ImVec2(c.x - r * 0.24f, c.y - r * 0.70f), ImVec2(c.x + r * 0.24f, c.y - r * 0.46f), accentCol, r * 0.08f);
				dl->AddLine(ImVec2(c.x - r * 0.26f, c.y - r * 0.16f), ImVec2(c.x + r * 0.26f, c.y - r * 0.16f), accentCol, sw);
				dl->AddLine(ImVec2(c.x - r * 0.26f, c.y + r * 0.10f), ImVec2(c.x + r * 0.26f, c.y + r * 0.10f), ivory, sw);
				dl->AddLine(ImVec2(c.x - r * 0.26f, c.y + r * 0.34f), ImVec2(c.x + r * 0.10f, c.y + r * 0.34f), ivory, sw);
				if (badgeDot)
					dl->AddCircleFilled(ImVec2(c.x + r * 0.68f, c.y - r * 0.64f), r * 0.19f, IM_COL32(236, 98, 88, 255), 10);
				break;
			}
			case 4: // Camera (Viewfinder)
				dl->AddRect(ImVec2(c.x - r * 0.64f, c.y - r * 0.42f), ImVec2(c.x + r * 0.64f, c.y + r * 0.48f), ivory, r * 0.18f, 0, std::max(1.5f, r * 0.11f));
				dl->AddCircle(ImVec2(c.x, c.y + r * 0.04f), r * 0.26f, accentCol, 16, std::max(1.6f, r * 0.12f));
				break;
			case 5: // Audio Setup sliders
			default:
				for (int s = -1; s <= 1; ++s)
				{
					const float y = c.y + s * r * 0.36f;
					dl->AddLine(ImVec2(c.x - r * 0.54f, y), ImVec2(c.x + r * 0.54f, y), ivory, std::max(1.4f, r * 0.10f));
					const float kx = c.x + (s == 0 ? -r * 0.22f : r * 0.22f);
					dl->AddCircleFilled(ImVec2(kx, y), r * 0.16f, accentCol, 12);
				}
				break;
			}
		}

		void ExecuteHomeApp(PlayerController& controller, int slot)
		{
			controller.RequestClickSfx();
			const auto snap = controller.GetUiSnapshot();
			switch (slot)
			{
			case 0:
				gMusicShowTracklist = !snap.playback.hasTrack;
				gMusicZone = gMusicShowTracklist ? MZ_TrackList : MZ_Transport;
				gShowSearchBar = (gSearchBuf[0] != '\0');
				controller.SetAndroidScreen(AndroidScreen::Music);
				break;
			case 1: controller.RequestPhoneAction(PhoneActionRequest::Contacts); break;
			case 2: controller.RequestPhoneAction(PhoneActionRequest::Messages); break;
			case 3: controller.RequestPhoneAction(PhoneActionRequest::Reports); break;
			case 4: controller.RequestPhoneAction(PhoneActionRequest::Camera); break;
			case 5:
				gSettingsRow = 0;
				controller.SetAndroidScreen(AndroidScreen::Settings);
				break;
			default: break;
			}
		}

		void ActivateSettingsRow(PlayerController& controller, const PlayerController::UiSnapshot& snap, int delta)
		{
			controller.RequestClickSfx();
			switch (gSettingsRow)
			{
			case 0: controller.SetMusicSourcePhoneApp(!snap.config.usePhoneMusicApp); break;
			case 1: controller.SetVolume(snap.config.volume + (delta >= 0 ? 5 : -5)); break;
			case 2: controller.CycleWallpaper(delta); break;
			case 3:
			{
				int hm = (static_cast<int>(snap.config.miniHudMode) + (delta >= 0 ? 1 : 2)) % 3;
				controller.SetMiniHudMode(static_cast<MiniHudMode>(hm));
				break;
			}
			case 4:
				controller.SetMiniHudCorner(snap.config.miniHudCorner == MiniHudCorner::TopRight
					? MiniHudCorner::BottomLeft : MiniHudCorner::TopRight);
				break;
			case 5: controller.RescanLibrary(); break;
			default: break;
			}
		}

		void DrainPhoneNavKeys(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const std::vector<size_t>& visibleQueuePositions)
		{
			std::vector<uint32_t> keys;
			{
				std::lock_guard<std::mutex> lk(gKeyMutex);
				keys.swap(gPendingNavKeys);
			}
			if (keys.empty()) return;

			const AndroidScreen scr = snap.phoneHud.screen;

			for (uint32_t vk : keys)
			{
				if (ImGui::GetIO().WantTextInput)
				{
					if (vk == VK_ESCAPE || vk == VK_RETURN)
						gUnfocusSearchBox = true;
					continue;
				}

				if (vk == 'M') { controller.RequestClickSfx(); controller.TogglePointerMode(); continue; }
				if (vk == VK_SPACE && scr != AndroidScreen::Camera)
				{
					controller.TogglePlayPause();
					controller.RequestClickSfx();
					continue;
				}
				if (vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS || vk == VK_SUBTRACT)
				{
					const int step = (vk == VK_OEM_PLUS || vk == VK_ADD) ? 5 : -5;
					const int nextVol = std::clamp(controller.GetUiSnapshot().config.volume + step, 0, 100);
					controller.SetVolume(nextVol);
					controller.RequestClickSfx();
					char vMsg[32]{};
					std::snprintf(vMsg, sizeof(vMsg), "Volume: %d%%", nextVol);
					controller.SetPhoneNotice(vMsg, 1.5);
					continue;
				}

				if (scr == AndroidScreen::Home)
				{
					const int cols = 2;
					const int rows = 3;
					int col = gHomeCursor % cols;
					int row = gHomeCursor / cols;
					if (vk == VK_RIGHT) { col = (col + 1) % cols; gHomeCursor = row * cols + col; controller.RequestClickSfx(); }
					else if (vk == VK_LEFT) { col = (col + cols - 1) % cols; gHomeCursor = row * cols + col; controller.RequestClickSfx(); }
					else if (vk == VK_DOWN) { row = (row + 1) % rows; gHomeCursor = row * cols + col; controller.RequestClickSfx(); }
					else if (vk == VK_UP) { row = (row + rows - 1) % rows; gHomeCursor = row * cols + col; controller.RequestClickSfx(); }
					else if (vk == VK_RETURN) { ExecuteHomeApp(controller, gHomeCursor); }
					else if (vk == VK_BACK || vk == VK_ESCAPE) { controller.RequestPhoneAction(PhoneActionRequest::ClosePhone); }
				}
				else if (scr == AndroidScreen::Music)
				{
					if (vk == VK_TAB)
					{
						gMusicShowTracklist = !gMusicShowTracklist;
						gMusicZone = gMusicShowTracklist ? MZ_TrackList : MZ_Transport;
						if (gMusicShowTracklist) gScrollToSelected = true;
						controller.RequestClickSfx();
						continue;
					}

					if (vk == VK_BACK || vk == VK_ESCAPE)
					{
						controller.RequestClickSfx();
						if (gMusicShowTracklist)
						{
							if (gShowSearchBar && gSearchBuf[0] == '\0')
								gShowSearchBar = false;
							else
							{
								gMusicShowTracklist = false;
								gMusicZone = MZ_Transport;
							}
						}
						else
						{
							controller.SetAndroidScreen(AndroidScreen::Home);
						}
						continue;
					}

					if (vk == VK_OEM_2)
					{
						gMusicShowTracklist = true;
						gShowSearchBar = true;
						gMusicZone = MZ_TopBar;
						gMusicTopBtn = 2;
						gFocusSearchBox = true;
						controller.RequestClickSfx();
						continue;
					}

					if (gMusicZone == MZ_TopBar)
					{
						if (vk == VK_LEFT) { gMusicTopBtn = (gMusicTopBtn + 2) % 3; controller.RequestClickSfx(); }
						else if (vk == VK_RIGHT) { gMusicTopBtn = (gMusicTopBtn + 1) % 3; controller.RequestClickSfx(); }
						else if (vk == VK_DOWN)
						{
							gMusicZone = (!snap.phoneHud.isLandscape && gMusicShowTracklist) ? MZ_TrackList : MZ_Transport;
							if (gMusicZone == MZ_TrackList) gScrollToSelected = true;
							controller.RequestClickSfx();
						}
						else if (vk == VK_RETURN)
						{
							controller.RequestClickSfx();
							if (gMusicTopBtn == 0)
							{
								controller.SetAndroidScreen(AndroidScreen::Home);
							}
							else if (gMusicTopBtn == 1)
							{
								CyclePlaylistTab(controller, snap, +1);
							}
							else
							{
								if (!snap.phoneHud.isLandscape && !gMusicShowTracklist)
								{
									if (snap.currentGlobalIndex != static_cast<size_t>(-1))
										controller.ToggleLikeTrack(snap.currentGlobalIndex);
								}
								else
								{
									gShowSearchBar = !gShowSearchBar;
									if (gShowSearchBar) gFocusSearchBox = true;
								}
							}
						}
					}
					else if (gMusicZone == MZ_Transport)
					{
						if (vk == VK_LEFT) { gMusicTransBtn = (gMusicTransBtn + 4) % 5; controller.RequestClickSfx(); }
						else if (vk == VK_RIGHT) { gMusicTransBtn = (gMusicTransBtn + 1) % 5; controller.RequestClickSfx(); }
						else if (vk == VK_UP)
						{
							if (!snap.phoneHud.isLandscape && gMusicShowTracklist)
							{
								gMusicZone = MZ_TrackList;
								gScrollToSelected = true;
							}
							else
							{
								gMusicZone = MZ_TopBar;
							}
							controller.RequestClickSfx();
						}
						else if (vk == VK_DOWN)
						{
							if (!snap.phoneHud.isLandscape && !gMusicShowTracklist)
							{
								gMusicShowTracklist = true;
								gMusicZone = MZ_TrackList;
								gScrollToSelected = true;
							}
							else
							{
								gMusicZone = MZ_TrackList;
								gScrollToSelected = true;
							}
							controller.RequestClickSfx();
						}
						else if (vk == VK_RETURN)
						{
							controller.RequestClickSfx();
							if (gMusicTransBtn == 0) controller.SetShuffle(!snap.config.shuffle);
							else if (gMusicTransBtn == 1) controller.PrevTrack();
							else if (gMusicTransBtn == 2) controller.TogglePlayPause();
							else if (gMusicTransBtn == 3) controller.NextTrack();
							else
							{
								gMusicShowTracklist = !gMusicShowTracklist;
								if (gMusicShowTracklist)
								{
									gMusicZone = MZ_TrackList;
									gScrollToSelected = true;
								}
							}
						}
					}
					else // MZ_TrackList
					{
						if (vk == VK_DOWN)
						{
							if (!visibleQueuePositions.empty() && gSelectedListRow + 1 < static_cast<int>(visibleQueuePositions.size()))
							{
								++gSelectedListRow;
								gScrollToSelected = true;
							}
							else
							{
								gMusicZone = MZ_Transport;
								gMusicTransBtn = 4;
							}
							controller.RequestClickSfx();
						}
						else if (vk == VK_UP)
						{
							if (gSelectedListRow <= 0 || visibleQueuePositions.empty())
							{
								gMusicZone = MZ_TopBar;
							}
							else
							{
								--gSelectedListRow;
								gScrollToSelected = true;
							}
							controller.RequestClickSfx();
						}
						else if (vk == VK_LEFT) { CyclePlaylistTab(controller, snap, -1); }
						else if (vk == VK_RIGHT) { CyclePlaylistTab(controller, snap, +1); }
						else if (vk == VK_RETURN)
						{
							if (gSelectedListRow >= 0 && static_cast<size_t>(gSelectedListRow) < visibleQueuePositions.size())
							{
								controller.PlayIndexInActivePlaylist(visibleQueuePositions[static_cast<size_t>(gSelectedListRow)]);
								controller.RequestClickSfx();
							}
							else
							{
								controller.TogglePlayPause();
							}
						}
						else if (vk == 'F' || vk == 'H')
						{
							size_t targetIdx = snap.currentGlobalIndex;
							if (gSelectedListRow >= 0 && static_cast<size_t>(gSelectedListRow) < visibleQueuePositions.size())
								targetIdx = snap.activeTrackIndices[visibleQueuePositions[static_cast<size_t>(gSelectedListRow)]];
							if (targetIdx != static_cast<size_t>(-1))
							{
								controller.ToggleLikeTrack(targetIdx);
								controller.RequestClickSfx();
							}
						}
						else if (vk == 'N')
						{
							if (gSelectedListRow >= 0 && static_cast<size_t>(gSelectedListRow) < visibleQueuePositions.size())
							{
								size_t gi = snap.activeTrackIndices[visibleQueuePositions[static_cast<size_t>(gSelectedListRow)]];
								controller.QueuePlayNext(gi);
								controller.RequestClickSfx();
							}
						}
						else if (vk == VK_PRIOR || vk == VK_NEXT)
						{
							if (gSelectedListRow >= 0 && static_cast<size_t>(gSelectedListRow) < visibleQueuePositions.size())
							{
								const size_t qPos = visibleQueuePositions[static_cast<size_t>(gSelectedListRow)];
								const int delta = (vk == VK_PRIOR) ? -1 : +1;
								controller.MoveQueuePosition(qPos, delta);
								gSelectedListRow = std::clamp(gSelectedListRow + delta, 0, std::max(0, static_cast<int>(visibleQueuePositions.size()) - 1));
								gScrollToSelected = true;
								controller.RequestClickSfx();
							}
						}
					}
				}
				else if (scr == AndroidScreen::Settings)
				{
					if (vk == VK_DOWN) { gSettingsRow = (gSettingsRow + 1) % 6; controller.RequestClickSfx(); }
					else if (vk == VK_UP) { gSettingsRow = (gSettingsRow + 5) % 6; controller.RequestClickSfx(); }
					else if (vk == VK_RIGHT || vk == VK_RETURN) { ActivateSettingsRow(controller, snap, +1); }
					else if (vk == VK_LEFT) { ActivateSettingsRow(controller, snap, -1); }
					else if (vk == VK_BACK || vk == VK_ESCAPE)
					{
						controller.RequestClickSfx();
						controller.SetAndroidScreen(AndroidScreen::Home);
					}
				}
				else if (scr == AndroidScreen::Camera)
				{
					if (vk == VK_RETURN || vk == VK_SPACE)
					{
						controller.RequestClickSfx();
						controller.RequestCapturePhoto();
					}
					else if (vk == VK_BACK || vk == VK_ESCAPE)
					{
						controller.RequestClickSfx();
						controller.SetAndroidScreen(AndroidScreen::Home);
					}
				}
			}
		}

		// Golden Waveform Progress Bar + Timestamps modeled cleanly after Screenshot 2026-12-13 080434.png
		void RenderGoldenWaveformBar(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			float width,
			float uiScale)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const ImVec2 p0 = ImGui::GetCursorScreenPos();
			const float waveH = 26.0f * uiScale;

			ImGui::InvisibleButton("##WaveSeek", ImVec2(width, waveH));
			if (ImGui::IsItemActive() || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)))
			{
				if (snap.playback.hasTrack && snap.playback.durationSec > 0.5)
				{
					float t = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / std::max(1.0f, width), 0.0f, 1.0f);
					controller.Seek(static_cast<double>(t) * snap.playback.durationSec);
				}
			}

			const float prog = (snap.playback.hasTrack && snap.playback.durationSec > 0.1)
				? std::clamp(static_cast<float>(snap.playback.positionSec / snap.playback.durationSec), 0.0f, 1.0f)
				: 0.0f;

			static constexpr float kBarHeights[28] = {
				0.26f, 0.42f, 0.68f, 0.36f, 0.85f, 0.55f, 0.94f, 0.48f,
				0.74f, 0.34f, 0.60f, 0.90f, 0.52f, 0.78f, 0.40f, 0.66f,
				0.88f, 0.46f, 0.72f, 0.32f, 0.58f, 0.82f, 0.50f, 0.64f,
				0.38f, 0.70f, 0.44f, 0.28f
			};
			const int nBars = 28;
			const float step = width / static_cast<float>(nBars);
			const float barW = std::max(2.0f, step * 0.52f);
			const float midY = p0.y + waveH * 0.52f;
			const ImU32 mutedCol = IM_COL32(78, 72, 62, 165);

			for (int i = 0; i < nBars; ++i)
			{
				const float frac = static_cast<float>(i) / static_cast<float>(nBars - 1);
				const float h = waveH * 0.44f * kBarHeights[i];
				const float bx = p0.x + i * step + (step - barW) * 0.5f;
				const ImU32 col = (snap.playback.hasTrack && frac <= prog) ? pal.accentPrimary : mutedCol;
				dl->AddRectFilled(ImVec2(bx, midY - h), ImVec2(bx + barW, midY + h * 0.65f), col, 1.2f);
			}

			char curB[16]{}, durB[16]{};
			FormatTime(snap.playback.positionSec, curB, sizeof(curB));
			FormatTime(snap.playback.durationSec, durB, sizeof(durB));
			ImGui::TextColored(pal.textMuted, "%s", curB);
			const float dw = ImGui::CalcTextSize(durB).x;
			ImGui::SameLine(std::max(60.0f, width - dw + 4.0f));
			ImGui::TextColored(pal.textMuted, "%s", durB);
		}

		// Interactive Rounded Floating Capsule Dock (`SHF | |< | Gold Play/Pause | >| | List`) matching Screenshot 080434.png
		void RenderBottomCapsuleDock(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			float width,
			float uiScale,
			bool zoneFocused,
			bool listHighlighted)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const ImVec2 p0 = ImGui::GetCursorScreenPos();
			const float dockH = 40.0f * uiScale;
			const float pillR = dockH * 0.5f;
			dl->AddRectFilled(ImVec2(p0.x + 1.0f, p0.y + 2.0f), ImVec2(p0.x + width - 1.0f, p0.y + dockH + 2.0f), IM_COL32(0, 0, 0, 110), pillR);
			dl->AddRectFilled(p0, ImVec2(p0.x + width, p0.y + dockH), IM_COL32(28, 25, 22, 244), pillR);
			dl->AddRect(p0, ImVec2(p0.x + width, p0.y + dockH),
				zoneFocused ? IM_COL32(229, 178, 99, 185) : IM_COL32(124, 108, 84, 115), pillR);

			const float cy = p0.y + dockH * 0.5f;
			const float slotW = width / 5.0f;
			const float playR = 15.5f * uiScale;
			const ImU32 ivory = IM_COL32(244, 240, 232, 248);
			const ImU32 darkIcon = IM_COL32(16, 14, 12, 255);

			for (int b = 0; b < 5; ++b)
			{
				const ImVec2 hit0(p0.x + slotW * b + 3.0f, p0.y + 3.0f);
				const ImVec2 hit1(p0.x + slotW * (b + 1) - 3.0f, p0.y + dockH - 3.0f);
				const float cx = (hit0.x + hit1.x) * 0.5f;

				ImGui::SetCursorScreenPos(ImVec2(p0.x + slotW * b, p0.y));
				ImGui::PushID(500 + b);
				if (ImGui::InvisibleButton("##DockBtn", ImVec2(slotW, dockH)))
				{
					gMusicZone = MZ_Transport;
					gMusicTransBtn = b;
					controller.RequestClickSfx();
					if (b == 0) controller.SetShuffle(!snap.config.shuffle);
					else if (b == 1) controller.PrevTrack();
					else if (b == 2) controller.TogglePlayPause();
					else if (b == 3) controller.NextTrack();
					else
					{
						gMusicShowTracklist = !gMusicShowTracklist;
						if (gMusicShowTracklist) { gMusicZone = MZ_TrackList; gScrollToSelected = true; }
					}
				}
				ImGui::PopID();

				const bool btnFocused = zoneFocused && (gMusicTransBtn == b);
				const bool hov = ImGui::IsItemHovered();
				DrawFocusFrame(dl, hit0, hit1, btnFocused, (b == 0 || b == 4) ? pillR * 0.72f : 8.0f * uiScale, uiScale);

				if (b == 2)
				{
					const ImU32 circCol = btnFocused ? IM_COL32(255, 214, 96, 255) : (hov ? pal.accentGold : pal.accentPrimary);
					dl->AddCircleFilled(ImVec2(cx, cy), playR, circCol, 28);
					if (snap.playback.isPlaying)
					{
						const float bw = 2.6f * uiScale;
						const float bh = 5.6f * uiScale;
						dl->AddRectFilled(ImVec2(cx - bw * 1.45f, cy - bh), ImVec2(cx - bw * 0.45f, cy + bh), darkIcon, 1.0f);
						dl->AddRectFilled(ImVec2(cx + bw * 0.45f, cy - bh), ImVec2(cx + bw * 1.45f, cy + bh), darkIcon, 1.0f);
					}
					else
					{
						const float tr = 5.8f * uiScale;
						dl->AddTriangleFilled(
							ImVec2(cx - tr * 0.45f, cy - tr),
							ImVec2(cx - tr * 0.45f, cy + tr),
							ImVec2(cx + tr * 0.95f, cy),
							darkIcon);
					}
				}
				else if (b == 4)
				{
					const ImU32 listCol = (btnFocused || hov || listHighlighted) ? IM_COL32(255, 216, 108, 255) : ivory;
					const float hw = 6.2f * uiScale;
					const float dy = 4.0f * uiScale;
					const float lt = std::max(1.6f, 1.8f * uiScale);
					for (int r = -1; r <= 1; ++r)
						dl->AddLine(ImVec2(cx - hw, cy + r * dy), ImVec2(cx + hw, cy + r * dy), listCol, lt);
				}
				else
				{
					const char* txt = nullptr;
					ImU32 col = (btnFocused || hov) ? IM_COL32(255, 224, 128, 255) : ivory;
					if (b == 0)
					{
						txt = snap.config.shuffle ? "SHF" : "SEQ";
						if (!btnFocused)
							col = snap.config.shuffle ? pal.accentPrimary : IM_COL32(158, 152, 144, 215);
					}
					else if (b == 1) txt = "|<";
					else txt = ">|";
					const ImVec2 ts = ImGui::CalcTextSize(txt);
					dl->AddText(ImVec2(cx - ts.x * 0.5f, cy - ts.y * 0.5f), col, txt);
				}
			}
			ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + dockH + 3.0f * uiScale));
		}

		void RenderAlbumCoverCard(ImDrawList* dl,
			const ImVec2& center,
			float size,
			const ThemePalette& pal,
			const PlayerController::UiSnapshot& snap,
			double nowSec)
		{
			const float hs = size * 0.5f;
			const ImVec2 c0(center.x - hs, center.y - hs);
			const ImVec2 c1(center.x + hs, center.y + hs);
			const float r = 10.0f * (size / 132.0f);

			dl->AddRectFilled(ImVec2(c0.x + 2, c0.y + 4), ImVec2(c1.x + 3, c1.y + 6), IM_COL32(0, 0, 0, 128), r);
			dl->AddRectFilledMultiColor(c0, c1,
				IM_COL32(46, 34, 20, 244), IM_COL32(34, 26, 17, 244),
				IM_COL32(14, 12, 11, 248), IM_COL32(18, 15, 13, 248));
			dl->AddRect(c0, c1, IM_COL32(229, 178, 99, 108), r, 0, 1.3f);

			// Minimalist Vinyl Disc + Warm HK Gold Label
			const float discR = size * 0.34f;
			dl->AddCircleFilled(center, discR, IM_COL32(12, 12, 14, 238), 40);
			dl->AddCircle(center, discR * 0.92f, IM_COL32(58, 52, 44, 120), 36, 1.0f);
			dl->AddCircle(center, discR * 0.70f, IM_COL32(72, 62, 46, 110), 32, 1.0f);
			dl->AddCircle(center, discR * 0.44f, pal.accentPrimary, 24, 1.6f);
			dl->AddCircleFilled(center, discR * 0.16f, pal.accentGold, 16);

			if (snap.playback.isPlaying)
			{
				const float eqW = size * 0.56f;
				const float eqX0 = center.x - eqW * 0.5f;
				const float eqBaseY = c1.y - 8.0f;
				const int bars = 12;
				const float step = eqW / static_cast<float>(bars);
				for (int i = 0; i < bars; ++i)
				{
					const float ph = static_cast<float>(std::fabs(std::sin(nowSec * 4.4 + i * 0.72)));
					const float bh = 3.0f + ph * (size * 0.11f);
					dl->AddRectFilled(
						ImVec2(eqX0 + i * step + 1.0f, eqBaseY - bh),
						ImVec2(eqX0 + (i + 1) * step - 1.5f, eqBaseY),
						IM_COL32(229, 178, 99, 200), 1.0f);
				}
			}

			if (snap.playback.hasTrack)
			{
				const size_t totalCnt = std::max<size_t>(1, snap.activeTrackIndices.size());
				const size_t posShown = std::min(snap.queueCursor + 1, totalCnt);
				char idxBuf[24]{};
				std::snprintf(idxBuf, sizeof(idxBuf), "%zu/%zu", posShown, totalCnt);
				dl->AddText(ImVec2(c0.x + 7.0f, c0.y + 5.0f), IM_COL32(229, 178, 99, 195), idxBuf);
			}
		}

		// Clean Raised Tracklist Sheet (Screenshot 080434.png Right) with zero text/timestamp collision or bottom clipping
		void RenderCleanTracklistSheet(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			const std::vector<size_t>& visibleQueuePositions,
			float width,
			float height,
			float uiScale,
			bool listFocused)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const ImVec2 s0 = ImGui::GetCursorScreenPos();
			const float sheetR = 9.0f * uiScale;
			dl->AddRectFilledMultiColor(s0, ImVec2(s0.x + width, s0.y + height),
				IM_COL32(25, 22, 18, 240), IM_COL32(25, 22, 18, 240),
				IM_COL32(14, 13, 12, 244), IM_COL32(14, 13, 12, 244));
			dl->AddRect(s0, ImVec2(s0.x + width, s0.y + height),
				listFocused ? IM_COL32(229, 178, 99, 145) : IM_COL32(104, 96, 84, 95), sheetR);

			// Top subtle handle pill matching Screenshot 080434.png right sheet
			const float pillW = 28.0f * uiScale;
			const float pillH = 2.6f * uiScale;
			dl->AddRectFilled(
				ImVec2(s0.x + (width - pillW) * 0.5f, s0.y + 5.0f * uiScale),
				ImVec2(s0.x + (width + pillW) * 0.5f, s0.y + 5.0f * uiScale + pillH),
				IM_COL32(229, 178, 99, 128), pillH * 0.5f);

			const float topInset = 11.0f * uiScale;
			const float botInset = 5.0f * uiScale;
			ImGui::SetCursorScreenPos(ImVec2(s0.x + 5.0f * uiScale, s0.y + topInset));
			if (ImGui::BeginChild("##CleanTrackRows", ImVec2(width - 10.0f * uiScale, std::max(32.0f, height - topInset - botInset)), false))
			{
				if (snap.tracks.empty())
				{
					ImGui::TextDisabled("Drop MP3/FLAC/M4A in");
					ImGui::TextDisabled("plugins\\PhoneMusic\\<Folder>\\");
				}
				else if (visibleQueuePositions.empty())
				{
					ImGui::TextDisabled("No tracks match search.");
				}
				else
				{
					if (gSelectedListRow >= static_cast<int>(visibleQueuePositions.size()))
						gSelectedListRow = std::max(0, static_cast<int>(visibleQueuePositions.size()) - 1);

					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(visibleQueuePositions.size()));
					while (clipper.Step())
					{
						for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
						{
							const size_t qPos = visibleQueuePositions[static_cast<size_t>(row)];
							const size_t gIdx = snap.activeTrackIndices[qPos];
							const TrackInfo& tr = snap.tracks[gIdx];
							const bool isCur = (gIdx == snap.currentGlobalIndex);
							const bool isLiked = snap.likedRelPaths.count(tr.relPathUtf8) > 0;
							const bool isCursorRow = (row == gSelectedListRow);
							const bool showFocusFrame = listFocused && isCursorRow;

							char durB[16]{};
							FormatTime(tr.durationSec, durB, sizeof(durB));

							ImGui::PushID(static_cast<int>(qPos));
							if (showFocusFrame && gScrollToSelected)
							{
								ImGui::SetScrollHereY(0.45f);
								gScrollToSelected = false;
							}

							const ImVec2 r0 = ImGui::GetCursorScreenPos();
							const float rowW = ImGui::GetContentRegionAvail().x;
							const float rowH = ImGui::GetTextLineHeight() + 8.0f * uiScale;
							const ImVec2 r1(r0.x + rowW, r0.y + rowH);
							ImDrawList* rdl = ImGui::GetWindowDrawList();

							if (showFocusFrame)
								DrawFocusFrame(rdl, r0, r1, true, 5.0f * uiScale, uiScale);
							else if (isCur)
								rdl->AddRectFilled(r0, r1, IM_COL32(229, 178, 99, 30), 5.0f * uiScale);

							if (ImGui::InvisibleButton("##TrackRow", ImVec2(rowW, rowH)))
							{
								gMusicZone = MZ_TrackList;
								gSelectedListRow = row;
								controller.PlayIndexInActivePlaylist(qPos);
								controller.RequestClickSfx();
							}

							char labelBuf[280]{};
							if (isCur)
								std::snprintf(labelBuf, sizeof(labelBuf), "▶ %s%s", isLiked ? "♥ " : "", tr.title.c_str());
							else
								std::snprintf(labelBuf, sizeof(labelBuf), "%2d  %s%s", row + 1, isLiked ? "♥ " : "", tr.title.c_str());

							const ImU32 txtCol = showFocusFrame
								? IM_COL32(255, 232, 150, 255)
								: (isCur ? pal.accentPrimary : IM_COL32(238, 235, 228, 232));
							const ImVec2 durSz = ImGui::CalcTextSize(durB);
							const float durX = r1.x - durSz.x - 6.0f * uiScale;
							const float txtY = r0.y + 4.0f * uiScale;
							const float maxTitleW = std::max(24.0f, durX - (r0.x + 6.0f * uiScale) - 10.0f * uiScale);

							rdl->PushClipRect(r0, ImVec2(durX - 8.0f * uiScale, r1.y), true);
							DrawEllipsizedText(rdl, ImVec2(r0.x + 6.0f * uiScale, txtY), maxTitleW, txtCol, labelBuf);
							rdl->PopClipRect();
							rdl->AddText(ImVec2(durX, txtY),
								showFocusFrame ? IM_COL32(255, 224, 140, 240) : IM_COL32(158, 154, 146, 200),
								durB);

							ImGui::PopID();
						}
					}
				}
			}
			ImGui::EndChild();
			ImGui::SetCursorScreenPos(ImVec2(s0.x, s0.y + height + 4.0f * uiScale));
		}

		// Clean 6-App Phone OS Home Screen (Music, Contacts, Messages, Reports, Camera, Settings)
		void RenderAndroidHomeGrid(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			bool hasCustomWall,
			float uiScale)
		{
			struct AppDef { int id; const char* name; };
			static constexpr AppDef kApps[6] = {
				{ 0, "Music"    },
				{ 1, "Contacts" },
				{ 2, "Messages" },
				{ 3, "Reports"  },
				{ 4, "Camera"   },
				{ 5, "Settings" }
			};

			ImDrawList* wd = ImGui::GetWindowDrawList();
			const ImVec2 wPos = ImGui::GetCursorScreenPos();
			const float availW = ImGui::GetContentRegionAvail().x;
			const float availH = ImGui::GetContentRegionAvail().y;

			// Top HK District + Track status glass banner
			const float heroH = 42.0f * uiScale;
			wd->AddRectFilled(wPos, ImVec2(wPos.x + availW, wPos.y + heroH), IM_COL32(12, 14, 18, hasCustomWall ? 168 : 204), 6.0f * uiScale);
			wd->AddRect(wPos, ImVec2(wPos.x + availW, wPos.y + heroH), IM_COL32(229, 178, 99, 110), 6.0f * uiScale);

			ImGui::BeginGroup();
			ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + 7.0f * uiScale, ImGui::GetCursorPosY() + 4.0f * uiScale));
			PushTitleFont();
			ImGui::TextColored(pal.accentVec, "%s", DistrictLabel(snap.phoneHud.districtCode));
			PopTitleFont();
			if (snap.phoneHud.heatLevel > 0)
			{
				ImGui::SameLine();
				ImGui::TextColored(pal.coralVec, " ★%d", snap.phoneHud.heatLevel);
			}

			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 7.0f * uiScale);
			if (snap.missionActive)
			{
				ImGui::TextColored(pal.goldVec, "Mission Audio Active");
			}
			else if (snap.playback.hasTrack)
			{
				char trackLine[72]{};
				std::snprintf(trackLine, sizeof(trackLine), "%s %s", snap.playback.isPlaying ? "♪" : "||", snap.playback.currentTrack.title.c_str());
				const ImVec2 tp = ImGui::GetCursorScreenPos();
				DrawEllipsizedText(wd, tp, availW - 14.0f * uiScale, IM_COL32(238, 234, 226, 246), trackLine);
				ImGui::Dummy(ImVec2(1.0f, ImGui::GetTextLineHeight()));
			}
			else
			{
				ImGui::TextDisabled("%zu Songs · Open Music", snap.tracks.size());
			}
			ImGui::EndGroup();

			const float footerH = 18.0f * uiScale;
			const float gridTop = wPos.y + heroH + 6.0f * uiScale;
			const float noticeH = snap.phoneHud.phoneNoticeText.empty() ? 0.0f : 18.0f * uiScale;
			const float gap = 6.0f * uiScale;
			const float bodyAvailH = std::max(140.0f, (wPos.y + availH - footerH - noticeH - gap * 2.0f) - gridTop);

			ImGui::SetCursorScreenPos(ImVec2(wPos.x, gridTop));

			const int cols = 2;
			const int rows = 3;
			const float tileW = (availW - (cols - 1) * gap) / static_cast<float>(cols);
			const float tileH = std::min(92.0f * uiScale, (bodyAvailH - (rows - 1) * gap) / static_cast<float>(rows));

			for (int i = 0; i < 6; ++i)
			{
				const int col = i % cols;
				if (col > 0) ImGui::SameLine(0.0f, gap);
				const ImVec2 p0 = ImGui::GetCursorScreenPos();
				const ImVec2 p1(p0.x + tileW, p0.y + tileH);
				const bool focused = (gHomeCursor == i);

				ImGui::PushID(i);
				if (ImGui::InvisibleButton("##AppTile", ImVec2(tileW, tileH)))
				{
					gHomeCursor = i;
					ExecuteHomeApp(controller, i);
				}
				if (ImGui::IsItemHovered() && snap.phoneHud.pointerMode)
					gHomeCursor = i;

				// Frosted glass outer card lets wallpaper shine vibrantly around crispy solid icon badges!
				const ImU32 cardFill = focused
					? IM_COL32(46, 36, 17, hasCustomWall ? 196 : 228)
					: IM_COL32(13, 15, 20, hasCustomWall ? 118 : 196);
				const ImU32 cardBorder = hasCustomWall ? IM_COL32(229, 178, 99, 105) : IM_COL32(94, 96, 102, 110);
				wd->AddRectFilled(p0, p1, cardFill, 7.0f * uiScale);
				wd->AddRect(p0, p1, cardBorder, 7.0f * uiScale);
				DrawFocusFrame(wd, p0, p1, focused, 7.0f * uiScale, uiScale);

				const float sqR = std::min(tileH * 0.25f, 19.5f * uiScale);
				const ImVec2 iconCenter(p0.x + tileW * 0.5f, p0.y + tileH * 0.39f);
				const ImU32 iconTileCol = focused ? IM_COL32(68, 52, 20, 248) : IM_COL32(14, 15, 20, 242);
				wd->AddRectFilled(ImVec2(iconCenter.x - sqR, iconCenter.y - sqR), ImVec2(iconCenter.x + sqR, iconCenter.y + sqR), iconTileCol, 6.0f * uiScale);
				wd->AddRect(ImVec2(iconCenter.x - sqR, iconCenter.y - sqR), ImVec2(iconCenter.x + sqR, iconCenter.y + sqR),
					focused ? IM_COL32(255, 212, 84, 255) : IM_COL32(229, 178, 99, 145), 6.0f * uiScale, 0, 1.3f * uiScale);

				const bool dot = (i == 0 && snap.playback.isPlaying) ||
				                 (i == 2 && snap.phoneHud.socialAlert) ||
				                 (i == 3 && snap.phoneHud.biosAlert);
				DrawVectorAppIcon(wd, kApps[i].id, iconCenter, sqR * 0.78f, pal.accentPrimary, dot);

				const ImVec2 ts = ImGui::CalcTextSize(kApps[i].name);
				const ImVec2 labelPos(p0.x + (tileW - ts.x) * 0.5f, p1.y - ts.y - 6.0f * uiScale);
				if (hasCustomWall)
					wd->AddText(ImVec2(labelPos.x + 1.0f, labelPos.y + 1.0f), IM_COL32(0, 0, 0, 220), kApps[i].name);
				wd->AddText(labelPos,
					focused ? IM_COL32(255, 230, 148, 255) : IM_COL32(246, 244, 238, 252),
					kApps[i].name);
				ImGui::PopID();
			}

			if (!snap.phoneHud.phoneNoticeText.empty())
			{
				ImGui::SetCursorScreenPos(ImVec2(wPos.x, wPos.y + availH - footerH - noticeH));
				RenderCenteredClampedText(snap.phoneHud.phoneNoticeText.c_str(), availW, pal.goldVec);
			}

			ImGui::SetCursorScreenPos(ImVec2(wPos.x, wPos.y + availH - footerH));
			RenderCenteredClampedText("Arrows Move  |  Enter Open  |  Esc Close", availW, pal.textPrimary);
		}

		// Minimalist HK Gold Portrait Music App (Now Playing <-> Tracklist Sheet) inside Wei's LCD
		void RenderAndroidMusicApp(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			const std::vector<size_t>& visibleQueuePositions,
			float uiScale)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const double nowSec = static_cast<double>(GetTickCount64()) / 1000.0;
			const bool curLiked = (snap.currentGlobalIndex != static_cast<size_t>(-1)) && controller.IsTrackLiked(snap.currentGlobalIndex);

			auto renderTopZoneBar = [&](float w, bool tracklistHeader) {
				const ImVec2 bp = ImGui::GetCursorScreenPos();
				const float bh = 23.0f * uiScale;
				const float w0 = 36.0f * uiScale;
				const float w2 = tracklistHeader ? 46.0f * uiScale : 32.0f * uiScale;
				const float w1 = std::max(60.0f, w - w0 - w2 - 8.0f * uiScale);
				const float x0 = bp.x;
				const float x1 = x0 + w0 + 4.0f * uiScale;
				const float x2 = x1 + w1 + 4.0f * uiScale;

				auto drawPillBtn = [&](int id, float bx, float bw, const char* lbl, bool activeHighlight, ImU32 customTxt = 0) {
					ImGui::SetCursorScreenPos(ImVec2(bx, bp.y));
					ImGui::PushID(700 + id);
					const bool clicked = ImGui::InvisibleButton("##TopBtn", ImVec2(bw, bh));
					ImGui::PopID();
					const bool foc = (gMusicZone == MZ_TopBar && gMusicTopBtn == id);
					dl->AddRectFilled(ImVec2(bx, bp.y), ImVec2(bx + bw, bp.y + bh),
						activeHighlight ? IM_COL32(34, 28, 18, 228) : IM_COL32(22, 24, 29, 224), bh * 0.45f);
					dl->AddRect(ImVec2(bx, bp.y), ImVec2(bx + bw, bp.y + bh), IM_COL32(94, 88, 76, 115), bh * 0.45f);
					DrawFocusFrame(dl, ImVec2(bx, bp.y), ImVec2(bx + bw, bp.y + bh), foc, bh * 0.45f, uiScale);
					const ImVec2 ts = ImGui::CalcTextSize(lbl);
					const ImU32 txtCol = foc ? IM_COL32(255, 226, 136, 255) : (customTxt ? customTxt : IM_COL32(236, 232, 224, 242));
					dl->PushClipRect(ImVec2(bx + 2.0f, bp.y), ImVec2(bx + bw - 2.0f, bp.y + bh), true);
					dl->AddText(ImVec2(bx + (bw - ts.x) * 0.5f, bp.y + (bh - ts.y) * 0.5f), txtCol, lbl);
					dl->PopClipRect();
					return clicked;
				};

				if (drawPillBtn(0, x0, w0, "<", false))
				{
					controller.RequestClickSfx();
					controller.SetAndroidScreen(AndroidScreen::Home);
				}
				char plBuf[64]{};
				std::snprintf(plBuf, sizeof(plBuf), "< %s (%zu) >", snap.activePlaylist.c_str(), visibleQueuePositions.size());
				if (drawPillBtn(1, x1, w1, plBuf, true))
				{
					gMusicZone = MZ_TopBar;
					gMusicTopBtn = 1;
					CyclePlaylistTab(controller, snap, +1);
				}
				if (tracklistHeader)
				{
					if (drawPillBtn(2, x2, w2, "/ Find", gShowSearchBar || gSearchBuf[0] != '\0'))
					{
						gMusicZone = MZ_TopBar;
						gMusicTopBtn = 2;
						gShowSearchBar = !gShowSearchBar;
						if (gShowSearchBar) gFocusSearchBox = true;
					}
				}
				else
				{
					if (drawPillBtn(2, x2, w2, curLiked ? "♥" : "♡", false, curLiked ? pal.accentCoral : 0))
					{
						gMusicZone = MZ_TopBar;
						gMusicTopBtn = 2;
						if (snap.currentGlobalIndex != static_cast<size_t>(-1))
						{
							controller.ToggleLikeTrack(snap.currentGlobalIndex);
							controller.RequestClickSfx();
						}
					}
				}
				ImGui::SetCursorScreenPos(ImVec2(bp.x, bp.y + bh + 5.0f * uiScale));
			};

			const float aw = ImGui::GetContentRegionAvail().x;
			const float totalH = ImGui::GetContentRegionAvail().y;
			const float startY = ImGui::GetCursorScreenPos().y;
			const float startX = ImGui::GetCursorScreenPos().x;
			const float dockH = 40.0f * uiScale;
			const float footerH = 16.0f * uiScale;

			if (!gMusicShowTracklist)
			{
				renderTopZoneBar(aw, false);

				const float remainBeforeDock = (startY + totalH - dockH - footerH - 8.0f * uiScale) - ImGui::GetCursorScreenPos().y;
				const float titleBlockH = 38.0f * uiScale;
				const float waveBlockH = 42.0f * uiScale;
				const float coverSz = std::clamp(remainBeforeDock - titleBlockH - waveBlockH - 14.0f * uiScale, 84.0f * uiScale, std::min(aw - 34.0f * uiScale, 146.0f * uiScale));

				const float coverY = ImGui::GetCursorScreenPos().y + std::max(2.0f, (remainBeforeDock - coverSz - titleBlockH - waveBlockH) * 0.35f);
				RenderAlbumCoverCard(dl, ImVec2(startX + aw * 0.5f, coverY + coverSz * 0.5f), coverSz, pal, snap, nowSec);
				ImGui::SetCursorScreenPos(ImVec2(startX, coverY + coverSz + 8.0f * uiScale));

				if (snap.missionActive)
				{
					RenderCenteredClampedText("Mission Active · Game Audio", aw - 8.0f * uiScale, pal.goldVec, true);
					RenderCenteredClampedText("Default Soundtrack", aw - 8.0f * uiScale, pal.textMuted);
				}
				else if (snap.playback.hasTrack)
				{
					const auto& ct = snap.playback.currentTrack;
					RenderCenteredClampedText(ct.title.c_str(), aw - 8.0f * uiScale, pal.accentVec, true);
					const char* subArtist = (!ct.artist.empty() && ct.artist != ct.title) ? ct.artist.c_str() : ct.folder.c_str();
					RenderCenteredClampedText(subArtist, aw - 8.0f * uiScale, pal.textMuted);
				}
				else
				{
					RenderCenteredClampedText("No Song Playing", aw - 8.0f * uiScale, pal.textPrimary, true);
					RenderCenteredClampedText("Press Down or ≡ for Songs", aw - 8.0f * uiScale, pal.textMuted);
				}

				ImGui::SetCursorScreenPos(ImVec2(startX, ImGui::GetCursorScreenPos().y + 3.0f * uiScale));
				RenderGoldenWaveformBar(controller, snap, pal, aw, uiScale);

				ImGui::SetCursorScreenPos(ImVec2(startX, startY + totalH - dockH - footerH - 4.0f * uiScale));
				RenderBottomCapsuleDock(controller, snap, pal, aw, uiScale, gMusicZone == MZ_Transport, false);

				const char* hint = (gMusicZone == MZ_TopBar)
					? "L/R Bar · Enter Select · Dn Dock"
					: "L/R Ctrl · Enter Press · Dn Songs";
				ImGui::SetCursorScreenPos(ImVec2(startX, startY + totalH - footerH));
				RenderCenteredClampedText(hint, aw, pal.textPrimary);
			}
			else
			{
				renderTopZoneBar(aw, true);

				{
					const ImVec2 m0 = ImGui::GetCursorScreenPos();
					const float mh = 19.0f * uiScale;
					ImGui::PushID(745);
					if (ImGui::InvisibleButton("##ReturnNowPlay", ImVec2(aw, mh)))
					{
						gMusicShowTracklist = false;
						gMusicZone = MZ_Transport;
						controller.RequestClickSfx();
					}
					ImGui::PopID();
					char miniBuf[96]{};
					if (snap.missionActive)
						std::snprintf(miniBuf, sizeof(miniBuf), "Mission Active · Game Soundtrack");
					else if (snap.playback.hasTrack)
						std::snprintf(miniBuf, sizeof(miniBuf), "%s  %s", snap.playback.isPlaying ? "♪" : "||", snap.playback.currentTrack.title.c_str());
					else
						std::snprintf(miniBuf, sizeof(miniBuf), "Pick any track below");
					DrawEllipsizedText(dl, ImVec2(m0.x + 6.0f * uiScale, m0.y + 1.0f * uiScale), aw - 12.0f * uiScale,
						snap.playback.isPlaying ? IM_COL32(229, 178, 99, 228) : IM_COL32(190, 186, 178, 220), miniBuf);
					ImGui::SetCursorScreenPos(ImVec2(startX, m0.y + mh + 3.0f * uiScale));
				}

				if (gShowSearchBar || gSearchBuf[0] != '\0')
				{
					if (gFocusSearchBox) { ImGui::SetKeyboardFocusHere(); gFocusSearchBox = false; }
					const float clrW = gSearchBuf[0] ? 22.0f * uiScale : 0.0f;
					ImGui::SetNextItemWidth(std::max(60.0f, aw - clrW));
					if (ImGui::InputTextWithHint("##CleanSearch", "Filter song ('/' key)...", gSearchBuf, sizeof(gSearchBuf), ImGuiInputTextFlags_EnterReturnsTrue))
						gUnfocusSearchBox = true;
					if (gUnfocusSearchBox) { ImGui::SetWindowFocus(nullptr); gUnfocusSearchBox = false; }
					if (gSearchBuf[0]) { ImGui::SameLine(); if (ImGui::SmallButton("X##ClrClean")) gSearchBuf[0] = '\0'; }
				}

				const float sheetH = std::max(84.0f, (startY + totalH - dockH - footerH - 8.0f * uiScale) - ImGui::GetCursorScreenPos().y);
				RenderCleanTracklistSheet(controller, snap, pal, visibleQueuePositions, aw, sheetH, uiScale, gMusicZone == MZ_TrackList);

				ImGui::SetCursorScreenPos(ImVec2(startX, startY + totalH - dockH - footerH - 4.0f * uiScale));
				RenderBottomCapsuleDock(controller, snap, pal, aw, uiScale, gMusicZone == MZ_Transport, true);

				const char* hint = "Up/Dn Song · Enter Play · F Like · Tab NowPlay";
				if (gMusicZone == MZ_Transport) hint = "L/R Ctrl · Enter Press · Esc Home";
				else if (gMusicZone == MZ_TopBar) hint = "L/R Playlist · Enter Select · Dn List";
				ImGui::SetCursorScreenPos(ImVec2(startX, startY + totalH - footerH));
				RenderCenteredClampedText(hint, aw, pal.textPrimary);
			}
		}

		// Clean Phone Settings (Audio Source, Perceptual Volume, Custom Wallpapers, HUD & Library)
		void RenderAndroidSettingsApp(PlayerController& controller,
			const PlayerController::UiSnapshot& snap,
			const ThemePalette& pal,
			float uiScale)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			if (ImGui::SmallButton("< Back"))
			{
				controller.RequestClickSfx();
				controller.SetAndroidScreen(AndroidScreen::Home);
			}
			ImGui::SameLine();
			PushTitleFont();
			ImGui::TextColored(pal.accentVec, "SETTINGS");
			PopTitleFont();
			ImGui::Separator();

			const char* labels[6] = {
				"Source",
				"Volume",
				"Wallpaper",
				"Top HUD",
				"Corner",
				"Library"
			};
			const char* hudModes[] = { "AutoFade", "AlwaysOn", "Hidden" };
			const char* corners[] = { "BtmLeft", "TopRight" };
			char vals[6][64]{};
			std::snprintf(vals[0], sizeof(vals[0]), "%s", snap.config.usePhoneMusicApp ? "Phone App" : "Game Radio");
			std::snprintf(vals[1], sizeof(vals[1]), "< %d%% >", snap.config.volume);
			if (snap.config.wallpaperFile.empty())
				std::snprintf(vals[2], sizeof(vals[2]), "< Mod 182 >");
			else
				std::snprintf(vals[2], sizeof(vals[2]), "< %s >", snap.config.wallpaperFile.c_str());
			std::snprintf(vals[3], sizeof(vals[3]), "%s", hudModes[static_cast<int>(snap.config.miniHudMode)]);
			std::snprintf(vals[4], sizeof(vals[4]), "%s", corners[static_cast<int>(snap.config.miniHudCorner)]);
			std::snprintf(vals[5], sizeof(vals[5]), "Rescan (%zu)", snap.tracks.size());

			const float availW = ImGui::GetContentRegionAvail().x;
			const float rowH = 29.0f * uiScale;
			for (int r = 0; r < 6; ++r)
			{
				const ImVec2 p0 = ImGui::GetCursorScreenPos();
				const ImVec2 p1(p0.x + availW, p0.y + rowH);
				const bool sel = (gSettingsRow == r);

				ImGui::PushID(800 + r);
				if (ImGui::InvisibleButton("##SetRow", ImVec2(availW, rowH)))
				{
					gSettingsRow = r;
					const int clickDelta = (ImGui::GetIO().MousePos.x < (p0.x + availW * 0.62f)) ? -1 : +1;
					ActivateSettingsRow(controller, snap, clickDelta);
				}
				ImGui::PopID();

				dl->AddRectFilled(p0, p1, sel ? IM_COL32(52, 40, 18, 232) : IM_COL32(16, 18, 24, 212), 5.0f * uiScale);
				DrawFocusFrame(dl, p0, p1, sel, 5.0f * uiScale, uiScale);

				const float ty = p0.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
				dl->AddText(ImVec2(p0.x + 7.0f * uiScale, ty),
					sel ? IM_COL32(255, 226, 136, 255) : IM_COL32(236, 234, 228, 240),
					sel ? ">" : " ");
				dl->AddText(ImVec2(p0.x + 17.0f * uiScale, ty),
					sel ? IM_COL32(255, 226, 136, 255) : IM_COL32(236, 234, 228, 240),
					labels[r]);

				const float valLeft = p0.x + 86.0f * uiScale;
				const float maxValW = std::max(30.0f, (p1.x - 7.0f * uiScale) - valLeft);
				const ImVec2 vs = ImGui::CalcTextSize(vals[r]);
				const float drawW = std::min(vs.x, maxValW);
				const float vx = p1.x - drawW - 7.0f * uiScale;
				dl->PushClipRect(ImVec2(valLeft, p0.y), ImVec2(p1.x - 5.0f * uiScale, p1.y), true);
				DrawEllipsizedText(dl, ImVec2(vx, ty), maxValW, sel ? IM_COL32(255, 255, 255, 255) : pal.accentPrimary, vals[r]);
				dl->PopClipRect();
				ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + 4.0f * uiScale));
			}

			ImGui::Spacing();
			const float halfW = std::max(50.0f, (availW - 5.0f * uiScale) * 0.5f);
			if (ImGui::Button("Music Folder", ImVec2(halfW, 0.0f)))
				ShellExecuteW(nullptr, L"open", snap.musicFolderPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			ImGui::SameLine(0.0f, 5.0f * uiScale);
			if (ImGui::Button("Wallpapers", ImVec2(halfW, 0.0f)))
				ShellExecuteW(nullptr, L"open", snap.wallpapersDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);

			if (!snap.phoneHud.phoneNoticeText.empty())
				RenderCenteredClampedText(snap.phoneHud.phoneNoticeText.c_str(), availW, pal.goldVec);
			RenderCenteredClampedText("Up/Dn Row  |  L/R Change  |  Esc Back", availW, pal.textPrimary);
		}

		void RenderCornerMiniHud(const PlayerController::UiSnapshot& snap, const ImVec2& displaySize, double nowSec, const ThemePalette& pal)
		{
			ImDrawList* fg = ImGui::GetForegroundDrawList();
			// Subtle shutter white flash + saved confirmation when shooting in First-Person Camera mode
			if (nowSec < snap.phoneHud.shutterFlashUntilSec)
			{
				const float fAlpha = static_cast<float>((snap.phoneHud.shutterFlashUntilSec - nowSec) / 0.16);
				fg->AddRectFilled(ImVec2(0, 0), displaySize, IM_COL32(255, 255, 255, static_cast<int>(185.0f * std::clamp(fAlpha, 0.0f, 1.0f))));
			}
			if (!snap.phoneHud.androidOsActive && !snap.phoneHud.phoneNoticeText.empty() &&
			    !snap.gamePaused && !snap.frontendActive)
			{
				const ImVec2 ts = ImGui::CalcTextSize(snap.phoneHud.phoneNoticeText.c_str());
				const float pw = ts.x + 26.0f;
				const float ph = 28.0f;
				const ImVec2 p0(displaySize.x - pw - 20.0f, 20.0f);
				fg->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), IM_COL32(12, 13, 16, 224), 4.0f);
				fg->AddRect(p0, ImVec2(p0.x + pw, p0.y + ph), pal.accentPrimary, 4.0f);
				fg->AddText(ImVec2(p0.x + 13.0f, p0.y + 6.0f), IM_COL32(255, 232, 160, 255), snap.phoneHud.phoneNoticeText.c_str());
				return;
			}

			if (snap.phoneHud.androidOsActive || snap.gamePaused || snap.missionActive || snap.frontendActive ||
			    !snap.config.usePhoneMusicApp || !snap.playback.hasTrack)
				return;
			if (snap.config.miniHudMode == MiniHudMode::Hidden)
				return;

			const bool always = (snap.config.miniHudMode == MiniHudMode::AlwaysOn);
			const double elapsedSinceWake = nowSec - snap.miniHudWakeTimeSec;
			if (!always && elapsedSinceWake > 5.0)
				return;

			float alpha = 0.82f;
			if (!always && elapsedSinceWake > 3.8)
				alpha = static_cast<float>(std::max(0.0, (5.0 - elapsedSinceWake) / 1.2)) * 0.82f;

			const float s = std::clamp(displaySize.y / 1080.0f, 0.72f, 2.0f);
			const float w = 290.0f * s;
			const float h = 56.0f * s;
			ImVec2 pos = (snap.config.miniHudCorner == MiniHudCorner::BottomLeft)
				? ImVec2(24.0f * s, displaySize.y - h - 224.0f * s)
				: ImVec2(displaySize.x - w - 20.0f * s, 18.0f * s);

			ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
			ImGui::SetNextWindowBgAlpha(alpha);
			ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.90f, 0.70f, 0.39f, alpha * 0.55f));
			ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
				ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoScrollbar;
			if (ImGui::Begin("##PhoneMiniHud", nullptr, flags))
			{
				const auto& tr = snap.playback.currentTrack;
				char curB[16]{};
				FormatTime(snap.playback.positionSec, curB, sizeof(curB));
				ImGui::TextColored(pal.accentVec, "♪ %s", tr.folder.c_str());
				const float cw = ImGui::CalcTextSize(curB).x;
				ImGui::SameLine(std::max(80.0f, w - cw - 16.0f * s));
				ImGui::TextDisabled("%s", curB);
				ImGui::TextColored(pal.textPrimary, "%s", tr.title.c_str());
				float frac = snap.playback.durationSec > 0.1 ? std::clamp(static_cast<float>(snap.playback.positionSec / snap.playback.durationSec), 0.0f, 1.0f) : 0.0f;
				ImGui::ProgressBar(frac, ImVec2(-1.0f, 2.5f * s), "");
			}
			ImGui::End();
			ImGui::PopStyleColor();
		}
	}

	void SetD3D11Device(ID3D11Device* device)
	{
		if (gD3DDevice != device)
		{
			ReleaseWallpaperTexture();
			gD3DDevice = device;
		}
	}

	void ReleaseGpuResources()
	{
		ReleaseWallpaperTexture();
		gD3DDevice = nullptr;
	}

	void SetTitleFont(ImFont* font)
	{
		gTitleFont = font;
	}

	void PushPhoneNavKey(uint32_t vk)
	{
		std::lock_guard<std::mutex> lk(gKeyMutex);
		if (gPendingNavKeys.size() < 16)
			gPendingNavKeys.push_back(vk);
	}

	void ApplyHongKongNeonTheme()
	{
		ImGuiStyle& st = ImGui::GetStyle();
		st.WindowRounding = 4.0f;
		st.FrameRounding = 3.0f;
		st.ChildRounding = 3.0f;
		st.ScrollbarRounding = 3.0f;
		st.GrabRounding = 3.0f;
		st.WindowBorderSize = 1.0f;
		st.FramePadding = ImVec2(6.0f, 4.0f);
		st.ItemSpacing = ImVec2(6.0f, 5.0f);

		ImVec4* c = st.Colors;
		c[ImGuiCol_WindowBg]         = ImVec4(0.045f, 0.042f, 0.038f, 0.94f);
		c[ImGuiCol_ChildBg]          = ImVec4(0.060f, 0.055f, 0.050f, 0.72f);
		c[ImGuiCol_Border]           = ImVec4(0.37f, 0.37f, 0.39f, 0.55f);
		c[ImGuiCol_TitleBg]          = ImVec4(0.055f, 0.055f, 0.060f, 0.96f);
		c[ImGuiCol_TitleBgActive]    = ImVec4(0.11f, 0.09f, 0.05f, 0.98f);
		c[ImGuiCol_Text]             = ImVec4(0.96f, 0.95f, 0.92f, 1.00f);
		c[ImGuiCol_TextDisabled]     = ImVec4(0.61f, 0.58f, 0.53f, 1.00f);
		c[ImGuiCol_Button]           = ImVec4(0.13f, 0.12f, 0.10f, 0.92f);
		c[ImGuiCol_ButtonHovered]    = ImVec4(0.32f, 0.25f, 0.13f, 0.95f);
		c[ImGuiCol_ButtonActive]     = ImVec4(0.90f, 0.70f, 0.39f, 1.00f);
		c[ImGuiCol_Header]           = ImVec4(0.28f, 0.21f, 0.10f, 0.72f);
		c[ImGuiCol_HeaderHovered]    = ImVec4(0.42f, 0.32f, 0.15f, 0.85f);
		c[ImGuiCol_HeaderActive]     = ImVec4(0.90f, 0.70f, 0.39f, 0.92f);
		c[ImGuiCol_FrameBg]          = ImVec4(0.10f, 0.09f, 0.08f, 0.94f);
		c[ImGuiCol_FrameBgHovered]   = ImVec4(0.17f, 0.15f, 0.13f, 0.96f);
		c[ImGuiCol_SliderGrab]       = ImVec4(0.90f, 0.70f, 0.39f, 1.00f);
		c[ImGuiCol_SliderGrabActive] = ImVec4(0.96f, 0.82f, 0.50f, 1.00f);
		c[ImGuiCol_PlotHistogram]    = ImVec4(0.90f, 0.70f, 0.39f, 1.00f);
		c[ImGuiCol_CheckMark]        = ImVec4(0.90f, 0.70f, 0.39f, 1.00f);
	}

	void HandleGamepadInput(PlayerController& controller)
	{
		if (!controller.IsAndroidOsActive())
		{
			gPrevButtons = 0;
			return;
		}
		EnsureXInput();
		if (!gXInputGetState) return;

		XInputGamepadState st{};
		if (gXInputGetState(0, &st) != 0) return;

		uint16_t pressed = static_cast<uint16_t>(st.wButtons & ~gPrevButtons);
		gPrevButtons = st.wButtons;
		if (!pressed) return;

		if (pressed & 0x0001) PushPhoneNavKey(VK_UP);
		if (pressed & 0x0002) PushPhoneNavKey(VK_DOWN);
		if (pressed & 0x0004) PushPhoneNavKey(VK_LEFT);
		if (pressed & 0x0008) PushPhoneNavKey(VK_RIGHT);
		if (pressed & 0x1000) PushPhoneNavKey(VK_RETURN); // A
		if (pressed & 0x2000) PushPhoneNavKey(VK_BACK);   // B
		if (pressed & 0x4000) PushPhoneNavKey(VK_SPACE);  // X -> Play/Pause
		if (pressed & 0x8000) PushPhoneNavKey('F');       // Y -> Like
		if (pressed & 0x0100) PushPhoneNavKey(VK_LEFT);   // LB -> Prev
		if (pressed & 0x0200) PushPhoneNavKey(VK_RIGHT);  // RB -> Next
	}

	void RenderOverlay(PlayerController& controller, const ImVec2& displaySize)
	{
		auto snap = controller.GetUiSnapshot();
		// Zero overlays on ESC Pause or Main Menu
		if (snap.gamePaused || snap.frontendActive)
			return;

		const ThemePalette pal = GetPalette(snap.config.phoneTheme);
		const double nowSec = static_cast<double>(GetTickCount64()) / 1000.0;
		RenderCornerMiniHud(snap, displaySize, nowSec, pal);

		if (!snap.phoneHud.androidOsActive)
			return;

		std::vector<size_t> visibleQueuePositions = FilterVisibleQueue(snap);
		DrainPhoneNavKeys(controller, snap, visibleQueuePositions);
		snap = controller.GetUiSnapshot();
		if (!snap.phoneHud.androidOsActive)
			return;

		if (snap.phoneHud.screen == AndroidScreen::Camera)
		{
			ImDrawList* bg = ImGui::GetBackgroundDrawList();
			const float W = displaySize.x;
			const float H = displaySize.y;
			const float m = std::max(36.0f, H * 0.05f);
			const float arm = std::max(28.0f, H * 0.045f);
			const ImU32 gCol = pal.accentPrimary;
			bg->AddLine(ImVec2(m, m), ImVec2(m + arm, m), gCol, 2.2f);
			bg->AddLine(ImVec2(m, m), ImVec2(m, m + arm), gCol, 2.2f);
			bg->AddLine(ImVec2(W - m, m), ImVec2(W - m - arm, m), gCol, 2.2f);
			bg->AddLine(ImVec2(W - m, m), ImVec2(W - m, m + arm), gCol, 2.2f);
			bg->AddLine(ImVec2(m, H - m), ImVec2(m + arm, H - m), gCol, 2.2f);
			bg->AddLine(ImVec2(m, H - m), ImVec2(m, H - m - arm), gCol, 2.2f);
			bg->AddLine(ImVec2(W - m, H - m), ImVec2(W - m - arm, H - m), gCol, 2.2f);
			bg->AddLine(ImVec2(W - m, H - m), ImVec2(W - m, H - m - arm), gCol, 2.2f);
			bg->AddCircle(ImVec2(W * 0.5f, H * 0.5f), 20.0f, IM_COL32(229, 178, 99, 125), 24, 1.4f);

			if (nowSec < snap.phoneHud.shutterFlashUntilSec)
			{
				const float rem = static_cast<float>(std::clamp((snap.phoneHud.shutterFlashUntilSec - nowSec) / 0.16, 0.0, 1.0));
				bg->AddRectFilled(ImVec2(0.0f, 0.0f), displaySize, IM_COL32(255, 250, 235, static_cast<int>(rem * 175.0f)));
			}

			const char* line1 = "PHOTO VIEWFINDER  |  LEFT CLICK / SPACE / ENTER: SNAP  |  MOUSE: ORBIT  |  ESC: BACK";
			char line2[192]{};
			if (!snap.phoneHud.phoneNoticeText.empty() && snap.phoneHud.phoneNoticeText.rfind("Saved:", 0) == 0)
				std::snprintf(line2, sizeof(line2), "SAVED -> plugins\\PhoneMusic\\Photos\\%s", snap.phoneHud.phoneNoticeText.c_str() + 7);
			else
				std::snprintf(line2, sizeof(line2), "Images Save To -> SleepingDogsDefinitiveEdition\\plugins\\PhoneMusic\\Photos\\");

			PushTitleFont();
			const ImVec2 sz1 = ImGui::CalcTextSize(line1);
			PopTitleFont();
			const ImVec2 sz2 = ImGui::CalcTextSize(line2);
			const float boxW = std::max(sz1.x, sz2.x) + 28.0f;
			const float boxH = sz1.y + sz2.y + 18.0f;
			const ImVec2 b0((W - boxW) * 0.5f, H - m - boxH - 4.0f);
			const ImVec2 b1(b0.x + boxW, b0.y + boxH);
			bg->AddRectFilled(b0, b1, IM_COL32(12, 12, 15, 212), 7.0f);
			bg->AddRect(b0, b1, IM_COL32(229, 178, 99, 150), 7.0f);
			if (gTitleFont)
				bg->AddText(gTitleFont, gTitleFont->FontSize, ImVec2((W - sz1.x) * 0.5f, b0.y + 6.0f), IM_COL32(246, 236, 206, 250), line1);
			else
				bg->AddText(ImVec2((W - sz1.x) * 0.5f, b0.y + 6.0f), IM_COL32(246, 236, 206, 250), line1);
			bg->AddText(ImVec2((W - sz2.x) * 0.5f, b0.y + sz1.y + 10.0f), IM_COL32(229, 178, 99, 245), line2);
			return;
		}

		// Always dock cleanly inside Wei Shen's authentic Portrait LCD bezel (preserves hardware chassis & Mod 182!)
		ImDrawList* bg = ImGui::GetBackgroundDrawList();
		const float sx = displaySize.x / 1920.0f;
		const float sy = displaySize.y / 1080.0f;
		const float px = snap.phoneHud.phoneX;
		const float py = snap.phoneHud.phoneY;
		const float ps = snap.phoneHud.phoneScale;
		float x0 = std::clamp((px - 45.0f * ps) * sx, 8.0f, std::max(8.0f, displaySize.x - 210.0f));
		float x1 = std::clamp((px + 190.0f * ps) * sx, x0 + 200.0f, displaySize.x - 8.0f);
		float y0 = std::clamp((py - 67.0f * ps) * sy, 8.0f, std::max(8.0f, displaySize.y - 310.0f));
		float y1 = std::clamp((py + 305.0f * ps) * sy, y0 + 300.0f, displaySize.y - 8.0f);
		const ImVec2 winPos(x0, y0);
		const ImVec2 winSize(x1 - x0, y1 - y0);
		const float uis = std::clamp(winSize.x / 258.5f, 0.60f, 2.20f);

		EnsureWallpaperTextureLoaded(snap);
		if (gWallpaperSrv && gWallpaperW > 0 && gWallpaperH > 0)
		{
			const float imgRatio = static_cast<float>(gWallpaperW) / static_cast<float>(gWallpaperH);
			const float dstRatio = winSize.x / std::max(1.0f, winSize.y);
			ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
			if (imgRatio > dstRatio)
			{
				const float span = dstRatio / imgRatio;
				uv0.x = 0.5f - span * 0.5f;
				uv1.x = 0.5f + span * 0.5f;
			}
			else
			{
				const float span = imgRatio / dstRatio;
				uv0.y = 0.5f - span * 0.5f;
				uv1.y = 0.5f + span * 0.5f;
			}
			bg->AddImage(reinterpret_cast<ImTextureID>(gWallpaperSrv), winPos, ImVec2(x1, y1), uv0, uv1);
		}

		const bool hasCustomWall = (gWallpaperSrv != nullptr);
		const ImU32 topTint = (snap.phoneHud.screen == AndroidScreen::Home)
			? IM_COL32(10, 12, 16, hasCustomWall ? 42 : 152)
			: IM_COL32(10, 11, 14, hasCustomWall ? 168 : 224);
		const ImU32 botTint = (snap.phoneHud.screen == AndroidScreen::Home)
			? IM_COL32(8, 10, 14, hasCustomWall ? 84 : 198)
			: IM_COL32(9, 10, 13, hasCustomWall ? 196 : 232);
		bg->AddRectFilledMultiColor(winPos, ImVec2(x1, y1), topTint, topTint, botTint, botTint);
		bg->AddRectFilled(ImVec2(x0, y1 - 22.0f * uis), ImVec2(x1, y1), IM_COL32(8, 9, 12, 232));
		bg->AddRect(winPos, ImVec2(x1, y1), IM_COL32(229, 178, 99, 64), 2.0f);

		ImGui::SetNextWindowPos(winPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * uis, 5.0f * uis));
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f * uis, 4.0f * uis));

		ImGuiWindowFlags scrFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
		if (ImGui::Begin("##HKPhoneScreen2012", nullptr, scrFlags))
		{
			if (snap.phoneHud.screen == AndroidScreen::Home)
				RenderAndroidHomeGrid(controller, snap, pal, hasCustomWall, uis);
			else if (snap.phoneHud.screen == AndroidScreen::Music)
				RenderAndroidMusicApp(controller, snap, pal, visibleQueuePositions, uis);
			else
				RenderAndroidSettingsApp(controller, snap, pal, uis);
		}
		ImGui::End();

		ImGui::PopStyleVar(2);
		ImGui::PopStyleColor(2);
	}
}
