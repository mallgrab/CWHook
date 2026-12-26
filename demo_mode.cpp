// Theater/Demo offline support for Call of Duty: Black Ops Cold War.
//
// ColdWar ships the BO4-era demo recorder/player but gates it behind online
// session checks and replaces the local filesystem implementation of
// Demo_OpenFileWrite / Demo_OpenFileRead with a memory-buffer / file-share
// streaming implementation. This module hooks the gating and storage layer to
// let recorded demos be stored in <game>\demos and loaded again with the
// built-in `demo_play <name>` command (which drives the normal theater
// playback path and its demo_* commands).
//
// NOTE: This file intentionally uses only Win32 primitives and plain C buffers
// (no std::mutex / std::string / std::vector). The game ships an old
// msvcp140.dll (14.24) in its directory, which is ABI-incompatible with the
// STL types from the VS2022 toolset used to build CWHook; using std::mutex in a
// game-called detour crashes inside msvcp140!_Mtx_lock.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#include <intrin.h>

#include "libs/minhook/include/MinHook.h"
#include "demo_mode.h"
#include "demo_overlay.h"
#include "theater.h"

extern FILE* logFile;

namespace
{
	// RVAs in the dumped ColdWar image (image base 0x7ff6957d0000).
	constexpr uint64_t RVA_Demo_IsEnabled = 0x941bad0;
	constexpr uint64_t RVA_Demo_OpenFileWrite = 0xb5a10d0;
	constexpr uint64_t RVA_Demo_OpenFileRead = 0xb5a10a0;
	constexpr uint64_t RVA_Demo_ValidateFileHandle = 0xb5a1070;
	constexpr uint64_t RVA_Demo_CloseFile = 0xb5a0fc0;
	constexpr uint64_t RVA_Demo_IsReadyForStreamedDemoPlayback = 0x96eefc0;
	constexpr uint64_t RVA_Demo_IsEnoughFileDataLoaded = 0x96eef50;
	constexpr uint64_t RVA_Demo_SetupStreamingForRecording = 0x9703a40;
	constexpr uint64_t RVA_Demo_StreamWrite = 0x96f0430;
	constexpr uint64_t RVA_Demo_InitServerRecording = 0x97a50e0;
	constexpr uint64_t RVA_ServerClients = 0x7ff6a6685b00 - 0x7ff6957d0000;
	constexpr uint64_t RVA_SessionMode = 0x7ff6ae22c7f8 - 0x7ff6957d0000;

	// Layout matches the 32-byte demoFileHandle used by Demo_OpenFileWrite /
	// Demo_OpenFileRead and Demo_CloseFile in ColdWar:
	//   +0x00 ptr        +0x08 size       +0x0c offset
	//   +0x10 handle     +0x18 ioMethod   +0x1c unknown
	struct DemoFileHandle
	{
		void* ptr;
		uint32_t size;
		uint32_t offset;
		uint64_t handle;
		uint32_t ioMethod;
		uint32_t unknown;
	};
	static_assert(sizeof(DemoFileHandle) == 0x20, "demoFileHandle layout mismatch");

	typedef bool(__fastcall* Demo_IsEnabledFn)();
	typedef bool(__fastcall* Demo_OpenFileWriteFn)(const char* filename, DemoFileHandle* handle, bool useFileSystem);
	typedef bool(__fastcall* Demo_OpenFileReadFn)(const char* filename, DemoFileHandle* handle, bool useFileSystem);
	typedef bool(__fastcall* Demo_ValidateFileHandleFn)(DemoFileHandle* handle);
	typedef void(__fastcall* Demo_CloseFileFn)(DemoFileHandle* handle);
	typedef bool(__fastcall* Demo_IsReadyFn)();
	typedef bool(__fastcall* Demo_IsEnoughDataFn)();
	typedef bool(__fastcall* Demo_SetupStreamingFn)(int controllerIndex, const char* demoName, DemoFileHandle* handle);
	typedef int(__fastcall* Demo_StreamWriteFn)(const void* data, int size);

	Demo_IsEnabledFn g_demoIsEnabledOrig = nullptr;
	Demo_ValidateFileHandleFn g_demoValidateHandleOrig = nullptr;
	Demo_CloseFileFn g_demoCloseFileOrig = nullptr;

	SRWLOCK g_lock = SRWLOCK_INIT;

	char g_exeDir[MAX_PATH] = {};
	char g_demoDir[MAX_PATH] = {};

	// Recording state.
	HANDLE g_recordFile = INVALID_HANDLE_VALUE;
	char g_recordPath[MAX_PATH] = {};
	uint8_t* g_recordBuffer = nullptr;
	size_t g_recordBufferUsed = 0;
	size_t g_recordBufferCap = 0;
	uint64_t g_recordBytes = 0;
	uint64_t g_recordBytesWritten = 0;
	void* g_recordHandle = nullptr;
	bool g_loggedFirstWrite = false;
	bool g_loggedStreamSetupSkip = false;
	volatile LONG g_autoRecord = 1;
	volatile LONG g_recordNextMatch = 0;
	// Clearing the one-shot arm must not turn off Demo_IsEnabled while the
	// engine is still writing that match.
	volatile LONG g_recordingActive = 0;
	volatile LONG g_enabledChecks = 0;
	volatile LONG g_recordOpens = 0;
	volatile LONG g_streamWrites = 0;
	uintptr_t g_imageBase = 0;
	volatile LONG g_startupEnabledChecks = 0;
	volatile LONG g_framePrecheckEnabledChecks = 0;
	volatile LONG g_callbackEnabledChecks = 0;
	volatile LONG g_recordInitRequested = 0;

	// Playback state. Keeps the loaded .demo bytes alive for the lifetime of a
	// playback (the engine only resets the handle on close, it never frees ptr).
	void* g_playbackBuffer = nullptr;
	size_t g_playbackBufferSize = 0;

	constexpr size_t kRecordFlushThreshold = 256 * 1024;
	constexpr size_t kRecordBufferAlloc = kRecordFlushThreshold + 0x1000;

	void DemoLog(const char* fmt, ...)
	{
		char msg[1024];
		va_list args;
		va_start(args, fmt);
		vsnprintf(msg, sizeof(msg), fmt, args);
		va_end(args);

		printf("%s", msg);
		fflush(stdout);

		FILE* lf = logFile;
		if (lf)
		{
			fprintf(lf, "%s", msg);
			fflush(lf);
		}
	}

	void TryLocalMpRecordingStartup()
	{
		if (!InterlockedCompareExchange(&g_recordingActive, 0, 0)
			|| InterlockedCompareExchange(&g_recordInitRequested, 0, 0))
			return;

		// Mirror this build's Com_SessionMode_IsGameMode and
		// Com_SessionMode_IsOnlineGame queries without changing the mode.
		constexpr uint32_t kMultiplayer = 1;
		constexpr uint32_t kNetworkModeMask = 0xf0;
		constexpr uint32_t kOnlineGame = 0x20;
		uint32_t sessionMode = 0;
		if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(g_imageBase + RVA_SessionMode),
				&sessionMode, sizeof(sessionMode), nullptr)
			|| (sessionMode >> 12) != kMultiplayer || (sessionMode & kNetworkModeMask) == kOnlineGame)
			return;

		const DemoRecordGateDiagnostics before = Demo_ReadRecordGateDiagnostics();
		if (before.demoState != 1 || before.startupAllowed != 1 || before.startupCompleted != 0
			|| before.startupDeferred != 0 || before.serverTickFlag != 0)
			return;

		uintptr_t clients = 0;
		int hostClientState = 0;
		// In the controlled single-player local host, slot zero is the host.
		// State 5 is the active state checked by the native recording precheck.
		if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(g_imageBase + RVA_ServerClients),
				&clients, sizeof(clients), nullptr)
			|| !clients || !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(clients),
				&hostClientState, sizeof(hostClientState), nullptr) || hostClientState != 5)
			return;

		// The initializer can defer to the owning thread. The engine's demo
		// update then consumes the deferred request and calls it again.
		if (InterlockedCompareExchange(&g_recordInitRequested, 1, 0) != 0)
			return;
		DemoLog("[demo] local MP: requesting native recording startup on the server tick\n");
		using InitServerRecordingFn = void(__fastcall*)();
		reinterpret_cast<InitServerRecordingFn>(g_imageBase + RVA_Demo_InitServerRecording)();
		const DemoRecordGateDiagnostics after = Demo_ReadRecordGateDiagnostics();
		DemoLog("[demo] local MP: native startup state=%d completed=%d deferred=%d tick=%d\n",
			after.demoState, after.startupCompleted, after.startupDeferred, after.serverTickFlag);
	}

	void BuildExeDirectory()
	{
		DWORD len = GetModuleFileNameA(nullptr, g_exeDir, (DWORD)sizeof(g_exeDir));
		if (len == 0 || len >= sizeof(g_exeDir))
		{
			strcpy_s(g_exeDir, ".");
		}
		else
		{
			char* slash = strrchr(g_exeDir, '\\');
			if (!slash)
				slash = strrchr(g_exeDir, '/');
			if (slash)
				*slash = '\0';
			else
				strcpy_s(g_exeDir, ".");
		}
		sprintf_s(g_demoDir, "%s\\demos", g_exeDir);
	}

	void SanitizeFileName(const char* input, char* out, size_t outSize)
	{
		if (!out || outSize == 0)
			return;
		out[0] = '\0';

		const char* src = input ? input : "";
		const char* slash = strrchr(src, '\\');
		const char* slash2 = strrchr(src, '/');
		if (slash2 && (!slash || slash2 > slash))
			slash = slash2;
		if (slash)
			src = slash + 1;

		size_t n = 0;
		for (; src[n] && n + 1 < outSize; ++n)
		{
			unsigned char c = (unsigned char)src[n];
			if (c < 0x20 || strchr("<>:\"/\\|?*", (int)c) != nullptr)
				out[n] = '_';
			else
				out[n] = (char)c;
		}
		out[n] = '\0';

		if (n == 0)
		{
			strcpy_s(out, outSize, "demo");
			n = 4;
		}

		if (n < 5 || _stricmp(out + n - 5, ".demo") != 0)
			strcat_s(out, outSize, ".demo");
	}

	void MakeDemoPath(const char* filename, char* out, size_t outSize)
	{
		char stem[MAX_PATH] = {};
		SanitizeFileName(filename, stem, sizeof(stem));
		sprintf_s(out, outSize, "%s\\%s", g_demoDir, stem);
	}

	bool FileExistsA(const char* path)
	{
		DWORD attrs = GetFileAttributesA(path);
		return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
	}

	bool ResolveDemoReadPath(const char* filename, char* outPath, size_t outSize)
	{
		if (!filename || !*filename)
			return false;

		char stem[MAX_PATH] = {};
		char stemDemo[MAX_PATH] = {};
		SanitizeFileName(filename, stem, sizeof(stem));

		char candidates[5][MAX_PATH] = {};
		int count = 0;

		if (strchr(filename, '/') || strchr(filename, '\\') || strchr(filename, ':'))
			strncpy_s(candidates[count++], filename, _TRUNCATE);
		sprintf_s(candidates[count++], "%s\\%s", g_demoDir, stem);
		if (!strstr(stem, ".demo") && !strstr(stem, ".DEMO"))
		{
			sprintf_s(stemDemo, "%s.demo", stem);
			sprintf_s(candidates[count++], "%s\\%s", g_demoDir, stemDemo);
		}
		sprintf_s(candidates[count++], "%s\\%s", g_exeDir, stem);
		strncpy_s(candidates[count++], filename, _TRUNCATE);

		for (int i = 0; i < count; ++i)
		{
			if (FileExistsA(candidates[i]))
			{
				strncpy_s(outPath, outSize, candidates[i], _TRUNCATE);
				return true;
			}
		}
		return false;
	}

	bool FlushRecordBufferLocked()
	{
		if (g_recordBufferUsed == 0)
			return true;
		if (g_recordFile == INVALID_HANDLE_VALUE || !g_recordBuffer)
			return false;

		size_t offset = 0;
		while (offset < g_recordBufferUsed)
		{
			size_t remaining = g_recordBufferUsed - offset;
			DWORD chunk = (DWORD)(remaining > 0x100000 ? 0x100000 : remaining);
			DWORD written = 0;
			BOOL ok = WriteFile(g_recordFile, g_recordBuffer + offset, chunk, &written, nullptr);
			DWORD error = ok ? ERROR_SUCCESS : GetLastError();
			offset += written;
			g_recordBytesWritten += written;
			if (!ok || written == 0)
			{
				DemoLog("[demo] write failed for %s (error %lu)\n", g_recordPath, error);
				break;
			}
		}
		if (offset < g_recordBufferUsed)
			memmove(g_recordBuffer, g_recordBuffer + offset, g_recordBufferUsed - offset);
		g_recordBufferUsed -= offset;
		return g_recordBufferUsed == 0;
	}

	void CloseRecordFileLocked()
	{
		if (g_recordFile == INVALID_HANDLE_VALUE)
		{
			InterlockedExchange(&g_recordingActive, 0);
			g_recordHandle = nullptr;
			g_recordPath[0] = '\0';
			g_recordBufferUsed = 0;
			g_recordBytes = 0;
			g_recordBytesWritten = 0;
			return;
		}

		bool complete = FlushRecordBufferLocked() && g_recordBytesWritten == g_recordBytes;
		CloseHandle(g_recordFile);
		g_recordFile = INVALID_HANDLE_VALUE;
		InterlockedExchange(&g_recordingActive, 0);

		if (complete && g_recordBytesWritten >= 128)
			DemoLog("[demo] saved %s (%llu bytes)\n", g_recordPath, (unsigned long long)g_recordBytesWritten);
		else if (complete)
			DemoLog("[demo] stopped before playable frames: %s (%llu bytes; file preserved)\n",
				g_recordPath, (unsigned long long)g_recordBytesWritten);
		else
			DemoLog("[demo] incomplete %s (%llu of %llu bytes written)\n", g_recordPath,
				(unsigned long long)g_recordBytesWritten, (unsigned long long)g_recordBytes);

		if (g_recordBuffer)
		{
			free(g_recordBuffer);
			g_recordBuffer = nullptr;
		}
		g_recordBufferUsed = 0;
		g_recordBufferCap = 0;
		g_recordHandle = nullptr;
		g_recordPath[0] = '\0';
		g_recordBytes = 0;
		g_recordBytesWritten = 0;
		g_loggedFirstWrite = false;
	}

	bool __fastcall Demo_IsEnabled_Hook()
	{
		InterlockedIncrement(&g_enabledChecks);
		// Record only the direct caller of the already-installed hook. These
		// ranges come from the saved Cold War function boundaries, not BO4.
		uintptr_t returnAddress = (uintptr_t)_ReturnAddress();
		uintptr_t rva = returnAddress - g_imageBase;
		if (rva >= 0x97a50e0 && rva < 0x97a5300)
			InterlockedIncrement(&g_startupEnabledChecks);
		else if (rva >= 0x97a5580 && rva < 0x97a5627)
		{
			InterlockedIncrement(&g_framePrecheckEnabledChecks);
			TryLocalMpRecordingStartup();
		}
		else if (rva >= 0x3c7add0 && rva < 0x3c7adf4)
			InterlockedIncrement(&g_callbackEnabledChecks);
		// Only start local recording when the panel has enabled it. Do not call
		// the original from our DLL: some engine functions inspect callers.
		return InterlockedCompareExchange(&g_autoRecord, 0, 0) != 0
			|| InterlockedCompareExchange(&g_recordNextMatch, 0, 0) != 0
			|| InterlockedCompareExchange(&g_recordingActive, 0, 0) != 0;
	}

	bool __fastcall Demo_OpenFileWrite_Hook(const char* filename, DemoFileHandle* handle, bool useFileSystem)
	{
		InterlockedIncrement(&g_recordOpens);
		(void)useFileSystem;
		AcquireSRWLockExclusive(&g_lock);

		CloseRecordFileLocked();

		if (!handle)
		{
			ReleaseSRWLockExclusive(&g_lock);
			return false;
		}

		char path[MAX_PATH] = {};
		MakeDemoPath(filename, path, sizeof(path));

		// Recordings are user data. A second match with the same generated name
		// must not truncate an earlier demo, even if it was incomplete.
		HANDLE file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		DWORD createError = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
		if (file == INVALID_HANDLE_VALUE && createError == ERROR_FILE_EXISTS)
		{
			char stem[MAX_PATH] = {};
			strcpy_s(stem, path);
			char* extension = strrchr(stem, '.');
			if (extension && _stricmp(extension, ".demo") == 0)
				*extension = '\0';
			for (int suffix = 1; suffix <= 999; ++suffix)
			{
				int length = snprintf(path, sizeof(path), "%s_%03d.demo", stem, suffix);
				if (length <= 0 || length >= (int)sizeof(path))
					break;
				file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
					CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				createError = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
				if (file != INVALID_HANDLE_VALUE || createError != ERROR_FILE_EXISTS)
					break;
			}
		}
		if (file == INVALID_HANDLE_VALUE)
		{
			DemoLog("[demo] failed to create %s (error %lu)\n", path, createError);
			ReleaseSRWLockExclusive(&g_lock);
			return false;
		}

		g_recordBuffer = (uint8_t*)malloc(kRecordBufferAlloc);
		if (!g_recordBuffer)
		{
			CloseHandle(file);
			ReleaseSRWLockExclusive(&g_lock);
			return false;
		}
		g_recordBufferUsed = 0;
		g_recordBufferCap = kRecordBufferAlloc;
		g_recordFile = file;
		strncpy_s(g_recordPath, path, _TRUNCATE);
		g_recordBytes = 0;
		g_recordBytesWritten = 0;
		g_recordHandle = handle;
		InterlockedExchange(&g_recordInitRequested, 0);
		InterlockedExchange(&g_recordingActive, 1);

		handle->ptr = nullptr;
		handle->size = 0;
		handle->offset = 0;
		handle->handle = 1;
		handle->ioMethod = 2; // DEMO_FILE_IO_METHOD_MEMORY_BUFFER
		handle->unknown = 0;

		DemoLog("[demo] recording %s -> %s\n", filename ? filename : "(null)", path);
		ReleaseSRWLockExclusive(&g_lock);
		return true;
	}

	bool __fastcall Demo_OpenFileRead_Hook(const char* filename, DemoFileHandle* handle, bool useFileSystem)
	{
		(void)useFileSystem;
		if (!handle)
			return false;
		char path[MAX_PATH] = {};
		if (!ResolveDemoReadPath(filename, path, sizeof(path)))
		{
			DemoLog("[demo] demo file not found: %s\n", filename ? filename : "(null)");
			return false;
		}

		HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			DemoLog("[demo] failed to open %s (error %lu)\n", path, GetLastError());
			return false;
		}

		LARGE_INTEGER fileSize{};
		if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart <= 0 || fileSize.QuadPart > 0x7fffffffLL)
		{
			DemoLog("[demo] invalid demo file size for %s\n", path);
			CloseHandle(file);
			return false;
		}

		size_t size = (size_t)fileSize.QuadPart;
		void* buffer = malloc(size);
		if (!buffer)
		{
			DemoLog("[demo] out of memory loading %s (%u bytes)\n", path, (unsigned)size);
			CloseHandle(file);
			return false;
		}

		size_t totalRead = 0;
		while (totalRead < size)
		{
			DWORD chunk = (DWORD)((size - totalRead) > 0x100000 ? 0x100000 : (size - totalRead));
			DWORD bytesRead = 0;
			if (!ReadFile(file, (uint8_t*)buffer + totalRead, chunk, &bytesRead, nullptr) || bytesRead == 0)
				break;
			totalRead += bytesRead;
		}
		CloseHandle(file);

		if (totalRead != size)
		{
			DemoLog("[demo] short read for %s (%u/%u)\n", path, (unsigned)totalRead, (unsigned)size);
			free(buffer);
			return false;
		}

		AcquireSRWLockExclusive(&g_lock);
		if (g_playbackBuffer)
		{
			free(g_playbackBuffer);
			g_playbackBuffer = nullptr;
			g_playbackBufferSize = 0;
		}
		g_playbackBuffer = buffer;
		g_playbackBufferSize = size;
		theater::FileLoaded();

		handle->ptr = buffer;
		handle->size = (uint32_t)size;
		handle->offset = 0;
		handle->handle = 1;
		handle->ioMethod = 2;
		handle->unknown = 0;

		DemoLog("[demo] loaded %s (%u bytes)\n", path, (unsigned)size);
		ReleaseSRWLockExclusive(&g_lock);
		return true;
	}

	bool __fastcall Demo_ValidateFileHandle_Hook(DemoFileHandle* handle)
	{
		// During Demo_Play_f the engine validates and copies the download-stream
		// handle before it calls Demo_OpenFileRead. That global handle is empty
		// offline, so treat it as valid; Demo_OpenFileRead then replaces the
		// fields with the locally loaded file.
		(void)handle;
		return true;
	}

	void __fastcall Demo_CloseFile_Hook(DemoFileHandle* handle)
	{
		AcquireSRWLockExclusive(&g_lock);
		if (g_recordFile != INVALID_HANDLE_VALUE && (g_recordHandle == nullptr || handle == g_recordHandle))
			CloseRecordFileLocked();
		ReleaseSRWLockExclusive(&g_lock);

		// Preserve original handle-clearing behavior.
		if (g_demoCloseFileOrig)
		{
			g_demoCloseFileOrig(handle);
		}
		else if (handle)
		{
			if (handle->ioMethod == 2)
				handle->offset = 0;
			handle->handle = 0;
			handle->ioMethod = 0;
		}
	}

	bool __fastcall Demo_IsReadyForStreamedDemoPlayback_Hook()
	{
		// Local files are fully resident in memory; no download stream needed.
		return true;
	}

	bool __fastcall Demo_IsEnoughFileDataLoaded_Hook()
	{
		// Used by the playback frame tick to ensure enough streamed bytes are
		// present. Our whole file is resident, so always report ready.
		return true;
	}

	bool __fastcall Demo_SetupStreamingForRecording_Hook(int controllerIndex, const char* demoName, DemoFileHandle* handle)
	{
		(void)controllerIndex;
		(void)handle;
		if (!g_loggedStreamSetupSkip)
		{
			g_loggedStreamSetupSkip = true;
			DemoLog("[demo] skipping fileshare streaming setup (%s); writing locally\n",
				demoName ? demoName : "?");
		}
		return true;
	}

	int __fastcall Demo_StreamWrite_Hook(const void* data, int size)
	{
		InterlockedIncrement(&g_streamWrites);
		if (size <= 0)
			return 0;
		if (!data)
			return 0;

		AcquireSRWLockExclusive(&g_lock);
		size_t toCopy = 0;
		if (g_recordFile != INVALID_HANDLE_VALUE && g_recordBuffer)
		{
			size_t remaining = g_recordBufferCap - g_recordBufferUsed;
			if ((size_t)size > remaining)
			{
				FlushRecordBufferLocked();
				remaining = g_recordBufferCap - g_recordBufferUsed;
				if ((size_t)size > remaining)
				{
					size_t newCap = g_recordBufferCap + (size_t)size + kRecordBufferAlloc;
					uint8_t* newBuf = (uint8_t*)realloc(g_recordBuffer, newCap);
					if (newBuf)
					{
						g_recordBuffer = newBuf;
						g_recordBufferCap = newCap;
						remaining = g_recordBufferCap - g_recordBufferUsed;
					}
				}
			}

			toCopy = (size_t)size < remaining ? (size_t)size : remaining;
			if (toCopy)
			{
				memcpy(g_recordBuffer + g_recordBufferUsed, data, toCopy);
				g_recordBufferUsed += toCopy;
			}
			g_recordBytes += (uint64_t)toCopy;
			// A 66-byte MP file can be created without any usable frames.
			// Keep the one-shot arm until recording produces a real stream.
			if (g_recordBytes >= 128
				&& InterlockedCompareExchange(&g_recordNextMatch, 0, 1) == 1)
				DemoLog("[demo] one-shot arm consumed after stream reached 128 bytes\n");

			if (!g_loggedFirstWrite)
			{
				g_loggedFirstWrite = true;
				DemoLog("[demo] received first %d bytes of demo stream for %s\n", size, g_recordPath);
			}

			if (g_recordBufferUsed >= kRecordFlushThreshold)
				FlushRecordBufferLocked();
		}
		ReleaseSRWLockExclusive(&g_lock);
		return (int)toCopy;
	}

	struct HookEntry
	{
		uint64_t rva;
		void* detour;
		void** original;
		const char* name;
	};

	bool InstallHooks()
	{
		uint64_t base = (uint64_t)GetModuleHandleA(nullptr);
		if (!base)
			return false;
		g_imageBase = (uintptr_t)base;
		BuildExeDirectory();
		CreateDirectoryA(g_demoDir, nullptr);

		HookEntry hooks[] = {
			{ RVA_Demo_IsEnabled, (void*)&Demo_IsEnabled_Hook, (void**)&g_demoIsEnabledOrig, "Demo_IsEnabled" },
			{ RVA_Demo_OpenFileWrite, (void*)&Demo_OpenFileWrite_Hook, nullptr, "Demo_OpenFileWrite" },
			{ RVA_Demo_OpenFileRead, (void*)&Demo_OpenFileRead_Hook, nullptr, "Demo_OpenFileRead" },
			{ RVA_Demo_ValidateFileHandle, (void*)&Demo_ValidateFileHandle_Hook, (void**)&g_demoValidateHandleOrig, "Demo_ValidateFileHandle" },
			{ RVA_Demo_CloseFile, (void*)&Demo_CloseFile_Hook, (void**)&g_demoCloseFileOrig, "Demo_CloseFile" },
			{ RVA_Demo_IsReadyForStreamedDemoPlayback, (void*)&Demo_IsReadyForStreamedDemoPlayback_Hook, nullptr, "Demo_IsReadyForStreamedDemoPlayback" },
			{ RVA_Demo_IsEnoughFileDataLoaded, (void*)&Demo_IsEnoughFileDataLoaded_Hook, nullptr, "Demo_IsEnoughFileDataLoaded" },
			{ RVA_Demo_SetupStreamingForRecording, (void*)&Demo_SetupStreamingForRecording_Hook, nullptr, "Demo_SetupStreamingForRecording" },
			{ RVA_Demo_StreamWrite, (void*)&Demo_StreamWrite_Hook, nullptr, "Demo_StreamWrite" },
		};

		int installed = 0;
		for (const HookEntry& entry : hooks)
		{
			void* target = (void*)(base + entry.rva);
			void* original = nullptr;
			MH_STATUS status = MH_CreateHook(target, entry.detour, &original);
			if (status != MH_OK)
			{
				DemoLog("[demo] MH_CreateHook(%s @ +0x%llx) failed: %d\n", entry.name, (unsigned long long)entry.rva, (int)status);
				continue;
			}
			if (entry.original)
				*entry.original = original;
			status = MH_EnableHook(target);
			if (status != MH_OK)
			{
				DemoLog("[demo] MH_EnableHook(%s @ +0x%llx) failed: %d\n", entry.name, (unsigned long long)entry.rva, (int)status);
				continue;
			}
			installed++;
		}

		DemoLog("[demo] initialized: %d/%u hooks, demos dir = %s\n", installed, (unsigned)(sizeof(hooks) / sizeof(hooks[0])), g_demoDir);
		return installed > 0;
	}
}

void InitializeDemoMode()
{
	static bool initialized = false;
	if (initialized)
		return;
	initialized = true;
	if (InstallHooks())
	{
		theater::Initialize(g_imageBase);
		InitializeDemoOverlay();
	}
}

bool Demo_QueueLocalPlayback(const char* command)
{
	constexpr char prefix[] = "demo_play ";
	const size_t length = strnlen_s(command, MAX_PATH + 16);
	if (length == 0 || length >= MAX_PATH + 16)
		return false;
	const int state = Demo_ReadRecordGateDiagnostics().demoState;
	if (!g_imageBase || (*reinterpret_cast<const uint32_t*>(g_imageBase + RVA_SessionMode) & 0xf0) == 0x20)
		return false;
	const bool startPlayback = state == 0 && length > sizeof(prefix) - 1
		&& strncmp(command, prefix, sizeof(prefix) - 1) == 0;
	const bool controlPlayback = state == 2 && (strcmp(command, "demo_jumptostart") == 0
		|| strcmp(command, "demo_pause") == 0 || strcmp(command, "demo_switchcamera") == 0);
	if (!startPlayback && !controlPlayback)
		return false;
	if (startPlayback && strspn(command + sizeof(prefix) - 1,
		"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != length - (sizeof(prefix) - 1))
		return false;

	// Com_EventLoop appends event type 3's string and a newline to the normal
	// client command buffer. The queue owns and frees the payload through the
	// game's CRT, so allocate it with the matching game allocator.
	using Allocate = void*(__fastcall*)(size_t);
	using QueueEvent = void(__fastcall*)(int time, int eventType, int value, int value2,
		int controller, int payloadBytes, void* payload);
	const auto allocate = reinterpret_cast<Allocate>(g_imageBase + 0xd598db0);
	const auto queueEvent = reinterpret_cast<QueueEvent>(g_imageBase + 0xcc557b0);
	const size_t payloadBytes = length + 1;
	auto* payload = static_cast<char*>(allocate(payloadBytes));
	if (!payload)
	{
		DemoLog("[demo] console event allocation failed\n");
		return false;
	}
	memcpy(payload, command, payloadBytes);
	constexpr int kConsoleEvent = 3;
	queueEvent(0, kConsoleEvent, 0, 0, 0, static_cast<int>(payloadBytes), payload);
	DemoLog("[demo] queued console event for %s\n", command);
	return true;
}

bool Demo_AutoRecordEnabled()
{
	return InterlockedCompareExchange(&g_autoRecord, 0, 0) != 0;
}

void Demo_SetAutoRecord(bool enabled)
{
	InterlockedExchange(&g_autoRecord, enabled ? 1 : 0);
	DemoLog("[demo] auto-record %s\n", enabled ? "enabled" : "disabled");
}

bool Demo_NextMatchArmed()
{
	return InterlockedCompareExchange(&g_recordNextMatch, 0, 0) != 0;
}

void Demo_ArmNextMatch()
{
	InterlockedExchange(&g_recordNextMatch, 1);
	DemoLog("[demo] armed next match\n");
}

long Demo_EnabledChecks()
{
	return InterlockedCompareExchange(&g_enabledChecks, 0, 0);
}

long Demo_RecordOpens()
{
	return InterlockedCompareExchange(&g_recordOpens, 0, 0);
}

long Demo_StreamWrites()
{
	return InterlockedCompareExchange(&g_streamWrites, 0, 0);
}

DemoRecordCallsiteCounters Demo_ReadRecordCallsiteCounters()
{
	return {
		InterlockedCompareExchange(&g_startupEnabledChecks, 0, 0),
		InterlockedCompareExchange(&g_framePrecheckEnabledChecks, 0, 0),
		InterlockedCompareExchange(&g_callbackEnabledChecks, 0, 0)
	};
}

DemoRecordGateDiagnostics Demo_ReadRecordGateDiagnostics()
{
	DemoRecordGateDiagnostics result = { -1, -1, -1, -1, -1 };
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	if (!base)
		return result;

	// Saved static analysis: Demo_IsRecording reads state at RVA 0x117b5f80.
	// The recording-tick precheck at RVA 0x97a5580 requires a nonzero byte at
	// [server context + 0x1a614]. ReadProcessMemory keeps this diagnostic safe
	// if the server context is being torn down while the panel renders.
	SIZE_T bytes = 0;
	if (ReadProcessMemory(GetCurrentProcess(), (void*)(base + 0x117b5f80),
		&result.demoState, sizeof(result.demoState), &bytes)
		&& bytes == sizeof(result.demoState))
	{
		uintptr_t serverContext = 0;
		bytes = 0;
		if (ReadProcessMemory(GetCurrentProcess(), (void*)(base + 0x117b5f90),
			&serverContext, sizeof(serverContext), &bytes)
			&& bytes == sizeof(serverContext)
			&& serverContext && serverContext <= UINTPTR_MAX - 0x1a614)
		{
			unsigned char flag = 0;
			bytes = 0;
			if (ReadProcessMemory(GetCurrentProcess(), (void*)(serverContext + 0x1a614),
				&flag, sizeof(flag), &bytes) && bytes == sizeof(flag))
				result.serverTickFlag = flag;

			// 0x97a50e0 marks +98896 on success; 0x941b350 consumes the
			// deferred-start request at +98897 from the wrong-thread path.
			unsigned char startup[4] = {};
			bytes = 0;
			if (ReadProcessMemory(GetCurrentProcess(), (void*)(serverContext + 98894),
				startup, sizeof(startup), &bytes) && bytes == sizeof(startup))
			{
				result.startupAllowed = startup[0];
				result.startupCompleted = startup[2];
				result.startupDeferred = startup[3];
			}
		}
	}
	return result;
}
