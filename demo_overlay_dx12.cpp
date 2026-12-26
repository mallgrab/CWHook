// ImGui drawn into the game's own Direct3D 12 back buffer. Adapted in design
// from E:\Projects\ogog-main\hook_lib\imgui_dx12.cpp, but with a captured
// direct command queue and per-buffer fence/allocator synchronization.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <intrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <algorithm>

#include "demo_overlay.h"
#include "demo_mode.h"
#include "demo_panel.h"
#include "theater_fx.h"
#include "libs/minhook/include/MinHook.h"
#include "libs/imgui/imgui.h"
#include "libs/imgui/backends/imgui_impl_dx12.h"
#include "libs/imgui/backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
extern FILE* logFile;

namespace
{
	typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(IDXGISwapChain*, UINT, UINT);
	typedef HRESULT(STDMETHODCALLTYPE* ResizeFn)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
	typedef void(STDMETHODCALLTYPE* ExecuteFn)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
	typedef BOOL(WINAPI* ClipCursorFn)(const RECT*);
	typedef BOOL(WINAPI* SetCursorPosFn)(int, int);
	typedef HWND(WINAPI* GetForegroundWindowFn)();
	typedef BOOL(WINAPI* GetCursorPosFn)(LPPOINT);
	typedef SHORT(WINAPI* GetKeyStateFn)(int);
	typedef UINT(WINAPI* GetRawInputBufferFn)(PRAWINPUT, PUINT, UINT);

	struct Frame
	{
		ID3D12CommandAllocator* allocator;
		ID3D12Resource* buffer;
		D3D12_CPU_DESCRIPTOR_HANDLE rtv;
		UINT64 fenceValue;
	};

	PresentFn g_originalPresent = nullptr;
	ResizeFn g_originalResize = nullptr;
	ExecuteFn g_originalExecute = nullptr;
	ClipCursorFn g_originalClipCursor = nullptr;
	SetCursorPosFn g_originalSetCursorPos = nullptr;
	GetForegroundWindowFn g_originalGetForegroundWindow = nullptr;
	GetCursorPosFn g_originalGetCursorPos = nullptr;
	GetKeyStateFn g_originalGetKeyState = nullptr;
	GetKeyStateFn g_originalGetAsyncKeyState = nullptr;
	GetRawInputBufferFn g_originalGetRawInputBuffer = nullptr;
	bool g_hiddenDesktopInputTest = false;
	constexpr UINT kDispatchCommand = WM_APP + 0x418;
	constexpr UINT kSyncCameraMouse = WM_APP + 0x419;
	volatile LONG g_traceHiddenInput = 0;
	volatile LONG g_tracePresentCount = 0;
	volatile LONG g_traceRawReads = 0;
	volatile LONG g_traceRawMousePackets = 0;
	volatile LONG g_traceRawErrors = 0;
	volatile LONG g_traceLastRawError = 0;
	volatile LONG g_traceDeltaSamples = 0;
	volatile LONG g_traceNonzeroDeltaSamples = 0;
	alignas(8) volatile LONG64 g_traceLastDelta = 0;
	volatile LONG g_testReplayDeltas = 0;
	volatile LONG g_testAppliedDeltas = 0;
	alignas(8) volatile LONG64 g_testPendingDelta = 0;
	POINT g_testPreviousClientPoint = {};
	bool g_testPreviousClientPointValid = false;
	PVOID volatile g_traceRawCaller = nullptr;
	PVOID volatile g_traceCursorCaller = nullptr;
	volatile LONG g_testCursorValid = 0;
	volatile LONG g_testCursorX = 0;
	volatile LONG g_testCursorY = 0;
	RECT g_testCameraClip = {};
	volatile LONG g_testCursorReads = 0;
	volatile LONG g_testLeftDown = 0;
	volatile LONG g_testLeftKeyReads = 0;
	RECT g_gameClip = {};
	volatile LONG g_clipSaved = 0;
	// Window messages and the game's buffered input can arrive between
	// client frames. Keep the two axes and the source switch together.
	SRWLOCK g_motionLock = SRWLOCK_INIT;
	struct CameraMouse
	{
		POINT previous;
		bool positioned, relative;
		float dx, dy;
	};
	CameraMouse g_cameraMouse = {};
	RECT g_editorPreview = {}; // Client coordinates, protected by g_motionLock.
	volatile LONG g_cameraLocked = 0;
	volatile LONG g_cameraLooking = 0; // A right-button gesture, independent of confinement.
	volatile LONG g_cameraSyncPending = 0;
	volatile LONG g_focusLost = 0;
	enum FlightKey : LONG { Forward = 1, Back = 2, Left = 4, Right = 8 };
	volatile LONG g_flightKeys = 0;
	volatile LONG g_editorBusy = 0;
	void* g_presentTarget = nullptr;
	void* g_resizeTarget = nullptr;
	void* g_executeTarget = nullptr;

	SRWLOCK g_deviceLock = SRWLOCK_INIT;
	ID3D12Device* g_presentDevice = nullptr; // held until process exit
	ID3D12CommandQueue* g_gameQueue = nullptr; // held until process exit
	volatile LONG g_started = 0;
	volatile LONG g_disabled = 0;
	volatile LONG g_visible = 0;
	volatile LONG g_refresh = 0;
	volatile LONG g_imguiReady = 0;
	volatile LONG g_suppressedMouseMoves = 0;
	volatile LONG g_suppressedMouseClips = 0;
	volatile LONG g_captureRequest = 0; // test-only WM_APP+0x412

	IDXGISwapChain* g_renderChain = nullptr;
	ID3D12Device* g_device = nullptr;
	ID3D12DescriptorHeap* g_rtvHeap = nullptr;
	ID3D12DescriptorHeap* g_srvHeap = nullptr;
	ID3D12GraphicsCommandList* g_commandList = nullptr;
	ID3D12Fence* g_fence = nullptr;
	HANDLE g_fenceEvent = nullptr;
	UINT64 g_nextFenceValue = 0;
	Frame* g_frames = nullptr;
	UINT g_frameCount = 0;
	HWND g_gameWindow = nullptr;
	WNDPROC g_previousWndProc = nullptr;
	LRESULT CALLBACK GameWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
	void OverlayLog(const char* message);

	bool WantsPanelMouse()
	{
		return DemoOverlay_IsVisible() && g_gameWindow && GetForegroundWindow() == g_gameWindow;
	}

	HWND WINAPI GetForegroundWindowTestHook()
	{
		// Isolated test process only. Do not spoof another application or a
		// production foreground launch.
		if (g_hiddenDesktopInputTest && g_gameWindow && IsWindow(g_gameWindow))
			return g_gameWindow;
		return g_originalGetForegroundWindow
			? g_originalGetForegroundWindow() : nullptr;
	}

	bool IsInactiveTestDesktop()
	{
		wchar_t testName[96] = {}, inputName[96] = {};
		DWORD needed = 0;
		HDESK threadDesktop = GetThreadDesktop(GetCurrentThreadId());
		HDESK inputDesktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
		if (!threadDesktop || !inputDesktop)
		{
			if (inputDesktop) CloseDesktop(inputDesktop);
			return false;
		}
		const bool isolated = GetUserObjectInformationW(threadDesktop, UOI_NAME,
			testName, sizeof(testName), &needed)
			&& GetUserObjectInformationW(inputDesktop, UOI_NAME, inputName, sizeof(inputName), &needed)
			&& wcsncmp(testName, L"CSRM-Test-", 10) == 0 && wcscmp(testName, inputName) != 0;
		CloseDesktop(inputDesktop);
		return isolated;
	}

	void TraceMouseDelta(void* caller)
	{
		InterlockedCompareExchangePointer(&g_traceCursorCaller, caller, nullptr);
		const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
		// IN_MouseMove reads and clears these two values just after this call.
		constexpr uintptr_t cursorReturnRva = 0xcdd738e;
		constexpr uintptr_t deltaRva = 0x7ff6b0117588 - 0x7ff6957d0000;
		if (reinterpret_cast<uintptr_t>(caller) != base + cursorReturnRva)
			return;

		auto* address = reinterpret_cast<LONG64*>(base + deltaRva);
		LONG64 delta = 0;
		if (!ReadProcessMemory(GetCurrentProcess(), address, &delta, sizeof(delta), nullptr))
			return;
		InterlockedIncrement(&g_traceDeltaSamples);
		if (delta)
			InterlockedIncrement(&g_traceNonzeroDeltaSamples);
		InterlockedExchange64(&g_traceLastDelta, delta);

		// Supply a single event only when expressly requested. Keep genuine
		// movement intact and let the normal mouse update consume the event.
		const LONG64 pending = InterlockedExchange64(&g_testPendingDelta, 0);
		if (!pending)
			return;
		if (delta || !IsInactiveTestDesktop())
		{
			OverlayLog(delta ? "[demo-ui] test delta skipped: native motion already pending"
				: "[demo-ui] test delta skipped: cursor reader not on inactive test desktop");
			return;
		}
		MEMORY_BASIC_INFORMATION region = {};
		const bool mapped = VirtualQuery(address, &region, sizeof(region)) != 0;
		const auto allocation = reinterpret_cast<uintptr_t>(region.AllocationBase);
		const bool imageData = region.Type == MEM_IMAGE && allocation == base
			&& (region.Protect == PAGE_READWRITE || region.Protect == PAGE_WRITECOPY);
		// In the reviewed test executable this .data field has also been
		// observed in an existing private allocation. Do not change its
		// protection or accept a different allocation.
		constexpr uintptr_t testAllocationRva = 0x7ff6dd240000 - 0x7ff6dce20000;
		const bool privateData = region.Type == MEM_PRIVATE && allocation == base + testAllocationRva
			&& region.Protect == PAGE_EXECUTE_READWRITE;
		if (mapped && region.State == MEM_COMMIT && (imageData || privateData))
		{
			if (InterlockedCompareExchange64(address, pending, 0) == 0)
				InterlockedIncrement(&g_testAppliedDeltas);
			else
				OverlayLog("[demo-ui] test delta skipped: native motion arrived before replay");
		}
		else
		{
			char status[192] = {};
			snprintf(status, sizeof(status),
				"[demo-ui] test delta skipped: accumulator mapping base=%p type=%#lx state=%#lx protection=%#lx",
				region.AllocationBase, region.Type, region.State, region.Protect);
			OverlayLog(status);
		}
	}

	BOOL WINAPI GetCursorPosTestHook(LPPOINT point)
	{
		if (g_hiddenDesktopInputTest && point
			&& InterlockedCompareExchange(&g_testCursorValid, 0, 0))
		{
			point->x = InterlockedCompareExchange(&g_testCursorX, 0, 0);
			point->y = InterlockedCompareExchange(&g_testCursorY, 0, 0);
			InterlockedIncrement(&g_testCursorReads);
			if (InterlockedCompareExchange(&g_traceHiddenInput, 0, 0))
			{
				const DWORD error = GetLastError();
				TraceMouseDelta(_ReturnAddress());
				SetLastError(error);
			}
			return TRUE;
		}
		return g_originalGetCursorPos ? g_originalGetCursorPos(point) : FALSE;
	}

	void CameraRawMotion(const RAWMOUSE& mouse)
	{
		if (!g_cameraLooking || g_focusLost || (mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
			|| (!mouse.lLastX && !mouse.lLastY))
			return;
		AcquireSRWLockExclusive(&g_motionLock);
		if (g_cameraLooking)
		{
			// Relative packets continue past the edges of the clipped window.
			// Stop using cursor differences for this capture to avoid counting
			// the same movement again through Windows' legacy mouse events.
			g_cameraMouse.relative = true;
			g_cameraMouse.dx += float(mouse.lLastX);
			g_cameraMouse.dy += float(mouse.lLastY);
		}
		ReleaseSRWLockExclusive(&g_motionLock);
	}

	UINT WINAPI GetRawInputBufferHook(PRAWINPUT input, PUINT size, UINT headerSize)
	{
		const UINT capacity = input && size ? *size : 0;
		const UINT result = g_originalGetRawInputBuffer(input, size, headerSize);
		const bool trace = g_traceHiddenInput != 0;
		if (!trace && !g_cameraLocked)
			return result;
		const DWORD error = GetLastError();
		if (trace)
		{
			InterlockedIncrement(&g_traceRawReads);
			InterlockedCompareExchangePointer(&g_traceRawCaller, _ReturnAddress(), nullptr);
		}
		if (result == static_cast<UINT>(-1))
		{
			if (trace)
			{
				InterlockedIncrement(&g_traceRawErrors);
				InterlockedExchange(&g_traceLastRawError, static_cast<LONG>(error));
			}
		}
		else if (input)
		{
			auto* cursor = reinterpret_cast<BYTE*>(input);
			size_t remaining = capacity;
			for (UINT index = 0; index < result && remaining >= sizeof(RAWINPUTHEADER); ++index)
			{
				auto* packet = reinterpret_cast<RAWINPUT*>(cursor);
				if (packet->header.dwSize < sizeof(RAWINPUTHEADER)
					|| packet->header.dwSize > remaining)
					break;
				if (packet->header.dwType == RIM_TYPEMOUSE && packet->header.dwSize >= sizeof(RAWINPUT))
				{
					if (trace)
						InterlockedIncrement(&g_traceRawMousePackets);
					if (g_cameraLocked)
					{
						if (GET_RAWINPUT_CODE_WPARAM(packet->header.wParam) == RIM_INPUT)
							CameraRawMotion(packet->data.mouse);
						// Freecam owns mouse input. Keep the buffer layout and
						// other devices intact without driving native Theater.
						packet->data.mouse = {};
					}
				}
				// Raw input blocks on x64 start at an eight-byte boundary.
				const size_t advance = (static_cast<size_t>(packet->header.dwSize) + 7) & ~size_t{7};
				if (advance > remaining)
					break;
				cursor += advance;
				remaining -= advance;
			}
		}
		SetLastError(error);
		return result;
	}

	SHORT WINAPI GetKeyStateTestHook(int key)
	{
		SHORT real = g_originalGetKeyState ? g_originalGetKeyState(key) : 0;
		if (g_hiddenDesktopInputTest && key == VK_LBUTTON)
		{
			InterlockedIncrement(&g_testLeftKeyReads);
			return InterlockedCompareExchange(&g_testLeftDown, 0, 0)
				? static_cast<SHORT>(real | 0x8001)
				: static_cast<SHORT>(real & ~0x8000);
		}
		return real;
	}

	SHORT WINAPI GetAsyncKeyStateTestHook(int key)
	{
		SHORT real = g_originalGetAsyncKeyState
			? g_originalGetAsyncKeyState(key) : 0;
		if (g_hiddenDesktopInputTest && key == VK_LBUTTON)
		{
			InterlockedIncrement(&g_testLeftKeyReads);
			return InterlockedCompareExchange(&g_testLeftDown, 0, 0)
				? static_cast<SHORT>(real | 0x8001)
				: static_cast<SHORT>(real & ~0x8000);
		}
		return real;
	}

	bool HiddenDesktopInputTestRequested()
	{
		char enabled[4] = {};
		if (GetEnvironmentVariableA("CWHOOK_OFFSCREEN_INPUT_TEST",
			enabled, sizeof(enabled)) != 1 || enabled[0] != '1')
			return false;
		HANDLE desktop = GetThreadDesktop(GetCurrentThreadId());
		wchar_t name[96] = {};
		DWORD needed = 0;
		return desktop && GetUserObjectInformationW(desktop, UOI_NAME,
			name, sizeof(name), &needed)
			&& wcsncmp(name, L"CSRM-Test-", 10) == 0;
	}

	BOOL WINAPI ClipCursorHook(const RECT* rect)
	{
		// In the inactive-desktop test, never alter the user's system cursor
		// clipping while simulating app activation inside the game.
		if (g_hiddenDesktopInputTest)
			return TRUE;
		// The game may re-clip every frame. Never suppress another application's
		// requests when the game loses focus.
		if (WantsPanelMouse() || (g_cameraLocked && GetForegroundWindow() == g_gameWindow))
		{
			InterlockedIncrement(&g_suppressedMouseClips);
			return TRUE;
		}
		return g_originalClipCursor(rect);
	}

	BOOL WINAPI SetCursorPosHook(int x, int y)
	{
		if (g_hiddenDesktopInputTest)
			return TRUE;
		if (WantsPanelMouse() || (g_cameraLocked && GetForegroundWindow() == g_gameWindow))
		{
			InterlockedIncrement(&g_suppressedMouseMoves);
			return TRUE;
		}
		return g_originalSetCursorPos(x, y);
	}

	void SetTestCursor(POINT point)
	{
		if (!IsRectEmpty(&g_testCameraClip))
		{
			point.x = std::clamp(point.x, g_testCameraClip.left, g_testCameraClip.right - 1);
			point.y = std::clamp(point.y, g_testCameraClip.top, g_testCameraClip.bottom - 1);
		}
		InterlockedExchange(&g_testCursorX, point.x);
		InterlockedExchange(&g_testCursorY, point.y);
		InterlockedExchange(&g_testCursorValid, 1);
	}

	enum class MouseMode { Game, Editor, Camera };

	void UpdateCameraCursor()
	{
		if (g_hiddenDesktopInputTest || g_focusLost || GetForegroundWindow() != g_gameWindow)
			return;
		// ImGui draws its own cursor. Avoid ShowCursor's per-thread counter.
		SetCursor(g_visible || g_cameraLooking ? nullptr : LoadCursor(nullptr, IDC_ARROW));
	}

	void SetCameraLook(bool looking)
	{
		if (looking == bool(g_cameraLooking))
			return;
		// Start at the current pointer, never at the last UI position.
		CameraMouse initial = {};
		if (looking)
			initial.positioned = GetCursorPos(&initial.previous) != FALSE;
		AcquireSRWLockExclusive(&g_motionLock);
		g_cameraMouse = initial;
		InterlockedExchange(&g_cameraLooking, looking);
		ReleaseSRWLockExclusive(&g_motionLock);
		UpdateCameraCursor();
	}

	MouseMode DesiredMouseMode()
	{
		if (g_focusLost || !g_gameWindow || GetForegroundWindow() != g_gameWindow || IsIconic(g_gameWindow))
			return MouseMode::Game;
		// Freecam confines the pointer even between look gestures.
		if (theater::GetPlayback().freeCamera)
			return MouseMode::Camera;
		return g_visible ? MouseMode::Editor : MouseMode::Game;
	}

	void SetMouseMode(MouseMode mode)
	{
		if (!g_originalClipCursor)
			return;
		const bool camera = mode == MouseMode::Camera;
		RECT client = {};
		if (camera)
		{
			if (!GetClientRect(g_gameWindow, &client) || IsRectEmpty(&client))
				return;
			POINT origin = {};
			if (!ClientToScreen(g_gameWindow, &origin) || GetForegroundWindow() != g_gameWindow)
				return;
			OffsetRect(&client, origin.x, origin.y);
		}
		// Keep the game's original (sometimes one-pixel) clip across both
		// overlay modes. Restoring it between them would warp the pointer.
		if (g_hiddenDesktopInputTest)
		{
			g_testCameraClip = client;
			if (camera && g_testCursorValid)
				SetTestCursor({ g_testCursorX, g_testCursorY });
		}
		else if (mode == MouseMode::Game)
		{
			if (InterlockedExchange(&g_clipSaved, 0))
				g_originalClipCursor(!g_focusLost && GetForegroundWindow() == g_gameWindow
					&& !IsIconic(g_gameWindow) ? &g_gameClip : nullptr);
		}
		else
		{
			if (!g_clipSaved && !GetClipCursor(&g_gameClip))
				return;
			if (!g_originalClipCursor(camera ? &client : nullptr))
				return;
			InterlockedExchange(&g_clipSaved, 1);
			if (g_visible && !g_cameraLocked)
				ReleaseCapture();
		}

		const bool wasLocked = g_cameraLocked != 0;
		if (camera)
		{
			// Rebase legacy input after a move or resize without dropping
			// relative motion or held flight keys.
			POINT pointer = {};
			const bool positioned = GetCursorPos(&pointer) != FALSE;
			AcquireSRWLockExclusive(&g_motionLock);
			g_cameraMouse.previous = pointer;
			g_cameraMouse.positioned = positioned;
			InterlockedExchange(&g_cameraLocked, 1);
			ReleaseSRWLockExclusive(&g_motionLock);
			UpdateCameraCursor();
		}
		else if (InterlockedExchange(&g_cameraLocked, 0))
		{
			SetCameraLook(false);
			InterlockedExchange(&g_flightKeys, 0);
		}
		if (g_hiddenDesktopInputTest && camera != wasLocked)
			OverlayLog(camera ? "[demo-ui] freecam mouse locked (virtual)" : "[demo-ui] freecam mouse released (virtual)");
	}

	void OverlayLog(const char* message)
	{
		printf("%s\n", message);
		fflush(stdout);
		if (logFile)
		{
			fprintf(logFile, "%s\n", message);
			fflush(logFile);
		}
	}

	void ReleaseGraphics()
	{
		SetMouseMode(MouseMode::Game);
		InterlockedExchange(&g_cameraSyncPending, 0);
		InterlockedExchange(&g_focusLost, 0);
		InterlockedExchange(&g_imguiReady, 0);
		if (g_previousWndProc && IsWindow(g_gameWindow)
			&& GetWindowLongPtrW(g_gameWindow, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&GameWndProc))
			SetWindowLongPtrW(g_gameWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_previousWndProc));
		g_previousWndProc = nullptr;
		// The outstanding lists can reference both the film pass and ImGui.
		if (g_fence && g_fenceEvent && g_frames)
		{
			for (UINT i = 0; i < g_frameCount; ++i)
			{
				if (g_frames[i].fenceValue > g_fence->GetCompletedValue()
					&& SUCCEEDED(g_fence->SetEventOnCompletion(g_frames[i].fenceValue, g_fenceEvent)))
					WaitForSingleObject(g_fenceEvent, 2000);
			}
		}
		if (ImGui::GetCurrentContext())
		{
			ImGui_ImplDX12_Shutdown();
			ImGui_ImplWin32_Shutdown();
			ImGui::DestroyContext();
		}
		theater::fx::Release();
		if (g_frames)
		{
			for (UINT i = 0; i < g_frameCount; ++i)
			{
				if (g_frames[i].buffer) g_frames[i].buffer->Release();
				if (g_frames[i].allocator) g_frames[i].allocator->Release();
			}
			free(g_frames);
			g_frames = nullptr;
		}
		if (g_fenceEvent) { CloseHandle(g_fenceEvent); g_fenceEvent = nullptr; }
		if (g_fence) { g_fence->Release(); g_fence = nullptr; }
		if (g_commandList) { g_commandList->Release(); g_commandList = nullptr; }
		if (g_srvHeap) { g_srvHeap->Release(); g_srvHeap = nullptr; }
		if (g_rtvHeap) { g_rtvHeap->Release(); g_rtvHeap = nullptr; }
		if (g_device) { g_device->Release(); g_device = nullptr; }
		if (g_renderChain) { g_renderChain->Release(); g_renderChain = nullptr; }
		g_frameCount = 0;
		g_nextFenceValue = 0;
		g_gameWindow = nullptr;
	}

	bool TheaterInput(UINT message, WPARAM key, LPARAM flags)
	{
		static bool alt = false, shift = false;
		const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
		const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
		const bool repeat = down && (flags & (1LL << 30));
		if (message == WM_KILLFOCUS || (message == WM_ACTIVATEAPP && !key))
			alt = shift = false;
		if (down || up)
		{
			if (key == VK_MENU || key == VK_LMENU || key == VK_RMENU)
				alt = down;
			if (key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT)
				shift = down;
		}
		const LONG flight = (down || up) && g_cameraLocked
			? (key == 'W' ? Forward : key == 'S' ? Back : key == 'A' ? Left : key == 'D' ? Right : 0) : 0;
		if (flight && up)
			InterlockedAnd(&g_flightKeys, ~flight);
		const bool wheel = message == WM_MOUSEWHEEL;
		if (!wheel && !flight && (!(down || up) || (key != 'Q' && key != 'E' && key != VK_SPACE)))
			return false;
		if (g_focusLost || (DemoOverlay_IsVisible() && g_editorBusy) || GetForegroundWindow() != g_gameWindow
			|| (g_hiddenDesktopInputTest && !IsInactiveTestDesktop()))
			return false;
		const auto live = theater::GetPlayback();
		if (!live.ready)
			return false;
		if (flight)
		{
			if (!live.freeCamera)
				return false;
			if (down && !repeat && !live.driving && live.targetMs < 0)
				InterlockedOr(&g_flightKeys, flight);
			return true;
		}
		if (wheel)
		{
			const float degrees = GET_WHEEL_DELTA_WPARAM(key) * (2.f / WHEEL_DELTA);
			if (alt || (!g_hiddenDesktopInputTest && (GetKeyState(VK_MENU) & 0x8000)))
				return theater::AdjustCamera(degrees, 0);
			if (shift || (GET_KEYSTATE_WPARAM(key) & MK_SHIFT))
				return theater::AdjustCamera(0, -degrees);
			return false;
		}
		if (alt || message == WM_SYSKEYDOWN || message == WM_SYSKEYUP
			|| (!g_hiddenDesktopInputTest && (GetKeyState(VK_CONTROL) & 0x8000)))
			return false;
		if (key == 'E' && !live.freeCamera)
			return false;
		if (up || repeat || live.targetMs >= 0)
			return true;
		if (key == 'Q')
			Demo_QueueLocalPlayback("demo_switchcamera");
		else if (key == 'E')
			DemoPanel_RequestKeyframe();
		else if (live.complete)
			theater::Seek(0);
		else
			Demo_QueueLocalPlayback("demo_pause");
		return true;
	}

	LRESULT CALLBACK GameWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// Diagnostic counts distinguish messages delivered to the game HWND
		// from device-originated WM_INPUT; neither alone proves menu handling.
		static volatile LONG rawInputMessages = 0;
		static volatile LONG mouseMoves = 0;
		static volatile LONG mouseDowns = 0;
		static volatile LONG mouseUps = 0;
		static volatile LONG returnDowns = 0;
		static volatile LONG activateAppMessages = 0;
		static volatile LONG activateMessages = 0;
		static volatile LONG setFocusMessages = 0;
		if (message == WM_ACTIVATEAPP) InterlockedIncrement(&activateAppMessages);
		if (message == WM_ACTIVATE) InterlockedIncrement(&activateMessages);
		if (message == WM_SETFOCUS) InterlockedIncrement(&setFocusMessages);
		if (message == WM_INPUT)
		{
			InterlockedIncrement(&rawInputMessages);
			// A dispatched packet is no longer in GetRawInputBuffer's queue.
			if (g_cameraLocked)
			{
				RAWINPUT packet = {};
				UINT size = sizeof(packet);
				if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &packet, &size,
					sizeof(RAWINPUTHEADER)) == sizeof(packet) && packet.header.dwType == RIM_TYPEMOUSE)
				{
					if (GET_RAWINPUT_CODE_WPARAM(wParam) == RIM_INPUT)
						CameraRawMotion(packet.data.mouse);
					return DefWindowProcW(window, message, wParam, lParam);
				}
			}
		}
		if (message == WM_MOUSEMOVE) InterlockedIncrement(&mouseMoves);
		if (g_hiddenDesktopInputTest && message == WM_MOUSEMOVE)
		{
			POINT cursor = {
				static_cast<short>(LOWORD(lParam)),
				static_cast<short>(HIWORD(lParam))
			};
			if (ClientToScreen(window, &cursor))
			{
				SetTestCursor(cursor);
				if (g_cameraLocked && g_visible)
				{
					POINT clipped = { g_testCursorX, g_testCursorY };
					if (ScreenToClient(window, &clipped))
						lParam = MAKELPARAM(clipped.x, clipped.y);
				}
			}
		}
		if (message == WM_LBUTTONDOWN) InterlockedIncrement(&mouseDowns);
		if (message == WM_LBUTTONUP) InterlockedIncrement(&mouseUps);
		if (g_hiddenDesktopInputTest && message == WM_LBUTTONDOWN)
			InterlockedExchange(&g_testLeftDown, 1);
		if (g_hiddenDesktopInputTest && message == WM_LBUTTONUP)
			InterlockedExchange(&g_testLeftDown, 0);
		if (message == WM_KEYDOWN && wParam == VK_RETURN)
			InterlockedIncrement(&returnDowns);
		if (message == WM_APP + 0x415 && g_hiddenDesktopInputTest)
		{
			// Inactive-desktop experiment: invoke the original WndProc from
			// inside its own GUI thread, rather than posting a mouse message
			// from the controller. Never synthesize OS-wide input.
			RECT bounds = {};
			const int x = static_cast<short>(LOWORD(lParam));
			const int y = static_cast<short>(HIWORD(lParam));
			if (!GetClientRect(window, &bounds)
				|| x < 0 || y < 0 || x >= bounds.right || y >= bounds.bottom
				|| wParam > 2)
				return 0;
			const UINT directMessage = wParam == 0 ? WM_MOUSEMOVE
				: (wParam == 1 ? WM_LBUTTONDOWN : WM_LBUTTONUP);
			if (wParam == 1)
				OverlayLog("[demo-ui] direct test mouse click through game GUI WndProc");
			// Recursion is only one level: the nested mouse message passes
			// through instrumentation, then CallWindowProcW(original).
			return GameWndProc(window, directMessage,
				wParam == 1 ? MK_LBUTTON : 0, lParam);
		}
		if (message == WM_APP + 0x416 && g_hiddenDesktopInputTest)
		{
			// Simulate GUI-thread app activation only inside the private
			// game window. This does NOT activate the Windows input desktop.
			GameWndProc(window, WM_ACTIVATEAPP, TRUE, 0);
			GameWndProc(window, WM_ACTIVATE, WA_ACTIVE, 0);
			GameWndProc(window, WM_SETFOCUS, 0, 0);
			OverlayLog("[demo-ui] test activation forwarded to original WndProc");
			return 0;
		}
		if (message == WM_APP + 0x417
			&& InterlockedCompareExchange(&g_testReplayDeltas, 0, 0))
		{
			if (wParam == 2 && g_cameraLocked && IsInactiveTestDesktop())
			{
				// Relative device travel and the resulting clipped pointer
				// position are separate, even on the virtual desktop.
				RAWMOUSE mouse = {};
				mouse.lLastX = static_cast<short>(LOWORD(lParam));
				mouse.lLastY = static_cast<short>(HIWORD(lParam));
				CameraRawMotion(mouse);
				SetTestCursor({ g_testCursorX + mouse.lLastX, g_testCursorY + mouse.lLastY });
				POINT point = { g_testCursorX, g_testCursorY };
				if (g_visible && ScreenToClient(window, &point))
					return GameWndProc(window, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
				return 0;
			}
			RECT bounds = {};
			const POINT cursor = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
			if (wParam > 1 || !GetClientRect(window, &bounds)
				|| !PtInRect(&bounds, cursor) || !IsInactiveTestDesktop()
				|| InterlockedCompareExchange(&g_visible, 0, 0))
				return 0;
			const LONG dx = cursor.x - g_testPreviousClientPoint.x;
			const LONG dy = cursor.y - g_testPreviousClientPoint.y;
			const LRESULT result = GameWndProc(window, WM_MOUSEMOVE, 0, lParam);
			if (wParam == 1 && g_testPreviousClientPointValid)
			{
				const auto packed = (static_cast<uint64_t>(static_cast<uint32_t>(dy)) << 32)
					| static_cast<uint32_t>(dx);
				InterlockedExchange64(&g_testPendingDelta, static_cast<LONG64>(packed));
			}
			g_testPreviousClientPoint = cursor;
			g_testPreviousClientPointValid = true;
			return result;
		}
		if (message == kDispatchCommand)
		{
			DemoPanel_DispatchCommand(!g_hiddenDesktopInputTest || IsInactiveTestDesktop());
			return 0;
		}
		if (message == kSyncCameraMouse)
		{
			SetMouseMode(DesiredMouseMode());
			InterlockedExchange(&g_cameraSyncPending, 0);
			return 0;
		}
		if (message == WM_SETFOCUS)
			InterlockedExchange(&g_focusLost, 0);
		if (message == WM_KILLFOCUS || (message == WM_ACTIVATEAPP && !wParam) || message == WM_DESTROY)
			InterlockedExchange(&g_focusLost, 1);
		if ((g_focusLost && (g_cameraLocked || g_clipSaved)) || message == WM_SETFOCUS
			|| (g_cameraLocked && (message == WM_MOVE || message == WM_SIZE)))
			SetMouseMode(DesiredMouseMode());
		if (g_cameraLocked && message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT)
		{
			UpdateCameraCursor();
			return TRUE;
		}
		if (g_cameraLooking && (message == WM_RBUTTONUP || message == WM_CAPTURECHANGED || message == WM_CANCELMODE))
		{
			SetCameraLook(false);
			if (message == WM_RBUTTONUP)
				return 1;
		}
		if (g_cameraLocked && (message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK)
			&& !g_focusLost && GetForegroundWindow() == window)
		{
			// A right click on a widget still belongs to ImGui. Once a look
			// starts on the image it may continue past the preview edges.
			const POINT cursor = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
			AcquireSRWLockShared(&g_motionLock);
			const bool overView = !g_visible || (!g_editorBusy && PtInRect(&g_editorPreview, cursor));
			ReleaseSRWLockShared(&g_motionLock);
			const auto live = theater::GetPlayback();
			if (overView && live.freeCamera && !live.driving && live.targetMs < 0)
			{
				SetCameraLook(true);
				return 1;
			}
		}
		if (TheaterInput(message, wParam, lParam))
			return 1;
		if (g_cameraLocked && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST
			&& (!g_visible || (g_cameraLooking && message != WM_MOUSEMOVE)))
			return 1;
		if (message == WM_APP + 0x414)
		{
			char status[440] = {};
			POINT pointer;
			if (g_hiddenDesktopInputTest && (g_cameraLocked || g_visible)
				&& GetCursorPos(&pointer) && ScreenToClient(window, &pointer))
			{
				const char* mode = g_visible ? (g_cameraLocked ? "editor freecam" : "editor") : "freecam";
				snprintf(status, sizeof(status), "[demo-ui] %s cursor=%ld,%ld looking=%ld",
					mode, pointer.x, pointer.y, g_cameraLooking);
				OverlayLog(status);
			}
			snprintf(status, sizeof(status),
				"[demo-ui] input counts: raw=%ld move=%ld down=%ld up=%ld enter=%ld foreground=%d physical_foreground=%d virtual_cursor_reads=%ld left_key_reads=%ld activateapp=%ld activate=%ld focus=%ld",
				InterlockedCompareExchange(&rawInputMessages, 0, 0),
				InterlockedCompareExchange(&mouseMoves, 0, 0),
				InterlockedCompareExchange(&mouseDowns, 0, 0),
				InterlockedCompareExchange(&mouseUps, 0, 0),
				InterlockedCompareExchange(&returnDowns, 0, 0),
				GetForegroundWindow() == window,
				(g_originalGetForegroundWindow
					? g_originalGetForegroundWindow() : GetForegroundWindow()) == window,
				InterlockedCompareExchange(&g_testCursorReads, 0, 0),
				InterlockedCompareExchange(&g_testLeftKeyReads, 0, 0),
				InterlockedCompareExchange(&activateAppMessages, 0, 0),
				InterlockedCompareExchange(&activateMessages, 0, 0),
				InterlockedCompareExchange(&setFocusMessages, 0, 0));
			OverlayLog(status);
			if (InterlockedCompareExchange(&g_traceHiddenInput, 0, 0))
			{
				snprintf(status, sizeof(status),
					"[demo-ui] input trace: present=%ld raw_buffer_calls=%ld mouse_packets=%ld raw_errors=%ld last_error=%ld exe=%p raw_caller=%p cursor_caller=%p delta_samples=%ld nonzero_delta=%ld last_delta=%016llx applied_delta=%ld",
					InterlockedCompareExchange(&g_tracePresentCount, 0, 0),
					InterlockedCompareExchange(&g_traceRawReads, 0, 0),
					InterlockedCompareExchange(&g_traceRawMousePackets, 0, 0),
					InterlockedCompareExchange(&g_traceRawErrors, 0, 0),
					InterlockedCompareExchange(&g_traceLastRawError, 0, 0),
					static_cast<void*>(GetModuleHandleW(nullptr)),
					InterlockedCompareExchangePointer(&g_traceRawCaller, nullptr, nullptr),
					InterlockedCompareExchangePointer(&g_traceCursorCaller, nullptr, nullptr),
					InterlockedCompareExchange(&g_traceDeltaSamples, 0, 0),
					InterlockedCompareExchange(&g_traceNonzeroDeltaSamples, 0, 0),
					static_cast<unsigned long long>(InterlockedCompareExchange64(&g_traceLastDelta, 0, 0)),
					InterlockedCompareExchange(&g_testAppliedDeltas, 0, 0));
				OverlayLog(status);
			}
			return 0;
		}
		if (message == WM_APP + 0x412)
		{
			if (wParam < (g_hiddenDesktopInputTest ? 128u : 16u))
				InterlockedExchange(&g_captureRequest, static_cast<LONG>(wParam + 1));
			return 0;
		}
		if (message == WM_APP + 0x413)
		{
			// Test only: change focus inside this private desktop's game GUI
			// thread. Never SwitchDesktop or move the visible user's cursor.
			SetActiveWindow(window);
			SetFocus(window);
			char status[192] = {};
			snprintf(status, sizeof(status),
				"[demo-ui] private focus: active=%d focused=%d foreground=%d",
				GetActiveWindow() == window, GetFocus() == window,
				GetForegroundWindow() == window);
			OverlayLog(status);
			return 0;
		}
		if (message == WM_KEYUP && wParam == VK_INSERT)
		{
			LONG wasVisible = InterlockedCompareExchange(&g_visible, 0, 0);
			DemoOverlay_SetVisible(!wasVisible);
			if (!wasVisible)
				InterlockedExchange(&g_refresh, 1);
			OverlayLog(wasVisible ? "[demo-ui] panel closed" : "[demo-ui] panel opened");
			return 1;
		}
		if (InterlockedCompareExchange(&g_imguiReady, 0, 0)
			&& InterlockedCompareExchange(&g_visible, 0, 0))
		{
			ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
			if (message == WM_INPUT)
				return DefWindowProcW(window, message, wParam, lParam);
			if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
				|| (message >= WM_KEYFIRST && message <= WM_KEYLAST)
				|| message == WM_CHAR)
				return 1;
		}
		const bool traceMove = message == WM_MOUSEMOVE
			&& InterlockedCompareExchange(&g_traceHiddenInput, 0, 0);
		const DWORD queuePosition = traceMove ? GetMessagePos() : 0;
		const LRESULT result = g_previousWndProc
			? CallWindowProcW(g_previousWndProc, window, message, wParam, lParam)
			: DefWindowProcW(window, message, wParam, lParam);
		if (traceMove)
		{
			char status[256] = {};
			snprintf(status, sizeof(status),
				"[demo-ui] input trace: move hwnd=%p tid=%lu client=%d,%d queue_screen=%d,%d original=%d present=%ld",
				static_cast<void*>(window), GetCurrentThreadId(),
				static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)),
				static_cast<short>(LOWORD(queuePosition)), static_cast<short>(HIWORD(queuePosition)),
				g_previousWndProc != nullptr, InterlockedCompareExchange(&g_tracePresentCount, 0, 0));
			OverlayLog(status);
		}
		return result;
	}

	bool InitializeGraphics(IDXGISwapChain* chain)
	{
		IDXGISwapChain3* chain3 = nullptr;
		if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3))))
			return false;
		HRESULT hr = chain3->GetHwnd(&g_gameWindow);
		chain3->Release();
		if (FAILED(hr) || !g_gameWindow)
			return false;

		DXGI_SWAP_CHAIN_DESC desc = {};
		hr = chain->GetDesc(&desc);
		if (FAILED(hr) || desc.BufferCount < 2 || desc.BufferCount > 8)
			return false;
		hr = chain->GetDevice(IID_PPV_ARGS(&g_device));
		if (FAILED(hr))
			return false;
		g_frameCount = desc.BufferCount;
		g_frames = static_cast<Frame*>(calloc(g_frameCount, sizeof(Frame)));
		if (!g_frames)
			goto fail;

		{
			D3D12_DESCRIPTOR_HEAP_DESC heap = {};
			heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			heap.NumDescriptors = g_frameCount;
			if (FAILED(g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_rtvHeap))))
				goto fail;
			heap = {};
			heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
			heap.NumDescriptors = 1;
			heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
			if (FAILED(g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_srvHeap))))
				goto fail;
		}
		{
			D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
			UINT stride = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
			for (UINT i = 0; i < g_frameCount; ++i)
			{
				Frame& frame = g_frames[i];
				if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
					IID_PPV_ARGS(&frame.allocator))))
					goto fail;
				if (FAILED(chain->GetBuffer(i, IID_PPV_ARGS(&frame.buffer))))
					goto fail;
				frame.rtv = rtv;
				g_device->CreateRenderTargetView(frame.buffer, nullptr, rtv);
				rtv.ptr += stride;
			}
		}
		if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
			g_frames[0].allocator, nullptr, IID_PPV_ARGS(&g_commandList)))
			|| FAILED(g_commandList->Close()))
			goto fail;
		if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))))
			goto fail;
		g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!g_fenceEvent)
			goto fail;

		{
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			DemoPanel_Initialize(float(desc.BufferDesc.Width), float(desc.BufferDesc.Height));
			bool win32Ready = ImGui_ImplWin32_Init(g_gameWindow);
			bool dx12Ready = win32Ready && ImGui_ImplDX12_Init(g_device, (int)g_frameCount,
				desc.BufferDesc.Format, g_srvHeap, g_srvHeap->GetCPUDescriptorHandleForHeapStart(),
				g_srvHeap->GetGPUDescriptorHandleForHeapStart());
			if (!dx12Ready)
			{
				if (win32Ready) ImGui_ImplWin32_Shutdown();
				ImGui::DestroyContext();
				goto fail;
			}
			if (!ImGui_ImplDX12_CreateDeviceObjects())
				goto fail;
		}
		SetLastError(0);
		g_previousWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(g_gameWindow, GWLP_WNDPROC));
		if (!g_previousWndProc)
			goto fail;
		g_previousWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
			g_gameWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&GameWndProc)));
		if (!g_previousWndProc)
		{
			OverlayLog("[demo-ui] could not subclass game window");
			goto fail;
		}
		chain->AddRef();
		g_renderChain = chain;
		InterlockedExchange(&g_imguiReady, 1);
		if (WantsPanelMouse())
			SetMouseMode(DesiredMouseMode());
		OverlayLog("[demo-ui] DX12 ImGui ready; press Insert");
		return true;

	fail:
		// This can be retried after a resize or new swap chain, but not every
		// frame: report the failure without interfering with normal Present.
		ReleaseGraphics();
		OverlayLog("[demo-ui] DX12 renderer initialization failed");
		return false;
	}

	bool SaveReadbackBmp(ID3D12Resource* readback, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& layout,
		UINT width, UINT height, DXGI_FORMAT format, LONG slot)
	{
		wchar_t path[MAX_PATH] = {};
		DWORD exeLength = GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (!exeLength || exeLength >= MAX_PATH)
			return false;
		wchar_t* filename = wcsrchr(path, L'\\');
		if (!filename)
			return false;
		++filename;
		if (swprintf_s(filename, MAX_PATH - (filename - path),
			L"cw_gpu_%lu_%ld.bmp", GetCurrentProcessId(), slot) < 0)
			return false;
		HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			char message[128] = {};
			snprintf(message, sizeof(message), "[demo-ui] GPU capture CreateFile failed: %lu",
				GetLastError());
			OverlayLog(message);
			return false;
		}
		BITMAPFILEHEADER fileHeader = {};
		BITMAPINFOHEADER infoHeader = {};
		fileHeader.bfType = 0x4D42;
		fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(infoHeader);
		fileHeader.bfSize = fileHeader.bfOffBits + width * height * 4;
		infoHeader.biSize = sizeof(infoHeader);
		infoHeader.biWidth = static_cast<LONG>(width);
		infoHeader.biHeight = -static_cast<LONG>(height); // top-down
		infoHeader.biPlanes = 1;
		infoHeader.biBitCount = 32;
		infoHeader.biCompression = BI_RGB;
		infoHeader.biSizeImage = width * height * 4;
		// CopyableFootprints reserves only the actual final row bytes, not a
		// full padded final row. Mapping rowPitch * height is E_INVALIDARG.
		D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(readback->GetDesc().Width) };
		uint8_t* mapped = nullptr;
		HRESULT mapResult = readback->Map(0, &readRange, reinterpret_cast<void**>(&mapped));
		bool ok = SUCCEEDED(mapResult);
		if (!ok)
		{
			char message[128] = {};
			snprintf(message, sizeof(message), "[demo-ui] GPU capture Map failed: 0x%08lx",
				static_cast<unsigned long>(mapResult));
			OverlayLog(message);
		}
		uint8_t* row = ok ? static_cast<uint8_t*>(malloc(width * 4)) : nullptr;
		if (!row)
			ok = false;
		DWORD written = 0;
		if (ok)
			ok = WriteFile(file, &fileHeader, sizeof(fileHeader), &written, nullptr)
				&& written == sizeof(fileHeader)
				&& WriteFile(file, &infoHeader, sizeof(infoHeader), &written, nullptr)
				&& written == sizeof(infoHeader);
		for (UINT y = 0; ok && y < height; ++y)
		{
			const uint8_t* src = mapped + static_cast<SIZE_T>(y) * layout.Footprint.RowPitch;
			for (UINT x = 0; x < width; ++x)
			{
				const uint8_t* p = src + x * 4;
				uint8_t* dst = row + x * 4;
				bool rgba = format == DXGI_FORMAT_R8G8B8A8_UNORM
					|| format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
				dst[0] = rgba ? p[2] : p[0];
				dst[1] = p[1];
				dst[2] = rgba ? p[0] : p[2];
				dst[3] = 0;
			}
			ok = WriteFile(file, row, width * 4, &written, nullptr) && written == width * 4;
		}
		if (row) free(row);
		if (mapped) { D3D12_RANGE none = { 0, 0 }; readback->Unmap(0, &none); }
		CloseHandle(file);
		if (!ok)
		{
			if (SUCCEEDED(mapResult))
			{
				char message[128] = {};
				snprintf(message, sizeof(message), "[demo-ui] GPU capture write failed: %lu",
					GetLastError());
				OverlayLog(message);
			}
			DeleteFileW(path); // only our new partial file
			return false;
		}
		char message[MAX_PATH + 64] = {};
		snprintf(message, sizeof(message), "[demo-ui] GPU capture saved: <game>\\cw_gpu_%lu_%ld.bmp",
			GetCurrentProcessId(), slot);
		OverlayLog(message);
		return true;
	}

	// This ImGui DX12 backend assumes a 1:1 client-to-framebuffer mapping.
	// Keep input in client coordinates when DXGI stretches the back buffer.
	void FitEditorToBuffer(D3D12_VIEWPORT& preview, const D3D12_RESOURCE_DESC& texture)
	{
		ImDrawData* data = ImGui::GetDrawData();
		const float sx = float(texture.Width) / data->DisplaySize.x;
		const float sy = float(texture.Height) / data->DisplaySize.y;
		if (sx == 1 && sy == 1)
			return;
		preview.TopLeftX *= sx;
		preview.TopLeftY *= sy;
		preview.Width *= sx;
		preview.Height *= sy;
		data->DisplaySize = ImVec2(float(texture.Width), float(texture.Height));
		data->ScaleClipRects(ImVec2(sx, sy));
		for (auto* list : data->CmdLists)
			for (auto& vertex : list->VtxBuffer)
			{
				vertex.pos.x *= sx;
				vertex.pos.y *= sy;
			}
	}

	void RenderPanel(IDXGISwapChain* chain)
	{
		if (!g_renderChain)
		{
			if (!InitializeGraphics(chain))
			{
				InterlockedExchange(&g_disabled, 1);
				return;
			}
		}
		if (g_renderChain != chain)
			return;
		bool showPanel = InterlockedCompareExchange(&g_visible, 0, 0) != 0;
		// Window ownership can change between Present and message delivery.
		// Recheck on the window thread; retry if clipping was unavailable.
		if ((DesiredMouseMode() == MouseMode::Camera) != bool(g_cameraLocked)
			&& !InterlockedExchange(&g_cameraSyncPending, 1)
			&& !PostMessageW(g_gameWindow, kSyncCameraMouse, 0, 0))
			InterlockedExchange(&g_cameraSyncPending, 0);
		DemoPanel_ApplyKeyframeRequest();
		LONG capture = InterlockedCompareExchange(&g_captureRequest, 0, 0);
		const auto visuals = theater::GetVisuals();
		if (!showPanel && !capture && !visuals.film)
			return;
		if (InterlockedExchange(&g_refresh, 0))
		{
			// A mouse or key release may have happened with the editor hidden.
			ImGui::GetIO().ClearInputKeys();
			DemoPanel_Refresh();
		}

		IDXGISwapChain3* chain3 = nullptr;
		if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3))))
			return;
		UINT index = chain3->GetCurrentBackBufferIndex();
		chain3->Release();
		if (index >= g_frameCount)
			return;
		Frame& frame = g_frames[index];
		if (frame.fenceValue > g_fence->GetCompletedValue())
		{
			// A zero-time wait can skip the film pass on alternating frames
			// and leave a stale signal for the next allocator or readback.
			if (FAILED(g_fence->SetEventOnCompletion(frame.fenceValue, g_fenceEvent))
				|| WaitForSingleObject(g_fenceEvent, 2000) != WAIT_OBJECT_0
				|| frame.fenceValue > g_fence->GetCompletedValue())
			{
				OverlayLog("[demo-ui] DX12 frame fence did not complete; disabling overlay");
				InterlockedExchange(&g_disabled, 1);
				return;
			}
		}

		const bool effects = (showPanel || visuals.film) && theater::fx::Prepare(g_device, frame.buffer);
		D3D12_VIEWPORT preview = {};
		if (showPanel)
		{
			ImGui_ImplDX12_NewFrame();
			ImGui_ImplWin32_NewFrame();
			ImGui::NewFrame();
			ImGui::GetIO().MouseDrawCursor = true;
			const DemoPreview rect = DemoPanel_Draw(effects);
			const bool busy = ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive()
				|| ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
			InterlockedExchange(&g_editorBusy, busy);
			if (busy)
				InterlockedExchange(&g_flightKeys, 0);
			// Publish only client-space bounds. Input runs off the ImGui
			// thread and must not use the scaled DX12 framebuffer rectangle.
			AcquireSRWLockExclusive(&g_motionLock);
			g_editorPreview = { LONG(rect.x), LONG(rect.y), LONG(rect.lookRight), LONG(rect.y + rect.height) };
			ReleaseSRWLockExclusive(&g_motionLock);
			// Override even the resize and timeline cursor shapes during a drag.
			if (g_cameraLooking)
				ImGui::SetMouseCursor(ImGuiMouseCursor_None);
			preview = { rect.x, rect.y, rect.width, rect.height, 0.0f, 1.0f };
			ImGui::Render();
			showPanel = rect.width > 0 && rect.height > 0;
		}
		if (FAILED(frame.allocator->Reset()) || FAILED(g_commandList->Reset(frame.allocator, nullptr)))
			return;
		D3D12_RESOURCE_DESC texture = frame.buffer->GetDesc();
		if (showPanel)
			FitEditorToBuffer(preview, texture);
		ID3D12Resource* readback = nullptr;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
		if (capture)
		{
			if (texture.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D
				&& texture.Width && texture.Width <= 8192
				&& texture.Height && texture.Height <= 8192
				&& texture.SampleDesc.Count == 1
				&& (texture.Format == DXGI_FORMAT_R8G8B8A8_UNORM
					|| texture.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
					|| texture.Format == DXGI_FORMAT_B8G8R8A8_UNORM
					|| texture.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB))
			{
				UINT rows = 0;
				UINT64 rowBytes = 0, total = 0;
				g_device->GetCopyableFootprints(&texture, 0, 1, 0, &footprint, &rows, &rowBytes, &total);
				D3D12_HEAP_PROPERTIES heap = {};
				heap.Type = D3D12_HEAP_TYPE_READBACK;
				D3D12_RESOURCE_DESC buffer = {};
				buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				buffer.Width = total;
				buffer.Height = 1;
				buffer.DepthOrArraySize = 1;
				buffer.MipLevels = 1;
				buffer.SampleDesc.Count = 1;
				buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
				if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
					&buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))))
					readback = nullptr;
			}
			InterlockedCompareExchange(&g_captureRequest, 0, capture);
			if (!readback)
				OverlayLog("[demo-ui] GPU capture unavailable for this swap-chain format");
		}
		const bool render = showPanel || effects;
		if (!render && !readback)
		{
			g_commandList->Close();
			return;
		}
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = frame.buffer;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
		barrier.Transition.StateAfter = render ? D3D12_RESOURCE_STATE_RENDER_TARGET
			: D3D12_RESOURCE_STATE_COPY_SOURCE;
		if (effects)
			theater::fx::Draw(g_commandList, frame.buffer, frame.rtv, visuals, showPanel ? &preview : nullptr);
		else
			g_commandList->ResourceBarrier(1, &barrier);
		if (showPanel)
		{
			g_commandList->OMSetRenderTargets(1, &frame.rtv, FALSE, nullptr);
			ID3D12DescriptorHeap* heaps[] = { g_srvHeap };
			g_commandList->SetDescriptorHeaps(1, heaps);
			ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_commandList);
		}
		if (readback)
		{
			if (render)
			{
				barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
				barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
				g_commandList->ResourceBarrier(1, &barrier);
			}
			D3D12_TEXTURE_COPY_LOCATION dst = {};
			dst.pResource = readback;
			dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			dst.PlacedFootprint = footprint;
			D3D12_TEXTURE_COPY_LOCATION src = {};
			src.pResource = frame.buffer;
			src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			g_commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
		}
		barrier.Transition.StateBefore = readback ? D3D12_RESOURCE_STATE_COPY_SOURCE
			: D3D12_RESOURCE_STATE_RENDER_TARGET;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
		g_commandList->ResourceBarrier(1, &barrier);
		if (FAILED(g_commandList->Close()))
		{
			if (readback) readback->Release();
			return;
		}
		ID3D12CommandList* commandLists[] = { g_commandList };
		g_gameQueue->ExecuteCommandLists(1, commandLists);
		if (SUCCEEDED(g_gameQueue->Signal(g_fence, ++g_nextFenceValue)))
			frame.fenceValue = g_nextFenceValue;
		else
		{
			OverlayLog("[demo-ui] DX12 fence signal failed; disabling overlay");
			InterlockedExchange(&g_disabled, 1);
		}
		if (readback)
		{
			if (frame.fenceValue == g_nextFenceValue
				&& SUCCEEDED(g_fence->SetEventOnCompletion(frame.fenceValue, g_fenceEvent))
				&& WaitForSingleObject(g_fenceEvent, 5000) == WAIT_OBJECT_0)
			{
				if (!SaveReadbackBmp(readback, footprint, static_cast<UINT>(texture.Width),
					texture.Height, texture.Format, capture))
					OverlayLog("[demo-ui] GPU capture file write failed");
				readback->Release();
			}
			else
			{
				// Command list may still reference the readback; a timeout
				// deliberately leaks this one-shot buffer instead of UAF.
				OverlayLog("[demo-ui] GPU capture fence did not complete");
			}
		}
	}

	HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* chain, UINT interval, UINT flags)
	{
		if (InterlockedCompareExchange(&g_traceHiddenInput, 0, 0) && chain == g_renderChain)
			InterlockedIncrement(&g_tracePresentCount);
		if (chain && !(flags & DXGI_PRESENT_TEST) && !InterlockedCompareExchange(&g_disabled, 0, 0))
		{
			AcquireSRWLockShared(&g_deviceLock);
			bool haveDevice = g_presentDevice != nullptr;
			bool haveQueue = g_gameQueue != nullptr;
			ReleaseSRWLockShared(&g_deviceLock);
			if (!haveDevice)
			{
				ID3D12Device* device = nullptr;
				if (SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device))))
				{
					AcquireSRWLockExclusive(&g_deviceLock);
					if (!g_presentDevice) { g_presentDevice = device; device = nullptr; }
					ReleaseSRWLockExclusive(&g_deviceLock);
					if (device) device->Release();
				}
			}
			else if (haveQueue)
				RenderPanel(chain);
		}
		return g_originalPresent(chain, interval, flags);
	}

	HRESULT STDMETHODCALLTYPE ResizeHook(IDXGISwapChain* chain, UINT count, UINT width, UINT height,
		DXGI_FORMAT format, UINT flags)
	{
		if (chain == g_renderChain)
			ReleaseGraphics();
		InterlockedExchange(&g_disabled, 0);
		return g_originalResize(chain, count, width, height, format, flags);
	}

	void STDMETHODCALLTYPE ExecuteHook(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists)
	{
		AcquireSRWLockShared(&g_deviceLock);
		bool needQueue = g_gameQueue == nullptr;
		ReleaseSRWLockShared(&g_deviceLock);
		if (queue && needQueue && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
		{
			AcquireSRWLockShared(&g_deviceLock);
			ID3D12Device* required = g_presentDevice;
			ReleaseSRWLockShared(&g_deviceLock);
			if (required)
			{
				ID3D12Device* actual = nullptr;
				if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&actual))))
				{
					if (actual == required)
					{
						AcquireSRWLockExclusive(&g_deviceLock);
						if (!g_gameQueue) { queue->AddRef(); g_gameQueue = queue; }
						ReleaseSRWLockExclusive(&g_deviceLock);
					}
					actual->Release();
				}
			}
		}
		g_originalExecute(queue, count, lists);
	}

	bool InstallHook(void* target, void* detour, void** trampoline)
	{
		if (MH_CreateHook(target, detour, trampoline) != MH_OK)
			return false;
		if (MH_EnableHook(target) == MH_OK)
			return true;
		MH_RemoveHook(target);
		return false;
	}

	bool InstallDX12Hooks()
	{
		// This dummy swap chain is only used to locate DXGI and D3D12 vtable
		// functions. It is not shown and never renders over the game.
		HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP,
			-32000, -32000, 8, 8, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		if (!window)
			return false;
		ID3D12Device* device = nullptr;
		ID3D12CommandQueue* queue = nullptr;
		IDXGIFactory4* factory = nullptr;
		IDXGISwapChain1* swap = nullptr;
		bool success = false;
		if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
			goto done;
		{
			D3D12_COMMAND_QUEUE_DESC desc = {};
			desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
			if (FAILED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))))
				goto done;
		}
		if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
			goto done;
		{
			DXGI_SWAP_CHAIN_DESC1 desc = {};
			desc.Width = 8;
			desc.Height = 8;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			desc.BufferCount = 2;
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			if (FAILED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &swap)))
				goto done;
		}
		{
			void** swapMethods = *reinterpret_cast<void***>(swap);
			void** queueMethods = *reinterpret_cast<void***>(queue);
			g_presentTarget = swapMethods[8];
			g_resizeTarget = swapMethods[13];
			g_executeTarget = queueMethods[10];
			if (!InstallHook(g_executeTarget, reinterpret_cast<void*>(&ExecuteHook),
				reinterpret_cast<void**>(&g_originalExecute)))
				goto done;
			if (!InstallHook(g_presentTarget, reinterpret_cast<void*>(&PresentHook),
				reinterpret_cast<void**>(&g_originalPresent)))
				goto rollbackExecute;
			if (!InstallHook(g_resizeTarget, reinterpret_cast<void*>(&ResizeHook),
				reinterpret_cast<void**>(&g_originalResize)))
				goto rollbackPresent;
			success = true;
			goto done;
		rollbackPresent:
			MH_DisableHook(g_presentTarget);
			MH_RemoveHook(g_presentTarget);
		rollbackExecute:
			MH_DisableHook(g_executeTarget);
			MH_RemoveHook(g_executeTarget);
		}
	done:
		if (swap) swap->Release();
		if (factory) factory->Release();
		if (queue) queue->Release();
		if (device) device->Release();
		DestroyWindow(window);
		if (success)
		{
			HMODULE user32 = GetModuleHandleW(L"user32.dll");
			void* clip = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "ClipCursor")) : nullptr;
			void* move = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "SetCursorPos")) : nullptr;
			if (!clip || !move
				|| !InstallHook(clip, reinterpret_cast<void*>(&ClipCursorHook),
					reinterpret_cast<void**>(&g_originalClipCursor))
				|| !InstallHook(move, reinterpret_cast<void*>(&SetCursorPosHook),
					reinterpret_cast<void**>(&g_originalSetCursorPos)))
				OverlayLog("[demo-ui] mouse unlock hooks unavailable; menu may recenter cursor");
			else
				OverlayLog("[demo-ui] mouse unlock hooks installed");
			// Use the game's existing raw-input stream and device registration.
			void* raw = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "GetRawInputBuffer")) : nullptr;
			if (!raw || !InstallHook(raw, reinterpret_cast<void*>(&GetRawInputBufferHook),
				reinterpret_cast<void**>(&g_originalGetRawInputBuffer)))
				OverlayLog("[demo-ui] buffered mouse input unavailable; using window input");
			if (HiddenDesktopInputTestRequested())
			{
				char replay[2] = {};
				const bool replayDeltas = GetEnvironmentVariableA("CWHOOK_OFFSCREEN_DELTAS", replay,
					sizeof(replay)) == 1 && replay[0] == '1' && IsInactiveTestDesktop();
				void* foreground = user32
					? reinterpret_cast<void*>(GetProcAddress(user32, "GetForegroundWindow"))
					: nullptr;
				void* cursor = user32
					? reinterpret_cast<void*>(GetProcAddress(user32, "GetCursorPos"))
					: nullptr;
				void* keyState = user32
					? reinterpret_cast<void*>(GetProcAddress(user32, "GetKeyState"))
					: nullptr;
				void* asyncKeyState = user32
					? reinterpret_cast<void*>(GetProcAddress(user32, "GetAsyncKeyState"))
					: nullptr;
				if (foreground && cursor
					&& InstallHook(foreground,
					reinterpret_cast<void*>(&GetForegroundWindowTestHook),
					reinterpret_cast<void**>(&g_originalGetForegroundWindow))
					&& InstallHook(cursor,
						reinterpret_cast<void*>(&GetCursorPosTestHook),
						reinterpret_cast<void**>(&g_originalGetCursorPos))
					&& (replayDeltas || (keyState && asyncKeyState
						&& InstallHook(keyState, reinterpret_cast<void*>(&GetKeyStateTestHook),
							reinterpret_cast<void**>(&g_originalGetKeyState))
						&& InstallHook(asyncKeyState, reinterpret_cast<void*>(&GetAsyncKeyStateTestHook),
							reinterpret_cast<void**>(&g_originalGetAsyncKeyState)))))
				{
					g_hiddenDesktopInputTest = true;
					OverlayLog(replayDeltas ? "[demo-ui] hidden-desktop foreground and cursor test hooks installed"
						: "[demo-ui] hidden-desktop foreground cursor and button-state test hooks installed");
					char trace[2] = {};
					if (GetEnvironmentVariableA("CWHOOK_OFFSCREEN_TRACE", trace, sizeof(trace)) == 1
						&& trace[0] == '1')
					{
						InterlockedExchange(&g_traceHiddenInput, 1);
						if (replayDeltas)
						{
							InterlockedExchange(&g_testReplayDeltas, 1);
							OverlayLog("[demo-ui] inactive-desktop mouse delta comparison enabled");
						}
					}
				}
				else
					OverlayLog("[demo-ui] hidden-desktop foreground test hook unavailable");
			}
		}
		return success;
	}

	DWORD WINAPI OverlayThread(void*)
	{
		if (!InstallDX12Hooks())
		{
			OverlayLog("[demo-ui] DX12 hook initialization failed");
			return 0;
		}
		OverlayLog("[demo-ui] DX12 hooks installed; awaiting game Present");
		return 0;
	}
}

void DemoOverlay_SetVisible(bool visible)
{
	InterlockedExchange(&g_visible, visible ? 1 : 0);
	SetMouseMode(DesiredMouseMode());
}

bool DemoOverlay_IsVisible()
{
	return InterlockedCompareExchange(&g_visible, 0, 0) != 0
		&& InterlockedCompareExchange(&g_imguiReady, 0, 0) != 0
		&& InterlockedCompareExchange(&g_disabled, 0, 0) == 0;
}

bool DemoOverlay_CameraMotion(DemoCameraInput& input)
{
	if (!g_cameraLocked || g_focusLost || GetForegroundWindow() != g_gameWindow)
		return false;
	const bool editor = g_visible != 0;
	const bool blocked = editor && g_editorBusy;
	if (g_cameraLooking)
	{
		POINT point = {};
		const bool positioned = GetCursorPos(&point) != FALSE;
		AcquireSRWLockExclusive(&g_motionLock);
		auto& mouse = g_cameraMouse;
		if (!blocked && g_cameraLooking)
		{
			if (mouse.relative)
			{
				input.mouseX = mouse.dx;
				input.mouseY = mouse.dy;
			}
			else if (positioned && mouse.positioned)
			{
				input.mouseX = float(point.x - mouse.previous.x);
				input.mouseY = float(point.y - mouse.previous.y);
			}
		}
		mouse.dx = mouse.dy = 0;
		mouse.previous = point;
		mouse.positioned = positioned;
		ReleaseSRWLockExclusive(&g_motionLock);
	}
	if (blocked)
		return false;
	const LONG held = g_flightKeys;
	input.forward = float(bool(held & Forward) - bool(held & Back));
	input.right = float(bool(held & Right) - bool(held & Left));
	return !editor || held || input.mouseX || input.mouseY;
}

long DemoOverlay_SuppressedMouseMoves()
{
	return InterlockedCompareExchange(&g_suppressedMouseMoves, 0, 0);
}

bool DemoOverlay_PostCommand()
{
	if (g_gameWindow && PostMessageW(g_gameWindow, kDispatchCommand, 0, 0))
		return true;
	OverlayLog("[demo-ui] could not post the panel request");
	return false;
}

long DemoOverlay_SuppressedMouseClips()
{
	return InterlockedCompareExchange(&g_suppressedMouseClips, 0, 0);
}

void InitializeDemoOverlay()
{
	if (InterlockedCompareExchange(&g_started, 1, 0) != 0)
		return;
	HANDLE thread = CreateThread(nullptr, 0, OverlayThread, nullptr, 0, nullptr);
	if (thread)
		CloseHandle(thread);
	else
		OverlayLog("[demo-ui] could not start DX12 worker");
}
