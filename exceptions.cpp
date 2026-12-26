#include <asmjit/core/operand.h>
#include <asmjit/x86/x86operand.h>
#define PHNT_VERSION PHNT_WIN10_22H2
#include <phnt_windows.h>
#include <phnt.h>
#include <ntexapi.h>
#include <ntpsapi.h>
#include <minidumpapiset.h>

#include <TlHelp32.h>
#include <mmeapi.h>

#include <stdio.h>
#include <intrin.h>

#include <asmjit/core/jitruntime.h>
#include <asmjit/x86/x86assembler.h>

#include "utils.h"
#include "systemhooks.h"
#include "arxan.h"
#include "exceptions.h"
#include "syscalls.h"

HANDLE exceptionHandle = nullptr;
std::vector<int> syscalls;

#pragma optimize("", off)
LONG WINAPI exceptionHandler(const LPEXCEPTION_POINTERS info)
{
	if (info->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT)
	{
		return EXCEPTION_CONTINUE_EXECUTION;
	}

	if (info->ExceptionRecord->ExceptionCode == STATUS_INVALID_HANDLE)
	{
		return EXCEPTION_CONTINUE_EXECUTION;
	}

	if (info->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP)
	{
		uint64_t baseAddr = reinterpret_cast<uint64_t>(GetModuleHandle(nullptr));
		uint64_t exceptionAddr = (uint64_t)info->ExceptionRecord->ExceptionAddress;
		uint64_t idaExceptionAddr = exceptionAddr - baseAddr + StartOfTextSection - 0x1000;

		uint64_t returnAddr = *(uint64_t*)info->ContextRecord->Rsp;
		returnAddr = returnAddr - baseAddr + StartOfTextSection - 0x1000;

		if (info->ContextRecord->Dr6 & 0x1)
		{
			// get size of image from codcw
			uint64_t baseAddressStart = (uint64_t)GetModuleHandle(nullptr);
			IMAGE_DOS_HEADER* pDOSHeader = (IMAGE_DOS_HEADER*)GetModuleHandle(nullptr);
			IMAGE_NT_HEADERS* pNTHeaders =(IMAGE_NT_HEADERS*)((BYTE*)pDOSHeader + pDOSHeader->e_lfanew);
			auto sizeOfImage = pNTHeaders->OptionalHeader.SizeOfImage;
			uint64_t baseAddressEnd = baseAddressStart + sizeOfImage;


			// This diagnostic runs on multiple game threads. Do not allocate
			// or block while handling an exception.
			static SRWLOCK locationsLock = SRWLOCK_INIT;
			static uint64_t locations[101] = {};
			static unsigned locationCount = 1;
			unsigned loggedLocationCount = 0;
			if (TryAcquireSRWLockExclusive(&locationsLock))
			{
				bool known = false;
				for (unsigned i = 0; i < locationCount; ++i)
					known |= locations[i] == exceptionAddr;
				if (!known)
					locations[locationCount++] = exceptionAddr;
				if (locationCount == _countof(locations))
					locationCount = 0;
				loggedLocationCount = locationCount;
				ReleaseSRWLockExclusive(&locationsLock);
			}

			/*
			83 F8 05 E9
			83 F8 05 75
			BlackOpsColdWar.exe+1234E2A - 83 F8 05              - cmp eax,05 { 00000005 }
			BlackOpsColdWar.exe+1234E2D - E9 0C76D31C           - jmp BlackOpsColdWar.exe+1DF6C43E

			83 F8 0F E9
			83 F8 0F 75
			BlackOpsColdWar.exe+6C9ECA - 83 F8 0F              - cmp eax,0F { 15 }
			BlackOpsColdWar.exe+6C9ECD - 75 2E                 - jne BlackOpsColdWar.exe+6C9EFD

			middle of decryption:
			80 79 FF 05
			80 79 FE 0F

			80 39 C3 75
			80 39 C3 E9
			BlackOpsColdWar.exe+CCD63F7 - 80 79 FF 05           - cmp byte ptr [rcx-01],05 { 5 }
			BlackOpsColdWar.exe+CCD63FB - 75 0B                 - jne BlackOpsColdWar.exe+CCD6408
			BlackOpsColdWar.exe+CCD63FD - 80 39 C3              - cmp byte ptr [rcx],-3D { 195 }
			BlackOpsColdWar.exe+CCD6400 - 75 06                 - jne BlackOpsColdWar.exe+CCD6408
			BlackOpsColdWar.exe+CCD6402 - 80 79 FE 0F           - cmp byte ptr [rcx-02],0F { 15 }
			BlackOpsColdWar.exe+CCD6406 - 74 11                 - je BlackOpsColdWar.exe+CCD6419
			*/

			printf("locationHit: %u\n\n", loggedLocationCount);

			/*
			printf("bp1: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fprintf(logFile, "bp1: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fflush(logFile);

			printf("loc %llx\n", info->ContextRecord->Rax);
			*/
		}
		
		if (info->ContextRecord->Dr6 & 0x2)
		{
			// get size of image from codcw
			uint64_t baseAddressStart = (uint64_t)GetModuleHandle(nullptr);
			IMAGE_DOS_HEADER* pDOSHeader = (IMAGE_DOS_HEADER*)GetModuleHandle(nullptr);
			IMAGE_NT_HEADERS* pNTHeaders =(IMAGE_NT_HEADERS*)((BYTE*)pDOSHeader + pDOSHeader->e_lfanew);
			auto sizeOfImage = pNTHeaders->OptionalHeader.SizeOfImage;
			uint64_t baseAddressEnd = baseAddressStart + sizeOfImage;

			static int counter = 0;
			counter++;

			printf("bp2: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fprintf(logFile, "bp2: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fflush(logFile);

			printf("loc %llx\n", info->ContextRecord->Rax);
		}
		
		if (info->ContextRecord->Dr6 & 0x4)
		{
			// get size of image from codcw
			uint64_t baseAddressStart = (uint64_t)GetModuleHandle(nullptr);
			IMAGE_DOS_HEADER* pDOSHeader = (IMAGE_DOS_HEADER*)GetModuleHandle(nullptr);
			IMAGE_NT_HEADERS* pNTHeaders =(IMAGE_NT_HEADERS*)((BYTE*)pDOSHeader + pDOSHeader->e_lfanew);
			auto sizeOfImage = pNTHeaders->OptionalHeader.SizeOfImage;
			uint64_t baseAddressEnd = baseAddressStart + sizeOfImage;

			static int counter = 0;
			counter++;

			printf("bp3: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fprintf(logFile, "bp3: %llx %llx %d\n", exceptionAddr, idaExceptionAddr, counter);
			fflush(logFile);

			printf("loc %llx\n", info->ContextRecord->Rax);
		}
		
		if (info->ContextRecord->Dr6 & 0x8)
		{
			if (info->ContextRecord->Rax != AllocateVirtualMemorySysCall)
			{
				//printf("syscall %llx\n", info->ContextRecord->Rax);
				info->ContextRecord->Rip = (uint64_t)ntdllAsmStubLocation;
			}
		}

		info->ContextRecord->EFlags |= ResumeFlag;
		return EXCEPTION_CONTINUE_EXECUTION;
	}

	/* TODO: uncomment this later since i think our int2d shit is broken a little bit cus we jmp into invalid code
	if (info->ExceptionRecord->ExceptionCode == 0xc0000005)
	{
		static int access_violation_counter = 0;
		access_violation_counter++;

		if (access_violation_counter == 2)
		{
			printf("something exploded: %llx\n", info->ExceptionRecord->ExceptionCode);
			fprintf(logFile, "something exploded: %llx\n", info->ExceptionRecord->ExceptionCode);
			fflush(logFile);

			HANDLE hFile = CreateFile("dump.dmp", GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

			MINIDUMP_EXCEPTION_INFORMATION minidump_exception_info = {GetCurrentThreadId(), info, FALSE};

			constexpr auto type = MiniDumpIgnoreInaccessibleMemory //
				| MiniDumpWithHandleData //
				| MiniDumpScanMemory //
				| MiniDumpWithProcessThreadData //
				| MiniDumpWithFullMemoryInfo //
				| MiniDumpWithThreadInfo //
				| MiniDumpWithUnloadedModules;

			MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, (MINIDUMP_TYPE)type, &minidump_exception_info, nullptr, nullptr);
			CloseHandle(hFile);

			SuspendAllThreads();
			__debugbreak();
		}
	}
	*/

	return EXCEPTION_CONTINUE_SEARCH;
}
#pragma optimize("", on)
