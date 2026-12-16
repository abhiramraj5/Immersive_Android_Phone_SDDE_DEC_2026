#include "log.hh"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace pmp::log
{
	namespace
	{
		std::mutex gMutex;
		FILE* gFile = nullptr;

		void WriteLine(const char* level, const char* fmt, va_list ap)
		{
			std::lock_guard<std::mutex> lock(gMutex);
			if (!gFile)
				return;

			SYSTEMTIME st{};
			GetLocalTime(&st);
			std::fprintf(gFile, "[%02u:%02u:%02u.%03u] [%s] ",
				st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level);
			std::vfprintf(gFile, fmt, ap);
			std::fputc('\n', gFile);
			std::fflush(gFile);
		}
	}

	void Init(const wchar_t* logPath)
	{
		std::lock_guard<std::mutex> lock(gMutex);
		if (gFile)
			std::fclose(gFile);
		gFile = _wfopen(logPath, L"w");
		if (gFile)
		{
			std::fprintf(gFile, "=== Immersive Android Phone & Music App for SDDE DEC-2026 (razzprime23 & Google Antigravity) ===\n");
			std::fflush(gFile);
		}
	}

	void Shutdown(bool processTerminating)
	{
		if (processTerminating)
		{
			std::unique_lock<std::mutex> lock(gMutex, std::try_to_lock);
			if (lock.owns_lock() && gFile)
			{
				std::fclose(gFile);
				gFile = nullptr;
			}
			return;
		}
		std::lock_guard<std::mutex> lock(gMutex);
		if (gFile)
		{
			std::fclose(gFile);
			gFile = nullptr;
		}
	}

	void Info(const char* fmt, ...)
	{
		va_list ap;
		va_start(ap, fmt);
		WriteLine("INFO", fmt, ap);
		va_end(ap);
	}

	void Warn(const char* fmt, ...)
	{
		va_list ap;
		va_start(ap, fmt);
		WriteLine("WARN", fmt, ap);
		va_end(ap);
	}

	void Error(const char* fmt, ...)
	{
		va_list ap;
		va_start(ap, fmt);
		WriteLine("ERR ", fmt, ap);
		va_end(ap);
	}
}
