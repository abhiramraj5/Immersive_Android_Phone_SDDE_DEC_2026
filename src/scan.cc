#include "scan.hh"

#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace pmp::scan
{
	namespace
	{
		struct PatByte
		{
			uint8_t val;
			bool wild;
		};

		bool ParsePattern(const char* pat, std::vector<PatByte>& out)
		{
			out.clear();
			if (!pat) return false;
			const char* p = pat;
			while (*p)
			{
				while (*p == ' ' || *p == '\t') ++p;
				if (!*p) break;
				if (*p == '?')
				{
					out.push_back({ 0, true });
					while (*p == '?') ++p;
				}
				else
				{
					auto hexVal = [](char c) -> int {
						if (c >= '0' && c <= '9') return c - '0';
						if (c >= 'a' && c <= 'f') return c - 'a' + 10;
						if (c >= 'A' && c <= 'F') return c - 'A' + 10;
						return -1;
					};
					int hi = hexVal(p[0]);
					int lo = p[1] ? hexVal(p[1]) : -1;
					if (hi < 0 || lo < 0) return false;
					out.push_back({ static_cast<uint8_t>((hi << 4) | lo), false });
					p += 2;
				}
			}
			return !out.empty();
		}
	}

	bool InspectModule(const uint8_t* buffer, size_t bufferSize, bool isFileBuffer, ModuleView& out)
	{
		out = {};
		if (!buffer || bufferSize < sizeof(IMAGE_DOS_HEADER))
			return false;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(buffer);
		if (dos->e_magic != IMAGE_DOS_SIGNATURE)
			return false;
		if (dos->e_lfanew <= 0 || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > bufferSize)
			return false;

		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(buffer + dos->e_lfanew);
		if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
			return false;

		out.base = buffer;
		out.imageSize = nt->OptionalHeader.SizeOfImage;
		out.peTimestamp = nt->FileHeader.TimeDateStamp;

		const auto* sec = IMAGE_FIRST_SECTION(nt);
		const WORD numSec = nt->FileHeader.NumberOfSections;
		const size_t effectiveLimit = isFileBuffer ? bufferSize : static_cast<size_t>(nt->OptionalHeader.SizeOfImage);
		for (WORD i = 0; i < numSec; ++i)
		{
			char name[9]{};
			std::memcpy(name, sec[i].Name, 8);
			const size_t offset = isFileBuffer ? sec[i].PointerToRawData : sec[i].VirtualAddress;
			const size_t size = isFileBuffer ? sec[i].SizeOfRawData : sec[i].Misc.VirtualSize;
			if (offset + size > effectiveLimit)
				continue;

			if (std::strcmp(name, ".text") == 0)
			{
				out.textPtr = buffer + offset;
				out.textSize = size;
			}
			else if (std::strcmp(name, ".rdata") == 0)
			{
				out.rdataPtr = buffer + offset;
				out.rdataSize = size;
			}
		}
		return out.textPtr != nullptr && out.textSize > 0;
	}

	std::vector<uintptr_t> FindPatternAll(const uint8_t* rangeStart, size_t rangeSize, const char* idaPattern, uintptr_t)
	{
		std::vector<uintptr_t> hits;
		std::vector<PatByte> pat;
		if (!rangeStart || !rangeSize || !ParsePattern(idaPattern, pat) || pat.size() > rangeSize)
			return hits;

		const size_t n = pat.size();
		const size_t limit = rangeSize - n;
		for (size_t i = 0; i <= limit; ++i)
		{
			bool ok = true;
			for (size_t j = 0; j < n; ++j)
			{
				if (!pat[j].wild && rangeStart[i + j] != pat[j].val)
				{
					ok = false;
					break;
				}
			}
			if (ok)
			{
				hits.push_back(reinterpret_cast<uintptr_t>(rangeStart + i));
			}
		}
		return hits;
	}

	uintptr_t FindUniqueInText(const ModuleView& mod, const char* idaPattern, size_t* outMatchCount)
	{
		auto hits = FindPatternAll(mod.textPtr, mod.textSize, idaPattern);
		if (outMatchCount)
			*outMatchCount = hits.size();
		return hits.size() == 1 ? hits[0] : 0;
	}

	const uintptr_t* FindRttiVtable(const ModuleView& mod, const char* mangledName, bool isFileBuffer, uint64_t peImageBase)
	{
		if (!mod.base || !mod.rdataPtr || !mangledName)
			return nullptr;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod.base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod.base + dos->e_lfanew);
		const uint64_t effectiveBase = isFileBuffer ? (peImageBase ? peImageBase : nt->OptionalHeader.ImageBase)
		                                            : reinterpret_cast<uint64_t>(mod.base);

		auto fileOffToRva = [&](size_t fo) -> uint32_t {
			if (!isFileBuffer)
				return static_cast<uint32_t>(fo);
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (fo >= sec[i].PointerToRawData && fo < sec[i].PointerToRawData + sec[i].SizeOfRawData)
					return sec[i].VirtualAddress + static_cast<uint32_t>(fo - sec[i].PointerToRawData);
			}
			return 0;
		};

		// TypeDescriptor stores name at +0x10
		const size_t nameLen = std::strlen(mangledName) + 1;
		const uint8_t* searchBase = mod.base;
		const size_t searchSize = nt->OptionalHeader.SizeOfImage;
		const uint8_t* tdNamePtr = nullptr;

		// Search whole module (.data holds MSVC RTTI TypeDescriptors)
		if (!isFileBuffer)
		{
			for (size_t i = 0x10; i + nameLen <= searchSize; ++i)
			{
				if (std::memcmp(searchBase + i, mangledName, nameLen) == 0)
				{
					tdNamePtr = searchBase + i;
					break;
				}
			}
		}
		else
		{
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD s = 0; s < nt->FileHeader.NumberOfSections && !tdNamePtr; ++s)
			{
				const size_t ro = sec[s].PointerToRawData;
				const size_t rs = sec[s].SizeOfRawData;
				for (size_t i = 0x10; i + nameLen <= rs; ++i)
				{
					if (std::memcmp(mod.base + ro + i, mangledName, nameLen) == 0)
					{
						tdNamePtr = mod.base + ro + i;
						break;
					}
				}
			}
		}
		if (!tdNamePtr)
			return nullptr;

		const uint32_t tdRva = fileOffToRva(static_cast<size_t>((tdNamePtr - 0x10) - mod.base));
		if (!tdRva)
			return nullptr;

		// Scan .rdata for RTTICompleteObjectLocator (signature == 1, offset == 0, pTypeDescriptor == tdRva)
		for (size_t i = 0; i + 20 <= mod.rdataSize; i += 4)
		{
			uint32_t sig = 0, offset = 0, cdOffset = 0, pTd = 0;
			std::memcpy(&sig, mod.rdataPtr + i, 4);
			std::memcpy(&offset, mod.rdataPtr + i + 4, 4);
			std::memcpy(&cdOffset, mod.rdataPtr + i + 8, 4);
			std::memcpy(&pTd, mod.rdataPtr + i + 12, 4);
			if (sig == 1 && offset == 0 && cdOffset == 0 && pTd == tdRva)
			{
				const uint32_t colRva = fileOffToRva(static_cast<size_t>((mod.rdataPtr + i) - mod.base));
				const uint64_t colVa = effectiveBase + colRva;
				for (size_t j = 0; j + 16 <= mod.rdataSize; j += 8)
				{
					uint64_t val = 0;
					std::memcpy(&val, mod.rdataPtr + j, 8);
					if (val == colVa)
					{
						return reinterpret_cast<const uintptr_t*>(mod.rdataPtr + j + 8);
					}
				}
			}
		}
		return nullptr;
	}

	size_t DetectPdaStateOffset(const uint8_t* handleMessageFn)
	{
		if (!handleMessageFn) return 0x138;
		for (size_t i = 0; i < 128; ++i)
		{
			if (handleMessageFn[i] == 0x83 && handleMessageFn[i + 1] == 0xB9 && handleMessageFn[i + 6] == 0x00)
			{
				uint32_t off = 0;
				std::memcpy(&off, handleMessageFn + i + 2, 4);
				if (off >= 0x40 && off <= 0x2A0) return off;
			}
			if (handleMessageFn[i] == 0x48 && handleMessageFn[i + 1] == 0x63 && handleMessageFn[i + 2] == 0x81)
			{
				uint32_t off = 0;
				std::memcpy(&off, handleMessageFn + i + 3, 4);
				if (off >= 0x40 && off <= 0x2A0) return off;
			}
		}
		return 0x138;
	}

	bool ResolvePdaHooks(const ModuleView& mod, uintptr_t handleMsgAddr, PdaHookTargets& out, bool isFileBuffer, uint64_t peImageBase)
	{
		out = {};
		if (!mod.base || !mod.textPtr || !handleMsgAddr)
			return false;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod.base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod.base + dos->e_lfanew);
		const uint64_t effectiveBase = isFileBuffer ? (peImageBase ? peImageBase : nt->OptionalHeader.ImageBase)
		                                            : reinterpret_cast<uint64_t>(mod.base);
		const uintptr_t textStartVa = isFileBuffer
			? (effectiveBase + IMAGE_FIRST_SECTION(nt)[0].VirtualAddress) // locate actual .text section below
			: reinterpret_cast<uintptr_t>(mod.textPtr);

		auto vaToPtrAndVa = [&](uintptr_t va, uintptr_t& realVa) -> const uint8_t* {
			realVa = va;
			if (!isFileBuffer)
				return reinterpret_cast<const uint8_t*>(va);
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			const uint64_t rva = va - effectiveBase;
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData))
					return mod.base + sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
			}
			return nullptr;
		};

		auto ptrToVa = [&](const uint8_t* p) -> uintptr_t {
			if (!isFileBuffer)
				return reinterpret_cast<uintptr_t>(p);
			const size_t fo = static_cast<size_t>(p - mod.base);
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (fo >= sec[i].PointerToRawData && fo < sec[i].PointerToRawData + sec[i].SizeOfRawData)
					return static_cast<uintptr_t>(effectiveBase + sec[i].VirtualAddress + (fo - sec[i].PointerToRawData));
			}
			return 0;
		};

		(void)textStartVa;

		static constexpr char kSigFlashAnimateIntro[] =
			"48 8B C4 57 48 81 EC 80 00 00 00 48 C7 40 A8 FE FF FF FF 48 89 58 08 48 89 70 10 0F 29 70 E8 48 8B F9 48 8B 42 60 48 8B 98 40 01 00 00";
		static constexpr char kSigFlashShowMenu[] =
			"40 53 48 83 EC 30 83 39 03 48 8B D9 75 30 48 8B 42 60 48 8B 88 40 01 00 00";

		auto animHits = FindPatternAll(mod.textPtr, mod.textSize, kSigFlashAnimateIntro);
		if (animHits.size() == 1)
			out.fnFlashAnimateIntro = ptrToVa(reinterpret_cast<const uint8_t*>(animHits[0]));

		auto showHits = FindPatternAll(mod.textPtr, mod.textSize, kSigFlashShowMenu);
		if (showHits.size() == 1)
			out.fnFlashShowMenu = ptrToVa(reinterpret_cast<const uint8_t*>(showHits[0]));

		uintptr_t dummyVa = 0;
		const uint8_t* hm = vaToPtrAndVa(handleMsgAddr, dummyVa);
		if (!hm)
			return false;

		out.mStateOffset = DetectPdaStateOffset(hm);

		// Extract gMsgExitOrBack from "44 3B 05 [disp32]" near handleMessage prologue
		for (size_t i = 0; i < 40; ++i)
		{
			if (hm[i] == 0x44 && hm[i + 1] == 0x3B && hm[i + 2] == 0x05)
			{
				int32_t disp = 0;
				std::memcpy(&disp, hm + i + 3, 4);
				out.pMsgExitOrBack = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + i + 7) + disp);
				break;
			}
		}

		// Locate "BA 4E 33 75 9E" (mov edx, 0x9E75334E = play_pda_click) inside handleMessage RootMenu dispatch
		// Note: handleMessage has one on phone open (0xF48906FE) and then 0x9E75334E right before Contacts/Messages/SocialHub
		for (size_t i = 0x100; i < 0x340; ++i)
		{
			if (hm[i] == 0xBA && hm[i + 1] == 0x4E && hm[i + 2] == 0x33 && hm[i + 3] == 0x75 && hm[i + 4] == 0x9E)
			{
				// Find preceding "3B 3D [disp32]" for gMsgAccept within 0x90 bytes
				for (size_t k = i; k > 0x80 && i - k < 0x90; --k)
				{
					if (hm[k] == 0x3B && hm[k + 1] == 0x3D)
					{
						int32_t disp = 0;
						std::memcpy(&disp, hm + k + 2, 4);
						out.pMsgAccept = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + k + 6) + disp);
						break;
					}
				}
				// Find preceding "48 8B 0D [disp32]" for gAudioMgr within 0x30 bytes
				for (size_t k = i; k > 0x80 && i - k < 0x30; --k)
				{
					if (hm[k] == 0x48 && hm[k + 1] == 0x8B && hm[k + 2] == 0x0D)
					{
						int32_t disp = 0;
						std::memcpy(&disp, hm + k + 3, 4);
						out.ppAudioMgr = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + k + 7) + disp);
						break;
					}
				}
				// Find following "E8 [disp32]" for CallAudioEvent within 0x18 bytes
				for (size_t k = i + 5; k < i + 0x18 && k < 0x380; ++k)
				{
					if (hm[k] == 0xE8)
					{
						int32_t disp = 0;
						std::memcpy(&disp, hm + k + 1, 4);
						out.fnPlayAudioEvent = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + k + 5) + disp);
						break;
					}
				}
				break;
			}
		}

		// Extract UIScreenManager::GetInstance + QueuePushScreen from Bios/CaseComplete dispatch block:
		// E8 [disp] 48 8D 15 [dispStr] 48 8B C8 45 33 C0 E8 [disp2]
		for (size_t i = 0x260; i < 0x360; ++i)
		{
			if (hm[i] == 0xE8 &&
			    hm[i + 5] == 0x48 && hm[i + 6] == 0x8D && hm[i + 7] == 0x15 &&
			    hm[i + 12] == 0x48 && hm[i + 13] == 0x8B && hm[i + 14] == 0xC8 &&
			    hm[i + 15] == 0x45 && hm[i + 16] == 0x33 && hm[i + 17] == 0xC0 &&
			    hm[i + 18] == 0xE8)
			{
				int32_t dMgr = 0, dPush = 0;
				std::memcpy(&dMgr, hm + i + 1, 4);
				std::memcpy(&dPush, hm + i + 19, 4);
				out.fnGetUIScreenMgr = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + i + 5) + dMgr);
				out.fnPushUIScreen = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + i + 23) + dPush);
				break;
			}
		}

		return out.fnFlashAnimateIntro != 0 && out.fnFlashShowMenu != 0 && out.pMsgExitOrBack != 0 && out.pMsgAccept != 0;
	}

	bool ResolvePdaExtraTargets(const ModuleView& mod, uintptr_t handleMsgAddr, uintptr_t updateAddr, PdaExtraTargets& out, bool isFileBuffer, uint64_t peImageBase)
	{
		out = {};
		if (!mod.base || !handleMsgAddr || !updateAddr)
			return false;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod.base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod.base + dos->e_lfanew);
		const uint64_t effectiveBase = isFileBuffer ? (peImageBase ? peImageBase : nt->OptionalHeader.ImageBase)
		                                            : reinterpret_cast<uint64_t>(mod.base);

		auto vaToPtr = [&](uintptr_t va, size_t minBytes) -> const uint8_t* {
			if (!isFileBuffer)
				return (va >= effectiveBase && (va - effectiveBase + minBytes) <= mod.imageSize)
					? reinterpret_cast<const uint8_t*>(va) : nullptr;
			const uint64_t rva = va - effectiveBase;
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (rva >= sec[i].VirtualAddress && rva + minBytes <= sec[i].VirtualAddress + sec[i].SizeOfRawData)
					return mod.base + sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
			}
			return nullptr;
		};

		// 1. Inside UIHK_PDAWidget::handleMessage (+0x50..+0x150): two identical 'cmp edi, [pMsgShowPhone]' (3B 3D disp32)
		const uint8_t* hm = vaToPtr(handleMsgAddr, 0x160);
		if (hm)
		{
			uintptr_t firstMatch = 0;
			for (size_t i = 0x50; i + 6 <= 0x160; ++i)
			{
				if (hm[i] == 0x3B && hm[i + 1] == 0x3D)
				{
					int32_t disp = 0;
					std::memcpy(&disp, hm + i + 2, 4);
					const uintptr_t target = static_cast<uintptr_t>(static_cast<int64_t>(handleMsgAddr + i + 6) + disp);
					if (!firstMatch)
						firstMatch = target;
					else if (firstMatch == target)
					{
						out.pMsgShowPhone = target;
						break;
					}
				}
			}
			if (!out.pMsgShowPhone)
				out.pMsgShowPhone = firstMatch;
		}

		// 2. Inside UIHK_PDAWidget::update (+0x20..+0xB0): mov rcx, [ppScaleformScreenMgr]; lea rdx, "MissionRewards"; call GetScreen; test rax, rax
		const uint8_t* upd = vaToPtr(updateAddr, 0xB0);
		if (upd)
		{
			for (size_t i = 0x20; i + 22 <= 0xB0; ++i)
			{
				if (upd[i] == 0x48 && upd[i + 1] == 0x8B && upd[i + 2] == 0x0D &&
				    upd[i + 7] == 0x48 && upd[i + 8] == 0x8D && upd[i + 9] == 0x15 &&
				    upd[i + 14] == 0xE8 &&
				    upd[i + 19] == 0x48 && upd[i + 20] == 0x85 && upd[i + 21] == 0xC0)
				{
					int32_t dMgr = 0, dCall = 0;
					std::memcpy(&dMgr, upd + i + 3, 4);
					std::memcpy(&dCall, upd + i + 15, 4);
					out.ppScaleformScreenMgr = static_cast<uintptr_t>(static_cast<int64_t>(updateAddr + i + 7) + dMgr);
					out.fnGetScaleformScreen = static_cast<uintptr_t>(static_cast<int64_t>(updateAddr + i + 19) + dCall);
					break;
				}
			}
		}

		return out.pMsgShowPhone != 0 && out.ppScaleformScreenMgr != 0 && out.fnGetScaleformScreen != 0;
	}

	bool ResolveProgressionTargets(const ModuleView& mod, uintptr_t pausePopulateAddr, ProgressionTargets& out, bool isFileBuffer, uint64_t peImageBase)
	{
		out = {};
		if (!mod.base || !pausePopulateAddr)
			return false;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod.base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod.base + dos->e_lfanew);
		const uint64_t effectiveBase = isFileBuffer ? (peImageBase ? peImageBase : nt->OptionalHeader.ImageBase)
		                                            : reinterpret_cast<uint64_t>(mod.base);

		auto vaToPtr = [&](uintptr_t va, size_t minBytes) -> const uint8_t* {
			if (!isFileBuffer)
				return (va >= effectiveBase && (va - effectiveBase + minBytes) <= mod.imageSize)
					? reinterpret_cast<const uint8_t*>(va) : nullptr;
			const uint64_t rva = va - effectiveBase;
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (rva >= sec[i].VirtualAddress && rva + minBytes <= sec[i].VirtualAddress + sec[i].SizeOfRawData)
					return mod.base + sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
			}
			return nullptr;
		};

		// Inside UIHKScreenPauseMenu::vt[1] (~0x150..0x200):
		//   E8 rel32                call ProgressionTracker::Instance()
		//   48 8B C8                mov rcx, rax
		//   E8 rel32                call GetActiveGameSlice
		//   48 85 C0                test rax, rax
		//   74 xx                   je ...
		//   80 B8 [pending32] 00    cmp byte ptr [rax+pendingOffset], 0
		//   75 xx                   jne ...
		//   8B 80 [type32]          mov eax, [rax+typeOffset]
		//   83 F8 0B                cmp eax, 0x0B
		constexpr size_t kScanBytes = 0x260;
		const uint8_t* fn = vaToPtr(pausePopulateAddr, kScanBytes);
		if (!fn)
			return false;

		for (size_t i = 0; i + 36 <= kScanBytes; ++i)
		{
			if (fn[i] == 0xE8 &&
			    fn[i + 5] == 0x48 && fn[i + 6] == 0x8B && fn[i + 7] == 0xC8 &&
			    fn[i + 8] == 0xE8 &&
			    fn[i + 13] == 0x48 && fn[i + 14] == 0x85 && fn[i + 15] == 0xC0 &&
			    fn[i + 16] == 0x74 &&
			    fn[i + 18] == 0x80 && fn[i + 19] == 0xB8 && fn[i + 24] == 0x00 &&
			    fn[i + 25] == 0x75 &&
			    fn[i + 27] == 0x8B && fn[i + 28] == 0x80 &&
			    fn[i + 33] == 0x83 && fn[i + 34] == 0xF8 && fn[i + 35] == 0x0B)
			{
				int32_t dProg = 0, dSlice = 0;
				uint32_t offPend = 0, offType = 0;
				std::memcpy(&dProg, fn + i + 1, 4);
				std::memcpy(&dSlice, fn + i + 9, 4);
				std::memcpy(&offPend, fn + i + 20, 4);
				std::memcpy(&offType, fn + i + 29, 4);
				out.fnGetProgressionTracker = static_cast<uintptr_t>(static_cast<int64_t>(pausePopulateAddr + i + 5) + dProg);
				out.fnGetActiveGameSlice = static_cast<uintptr_t>(static_cast<int64_t>(pausePopulateAddr + i + 13) + dSlice);
				out.pendingOffset = offPend;
				out.typeOffset = offType;
				return true;
			}
		}
		return false;
	}

	bool ResolveCameraTargets(const ModuleView& mod, CameraTargets& out, bool isFileBuffer, uint64_t peImageBase)
	{
		out = {};
		if (!mod.base || !mod.textPtr)
			return false;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod.base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod.base + dos->e_lfanew);
		const uint64_t effectiveBase = isFileBuffer ? (peImageBase ? peImageBase : nt->OptionalHeader.ImageBase)
		                                            : reinterpret_cast<uint64_t>(mod.base);

		auto ptrToVa = [&](const uint8_t* p) -> uintptr_t {
			if (!p) return 0;
			if (!isFileBuffer)
				return reinterpret_cast<uintptr_t>(p);
			const size_t fo = static_cast<size_t>(p - mod.base);
			const auto* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
			{
				if (fo >= sec[i].PointerToRawData && fo < sec[i].PointerToRawData + sec[i].SizeOfRawData)
					return static_cast<uintptr_t>(effectiveBase + sec[i].VirtualAddress + (fo - sec[i].PointerToRawData));
			}
			return 0;
		};

		static constexpr char kSigCanShowCamera[] =
			"40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 84 C0 74 34";
		static constexpr char kSigIsPhoneCameraHeld[] =
			"48 83 EC 28 E8 ? ? ? ? 48 85 C0 74 49 8B 15 ? ? ? ? 48 8B C8 E8 ? ? ? ? 48 85 C0 74 36 48 8B 48 60";
		static constexpr char kSigScreenCamShutter[] =
			"48 8B C4 57 48 83 EC 70 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 89 70 10 48 8B D9 48 8B 41 60 48 8B B8 40 01 00 00";

		out.fnCanShowCamera = ptrToVa(reinterpret_cast<const uint8_t*>(FindUniqueInText(mod, kSigCanShowCamera)));
		out.fnIsPhoneCameraHeld = ptrToVa(reinterpret_cast<const uint8_t*>(FindUniqueInText(mod, kSigIsPhoneCameraHeld)));
		out.fnScreenCamShutter = ptrToVa(reinterpret_cast<const uint8_t*>(FindUniqueInText(mod, kSigScreenCamShutter)));

		return out.fnCanShowCamera != 0 && out.fnIsPhoneCameraHeld != 0 && out.fnScreenCamShutter != 0;
	}
}
