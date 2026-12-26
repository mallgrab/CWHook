#define PHNT_VERSION PHNT_WIN10_22H2
#include <phnt_windows.h>
#include <phnt.h>
#include <ntexapi.h>
#include <ntpsapi.h>
#include <minidumpapiset.h>

#include <TlHelp32.h>
#include <mmeapi.h>

#include <filesystem>
#include <string.h>
#include <stdio.h>
#include <vector>
#include <atomic>
#include <stdint.h>
#include <intrin.h>
#include <string>
#include <string_view>
#include <iostream>
#include <filesystem>

#include <asmjit/core/jitruntime.h>
#include <asmjit/x86/x86assembler.h>

#include "libs/patterns/Hooking.Patterns.h"
#include "libs/minhook/include/MinHook.h"
#include "restorentdll.h"
#include "utils.h"
#include "systemhooks.h"
#include "exceptions.h"
#include "arxan.h"
#include "paths.h"
#include "pluginloader.h"

bool weAreDebugging = false;
DWORD inputThreadId = -1;
HANDLE inputHandle = nullptr;
void* RtlRestoreContextAddr;

// ntdll hooks
NtUserQueryWindow_t NtUserQueryWindowOrig;
NtUserGetForegroundWindow_t NtUserGetForegroundWindowOrig;
NtUserBuildHwndList_t NtUserBuildHwndListOrig;
NtSetInformationProcess_t NtSetInformationProcessOrig;
NtUserFindWindowEx_t NtUserFindWindowExOrig;
NtUserWindowFromPoint_t NtUserWindowFromPointOrig;
NtAllocateVirtualMemory_t NtAllocateVirtualMemoryOrig;
NtMapViewOfSection_t NtMapViewOfSectionOrig;
NtSetInformationJobObject_t NtSetInformationJobObjectOrig;
NtUserGetClassName_t NtUserGetClassNameOrig;
NtUserInternalGetWindowText_t NtUserInternalGetWindowTextOrig;
LdrRegisterDllNotification_t LdrRegisterDllNotificationOrig;

// kernel32 hooks

// kernelbase hooks

GetWindowText_t GetWindowTextOrig;
EnumWindowsOrig_t EnumWindowsOrig;
GetThreadContext_t GetThreadContextOrig;
CreateThread_t CreateThreadOrig;
AddVectoredExceptionHandler_t AddVectoredExceptionHandlerOrig;
RemoveVectoredExceptionHandler_t RemoveVectoredExceptionHandlerOrig;
SetUnhandledExceptionFilter_t SetUnhandledExceptionFilterOrig;
CheckRemoteDebuggerPresent_t CheckRemoteDebuggerPresentOrig;
CreateMutexEx_t CreateMutexExOrig;
SetWindowsHookEx_t SetWindowsHookExOrig;
SetThreadContext_t SetThreadContextOrig;
CreateWindowEx_t CreateWindowExOrig;
RtlRestoreContext_t RtlRestoreContextOrig;
FreeLibrary_t FreeLibraryOrig;
FreeLibraryAndExitThread_t FreeLibraryAndExitThreadOrig;
GetWindowThreadProcessId_t GetWindowThreadProcessIdOrig;
GetClassName_t GetClassNameOrig;
EnumChildWindows_t EnumChildWindowsOrig;
GetMenu_t GetMenuOrig;
GetMenuString_t GetMenuStringOrig;
GetSubMenu_t GetSubMenuOrig;

GetTickCount_t GetTickCountOrig;
GetTickCount64_t GetTickCount64Orig;
GetLocalTime_t GetLocalTimeOrig;
GetSystemTime_t GetSystemTimeOrig;
NtQuerySystemTime_t NtQuerySystemTimeOrig;
NtQueryPerformanceCounter_t NtQueryPerformanceCounterOrig;

std::vector<VectoredException> VectoredExceptions;
std::vector<UnhandledExceptionFilterRegistration> UnhandledExceptionFilters;
CONTEXT context = {};
uint64_t ntdllSize = 0;

#ifndef CWHOOK_SUBSTITUTE_VEH_HANDLERS
#define CWHOOK_SUBSTITUTE_VEH_HANDLERS 1
#endif

static SRWLOCK g_exceptionRegistryLock = SRWLOCK_INIT;
static std::atomic<uint64_t> g_exceptionRegistrationSequence{ 1 };
static bool g_minHookInitialized = false;
static bool g_substituteVectoredHandlers = (CWHOOK_SUBSTITUTE_VEH_HANDLERS != 0);

PVOID __fastcall AddVectoredExceptionHandlerFunc(ULONG First, PVECTORED_EXCEPTION_HANDLER Handler);
ULONG __stdcall RemoveVectoredExceptionHandlerFunc(PVOID Handle);
LPTOP_LEVEL_EXCEPTION_FILTER __stdcall SetUnhandledExceptionFilterFunc(LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter);

struct VectoredHandlerTrampolineContext
{
	PVECTORED_EXCEPTION_HANDLER originalHandler;
	ExceptionHandlerClassification classification;
	uint64_t registrationOrder;
};

static constexpr size_t kMaxVectoredHandlerTrampolines = 8192;
static constexpr size_t kTrampolineStride = 32;
static uint8_t* g_trampolineStubPool = nullptr;
static VectoredHandlerTrampolineContext g_trampolineContexts[kMaxVectoredHandlerTrampolines];
static size_t g_trampolineCount = 0;

struct KnownExceptionCode
{
	uint32_t code;
	ExceptionHandlerClassification classification;
};

static const KnownExceptionCode kKnownExceptionCodes[] = {
	{ static_cast<uint32_t>(EXCEPTION_BREAKPOINT), ExceptionHandlerClassification::Breakpoint },
	{ static_cast<uint32_t>(EXCEPTION_ILLEGAL_INSTRUCTION), ExceptionHandlerClassification::IllegalInstruction },
	{ static_cast<uint32_t>(STATUS_INVALID_HANDLE), ExceptionHandlerClassification::InvalidHandle },
};

ExceptionHandlerClassification ClassifyExceptionCode(DWORD exceptionCode)
{
	for (const auto& entry : kKnownExceptionCodes)
	{
		if (entry.code == exceptionCode)
			return entry.classification;
	}
	return ExceptionHandlerClassification::Other;
}

const char* ExceptionHandlerClassificationName(ExceptionHandlerClassification classification)
{
	switch (classification)
	{
	case ExceptionHandlerClassification::Breakpoint:
		return "breakpoint";
	case ExceptionHandlerClassification::IllegalInstruction:
		return "illegal-instruction";
	case ExceptionHandlerClassification::InvalidHandle:
		return "invalid-handle";
	case ExceptionHandlerClassification::Other:
		return "other";
	case ExceptionHandlerClassification::Unknown:
	default:
		return "unknown";
	}
}

static size_t ReadCodeBytesSafely(const void* address, void* buffer, size_t size)
{
	if (!address || !buffer || !size)
		return 0;

	const uint8_t* current = static_cast<const uint8_t*>(address);
	uint8_t* output = static_cast<uint8_t*>(buffer);
	size_t copied = 0;

	while (copied < size)
	{
		MEMORY_BASIC_INFORMATION info{};
		if (VirtualQuery(current + copied, &info, sizeof(info)) == 0)
			break;
		if (info.State != MEM_COMMIT)
			break;

		const DWORD protect = info.Protect & 0xFF;
		if (protect == PAGE_NOACCESS || protect == PAGE_GUARD)
			break;

		const uint8_t* regionBase = static_cast<const uint8_t*>(info.BaseAddress);
		const size_t offset = static_cast<size_t>((current + copied) - regionBase);
		if (offset >= info.RegionSize)
			break;

		const size_t available = info.RegionSize - offset;
		const size_t remaining = size - copied;
		const size_t toCopy = available < remaining ? available : remaining;
		memcpy(output + copied, current + copied, toCopy);
		copied += toCopy;
	}

	return copied;
}

static size_t FindCmpImmediate(const uint8_t* bytes, size_t size, uint32_t immediate)
{
	auto immediateMatches = [&](size_t offset) -> bool {
		uint32_t value = 0;
		memcpy(&value, bytes + offset, sizeof(value));
		return value == immediate;
	};

	for (size_t i = 0; i + 1 < size; ++i)
	{
		// cmp eax, imm32
		if (bytes[i] == 0x3D && i + 5 <= size && immediateMatches(i + 1))
			return i;

		// cmp r/m32, imm32 with mod=3, reg=7 (0x81 /7)
		if (bytes[i] == 0x81 && i + 6 <= size && bytes[i + 1] >= 0xF8 && immediateMatches(i + 2))
			return i;

		// cmp r8d-r15d, imm32
		if (bytes[i] == 0x41 && i + 7 <= size && bytes[i + 1] == 0x81 && bytes[i + 2] >= 0xF8 && immediateMatches(i + 3))
			return i;
	}

	return SIZE_MAX;
}

static size_t ContainsImmediate(const uint8_t* bytes, size_t size, uint32_t immediate)
{
	if (size < sizeof(immediate))
		return SIZE_MAX;

	for (size_t i = 0; i + sizeof(immediate) <= size; ++i)
	{
		uint32_t value = 0;
		memcpy(&value, bytes + i, sizeof(value));
		if (value == immediate)
			return i;
	}

	return SIZE_MAX;
}

ExceptionHandlerClassification ClassifyExceptionHandler(PVOID handler)
{
	if (!handler)
		return ExceptionHandlerClassification::Unknown;

	uint8_t bytes[0x100] = {};
	const size_t size = ReadCodeBytesSafely(handler, bytes, sizeof(bytes));
	if (size < sizeof(uint32_t))
		return ExceptionHandlerClassification::Unknown;

	ExceptionHandlerClassification result = ExceptionHandlerClassification::Unknown;
	size_t bestOffset = SIZE_MAX;
	for (const auto& entry : kKnownExceptionCodes)
	{
		const size_t offset = FindCmpImmediate(bytes, size, entry.code);
		if (offset < bestOffset)
		{
			bestOffset = offset;
			result = entry.classification;
		}
	}

	if (result != ExceptionHandlerClassification::Unknown)
		return result;

	for (const auto& entry : kKnownExceptionCodes)
	{
		if (ContainsImmediate(bytes, size, entry.code) != SIZE_MAX)
		{
			if (result == ExceptionHandlerClassification::Unknown)
				result = entry.classification;
			else if (result != entry.classification)
				return ExceptionHandlerClassification::Unknown;
		}
	}

	return result;
}

static LONG WINAPI VectoredHandlerTrampoline(PEXCEPTION_POINTERS ExceptionInfo, VectoredHandlerTrampolineContext* Context)
{
	if (!Context || !Context->originalHandler)
		return EXCEPTION_CONTINUE_SEARCH;

	return Context->originalHandler(ExceptionInfo);
}

static PVECTORED_EXCEPTION_HANDLER CreateVectoredHandlerTrampoline(PVOID originalHandler, ExceptionHandlerClassification classification, uint64_t registrationOrder)
{
	if (!g_trampolineStubPool || !originalHandler || !g_substituteVectoredHandlers)
		return nullptr;

	if (g_trampolineCount >= kMaxVectoredHandlerTrampolines)
		return nullptr;

	const size_t index = g_trampolineCount++;
	auto* context = &g_trampolineContexts[index];
	context->originalHandler = reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(originalHandler);
	context->classification = classification;
	context->registrationOrder = registrationOrder;

	uint8_t* stub = g_trampolineStubPool + index * kTrampolineStride;
	memset(stub, 0xCC, kTrampolineStride);

	// mov rdx, context
	stub[0] = 0x48;
	stub[1] = 0xBA;
	const uint64_t contextAddress = reinterpret_cast<uint64_t>(context);
	memcpy(stub + 2, &contextAddress, sizeof(contextAddress));

	// mov rax, VectoredHandlerTrampoline
	stub[10] = 0x48;
	stub[11] = 0xB8;
	const uint64_t dispatcherAddress = reinterpret_cast<uint64_t>(&VectoredHandlerTrampoline);
	memcpy(stub + 12, &dispatcherAddress, sizeof(dispatcherAddress));

	// jmp rax
	stub[20] = 0xFF;
	stub[21] = 0xE0;

	FlushInstructionCache(GetCurrentProcess(), stub, 22);
	return reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(stub);
}

void SanitizeProcessDebugState()
{
	auto* const peb = reinterpret_cast<PPEB>(__readgsqword(0x60));
	if (!peb)
		return;

	peb->BeingDebugged = 0;

	// NtGlobalFlag: clear FLG_HEAP_ENABLE_TAIL_CHECK | FLG_HEAP_ENABLE_FREE_CHECK | FLG_HEAP_VALIDATE_PARAMETERS
	*reinterpret_cast<PDWORD>(reinterpret_cast<LPBYTE>(peb) + 0xBC) &= ~0x70u;

	// A debugger launched with a debug heap leaves Flags/ForceFlags set on the process heap.
	auto* const heap = *reinterpret_cast<PVOID*>(reinterpret_cast<LPBYTE>(peb) + 0x30);
	if (heap)
	{
		*reinterpret_cast<PDWORD>(reinterpret_cast<LPBYTE>(heap) + 0x70) = 2; // HEAP_GROWABLE only
		*reinterpret_cast<PDWORD>(reinterpret_cast<LPBYTE>(heap) + 0x74) = 0; // ForceFlags = 0
	}
}

static bool EnsureMinHookInitialized()
{
	if (g_minHookInitialized)
		return true;

	const MH_STATUS status = MH_Initialize();
	if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED)
		g_minHookInitialized = true;
	else
		printf("MH_Initialize failed: %s\n", MH_StatusToString(status));

	return g_minHookInitialized;
}

void InitializeEarlyExceptionHooks()
{
	static bool initialized = false;
	if (initialized)
		return;
	initialized = true;

	HMODULE ntdll = GetModuleHandleA("ntdll.dll");
	HMODULE kernelbase = GetModuleHandleA("kernelbase.dll");

	void* rtlAdd = ntdll ? reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlAddVectoredExceptionHandler")) : nullptr;
	void* rtlRemove = ntdll ? reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlRemoveVectoredExceptionHandler")) : nullptr;
	void* setUnhandled = kernelbase ? reinterpret_cast<void*>(GetProcAddress(kernelbase, "SetUnhandledExceptionFilter")) : nullptr;
	if (!setUnhandled)
	{
		HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
		if (kernel32)
			setUnhandled = reinterpret_cast<void*>(GetProcAddress(kernel32, "SetUnhandledExceptionFilter"));
	}

	if (g_substituteVectoredHandlers && !g_trampolineStubPool)
	{
		g_trampolineStubPool = static_cast<uint8_t*>(VirtualAlloc(nullptr,
			kMaxVectoredHandlerTrampolines * kTrampolineStride,
			MEM_COMMIT | MEM_RESERVE,
			PAGE_EXECUTE_READWRITE));
		if (!g_trampolineStubPool)
			g_substituteVectoredHandlers = false;
	}

	if (rtlAdd)
	{
		auto rawAdd = reinterpret_cast<AddVectoredExceptionHandler_t>(rtlAdd);
		if (!exceptionHandle)
			exceptionHandle = rawAdd(1, &exceptionHandler);
	}

	if (!EnsureMinHookInitialized())
		return;

	auto installEarlyHook = [](void* target, void* detour, void** original, const char* name) {
		if (!target)
			return;
		const MH_STATUS createStatus = MH_CreateHook(target, detour, original);
		if (createStatus != MH_OK)
		{
			printf("early hook %s create failed: %s\n", name, MH_StatusToString(createStatus));
			return;
		}
		const MH_STATUS enableStatus = MH_EnableHook(target);
		if (enableStatus != MH_OK)
			printf("early hook %s enable failed: %s\n", name, MH_StatusToString(enableStatus));
	};

	AddVectoredExceptionHandlerOrig = reinterpret_cast<AddVectoredExceptionHandler_t>(rtlAdd);
	RemoveVectoredExceptionHandlerOrig = reinterpret_cast<RemoveVectoredExceptionHandler_t>(rtlRemove);
	if (rtlAdd)
		installEarlyHook(rtlAdd, reinterpret_cast<void*>(&AddVectoredExceptionHandlerFunc),
			reinterpret_cast<void**>(&AddVectoredExceptionHandlerOrig), "RtlAddVectoredExceptionHandler");
	if (rtlRemove)
		installEarlyHook(rtlRemove, reinterpret_cast<void*>(&RemoveVectoredExceptionHandlerFunc),
			reinterpret_cast<void**>(&RemoveVectoredExceptionHandlerOrig), "RtlRemoveVectoredExceptionHandler");
	if (setUnhandled)
		installEarlyHook(setUnhandled, reinterpret_cast<void*>(&SetUnhandledExceptionFilterFunc),
			reinterpret_cast<void**>(&SetUnhandledExceptionFilterOrig), "SetUnhandledExceptionFilter");
}

PVECTORED_EXCEPTION_HANDLER GetFirstRegisteredVectoredExceptionHandler()
{
	PVECTORED_EXCEPTION_HANDLER result = nullptr;
	AcquireSRWLockShared(&g_exceptionRegistryLock);
	for (const auto& entry : VectoredExceptions)
	{
		if (entry.active && !entry.own && entry.func)
		{
			result = reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(entry.func);
			break;
		}
	}
	ReleaseSRWLockShared(&g_exceptionRegistryLock);
	return result;
}

size_t RemoveAllRegisteredVectoredExceptionHandlers()
{
	std::vector<PVOID> handles;
	AcquireSRWLockShared(&g_exceptionRegistryLock);
	for (const auto& entry : VectoredExceptions)
	{
		if (entry.active && !entry.own && entry.handlerResult)
			handles.push_back(reinterpret_cast<PVOID>(entry.handlerResult));
	}
	ReleaseSRWLockShared(&g_exceptionRegistryLock);

	size_t removed = 0;
	for (PVOID handle : handles)
	{
		if (RemoveVectoredExceptionHandlerOrig && RemoveVectoredExceptionHandlerOrig(handle))
			removed++;
	}

	if (!handles.empty())
	{
		AcquireSRWLockExclusive(&g_exceptionRegistryLock);
		for (auto it = VectoredExceptions.begin(); it != VectoredExceptions.end();)
		{
			bool removedEntry = false;
			for (PVOID handle : handles)
			{
				if (it->handlerResult == reinterpret_cast<uint64_t>(handle))
				{
					removedEntry = true;
					break;
				}
			}
			if (removedEntry)
				it = VectoredExceptions.erase(it);
			else
				++it;
		}
		ReleaseSRWLockExclusive(&g_exceptionRegistryLock);
	}

	return removed;
}

bool GetThreadContextFunc(HANDLE thread, CONTEXT context)
{
	uint64_t baseAddr = reinterpret_cast<uint64_t>(GetModuleHandle(nullptr));
	auto* source = _ReturnAddress();
	HMODULE module;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(source), &module);

	if ((baseAddr == (uint64_t)module) && !weAreDebugging)
		return 0;
	else
		return GetThreadContextOrig(thread, &context);
}

bool SetThreadContextFunc(HANDLE thread, CONTEXT* context)
{
	HMODULE module;
	uint64_t baseAddr = reinterpret_cast<uint64_t>(GetModuleHandle(nullptr));
	auto* source = _ReturnAddress();
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(source), &module);

	if ((baseAddr == (uint64_t)module) && !weAreDebugging)
		return 0;
	else
		return SetThreadContextOrig(thread, context);
}

HHOOK SetWindowsHookExFunc(int idHook, HOOKPROC lpfn, HINSTANCE hmod, DWORD dwThreadId)
{
	return 0;
}

void RtlRestoreContextFunc(PCONTEXT ContextRecord, _EXCEPTION_RECORD* ExceptionRecord)
{
	// After recovering from an exception, the main thread's hw Dr0-3 registers get set.
	// Clears hw breakpoints
	ContextRecord->Dr0 = 0;
	ContextRecord->Dr1 = 0;
	ContextRecord->Dr2 = 0;
	ContextRecord->Dr3 = 0;
	RtlRestoreContextOrig(ContextRecord, ExceptionRecord);

	MH_RemoveHook(RtlRestoreContextAddr);
}

NTSTATUS NtAllocateVirtualMemoryFunc(HANDLE ProcessHandle,
	PVOID* BaseAddress,
	ULONG_PTR ZeroBits,
	SIZE_T RegionSize,
	ULONG AllocationType,
	ULONG Protect)
{
	NTSTATUS result = NtAllocateVirtualMemoryOrig(ProcessHandle,BaseAddress,ZeroBits,RegionSize,AllocationType,Protect);
	static bool bInit = false;

	if (Protect & PAGE_EXECUTE_READWRITE && *(SIZE_T*)RegionSize == ntdllSize && !bInit)
	{
		static int counter = 0;
		counter++;

		/* checksum counts for latest build supported by donetsk defcon
			p 57
			p 41
			p 30
		*/
		static bool firstTime = true;
		if (firstTime)
		{
			clock_t start_time = clock();
			CreateInlineAsmStub();
			RemoveInt2DAntiDebugging(); // might have to move this back to veh added again ... cause of 1 more location
			CreateChecksumHealingStub();
			
			double elapsed_time = (double)(clock() - start_time) / CLOCKS_PER_SEC;
			printf("creating inline hooks for checksums took: %f seconds\n", elapsed_time);
			printf("done hooking\n");
			
			firstTime = false;
		}

		if (counter == 6)
		{
			DisableTlsCallbacks();
			DisableKiUserApcDispatcherHook();
			RestoreKernel32ThreadInitThunkFunction();
			RemoveNtdllChecksumChecks();
			RestoreNtdllDbgFunctions();

			InitializePluginLoader();
			CreateThread(NULL, NULL, (LPTHREAD_START_ROUTINE)DbgRemove, NULL, NULL, NULL);

			bInit = true;
		}
	}

	return result;
}

HWND DialogButton = 0;
DWORD WINAPI testThread()
{
	while (true)
	{
		SendMessage(DialogButton, BM_CLICK, 0, 0);

		if (!IsWindowVisible(DialogButton))
			return 0;
	}
}

HWND CreateWindowExFunc(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle,
	int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam)
{
	HWND result = CreateWindowExOrig(dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);

	// style for buttons, hardcoded since I didn't bother reading the flags for when a button is made
	if (dwStyle == 0x50000000)
	{
		static int counter = 0;
		counter++;

		// sliders get included too as "buttons", 3rd counter is the recommended options
		if (counter == 5)
		{
			DialogButton = result;
			CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)testThread, NULL, 0, NULL);
		}
	}

	return result;
}

HWND NtUserFindWindowExFunc(HWND hwndParent, HWND hwndChildAfter, PUNICODE_STRING ucClassName, PUNICODE_STRING ucWindowName)
{
	printf("ntuserfindwindowexfunc got called\n");

	return 0;
}

HWND NtUserWindowFromPointFunc(LONG X,LONG Y)
{
	printf("window from point got called\n");

	return 0x0;
}

int GetWindowTextFunc(HWND hWnd, LPSTR lpString, int nMaxCount)
{
	return 0;
}

// game closes itself if we return false
BOOL EnumWindowsFunc(WNDENUMPROC lpEnumFunc, LPARAM lParam)
{
	return EnumWindowsOrig(lpEnumFunc, lParam);
}

HANDLE WINAPI CreateThreadFunc(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId)
{
	if (weAreDebugging)
	{
		HANDLE thread = CreateThreadOrig(lpThreadAttributes, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags, lpThreadId);
		return thread;
	}

	// Loop each thread and attach breakpoints
	HANDLE snapshotHandle = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, GetCurrentProcessId());

	THREADENTRY32 entry = {};
	entry.dwSize = sizeof(THREADENTRY32);
	Thread32First(snapshotHandle, &entry);

	do {
		if (entry.th32OwnerProcessID == GetCurrentProcessId())
		{
			HANDLE currentThread = OpenThread(THREAD_ALL_ACCESS, false, entry.th32ThreadID);
			bool setThreadResult = 1;

			if (!suspendNewThreads)
				setThreadResult = SetThreadContextOrig(currentThread, &context);
		}

	} while (Thread32Next(snapshotHandle, &entry));

	HANDLE thread = CreateThreadOrig(lpThreadAttributes, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags, lpThreadId);

	if (suspendNewThreads)
		SuspendThread(thread);

	return thread;
}

HANDLE CreateMutexExFunc(const LPSECURITY_ATTRIBUTES attributes, const LPCSTR name, const DWORD flags, const DWORD access)
{
	int compare1 = strcmp(name, "$ IDA trusted_idbs");
	int compare2 = strcmp(name, "$ IDA registry mutex $");

	if (compare1 == 0)
		return CreateMutexExOrig(attributes, "blablabla", flags, access);

	if (compare2 == 0)
		return CreateMutexExOrig(attributes, "blablablabla", flags, access);

	return CreateMutexExOrig(attributes, name, flags, access);
}

// TODO: maybe causes a startup crash now? tries to read memory from 0x0 inside crashdump
HANDLE NtUserQueryWindowFunc(HWND hwnd, WINDOWINFOCLASS WindowInfo)
{
	//if ((WindowInfo == WindowProcess || WindowInfo == WindowThread) && IsWindowBad(hwnd))
	if (WindowInfo == WindowProcess || WindowInfo == WindowThread)
	{
		if (WindowInfo == WindowProcess)
			return NtCurrentTeb()->ClientId.UniqueProcess;
		if (WindowInfo == WindowThread)
			return NtCurrentTeb()->ClientId.UniqueThread;
	}

	return NtUserQueryWindowOrig(hwnd, WindowInfo);
}

HWND NtUserGetForegroundWindowFunc()
{
	/*
	HWND result = NtUserGetForegroundWindowOrig();

	if (result != nullptr && IsWindowBad(result))
		result = NULL;

	return result;
	*/

	HWND result = NtUserGetForegroundWindowOrig();
	DWORD processId = 0;
	GetWindowThreadProcessIdOrig(result, &processId);

	if (processId == GetCurrentProcessId())
		return result;
	else
		return 0x0;
}

NTSTATUS NtUserBuildHwndListFunc(HDESK hDesk, HWND hWndNext, BOOL EnumChildren, BOOL RemoveImmersive, DWORD ThreadID, UINT Max, HWND* List, PULONG Cnt)
{
	NTSTATUS result = NtUserBuildHwndListOrig(hDesk, hWndNext, 0, RemoveImmersive, ThreadID, Max, List, Cnt);

	if (NT_SUCCESS(result) && List != nullptr && Cnt != nullptr)
		FilterHwndList(List, Cnt);

	return result;
}

DWORD GetWindowThreadProcessIdFunc(HWND hWnd, LPDWORD lpdwProcessId)
{
	//return GetWindowThreadProcessIdOrig(hWnd, lpdwProcessId);
	return 0x0;
}

int GetClassNameFunc(HWND hWnd, LPSTR lpClassName, int nMaxCount)
{
	//return GetClassNameOrig(hWnd, lpClassName, nMaxCount);
	return 0x0;
}


BOOL EnumChildWindowsFunc(HWND hWndParent, WNDENUMPROC lpEnumFunc, LPARAM lParam)
{
	//return EnumChildWindowsOrig(hWndParent, lpEnumFunc, lParam);
	return false;
}


HMENU GetMenuFunc(HWND hWnd)
{
	//return GetMenuOrig(hWnd);
	return 0x0;
}


int GetMenuStringFunc(HMENU hMenu,UINT uIDItem,LPSTR lpString, int cchMax,UINT flags)
{
	//return GetMenuStringOrig(hMenu, uIDItem, lpString, cchMax, flags);
	return 0x0;
}


HMENU GetSubMenuFunc(HMENU hMenu, int nPos)
{
	//return GetSubMenuOrig(hMenu, nPos);
	return 0x0;
}

BOOL CheckRemoteDebuggerPresentFunc(HANDLE hProcess, PBOOL pbDebuggerPresent)
{
	*(BOOL*)pbDebuggerPresent = false;
	return true;
}

NTSTATUS NTAPI LdrRegisterDllNotificationFunc(ULONG Flags, PLDR_DLL_NOTIFICATION_FUNCTION NotificationFunction, PVOID Context, PVOID* Cookie)
{
	printf("tried to add dll notif callback\n");
	return STATUS_SUCCESS;
}

PVOID __fastcall AddVectoredExceptionHandlerFunc(ULONG First, PVECTORED_EXCEPTION_HANDLER Handler)
{
	if (!AddVectoredExceptionHandlerOrig)
		return nullptr;

	const bool isOwnHandler = (Handler == &exceptionHandler);
	const uint64_t registrationOrder = g_exceptionRegistrationSequence.fetch_add(1, std::memory_order_relaxed);
	const ExceptionHandlerClassification classification = isOwnHandler
		? ExceptionHandlerClassification::Other
		: ClassifyExceptionHandler(reinterpret_cast<PVOID>(Handler));

	PVECTORED_EXCEPTION_HANDLER installedHandler = Handler;
	bool substituted = false;
	if (!isOwnHandler && Handler && g_substituteVectoredHandlers)
	{
		AcquireSRWLockExclusive(&g_exceptionRegistryLock);
		PVECTORED_EXCEPTION_HANDLER trampoline = CreateVectoredHandlerTrampoline(
			reinterpret_cast<PVOID>(Handler), classification, registrationOrder);
		ReleaseSRWLockExclusive(&g_exceptionRegistryLock);
		if (trampoline)
		{
			installedHandler = trampoline;
			substituted = true;
		}
	}

	PVOID handlerHandle = AddVectoredExceptionHandlerOrig(First, installedHandler);

	if (handlerHandle && !isOwnHandler)
	{
		VectoredException record{};
		record.kind = ExceptionHandlerKind::VectoredException;
		record.func = reinterpret_cast<PVOID>(Handler);
		record.handlerResult = reinterpret_cast<uint64_t>(handlerHandle);
		record.registeredFunc = reinterpret_cast<PVOID>(installedHandler);
		record.first = First;
		record.threadId = GetCurrentThreadId();
		record.registrationOrder = registrationOrder;
		record.classification = classification;
		record.own = false;
		record.substituted = substituted;
		record.active = true;

		AcquireSRWLockExclusive(&g_exceptionRegistryLock);
		VectoredExceptions.push_back(record);
		ReleaseSRWLockExclusive(&g_exceptionRegistryLock);
	}

	return handlerHandle;
}

ULONG __stdcall RemoveVectoredExceptionHandlerFunc(PVOID Handle)
{
	ULONG result = 0;
	if (RemoveVectoredExceptionHandlerOrig)
		result = RemoveVectoredExceptionHandlerOrig(Handle);

	if (Handle)
	{
		AcquireSRWLockExclusive(&g_exceptionRegistryLock);
		for (auto it = VectoredExceptions.begin(); it != VectoredExceptions.end();)
		{
			if (it->handlerResult == reinterpret_cast<uint64_t>(Handle))
				it = VectoredExceptions.erase(it);
			else
				++it;
		}
		ReleaseSRWLockExclusive(&g_exceptionRegistryLock);
	}

	return result;
}

LPTOP_LEVEL_EXCEPTION_FILTER __stdcall SetUnhandledExceptionFilterFunc(LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter)
{
	UnhandledExceptionFilterRegistration record{};
	record.kind = ExceptionHandlerKind::UnhandledExceptionFilter;
	record.handler = reinterpret_cast<PVOID>(lpTopLevelExceptionFilter);
	record.previousFilter = nullptr;
	record.threadId = GetCurrentThreadId();
	record.registrationOrder = g_exceptionRegistrationSequence.fetch_add(1, std::memory_order_relaxed);
	record.classification = ClassifyExceptionHandler(reinterpret_cast<PVOID>(lpTopLevelExceptionFilter));
	record.active = true;

	AcquireSRWLockExclusive(&g_exceptionRegistryLock);
	UnhandledExceptionFilters.push_back(record);
	ReleaseSRWLockExclusive(&g_exceptionRegistryLock);

	return nullptr;
}

void generalTlsCallbackFunction()
{
	return;
}

void DisableKiUserApcDispatcherHook()
{
	void* KiUserApcDispatcherAddr = (void*)GetProcAddress(GetModuleHandle("ntdll.dll"), "KiUserApcDispatcher");
	uint8_t bytes[14] = {0x48, 0x8b, 0x4c, 0x24, 0x18, 0x48, 0x8b, 0xc1, 0x4c, 0x8b, 0xcc, 0x48, 0xc1, 0xf9};

	DWORD old_protect{};
	VirtualProtect(KiUserApcDispatcherAddr, sizeof(uint8_t) * 14, PAGE_EXECUTE_READWRITE, &old_protect);
	memcpy(KiUserApcDispatcherAddr, bytes, sizeof(uint8_t) * 14);
	VirtualProtect(KiUserApcDispatcherAddr, sizeof(uint8_t) * 14, old_protect, &old_protect);
	FlushInstructionCache(GetCurrentProcess(), KiUserApcDispatcherAddr, sizeof(uint8_t) * 14);
}

void RestoreKernel32ThreadInitThunkFunction()
{
	// cold war removes the function ptr from ntdll Kernel32ThreadInitThunkFunction to its own, redirecting createremotethread
	// does rdtsc checks which in turn makes it so that if the process is completely suspended, will crash on created threads
	void* BaseInitThread = (void*)GetProcAddress(GetModuleHandle("ntdll.dll"), "RtlUserThreadStart");
	void* BaseThreadInitThunk = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "BaseThreadInitThunk");

	PVOID RtlUserThreadStart = (PVOID)((DWORD64)BaseInitThread + 0x7);
	DWORD64 RtlUserThreadStartFuncOffset = (UINT64)((PUCHAR)RtlUserThreadStart + *(PULONG)((PUCHAR)RtlUserThreadStart + 0x3) + 0x7);
	uint64_t* basethreadinitptr = (uint64_t*)RtlUserThreadStartFuncOffset;
	memcpy(basethreadinitptr, &BaseThreadInitThunk, sizeof(uint64_t));
}

void DisableTlsCallbacks()
{
	uint64_t baseAddr = reinterpret_cast<uint64_t>(GetModuleHandle(nullptr));
	char* tlscallback_1 = reinterpret_cast<char*>(baseAddr + 0x6b9220);
	char* tlscallback_2 = reinterpret_cast<char*>(baseAddr + 0x6d7110);
	char* tlscallback_3 = reinterpret_cast<char*>(baseAddr + 0x6e8480);
	char* tlscallback_4 = reinterpret_cast<char*>(baseAddr + 0x6e9a90);

	printf("tls1: %llx\n", tlscallback_1);
	printf("tls2: %llx\n", tlscallback_2);
	printf("tls3: %llx\n", tlscallback_3);
	printf("tls4: %llx\n", tlscallback_4);

	if (MH_CreateHook(tlscallback_1, &generalTlsCallbackFunction, NULL) != MH_OK) { printf("hook didn't work\n"); }
	if (MH_EnableHook(tlscallback_1) != MH_OK) { printf("hook didn't work\n"); }

	if (MH_CreateHook(tlscallback_2, &generalTlsCallbackFunction, NULL) != MH_OK) { printf("hook didn't work\n"); }
	if (MH_EnableHook(tlscallback_2) != MH_OK) { printf("hook didn't work\n"); }

	if (MH_CreateHook(tlscallback_3, &generalTlsCallbackFunction, NULL) != MH_OK) { printf("hook didn't work\n"); }
	if (MH_EnableHook(tlscallback_3) != MH_OK) { printf("hook didn't work\n"); }

	if (MH_CreateHook(tlscallback_4, &generalTlsCallbackFunction, NULL) != MH_OK) { printf("hook didn't work\n"); }
	if (MH_EnableHook(tlscallback_4) != MH_OK) { printf("hook didn't work\n"); }

	printf("disabled tls callbacks\n");
}

DWORD WINAPI ConsoleInput(LPVOID lpReserved)
{
	bool setHWBP = false;
	while (true)
	{
		std::string input;
		getline(std::cin, input);

		if (setHWBP)
		{
			uint64_t baseAddr = reinterpret_cast<uint64_t>(GetModuleHandle(nullptr));
			uint64_t hwbpAddress = strtoll(input.c_str(), NULL, 16);
			char* bpAddr1 = reinterpret_cast<char*>(baseAddr + hwbpAddress - StartOfBinary);
			placeHardwareBP(bpAddr1, 3, Condition::Write);
			setHWBP = false;
		}

		if (strcmp(input.c_str(), "b") == 0)
		{
			printf("set breakpoint\n");
			setHWBP = true;
		}
	}
	return 0;
}

static DWORD OneTickCount = 0;
static ULONGLONG OneTick64Count = 0;

DWORD WINAPI GetTickCountFunc(void)
{
	if (!OneTickCount)
	{
		OneTickCount = GetTickCountOrig();
	}
	else
	{
		OneTickCount++;
	}
	return OneTickCount;
}

ULONGLONG WINAPI GetTickCount64Func(void) //yes we can use DWORD
{
	if (!OneTick64Count)
	{
		OneTick64Count = GetTickCount64Orig();
	}
	else
	{
		OneTick64Count++;
	}
	return OneTick64Count;
}

static SYSTEMTIME OneLocalTime = { 0 };
static SYSTEMTIME OneSystemTime = { 0 };

void IncreaseSystemTime(LPSYSTEMTIME lpTime)
{
	lpTime->wMilliseconds++;

	//The hour. The valid values for this member are 0 through 23.
	//The minute. The valid values for this member are 0 through 59.
	//The second. The valid values for this member are 0 through 59.
	//The millisecond. The valid values for this member are 0 through 999.

	if (lpTime->wMilliseconds > 999)
	{
		lpTime->wSecond++;
		lpTime->wMilliseconds = 0;

		if (lpTime->wSecond > 59)
		{
			lpTime->wMinute++;
			lpTime->wSecond = 0;

			if (lpTime->wMinute > 59)
			{
				lpTime->wHour++;
				lpTime->wMinute = 0;

				if (lpTime->wHour > 23)
				{
					lpTime->wDay++;
					lpTime->wDayOfWeek++;
					lpTime->wHour = 0;
				}
			}
		}
	}
}

void WINAPI GetLocalTimeFunc(LPSYSTEMTIME lpSystemTime)
{
	if (!OneLocalTime.wYear)
	{
		GetLocalTimeOrig(&OneLocalTime);
	}
	else
	{
		IncreaseSystemTime(&OneLocalTime);
	}

	if (lpSystemTime)
	{
		memcpy(lpSystemTime, &OneLocalTime, sizeof(SYSTEMTIME));
	}
}

void WINAPI GetSystemTimeFunc(LPSYSTEMTIME lpSystemTime)
{
	if (!OneSystemTime.wYear)
	{
		GetSystemTimeOrig(&OneSystemTime);
	}
	else
	{
		IncreaseSystemTime(&OneSystemTime);
	}

	if (lpSystemTime)
	{
		memcpy(lpSystemTime, &OneSystemTime, sizeof(SYSTEMTIME));
	}
}

static LARGE_INTEGER OneNativeSysTime = { 0 };

NTSTATUS WINAPI NtQuerySystemTimeFunc(PLARGE_INTEGER SystemTime)
{
	if (!OneNativeSysTime.QuadPart)
	{
		NtQuerySystemTimeOrig(&OneNativeSysTime);
	}
	else
	{
		OneNativeSysTime.QuadPart++;
	}

	NTSTATUS ntStat = NtQuerySystemTimeOrig(SystemTime);

	if (ntStat == STATUS_SUCCESS)
	{
		if (SystemTime)
		{
			SystemTime->QuadPart = OneNativeSysTime.QuadPart;
		}
	}

	return ntStat;
}

void InitializeSystemHooks()
{
	void* GetThreadContextAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "GetThreadContext");
	void* SetThreadContextAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "SetThreadContext");
	void* CheckRemoteDebuggerPresentAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "CheckRemoteDebuggerPresent");
	void* OutputDebugStringAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "OutputDebugStringA");
	void* FreeLibraryAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "FreeLibrary");
	void* FreeLibraryAndExitThreadAddr = (void*)GetProcAddress(GetModuleHandle("kernelbase.dll"), "FreeLibraryAndExitThread");

	void* CreateThreadAddr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "CreateThread");
	void* CreateMutexExAddr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "CreateMutexExA");

	// we need this hook for hwbp syscall stuff to work
	void* NtAllocateVirtualMemoryAddr = (void*)GetProcAddress(GetModuleHandle("ntdll.dll"), "NtAllocateVirtualMemory");
	void* LdrRegisterDllNotificationAddr = (void*)GetProcAddress(GetModuleHandle("ntdll.dll"), "LdrRegisterDllNotification");

	void* EnumWindowsAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "EnumWindows");
	void* GetWindowThreadProcessIdAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetWindowThreadProcessId");
	void* GetClassNameAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetClassNameA");
	void* GetWindowTextAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetWindowTextA");
	void* EnumChildWindowsAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "EnumChildWindows");
	void* GetMenuAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetMenu");
	void* GetMenuStringAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetMenuStringA");
	void* GetSubMenuAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "GetSubMenu");
	void* SetWindowsHookExAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "SetWindowsHookExW");
	void* CreateWindowExAddr = (void*)GetProcAddress(GetModuleHandle("user32.dll"), "CreateWindowExW");

	void* GetTickCountAddr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "GetTickCount");
	void* GetTickCount64Addr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "GetTickCount64");
	void* GetLocalTimeAddr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "GetLocalTime");
	void* GetSystemTimeAddr = (void*)GetProcAddress(GetModuleHandle("kernel32.dll"), "GetSystemTime");
	void* NtQuerySystemTimeAddr = (void*)GetProcAddress(GetModuleHandle("ntdll.dll"), "NtQuerySystemTime");

	void* NtUserQueryWindowAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserQueryWindow");
	void* NtUserGetForegroundWindowAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserGetForegroundWindow");
	void* NtUserBuildHwndListAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserBuildHwndList");
	void* NtUserFindWindowExAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserFindWindowEx");
	void* NtUserWindowFromPointAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserWindowFromPoint");
	void* NtUserInternalGetWindowTextAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserInternalGetWindowText");
	void* NtUserGetWindowProcessHandleAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserGetWindowProcessHandle");
	void* NtUserGetTopLevelWindowAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserGetTopLevelWindow");
	void* NtUserChildWindowFromPointExAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserChildWindowFromPointEx");
	void* NtUserInternalGetWindowIconAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserInternalGetWindowIcon");
	void* NtUserRealChildWindowFromPointAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserRealChildWindowFromPoint");
	void* NtUserWindowFromDCAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserWindowFromDC");
	void* NtUserGetClassNameAddr = (void*)GetProcAddress(GetModuleHandle("win32u.dll"), "NtUserGetClassName");

	struct hook_t
	{
		void* addr;
		void* ourFunction;
		void** originalFunction;
	};

	hook_t hooks[] {
		{SetThreadContextAddr, &SetThreadContextFunc, (LPVOID*)(&SetThreadContextOrig)},
		{NtUserQueryWindowAddr, &NtUserQueryWindowFunc, (LPVOID*)(&NtUserQueryWindowOrig)},
		{NtUserInternalGetWindowTextAddr, &GetMenuFunc, (LPVOID*)(&NtUserInternalGetWindowTextOrig)},
		{LdrRegisterDllNotificationAddr, &LdrRegisterDllNotificationFunc, (LPVOID*)(&LdrRegisterDllNotificationOrig)},
		{NtUserGetClassNameAddr, &GetMenuFunc, (LPVOID*)(&NtUserGetClassNameOrig)},
		{NtUserFindWindowExAddr, &NtUserFindWindowExFunc, (LPVOID*)(&NtUserFindWindowExOrig)},
		{NtUserWindowFromPointAddr, &NtUserWindowFromPointFunc, (LPVOID*)(&NtUserWindowFromPointOrig)},
		{CreateWindowExAddr, &CreateWindowExFunc, (LPVOID*)(&CreateWindowExOrig)},
		{GetWindowTextAddr, &GetWindowTextFunc, (LPVOID*)(&GetWindowTextOrig)},
		{EnumWindowsAddr, &EnumWindowsFunc, (LPVOID*)(&EnumWindowsOrig)},
		{GetThreadContextAddr, &GetThreadContextFunc, (LPVOID*)(&GetThreadContextOrig)},
		{CreateThreadAddr, &CreateThreadFunc, (LPVOID*)(&CreateThreadOrig)},
		{SetWindowsHookExAddr, &SetWindowsHookExFunc, (LPVOID*)(&SetWindowsHookExOrig)},
		{CreateMutexExAddr, &CreateMutexExFunc, (LPVOID*)(&CreateMutexExOrig)},

		{CheckRemoteDebuggerPresentAddr, &CheckRemoteDebuggerPresentFunc, (LPVOID*)(&CheckRemoteDebuggerPresentOrig)},
		{NtUserGetForegroundWindowAddr, &NtUserGetForegroundWindowFunc, (LPVOID*)(&NtUserGetForegroundWindowOrig)},
		{NtUserBuildHwndListAddr, &NtUserBuildHwndListFunc, (LPVOID*)(&NtUserBuildHwndListOrig)},

		{GetTickCountAddr, &GetTickCountFunc, (LPVOID*)(&GetTickCountOrig)},
		{GetTickCount64Addr, &GetTickCount64Func, (LPVOID*)(&GetTickCount64Orig)},
		{GetLocalTimeAddr, &GetLocalTimeFunc, (LPVOID*)(&GetLocalTimeOrig)},
		{GetSystemTimeAddr, &GetSystemTimeFunc, (LPVOID*)(&GetSystemTimeOrig)},
		{NtQuerySystemTimeAddr, &NtQuerySystemTimeFunc, (LPVOID*)(&NtQuerySystemTimeOrig)},

		{GetWindowThreadProcessIdAddr, &GetWindowThreadProcessIdFunc, (LPVOID*)(&GetWindowThreadProcessIdOrig)},
		{GetClassNameAddr, &GetClassNameFunc, (LPVOID*)(&GetClassNameOrig)},
		{EnumChildWindowsAddr, &EnumChildWindowsFunc, (LPVOID*)(&EnumChildWindowsOrig)},
		{GetMenuAddr, &GetMenuFunc, (LPVOID*)(&GetMenuOrig)},
		{GetMenuStringAddr, &GetMenuStringFunc, (LPVOID*)(&GetMenuStringOrig)},
		{GetSubMenuAddr, &GetSubMenuFunc, (LPVOID*)(&GetSubMenuOrig)},
		
		{NtUserGetWindowProcessHandleAddr, &GetMenuFunc, NULL},
		{NtUserGetTopLevelWindowAddr, &GetMenuFunc, NULL},
		{NtUserChildWindowFromPointExAddr, &GetMenuFunc, NULL},
		{NtUserInternalGetWindowIconAddr, &GetMenuFunc, NULL},
		{NtUserRealChildWindowFromPointAddr, &GetMenuFunc, NULL},
		{NtUserWindowFromDCAddr, &GetMenuFunc, NULL},
		
		{NtAllocateVirtualMemoryAddr, &NtAllocateVirtualMemoryFunc, (LPVOID*)(&NtAllocateVirtualMemoryOrig)},
	};

	size_t amountHooks = sizeof(hooks) / sizeof(hook_t);
	for (int i=0; i < amountHooks; i++)
	{
		if (MH_CreateHook(hooks[i].addr, hooks[i].ourFunction, hooks[i].originalFunction) != MH_OK)
			printf("system hook %d didn't work\n", i);

		if (MH_EnableHook(hooks[i].addr) != MH_OK)
			printf("system hook %d didn't work\n", i);
	}
}