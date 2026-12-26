// Minimal launch-from-start debugger for BlackOpsColdWar.exe + CWHook.
//
// Usage:
//   mini_debugger.exe [--timeout <seconds>] [--bp-rva <hex>] [--verbose] <exe> [args...]
//
// Behavior:
//   * Launches the target with DEBUG_ONLY_THIS_PROCESS so the debugger is
//     attached before the loader runs DllMain/TLS callbacks.
//   * Passes Arxan/CWHook first-chance exceptions (breakpoint, illegal
//     instruction, invalid handle, single step) to the debuggee with
//     DBG_EXCEPTION_NOT_HANDLED, allowing the debuggee's VEH chain to run.
//   * Software breakpoints installed by this debugger (--bp-rva) are tracked
//     in a breakpoint table and handled normally with DBG_CONTINUE.
//
// Build (x64 Native Tools Command Prompt):
//   cl /nologo /O2 /EHsc /std:c++20 mini_debugger.cpp

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
	struct ExceptionStats
	{
		uint64_t count = 0;
		uint64_t firstChance = 0;
		uint64_t passed = 0;
		uint64_t handled = 0;
	};

	struct DebuggerBreakpoint
	{
		uint8_t originalByte = 0;
		bool active = true;
	};

	std::map<DWORD, ExceptionStats> g_stats;
	std::map<uint64_t, DebuggerBreakpoint> g_breakpoints;
	std::vector<uint64_t> g_pendingBreakpointRvas;

	HANDLE g_process = nullptr;
	uint64_t g_mainModuleBase = 0;
	bool g_verbose = false;

	DWORD WINAPI TimeoutThread(LPVOID parameter)
	{
		const DWORD seconds = static_cast<DWORD>(reinterpret_cast<uintptr_t>(parameter));
		Sleep(seconds * 1000);
		printf("[mini_debugger] timeout %lu seconds reached, terminating debuggee\n", seconds);
		fflush(stdout);
		if (g_process)
			TerminateProcess(g_process, 0);
		return 0;
	}

	bool InstallBreakpoint(uint64_t address)
	{
		uint8_t originalByte = 0;
		SIZE_T bytesRead = 0;
		if (!ReadProcessMemory(g_process, reinterpret_cast<LPCVOID>(address), &originalByte, sizeof(originalByte), &bytesRead) ||
			bytesRead != sizeof(originalByte))
		{
			printf("[mini_debugger] failed to read breakpoint address %llx\n", static_cast<unsigned long long>(address));
			return false;
		}

		const uint8_t breakpointByte = 0xCC;
		SIZE_T bytesWritten = 0;
		if (!WriteProcessMemory(g_process, reinterpret_cast<LPVOID>(address), &breakpointByte, sizeof(breakpointByte), &bytesWritten) ||
			bytesWritten != sizeof(breakpointByte))
		{
			printf("[mini_debugger] failed to write breakpoint at %llx\n", static_cast<unsigned long long>(address));
			return false;
		}

		FlushInstructionCache(g_process, reinterpret_cast<LPCVOID>(address), sizeof(breakpointByte));
		g_breakpoints[address] = DebuggerBreakpoint{ originalByte, true };
		printf("[mini_debugger] debugger-owned breakpoint installed at %llx\n", static_cast<unsigned long long>(address));
		fflush(stdout);
		return true;
	}

	bool HandleDebuggerBreakpoint(const EXCEPTION_DEBUG_INFO& info, DWORD threadId)
	{
		const uint64_t exceptionAddress = reinterpret_cast<uint64_t>(info.ExceptionRecord.ExceptionAddress);
		auto breakpoint = g_breakpoints.find(exceptionAddress);
		if (breakpoint == g_breakpoints.end() || !breakpoint->second.active)
			return false;

		// Restore the original instruction byte, then resume at the breakpoint
		// address so the instruction executes normally.
		const uint8_t originalByte = breakpoint->second.originalByte;
		SIZE_T bytesWritten = 0;
		WriteProcessMemory(g_process, reinterpret_cast<LPVOID>(exceptionAddress), &originalByte, sizeof(originalByte), &bytesWritten);
		FlushInstructionCache(g_process, reinterpret_cast<LPCVOID>(exceptionAddress), sizeof(originalByte));
		breakpoint->second.active = false;

		HANDLE threadHandle = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, threadId);
		if (threadHandle)
		{
			CONTEXT context{};
			context.ContextFlags = CONTEXT_CONTROL;
			if (GetThreadContext(threadHandle, &context))
			{
				context.Rip = exceptionAddress;
				SetThreadContext(threadHandle, &context);
			}
			CloseHandle(threadHandle);
		}

		printf("[mini_debugger] debugger-owned breakpoint hit at %llx (thread %lu), handled normally\n",
			static_cast<unsigned long long>(exceptionAddress), threadId);
		fflush(stdout);
		return true;
	}

	std::wstring QuoteArgument(const std::wstring& value)
	{
		if (!value.empty() && value.find_first_of(L" \t\"") == std::wstring::npos)
			return value;
		std::wstring result = L"\"";
		for (wchar_t ch : value)
		{
			if (ch == L'"')
				result += L'\\';
			result += ch;
		}
		result += L"\"";
		return result;
	}
}

int main(int argc, char** argv)
{
	unsigned int timeoutSeconds = 0;
	std::wstring commandLine;
	std::string exePath;

	for (int i = 1; i < argc; ++i)
	{
		if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc)
		{
			timeoutSeconds = static_cast<unsigned int>(atoi(argv[++i]));
		}
		else if (strcmp(argv[i], "--bp-rva") == 0 && i + 1 < argc)
		{
			g_pendingBreakpointRvas.push_back(_strtoui64(argv[++i], nullptr, 16));
		}
		else if (strcmp(argv[i], "--verbose") == 0)
		{
			g_verbose = true;
		}
		else if (exePath.empty())
		{
			exePath = argv[i];
			wchar_t widePath[MAX_PATH] = {};
			MultiByteToWideChar(CP_ACP, 0, exePath.c_str(), -1, widePath, MAX_PATH);
			commandLine = L"\"" + std::wstring(widePath) + L"\"";
		}
		else
		{
			wchar_t wideArg[1024] = {};
			MultiByteToWideChar(CP_ACP, 0, argv[i], -1, wideArg, 1024);
			commandLine += L" ";
			commandLine += QuoteArgument(wideArg);
		}
	}

	if (exePath.empty())
	{
		printf("usage: mini_debugger [--timeout N] [--bp-rva HEX]... [--verbose] <exe> [args...]\n");
		return 1;
	}

	STARTUPINFOW startupInfo{};
	startupInfo.cb = sizeof(startupInfo);
	PROCESS_INFORMATION processInfo{};
	if (!CreateProcessW(nullptr, &commandLine[0], nullptr, nullptr, FALSE,
		DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr, &startupInfo, &processInfo))
	{
		printf("[mini_debugger] CreateProcess failed: %lu\n", GetLastError());
		return 1;
	}

	g_process = processInfo.hProcess;
	CloseHandle(processInfo.hThread);

	printf("[mini_debugger] started pid=%lu\n", processInfo.dwProcessId);
	fflush(stdout);

	if (timeoutSeconds)
	{
		HANDLE timeoutThread = CreateThread(nullptr, 0, TimeoutThread,
			reinterpret_cast<LPVOID>(static_cast<uintptr_t>(timeoutSeconds)), 0, nullptr);
		if (timeoutThread)
			CloseHandle(timeoutThread);
	}

	bool initialBreakpointSeen = false;
	uint64_t totalDebugEvents = 0;

	for (;;)
	{
		DEBUG_EVENT event{};
		if (!WaitForDebugEvent(&event, INFINITE))
			break;

		DWORD continueStatus = DBG_CONTINUE;
		bool printEvent = false;

		switch (event.dwDebugEventCode)
		{
		case CREATE_PROCESS_DEBUG_EVENT:
			if (event.u.CreateProcessInfo.hFile)
				CloseHandle(event.u.CreateProcessInfo.hFile);
			g_mainModuleBase = reinterpret_cast<uint64_t>(event.u.CreateProcessInfo.lpBaseOfImage);
			printf("[mini_debugger] process created mainBase=%llx mainThread=%lu\n",
				static_cast<unsigned long long>(g_mainModuleBase), event.dwThreadId);
			fflush(stdout);
			for (uint64_t rva : g_pendingBreakpointRvas)
				InstallBreakpoint(g_mainModuleBase + rva);
			break;

		case LOAD_DLL_DEBUG_EVENT:
			if (event.u.LoadDll.hFile)
				CloseHandle(event.u.LoadDll.hFile);
			break;

		case EXCEPTION_DEBUG_EVENT:
		{
			const EXCEPTION_DEBUG_INFO& info = event.u.Exception;
			const DWORD code = info.ExceptionRecord.ExceptionCode;
			ExceptionStats& stats = g_stats[code];
			stats.count++;
			if (info.dwFirstChance)
				stats.firstChance++;

			// Debugger-owned software breakpoints are handled normally.
			if (code == EXCEPTION_BREAKPOINT && HandleDebuggerBreakpoint(info, event.dwThreadId))
			{
				stats.handled++;
				continueStatus = DBG_CONTINUE;
			}
			// The first unowned breakpoint is the system/debugger initial breakpoint.
			else if (code == EXCEPTION_BREAKPOINT && !initialBreakpointSeen)
			{
				initialBreakpointSeen = true;
				stats.handled++;
				continueStatus = DBG_CONTINUE;
				printf("[mini_debugger] system initial breakpoint at %p, continuing\n",
					info.ExceptionRecord.ExceptionAddress);
				fflush(stdout);
			}
			// Pass Arxan/CWHook generated exceptions to the debuggee so its VEH
			// chain can process them (debuggee handlers fix up context/RIP).
			else if (code == EXCEPTION_BREAKPOINT ||
				code == EXCEPTION_ILLEGAL_INSTRUCTION ||
				code == STATUS_INVALID_HANDLE ||
				code == EXCEPTION_SINGLE_STEP)
			{
				stats.passed++;
				continueStatus = DBG_EXCEPTION_NOT_HANDLED;
			}
			else
			{
				stats.passed++;
				continueStatus = DBG_EXCEPTION_NOT_HANDLED;
				if (!info.dwFirstChance)
					printEvent = true;
			}

			if (g_verbose || stats.count <= 2 || (stats.count % 1000) == 0)
				printEvent = true;
			break;
		}

		case EXIT_PROCESS_DEBUG_EVENT:
			printf("[mini_debugger] process exited code=%lu\n", event.u.ExitProcess.dwExitCode);
			fflush(stdout);
			ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
			goto done;

		case CREATE_THREAD_DEBUG_EVENT:
		case EXIT_THREAD_DEBUG_EVENT:
		case OUTPUT_DEBUG_STRING_EVENT:
		case RIP_EVENT:
		default:
			continueStatus = DBG_CONTINUE;
			break;
		}

		totalDebugEvents++;
		if (printEvent && event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
		{
			const EXCEPTION_DEBUG_INFO& info = event.u.Exception;
			printf("[mini_debugger] exception code=%08lx first=%lu addr=%p %s (count=%llu)\n",
				info.ExceptionRecord.ExceptionCode,
				info.dwFirstChance,
				info.ExceptionRecord.ExceptionAddress,
				continueStatus == DBG_CONTINUE ? "DBG_CONTINUE" : "DBG_EXCEPTION_NOT_HANDLED",
				static_cast<unsigned long long>(g_stats[info.ExceptionRecord.ExceptionCode].count));
			fflush(stdout);
		}

		if (!ContinueDebugEvent(event.dwProcessId, event.dwThreadId, continueStatus))
		{
			printf("[mini_debugger] ContinueDebugEvent failed: %lu\n", GetLastError());
			break;
		}
	}

done:
	printf("[mini_debugger] summary: totalEvents=%llu\n", static_cast<unsigned long long>(totalDebugEvents));
	for (const auto& pair : g_stats)
	{
		const ExceptionStats& stats = pair.second;
		printf("  code=%08lx count=%llu firstChance=%llu passed=%llu handled=%llu\n",
			pair.first, static_cast<unsigned long long>(stats.count),
			static_cast<unsigned long long>(stats.firstChance),
			static_cast<unsigned long long>(stats.passed),
			static_cast<unsigned long long>(stats.handled));
	}
	fflush(stdout);

	TerminateProcess(g_process, 0);
	CloseHandle(g_process);
	return 0;
}
