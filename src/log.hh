#pragma once

#include <cstddef>

namespace pmp::log
{
	void Init(const wchar_t* logPath);
	void Shutdown(bool processTerminating = false);
	void Info(const char* fmt, ...);
	void Warn(const char* fmt, ...);
	void Error(const char* fmt, ...);
}
