#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace pmp::scan
{
	struct ModuleView
	{
		const uint8_t* base = nullptr;
		size_t imageSize = 0;
		const uint8_t* textPtr = nullptr;
		size_t textSize = 0;
		const uint8_t* rdataPtr = nullptr;
		size_t rdataSize = 0;
		uint32_t peTimestamp = 0;
	};

	// Inspects either the live in-memory module (isFileBuffer=false) or raw PE file buffer for offline unit tests.
	bool InspectModule(const uint8_t* buffer, size_t bufferSize, bool isFileBuffer, ModuleView& out);

	// Scans [rangeStart, rangeStart+rangeSize) for an IDA-style AOB string ("40 53 ? ? 30").
	// Returns all matched addresses (usually checked for == 1).
	std::vector<uintptr_t> FindPatternAll(const uint8_t* rangeStart, size_t rangeSize, const char* idaPattern, uintptr_t mapBaseForFileOffset = 0);

	// Convenience helper returning the unique hit inside .text (or 0 if 0 or >1 hits).
	uintptr_t FindUniqueInText(const ModuleView& mod, const char* idaPattern, size_t* outMatchCount = nullptr);

	// Resolves an MSVC x64 RTTI vftable address inside .rdata using its mangled TypeDescriptor name (e.g. ".?AVUIHK_PDAWidget@UFG@@").
	// Works seamlessly in live memory (real pointer matching) or raw PE buffer (ImageBase-rebased pointer matching).
	const uintptr_t* FindRttiVtable(const ModuleView& mod, const char* mangledName, bool isFileBuffer = false, uint64_t peImageBase = 0);

	// Dynamically extracts UIHK_PDAWidget::mState offset from UIHK_PDAWidget::handleMessage prologue bytes.
	size_t DetectPdaStateOffset(const uint8_t* handleMessageFn);

	struct PdaHookTargets
	{
		uintptr_t fnFlashAnimateIntro = 0; // Flash_SmartphoneAnimateIntro(PDARootMenuWidget*, UIScreen*)
		uintptr_t fnFlashShowMenu = 0;     // Flash_SmartphoneShowMenu(PDARootMenuWidget*, UIScreen*)
		uintptr_t pMsgExitOrBack = 0;      // address of uint32_t msgId for phone Back / Cancel
		uintptr_t pMsgAccept = 0;          // address of uint32_t msgId for phone Accept
		uintptr_t ppAudioMgr = 0;          // address of void* global audio manager
		uintptr_t fnPlayAudioEvent = 0;    // void(__fastcall*)(void* mgr, uint32_t eventHash, void*, void*, uint64_t)
		uintptr_t fnGetUIScreenMgr = 0;    // void*(__fastcall*)()
		uintptr_t fnPushUIScreen = 0;      // void(__fastcall*)(void* uiScreenMgr, const char* screenName, int unk)
		size_t mStateOffset = 0x138;
	};

	// Resolves dynamic AOB hooks & handleMessage RIP-relative game pointers cleanly on any Steam/GOG build.
	bool ResolvePdaHooks(const ModuleView& mod, uintptr_t handleMsgAddr, PdaHookTargets& out, bool isFileBuffer = false, uint64_t peImageBase = 0);

	struct PdaExtraTargets
	{
		uintptr_t pMsgShowPhone = 0;         // Up Arrow / open phone msg ID (0x142431B00)
		uintptr_t ppScaleformScreenMgr = 0;  // UIScreenManager* singleton (0x14249C1C0)
		uintptr_t fnGetScaleformScreen = 0;  // UIScreenManager::GetScreen(mgr, name) (0x140A2B8E0)
	};

	bool ResolvePdaExtraTargets(const ModuleView& mod, uintptr_t handleMsgAddr, uintptr_t updateAddr, PdaExtraTargets& out, bool isFileBuffer = false, uint64_t peImageBase = 0);

	struct ProgressionTargets
	{
		uintptr_t fnGetProgressionTracker = 0; // UFG::ProgressionTracker::Instance()
		uintptr_t fnGetActiveGameSlice = 0;    // ProgressionTracker::GetActiveMaster()
		size_t pendingOffset = 0x14B;          // GameSlice::mPending
		size_t typeOffset = 0x10C;             // GameSlice::mType (6..11 = mission/case/favor/race/event)
	};

	bool ResolveProgressionTargets(const ModuleView& mod, uintptr_t pausePopulateAddr, ProgressionTargets& out, bool isFileBuffer = false, uint64_t peImageBase = 0);

	struct CameraTargets
	{
		uintptr_t fnCanShowCamera = 0;      // CanLaunchCameraFromRootMenu (0x1405D49C0)
		uintptr_t fnIsPhoneCameraHeld = 0;  // UIHKScreenCamera::Update held check (0x1405EE3C0)
		uintptr_t fnScreenCamShutter = 0;   // UIHKScreenCamera shutter handler (0x140641E40)
	};

	bool ResolveCameraTargets(const ModuleView& mod, CameraTargets& out, bool isFileBuffer = false, uint64_t peImageBase = 0);
}
