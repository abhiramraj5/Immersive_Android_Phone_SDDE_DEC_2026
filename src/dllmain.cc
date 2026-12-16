#include <Windows.h>
#include "hooks.hh"

namespace
{
	DWORD WINAPI InitThread(LPVOID)
	{
		pmp::hooks::Install();
		return 0;
	}
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	if (ul_reason_for_call == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(hModule);
		HANDLE hThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
		if (hThread) CloseHandle(hThread);
	}
	else if (ul_reason_for_call == DLL_PROCESS_DETACH)
	{
		pmp::hooks::Uninstall(lpReserved != nullptr);
	}
	return TRUE;
}
