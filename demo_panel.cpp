// In-game local recording, transport and camera controls.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <float.h>
#include <math.h>
#include <algorithm>
#include <vector>

#include "demo_mode.h"
#include "demo_overlay.h"
#include "demo_panel.h"
#include "theater.h"
#include "libs/imgui/imgui.h"

extern FILE* logFile;

namespace
{
	struct DemoEntry
	{
		char filename[MAX_PATH];
		uint64_t bytes;
		FILETIME modified;
	};

	std::vector<DemoEntry> g_demos;
	int g_selected = -1;
	char g_demoDirectory[MAX_PATH] = {};
	char g_playingFilename[MAX_PATH] = {};
	char g_status[256] = {};
	char g_pendingCommand[MAX_PATH + 96] = {};
	volatile LONG g_commandBusy = 0;
	volatile LONG g_commandFailed = 0;

	using namespace theater;
	enum Tab { Demos, Camera, Look, Record };
	Tab g_tab = Demos;
	const char* kTabs[] = { "DEMOS", "CAMERA", "VISUALS", "RECORD" };
	constexpr float kDefaultSplit = .74f;
	constexpr float kResizeWidth = 6.f;
	float g_split = kDefaultSplit;
	int g_scrubMs = -1;
	int g_seekMs = 0;
	ImFont* g_bold = nullptr;
	bool g_icons = false;
	constexpr ImU32 kAccent = IM_COL32(79, 144, 255, 255);
	constexpr ImU32 kRule = IM_COL32(58, 60, 65, 255);
	constexpr ImU32 kSurface = IM_COL32(17, 18, 20, 255);
	constexpr ImU32 kSelected = IM_COL32(42, 75, 120, 255);

	void SetupStyle(float width, float height)
	{
		const float size = std::clamp(roundf(std::min(width / 105, height / 57)), 14.f, 36.f);
		auto& style = ImGui::GetStyle();
		ImGui::StyleColorsDark();
		style.WindowPadding = ImVec2(13, 12);
		style.FramePadding = ImVec2(7, 4);
		style.ItemSpacing = ImVec2(7, 5);
		style.WindowBorderSize = 0;
		style.ScrollbarSize = 10;
		style.FrameRounding = 2;
		style.GrabRounding = 1;
		style.SeparatorTextPadding = ImVec2(0, 3);
		style.ScaleAllSizes(size / 18.f);
		style.WindowMinSize = ImVec2(1, 1);
		style.SeparatorTextBorderSize = 1;
		style.Colors[ImGuiCol_WindowBg] = ImColor(kSurface);
		style.Colors[ImGuiCol_PopupBg] = ImColor(27, 28, 31);
		style.Colors[ImGuiCol_MenuBarBg] = ImColor(36, 37, 40);
		style.Colors[ImGuiCol_Border] = style.Colors[ImGuiCol_Separator] = ImColor(kRule);
		style.Colors[ImGuiCol_Text] = ImColor(238, 239, 242);
		style.Colors[ImGuiCol_TextDisabled] = ImColor(155, 159, 167);
		style.Colors[ImGuiCol_FrameBg] = ImColor(8, 9, 11);
		style.Colors[ImGuiCol_FrameBgHovered] = ImColor(45, 50, 58);
		style.Colors[ImGuiCol_FrameBgActive] = ImColor(40, 56, 80);
		style.Colors[ImGuiCol_Button] = ImColor(49, 50, 54);
		style.Colors[ImGuiCol_ButtonHovered] = ImColor(69, 73, 82);
		style.Colors[ImGuiCol_ButtonActive] = ImColor(49, 91, 157);
		style.Colors[ImGuiCol_Header] = ImColor(kSelected);
		style.Colors[ImGuiCol_HeaderHovered] = ImColor(56, 68, 87);
		style.Colors[ImGuiCol_CheckMark] = style.Colors[ImGuiCol_SliderGrab] = ImColor(kAccent);

		// Use fonts shipped with Windows. The editor also works with ImGui's
		// embedded font and text labels on installations missing these faces.
		char windows[MAX_PATH] = {};
		GetWindowsDirectoryA(windows, MAX_PATH);
		auto* fonts = ImGui::GetIO().Fonts;
		auto load = [&](const char* name, float px, const ImWchar* glyphs = nullptr) -> ImFont* {
			char path[MAX_PATH];
			if (snprintf(path, sizeof(path), "%s\\Fonts\\%s.ttf", windows, name) >= MAX_PATH
				|| GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
				return nullptr;
			ImFontConfig config;
			config.MergeMode = glyphs != nullptr;
			return fonts->AddFontFromFileTTF(path, px, &config, glyphs);
		};
		ImFont* regular = load("segoeui", size);
		if (!regular)
			regular = fonts->AddFontDefault();
		static const ImWchar icons[] = {
			0xE714, 0xE714, 0xE768, 0xE769, 0xE7C8, 0xE7C8, 0xE892, 0xE892,
			0xE8A5, 0xE8A5, 0xE9E9, 0xE9E9, 0
		};
		g_icons = load("segmdl2", roundf(size * .72f), icons) != nullptr;
		g_bold = load("seguisb", size);
		if (!g_bold)
			g_bold = regular;
	}

	const char* kTransitions[] = { "Cut", "Linear", "Ease in/out", "Catmull-Rom" };
	CameraPoint g_points[MaxPoints] = {};
	int g_pointCount = 0;
	int g_nextPointId = 1;
	int g_selectedPointId = 0;
	CameraPoint g_pointEditor = { 0, 0.0f, { 0, 0, 0 }, { 0, 0, 0 }, 80.0f, CatmullRom };
	CameraPoint g_pendingPose = {};
	volatile LONG g_poseReady = 0;
	bool g_revealPoint = false;
	float g_previewSeconds = 0.0f;
	char g_cameraStatus[192] = "Select standard free camera in Theater to play a path.";
	char g_cameraPathName[64] = "camera_path";

	bool CameraPathFilename(char* path, size_t capacity)
	{
		if (!g_demoDirectory[0] || !g_cameraPathName[0])
			return false;
		for (const char* c = g_cameraPathName; *c; ++c)
			if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z')
				|| (*c >= '0' && *c <= '9') || *c == '_' || *c == '-'))
				return false;
		int length = snprintf(path, capacity, "%s\\%s.cwcam", g_demoDirectory, g_cameraPathName);
		return length > 0 && length < (int)capacity;
	}

	void SaveCameraPath()
	{
		char path[MAX_PATH] = {};
		if (!CameraPathFilename(path, sizeof(path)) || !g_pointCount)
		{
			strcpy_s(g_cameraStatus, "Choose a safe file name and add at least one keyframe.");
			return;
		}
		// CREATE_NEW deliberately never overwrites an existing user camera path.
		HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			strcpy_s(g_cameraStatus, "Could not create path (existing files are never overwritten).");
			return;
		}
		bool ok = true;
		const char* header = "CWHookCameraPath 1\n";
		DWORD written = 0;
		ok = WriteFile(file, header, (DWORD)strlen(header), &written, nullptr)
			&& written == strlen(header);
		for (int i = 0; ok && i < g_pointCount; ++i)
		{
			const CameraPoint& p = g_points[i];
			if (!ValidCameraPoint(p))
			{
				ok = false;
				break;
			}
			char line[256] = {};
			int length = snprintf(line, sizeof(line),
				"%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d\n",
				p.timeSeconds, p.position[0], p.position[1], p.position[2],
				p.angles[0], p.angles[1], p.angles[2], p.fov, p.transitionToNext);
			if (length <= 0 || length >= (int)sizeof(line))
			{
				ok = false;
				break;
			}
			written = 0;
			ok = WriteFile(file, line, (DWORD)length, &written, nullptr)
				&& written == (DWORD)length;
		}
		if (ok)
			ok = FlushFileBuffers(file) != 0;
		CloseHandle(file);
		if (!ok)
		{
			DeleteFileA(path); // This call created the partial file above.
			strcpy_s(g_cameraStatus, "Camera path write failed; partial new file removed.");
		}
		else
			sprintf_s(g_cameraStatus, "Saved %d points to %s.cwcam.", g_pointCount, g_cameraPathName);
	}

	void LoadCameraPath()
	{
		char path[MAX_PATH] = {};
		if (!CameraPathFilename(path, sizeof(path)))
		{
			strcpy_s(g_cameraStatus, "Invalid path name; use letters, digits, _ or -.");
			return;
		}
		FILE* file = nullptr;
		if (fopen_s(&file, path, "r") != 0 || !file)
		{
			strcpy_s(g_cameraStatus, "Camera path not found.");
			return;
		}
		const int count = ReadPath(file, g_points);
		fclose(file);
		if (!count)
		{
			strcpy_s(g_cameraStatus, "Invalid camera path; existing points left unchanged.");
			return;
		}
		Release();
		g_pointCount = count;
		g_nextPointId = count + 1;
		g_selectedPointId = 0;
		sprintf_s(g_cameraStatus, "Loaded %d points from %s.cwcam.", count, g_cameraPathName);
	}

	bool QueueConsoleCommand(const char* command)
	{
		if (InterlockedCompareExchange(&g_commandBusy, -1, 0) != 0)
		{
			strcpy_s(g_status, "A console command is already pending.");
			return false;
		}
		if (strcpy_s(g_pendingCommand, command) != 0)
		{
			InterlockedExchange(&g_commandBusy, 0);
			strcpy_s(g_status, "Console command is too long.");
			return false;
		}
		InterlockedExchange(&g_commandBusy, 1);
		if (!DemoOverlay_PostCommand())
		{
			InterlockedExchange(&g_commandBusy, 0);
			strcpy_s(g_status, "Could not post the playback request.");
			return false;
		}
		return true;
	}

	bool ValidDemoName(const char* filename, char* name, size_t capacity)
	{
		size_t len = strlen(filename);
		if (len <= 5 || _stricmp(filename + len - 5, ".demo") != 0 || len - 5 >= capacity)
			return false;
		for (size_t i = 0; i < len - 5; ++i)
		{
			char c = filename[i];
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
				|| (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
				return false;
			name[i] = c;
		}
		name[len - 5] = '\0';
		return true;
	}

}

void DemoPanel_Initialize(float width, float height)
{
	SetupStyle(width, height);
	char path[MAX_PATH] = {};
	DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
	if (!len || len >= MAX_PATH)
		return;
	char* slash = strrchr(path, '\\');
	if (!slash)
		return;
	*slash = '\0';
	if (snprintf(g_demoDirectory, sizeof(g_demoDirectory), "%s\\demos", path) >= (int)sizeof(g_demoDirectory))
		g_demoDirectory[0] = '\0';
	DemoPanel_Refresh();
}

void DemoPanel_Refresh()
{
	g_scrubMs = -1;
	// Opening the panel also refreshes this list. Keep the chosen recording
	// selected even when a new file changes its position in the sort order.
	char selected[MAX_PATH] = {};
	if (g_selected >= 0)
		strcpy_s(selected, g_demos[g_selected].filename);
	g_demos.clear();
	g_selected = -1;
	if (!g_demoDirectory[0])
	{
		strcpy_s(g_status, "Could not locate the demos directory.");
		return;
	}
	char pattern[MAX_PATH] = {};
	if (snprintf(pattern, sizeof(pattern), "%s\\*.demo", g_demoDirectory) >= (int)sizeof(pattern))
	{
		strcpy_s(g_status, "Demo directory path is too long.");
		return;
	}
	WIN32_FIND_DATAA data = {};
	HANDLE find = FindFirstFileA(pattern, &data);
	if (find == INVALID_HANDLE_VALUE)
	{
		strcpy_s(g_status, "No local .demo files yet.");
		return;
	}
	int incomplete = 0;
	do
	{
		if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		// In an MP repro the recorder opened a 66-byte .demo but never wrote
		// frames. Keep that file untouched, but do not offer it for playback.
		uint64_t bytes = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
		if (bytes < 128)
		{
			++incomplete;
			continue;
		}
		DemoEntry& entry = g_demos.emplace_back();
		strncpy_s(entry.filename, data.cFileName, _TRUNCATE);
		entry.bytes = bytes;
		entry.modified = data.ftLastWriteTime;
	} while (FindNextFileA(find, &data));
	FindClose(find);
	std::sort(g_demos.begin(), g_demos.end(), [](const DemoEntry& a, const DemoEntry& b) {
		const int order = CompareFileTime(&a.modified, &b.modified);
		return order ? order > 0 : _stricmp(a.filename, b.filename) < 0;
	});
	if (!g_demos.empty())
	{
		auto found = std::find_if(g_demos.begin(), g_demos.end(), [&](const DemoEntry& entry) {
			return _stricmp(entry.filename, selected) == 0;
		});
		g_selected = found == g_demos.end() ? 0 : static_cast<int>(found - g_demos.begin());
	}
	sprintf_s(g_status, "%zu local recording%s. %d incomplete file%s hidden.",
		g_demos.size(), g_demos.size() == 1 ? "" : "s", incomplete, incomplete == 1 ? "" : "s");
}

namespace
{
	void Section(const char* title)
	{
		ImGui::PushFont(g_bold);
		ImGui::SeparatorText(title);
		ImGui::PopFont();
	}

	void Label(const char* text)
	{
		const float column = ImGui::GetCursorPosX() + std::min(ImGui::GetFontSize() * 7.4f,
			ImGui::GetContentRegionAvail().x * .44f);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(text);
		ImGui::SameLine(column);
		ImGui::SetNextItemWidth(-FLT_MIN);
	}

	void DrawRecordTab()
	{
		Section("Match recording");
		bool autoRecord = Demo_AutoRecordEnabled();
		if (ImGui::Checkbox("Automatically record matches", &autoRecord))
			Demo_SetAutoRecord(autoRecord);
		if (ImGui::Button("Force record next match", ImVec2(-FLT_MIN, 0)))
			Demo_ArmNextMatch();
		ImGui::TextWrapped("%s", Demo_NextMatchArmed() ? "Armed for the next local match."
			: "Arm in the lobby to record one match with auto-record off.");
		ImGui::Spacing();
		Section("Save location");
		ImGui::TextWrapped("%s", g_demoDirectory);
		ImGui::TextWrapped("%s", g_status);
		ImGui::Spacing();
		Section("Recording diagnostics");
		const auto gate = Demo_ReadRecordGateDiagnostics();
		const auto calls = Demo_ReadRecordCallsiteCounters();
		ImGui::Text("Engine state: %d    Tick gate: %d", gate.demoState, gate.serverTickFlag);
		ImGui::Text("Recording checks: %ld", Demo_EnabledChecks());
		ImGui::Text("File opens: %ld    Writes: %ld", Demo_RecordOpens(), Demo_StreamWrites());
		ImGui::TextWrapped("Allowed / completed / deferred: %d / %d / %d",
			gate.startupAllowed, gate.startupCompleted, gate.startupDeferred);
		ImGui::TextWrapped("Startup / precheck / callback: %ld / %ld / %ld",
			calls.startup, calls.framePrecheck, calls.callback);
		ImGui::TextWrapped("Blocked mouse recenter / clip: %ld / %ld",
			DemoOverlay_SuppressedMouseMoves(), DemoOverlay_SuppressedMouseClips());
	}

	void DrawDemosTab(const Playback& s)
	{
		static ImGuiTextFilter filter;
		const float row = ImGui::GetFrameHeightWithSpacing();
		const float refresh = ImGui::CalcTextSize("Refresh").x + 2 * ImGui::GetStyle().FramePadding.x;
		ImGui::SetNextItemWidth(-refresh - ImGui::GetStyle().ItemSpacing.x);
		if (ImGui::InputTextWithHint("##filter", "Search recordings", filter.InputBuf, sizeof(filter.InputBuf)))
			filter.Build();
		ImGui::SameLine();
		if (ImGui::Button("Refresh", ImVec2(refresh, 0)))
			DemoPanel_Refresh();
		ImGui::TextWrapped("%s", g_status);

		static std::vector<int> matches;
		matches.clear();
		if (filter.IsActive())
			for (int i = 0; i < int(g_demos.size()); ++i)
				if (filter.PassFilter(g_demos[i].filename))
					matches.push_back(i);
		const int count = int(filter.IsActive() ? matches.size() : g_demos.size());
		const float listHeight = std::max(row * 2, ImGui::GetContentRegionAvail().y - row * 3);
		ImGui::BeginChild("demo_list", ImVec2(0, listHeight), ImGuiChildFlags_Border);
		if (!count)
			ImGui::TextDisabled("%s", filter.IsActive() ? "No matching recordings" : "No local recordings");
		ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, .5f));
		ImGuiListClipper rows;
		rows.Begin(count, row);
		while (rows.Step())
		{
			for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i)
			{
				const int index = filter.IsActive() ? matches[i] : i;
				const auto& entry = g_demos[index];
				const auto pos = ImGui::GetCursorScreenPos();
				const float end = pos.x + ImGui::GetContentRegionAvail().x;
				ImGui::PushID(index);
				if (ImGui::Selectable(entry.filename, g_selected == index, 0, ImVec2(0, ImGui::GetFrameHeight())))
					g_selected = index;
				ImGui::SetItemTooltip("%s\n%.1f MB", entry.filename, double(entry.bytes) / (1024 * 1024));
				char size[32];
				sprintf_s(size, "%.1f MB", double(entry.bytes) / (1024 * 1024));
				const float x = end - ImGui::CalcTextSize(size).x;
				if (pos.x + ImGui::CalcTextSize(entry.filename).x + ImGui::GetFontSize() < x)
					ImGui::GetWindowDrawList()->AddText(ImVec2(x, pos.y + ImGui::GetStyle().FramePadding.y),
						ImGui::GetColorU32(ImGuiCol_TextDisabled), size);
				ImGui::PopID();
			}
		}
		ImGui::PopStyleVar();
		ImGui::EndChild();
		const bool selected = g_selected >= 0 && filter.PassFilter(g_demos[g_selected].filename);
		ImGui::BeginDisabled(!selected || s.ready);
		ImGui::PushStyleColor(ImGuiCol_Button, kSelected);
		if (ImGui::Button("Play selected in Theater", ImVec2(-FLT_MIN, row)))
		{
			char name[MAX_PATH] = {};
			const char* filename = g_demos[g_selected].filename;
			if (!ValidDemoName(filename, name, sizeof(name)))
				strcpy_s(g_status, "Filename cannot be used in the game console.");
			else
			{
				char command[MAX_PATH + 16] = {};
				sprintf_s(command, "demo_play %s", name);
				if (QueueConsoleCommand(command))
				{
					strcpy_s(g_playingFilename, filename);
					DemoOverlay_SetVisible(false);
				}
			}
		}
		ImGui::PopStyleColor();
		ImGui::EndDisabled();
		ImGui::PushTextWrapPos(0);
		ImGui::TextDisabled("%s", s.ready ? "Return to the lobby to play another recording."
			: "Start from the matching local Multiplayer or Zombies lobby.");
		ImGui::PopTextWrapPos();
	}

	template<int N>
	bool Choices(const char* id, const char* const (&labels)[N], int& current)
	{
		const float width = (ImGui::GetContentRegionAvail().x - (N - 1) * 2) / N;
		const int before = current;
		ImGui::PushID(id);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1, ImGui::GetStyle().FramePadding.y));
		for (int i = 0; i < N; ++i)
		{
			if (i) ImGui::SameLine(0, 2);
			const bool selected = i == current;
			if (selected) ImGui::PushStyleColor(ImGuiCol_Button, kSelected);
			if (ImGui::Button(labels[i], ImVec2(width, 0)))
				current = i;
			if (selected) ImGui::PopStyleColor();
		}
		ImGui::PopStyleVar();
		ImGui::PopID();
		return current != before;
	}

	void DrawVisualsTab(const Playback& s)
	{
		if (!s.ready)
		{
			Section("Visuals");
			ImGui::TextWrapped("Play a local recording from Demos to edit its look.");
			return;
		}
		auto v = GetVisuals();
		bool changed = false;
		constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
		auto slider = [&](const char* name, float& value, float low, float high, const char* format, bool log = false) {
			ImGui::PushID(name);
			Label(name);
			changed |= ImGui::SliderFloat("##value", &value, low, high, format,
				ImGuiSliderFlags_AlwaysClamp | (log ? ImGuiSliderFlags_Logarithmic : 0));
			ImGui::PopID();
		};
		ImGui::AlignTextToFramePadding();
		ImGui::PushFont(g_bold);
		ImGui::TextUnformatted("Game HUD");
		ImGui::PopFont();
		ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize("Reset visuals").x
			- ImGui::GetStyle().FramePadding.x * 2);
		if (ImGui::Button("Reset visuals"))
		{
			v = {};
			changed = true;
		}
		int hud = int(v.hud);
		const char* labels[] = { "Full", "Hidden", "Killfeed only", "Points only" };
		changed |= Choices("hud", labels, hud);
		v.hud = Hud(hud);
		Section("Camera and viewmodel");
		const float column = ImGui::GetCursorPosX() + ImGui::GetFontSize() * 7.4f;
		ImGui::BeginDisabled(s.driving);
		changed |= ImGui::Checkbox("Override FOV", &v.overrideFov);
		ImGui::SameLine(column);
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::BeginDisabled(!v.overrideFov);
		changed |= ImGui::SliderFloat("##fov", &v.fov, 1, 179, "%.1f deg", clamp);
		ImGui::EndDisabled();
		ImGui::EndDisabled();
		if (s.driving)
			ImGui::TextDisabled("FOV is controlled by the camera path.");
		changed |= ImGui::Checkbox("Show viewmodel", &v.showGun);
		ImGui::BeginDisabled(!v.showGun);
		slider("Forward", v.gun[0], -20, 20, "%.2f");
		slider("Right", v.gun[1], -20, 20, "%.2f");
		slider("Up", v.gun[2], -20, 20, "%.2f");
		ImGui::EndDisabled();
		Section("Film color");
		changed |= ImGui::Checkbox("Enable film", &v.film);
		ImGui::SameLine(column);
		ImGui::TextDisabled("Shadows / Mids / Highlights");
		ImGui::BeginDisabled(!v.film);
		slider("Brightness", v.brightness, -1, 1, "%.2f");
		Label("Contrast");
		changed |= ImGui::SliderFloat3("##contrast", v.contrast, 0, 2, "%.2f", clamp);
		Label("Saturation");
		changed |= ImGui::SliderFloat3("##saturation", v.saturation, 0, 2, "%.2f", clamp);
		ImGui::EndDisabled();
		Section("Atmosphere and lens");
		const char* modes[] = { "Recorded", "Off", "Manual" };
		Label("Fog");
		changed |= Choices("fog", modes, v.fog);
		ImGui::BeginDisabled(v.fog != 2);
		slider("Fog density", v.fogDensity, .01f, 20, "%.2fx", true);
		ImGui::EndDisabled();
		Label("Depth of field");
		int lens = v.dof ? 3 - v.dof : 0; // Lens and fog use opposite off/manual values.
		changed |= Choices("lens", modes, lens);
		v.dof = lens ? 3 - lens : 0;
		ImGui::BeginDisabled(v.dof != 1);
		slider("Focus distance", v.focus, 2, 10000, "%.1f in", true);
		slider("Focal length", v.focalLength, 8, 200, "%.1f mm");
		slider("Aperture", v.fStop, .5f, 32, "f/%.1f", true);
		ImGui::EndDisabled();
		Section("Lighting");
		changed |= ImGui::Checkbox("Override sun", &v.sun);
		ImGui::BeginDisabled(!v.sun);
		slider("Sun yaw", v.sunYaw, -180, 180, "%.1f deg");
		slider("Sun pitch", v.sunPitch, -90, 90, "%.1f deg");
		slider("Sun exposure", v.sunExposure, -8, 4, "%+.2f stops");
		Label("Sun tint");
		changed |= ImGui::ColorEdit3("##sunTint", v.sunTint);
		ImGui::EndDisabled();
		if (changed)
			SetVisuals(v);
	}

	void SelectPoint(const CameraPoint& point, const Playback& live)
	{
		g_selectedPointId = point.id;
		g_pointEditor = point;
		g_previewSeconds = point.timeSeconds;
		if (!live.ready)
			return;
		const int ms = int(std::min(std::round(double(point.timeSeconds) * 1000), double(live.durationMs)));
		if (Seek(ms, true, &point))
		{
			g_seekMs = ms;
			sprintf_s(g_cameraStatus, "Selected keyframe at %.3f s.", point.timeSeconds);
		}
		else
			strcpy_s(g_cameraStatus, "Could not seek to this point. Wait for the current seek to finish.");
	}

	bool CapturePose(const CameraPoint& pose)
	{
		if (!ValidCameraPoint(pose))
		{
			strcpy_s(g_cameraStatus, "No live pose available; switch to standard Theater free camera.");
			return false;
		}
		const int transition = g_pointEditor.transitionToNext;
		g_pointEditor = pose;
		g_pointEditor.transitionToNext = transition;
		g_previewSeconds = pose.timeSeconds;
		strcpy_s(g_cameraStatus, "Captured position, angles and demo time.");
		if (logFile)
		{
			fprintf(logFile, "[demo] captured Theater free-camera pose: position=(%.3f, %.3f, %.3f) angles=(%.3f, %.3f, %.3f) fov=%.3f time=%.3f\n",
				pose.position[0], pose.position[1], pose.position[2],
				pose.angles[0], pose.angles[1], pose.angles[2], pose.fov, pose.timeSeconds);
			fflush(logFile);
		}
		return true;
	}

	void AddPoint()
	{
		if (!ValidCameraPoint(g_pointEditor))
			strcpy_s(g_cameraStatus, "Invalid point: finite coordinates, time >= 0, FOV 0..180 required.");
		else if (std::any_of(g_points, g_points + g_pointCount,
			[](const CameraPoint& p) { return p.timeSeconds == g_pointEditor.timeSeconds; }))
			strcpy_s(g_cameraStatus, "A point already starts at that time.");
		else if (g_pointCount == IM_ARRAYSIZE(g_points))
			strcpy_s(g_cameraStatus, "The 128-point limit has been reached.");
		else
		{
			g_pointEditor.id = g_nextPointId++;
			g_selectedPointId = g_pointEditor.id;
			g_points[g_pointCount++] = g_pointEditor;
			std::sort(g_points, g_points + g_pointCount, Earlier);
			g_revealPoint = true;
			Release();
			sprintf_s(g_cameraStatus, "Added keyframe at %.3f s.", g_pointEditor.timeSeconds);
		}
	}

	void DrawDollycamTab(const Playback& live)
	{
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float half = floorf((ImGui::GetContentRegionAvail().x - spacing) / 2);
		Section("Dollycam");
		ImGui::BeginDisabled(!live.freeCamera || live.driving || live.targetMs >= 0);
		if (ImGui::Button("Capture pose", ImVec2(half, 0)))
			CapturePose(live.sample);
		ImGui::SetItemTooltip("E captures the current pose and adds a keyframe.");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!live.freeCamera || !g_pointCount || live.targetMs >= 0);
		if (ImGui::Button(live.driving ? "Stop path" : "Play path", ImVec2(-FLT_MIN, 0)))
		{
			if (live.driving)
				Release();
			else if (!Drive(g_points, g_pointCount))
				strcpy_s(g_cameraStatus, "Cannot play this path. Check the free camera and keyframes.");
		}
		ImGui::EndDisabled();
		Label("Path (.cwcam)");
		ImGui::InputText("##pathName", g_cameraPathName, sizeof(g_cameraPathName),
			ImGuiInputTextFlags_AutoSelectAll);
		if (ImGui::Button("Save new path", ImVec2(half, 0)))
			SaveCameraPath();
		ImGui::SetItemTooltip("Save in demos without overwriting an existing file.");
		ImGui::SameLine();
		if (ImGui::Button("Load path", ImVec2(-FLT_MIN, 0)))
			LoadCameraPath();
		Section("Keyframes");
		ImGui::BeginChild("camera_points", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 5
			+ ImGui::GetStyle().WindowPadding.y * 2), ImGuiChildFlags_Border);
		if (!g_pointCount)
			ImGui::TextDisabled("No keyframes yet");
		for (int i = 0; i < g_pointCount; ++i)
		{
			const CameraPoint& point = g_points[i];
			char label[96] = {};
			sprintf_s(label, "%02d     %07.3f s     %s##%d", i + 1, point.timeSeconds,
				kTransitions[point.transitionToNext], point.id);
			if (ImGui::Selectable(label, g_selectedPointId == point.id) && live.targetMs < 0)
				SelectPoint(point, live);
			if (g_revealPoint && point.id == g_selectedPointId)
				ImGui::SetScrollHereY();
		}
		g_revealPoint = false;
		ImGui::EndChild();
		Label("Time (s)");
		ImGui::InputFloat("##seconds", &g_pointEditor.timeSeconds, 0.1f, 1.0f, "%.3f");
		Label("Position X / Y / Z");
		ImGui::InputFloat3("##position", g_pointEditor.position, "%.3f");
		Label("Pitch / yaw / roll");
		ImGui::InputFloat3("##angles", g_pointEditor.angles, "%.3f");
		Label("FOV");
		ImGui::InputFloat("##pointFov", &g_pointEditor.fov, 0.5f, 5.0f, "%.2f");
		Label("Transition");
		ImGui::Combo("##transition", &g_pointEditor.transitionToNext,
			kTransitions, IM_ARRAYSIZE(kTransitions));

		const float third = floorf((ImGui::GetContentRegionAvail().x - spacing * 2) / 3);
		if (ImGui::Button("Add point", ImVec2(third, 0)))
			AddPoint();
		ImGui::SameLine();
		ImGui::BeginDisabled(g_selectedPointId == 0);
		if (ImGui::Button("Update", ImVec2(third, 0)))
		{
			if (!ValidCameraPoint(g_pointEditor))
				strcpy_s(g_cameraStatus, "Invalid point: finite coordinates, time >= 0, FOV 0..180 required.");
			else if (std::any_of(g_points, g_points + g_pointCount,
				[](const CameraPoint& p) { return p.id != g_selectedPointId
					&& p.timeSeconds == g_pointEditor.timeSeconds; }))
				strcpy_s(g_cameraStatus, "A different point already starts at that time.");
			else
			{
				for (int i = 0; i < g_pointCount; ++i)
					if (g_points[i].id == g_selectedPointId)
					{
						g_pointEditor.id = g_selectedPointId;
						g_points[i] = g_pointEditor;
						std::sort(g_points, g_points + g_pointCount, Earlier);
						Release();
						strcpy_s(g_cameraStatus, "Point updated.");
						break;
					}
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Delete", ImVec2(-FLT_MIN, 0)))
		{
			for (int i = 0; i < g_pointCount; ++i)
				if (g_points[i].id == g_selectedPointId)
				{
					memmove(g_points + i, g_points + i + 1,
						(g_pointCount - i - 1) * sizeof(g_points[0]));
					--g_pointCount;
					Release();
					g_selectedPointId = 0;
					strcpy_s(g_cameraStatus, "Point deleted.");
					break;
				}
		}
		ImGui::EndDisabled();
		ImGui::TextWrapped("%s", g_cameraStatus);
		Section("Path preview");
		Label("Preview at (s)");
		ImGui::BeginDisabled(live.driving);
		ImGui::InputFloat("##preview", &g_previewSeconds, 0.1f, 1.0f, "%.3f");
		ImGui::EndDisabled();
		if (!_finite(g_previewSeconds) || g_previewSeconds < 0)
			g_previewSeconds = 0;
		if (g_pointCount)
		{
			CameraPoint preview = SampleCamera(g_points, g_pointCount, live.driving ? live.elapsedMs * .001f : g_previewSeconds);
			ImGui::TextWrapped("Position: %.2f / %.2f / %.2f", preview.position[0],
				preview.position[1], preview.position[2]);
			ImGui::TextWrapped("Pitch / yaw / roll: %.2f / %.2f / %.2f",
				preview.angles[0], preview.angles[1], preview.angles[2]);
			ImGui::Text("FOV: %.2f", preview.fov);
		}
	}

	void DrawMenu()
	{
		if (!ImGui::BeginMainMenuBar())
			return;
		if (ImGui::BeginMenu("File"))
		{
			if (ImGui::MenuItem("Refresh recordings"))
			{
				DemoPanel_Refresh();
				g_tab = Demos;
			}
			if (ImGui::MenuItem("Camera paths"))
				g_tab = Camera;
			ImGui::Separator();
			if (ImGui::MenuItem("Hide editor", "Insert"))
				DemoOverlay_SetVisible(false);
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("View"))
		{
			for (int i = 0; i < IM_ARRAYSIZE(kTabs); ++i)
				if (ImGui::MenuItem(kTabs[i], nullptr, g_tab == i))
					g_tab = Tab(i);
			ImGui::Separator();
			if (ImGui::MenuItem("Reset layout"))
				g_split = kDefaultSplit;
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Controls"))
		{
			ImGui::TextUnformatted("Insert     Toggle editor / full game view");
			ImGui::TextUnformatted("Drag the preview's right edge to resize it.");
			ImGui::TextUnformatted("Space     Pause / resume");
			ImGui::TextUnformatted("Q             Cycle camera");
			ImGui::TextUnformatted("WASD    Fly in free camera, including in the editor");
			ImGui::TextUnformatted("Hold right-click on the game image to look around.");
			ImGui::TextUnformatted("Release to show the cursor and use the editor.");
			ImGui::TextUnformatted("E             Capture and add a free-camera keyframe");
			ImGui::TextUnformatted("Alt + wheel       Roll free camera");
			ImGui::TextUnformatted("Shift + wheel    Up to zoom in, down to zoom out");
			ImGui::TextUnformatted("Release the timeline to seek and pause.");
			ImGui::TextUnformatted("Click a keyframe to jump to its time and pose.");
			ImGui::TextUnformatted("Ctrl + click a slider to enter a value.");
			ImGui::EndMenu();
		}
		const char* brand = "Cold War Theater";
		ImGui::PushFont(g_bold);
		const float x = ImGui::GetWindowWidth() - ImGui::CalcTextSize(brand).x - ImGui::GetStyle().WindowPadding.x;
		ImGui::PopFont();
		const char* hint = "Insert: full screen";
		const float hintX = x - ImGui::CalcTextSize(hint).x - 1.5f * ImGui::GetFontSize();
		if (hintX > ImGui::GetCursorPosX())
		{
			ImGui::SetCursorPosX(hintX);
			ImGui::TextDisabled("%s", hint);
		}
		ImGui::SetCursorPosX(x);
		ImGui::PushFont(g_bold);
		ImGui::TextUnformatted(brand);
		ImGui::PopFont();
		ImGui::EndMainMenuBar();
	}

	void BeginPane(const char* name, float x, float y, float width, float height, ImGuiWindowFlags flags)
	{
		ImGui::SetNextWindowPos(ImVec2(x, y));
		ImGui::SetNextWindowSize(ImVec2(width, height));
		ImGui::Begin(name, nullptr, flags | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
	}

	void DrawInspector(const Playback& s, float x, float y, float width, float height, float bar)
	{
		const float gap = floorf(bar / 9);
		const float buttonWidth = (width - 5 * gap) / 4;
		BeginPane("##tabs", x, y, width, bar, ImGuiWindowFlags_NoScrollbar);
		const char* icons[] = { "\xee\xa2\xa5", "\xee\x9c\x94", "\xee\xa7\xa9", "\xee\x9f\x88" };
		for (int i = 0; i < IM_ARRAYSIZE(kTabs); ++i)
		{
			char label[32];
			const bool compact = buttonWidth < ImGui::GetFontSize() * 5.3f;
			if (g_icons && !compact)
				sprintf_s(label, "%s  %s", icons[i], kTabs[i]);
			else
				strcpy_s(label, kTabs[i]);
			const bool active = g_tab == i;
			ImGui::SetCursorPos(ImVec2(gap + i * (buttonWidth + gap), gap));
			ImGui::PushStyleColor(ImGuiCol_Button, active ? kSurface : ImGui::GetColorU32(ImGuiCol_Button));
			if (ImGui::Button(label, ImVec2(buttonWidth, bar - 2 * gap)))
				g_tab = Tab(i);
			ImGui::PopStyleColor();
			if (active)
			{
				ImVec2 end = ImGui::GetItemRectMax();
				ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(ImGui::GetItemRectMin().x, end.y - 2), end, kAccent);
			}
		}
		ImGui::GetWindowDrawList()->AddLine(ImVec2(x, y + bar - 1), ImVec2(x + width, y + bar - 1), kRule);
		ImGui::End();

		// Separate windows keep each tool's own scroll position. Only the tool
		// body scrolls; the tab strip, camera selector and transport stay put.
		BeginPane(kTabs[g_tab], x, y + bar, width, height - bar, 0);
		switch (g_tab)
		{
		case Demos: DrawDemosTab(s); break;
		case Camera: DrawDollycamTab(s); break;
		case Look: DrawVisualsTab(s); break;
		case Record: DrawRecordTab(); break;
		}
		ImGui::End();
	}

	void DrawPreviewBar(const Playback& s, float top, float width, float height, float bar, bool available)
	{
		// The resize handle is flush with the edge, outside normal item padding.
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
		BeginPane("##preview", 0, top, width, height, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
		ImGui::PopStyleVar();
		const auto& style = ImGui::GetStyle();
		auto* draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(ImVec2(0, top), ImVec2(width, top + bar), kSurface);
		ImGui::SetCursorPos(ImVec2(style.WindowPadding.x, floorf((bar - ImGui::GetFrameHeight()) * .5f)));
		ImGui::BeginDisabled(!s.ready || s.targetMs >= 0);
		if (ImGui::Button("Cycle camera"))
			QueueConsoleCommand("demo_switchcamera");
		ImGui::SetItemTooltip("Cycle camera (Q)");
		ImGui::EndDisabled();
		ImGui::SameLine(0, style.WindowPadding.x);
		ImGui::TextDisabled("%s", !available ? "Preview unavailable" : !s.ready ? "Game preview"
			: s.driving ? "Dollycam" : s.freeCamera ? "Free camera" : "Theater camera");
		if (s.ready && s.fov > 0 && width > ImGui::GetFontSize() * 35)
		{
			ImGui::SameLine(0, style.WindowPadding.x);
			ImGui::TextDisabled("FOV %.1f", s.fov);
		}
		if (s.freeCamera && width > ImGui::GetFontSize() * 45)
		{
			ImGui::SameLine(0, style.WindowPadding.x);
			ImGui::TextDisabled("Pitch %.1f    Roll %.1f", s.sample.angles[0], s.sample.angles[2]);
		}
		const char* file = s.ready ? g_playingFilename : g_selected >= 0 ? g_demos[g_selected].filename : "";
		const float right = width - style.WindowPadding.x;
		const float start = std::max(ImGui::GetItemRectMax().x + style.WindowPadding.x, right - ImGui::CalcTextSize(file).x);
		if (file[0] && start < right)
		{
			ImGui::SameLine(start);
			ImGui::TextUnformatted(file);
			ImGui::SetItemTooltip("%s", file);
		}

		ImGui::SetCursorPos(ImVec2(width - kResizeWidth, 0));
		ImGui::InvisibleButton("##resize", ImVec2(kResizeWidth, height));
		const bool resize = ImGui::IsItemHovered() || ImGui::IsItemActive();
		if (resize)
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
		if (ImGui::IsItemActive())
			g_split = ImGui::GetMousePos().x / ImGui::GetIO().DisplaySize.x;
		draw->AddLine(ImVec2(width - 1, top), ImVec2(width - 1, top + height), resize ? kAccent : kRule, resize ? 3.f : 1.f);
		ImGui::End();
	}

	void Timecode(char (&text)[32], int ms)
	{
		sprintf_s(text, "%02d:%02d.%03d", ms / 60000, ms / 1000 % 60, ms % 1000);
	}

	// One scale for the playhead, ruler, and camera markers. Rewinding can
	// restore a snapshot, so commit only one seek when the drag finishes.
	void DrawTracks(const Playback& s, float left, float right, float top, float bottom, float row)
	{
		const float width = right - left;
		const float font = ImGui::GetFontSize();
		const float rail = bottom - row;
		const bool enabled = s.ready && s.durationMs > 0 && s.targetMs < 0;
		auto* draw = ImGui::GetWindowDrawList();
		const auto mouse = ImGui::GetMousePos();
		ImGui::SetCursorScreenPos(ImVec2(left, top));
		ImGui::BeginDisabled(!enabled);
		ImGui::InvisibleButton("##scrub", ImVec2(width, rail - top));
		if (enabled && (ImGui::IsItemHovered() || ImGui::IsItemActive()))
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			const int ms = int(std::round(std::clamp(double(mouse.x - left) / width, 0., 1.) * s.durationMs));
			char hover[32];
			Timecode(hover, ms);
			ImGui::SetTooltip("%s", hover);
			if (ImGui::IsItemActive())
				g_scrubMs = ms;
		}
		if (!ImGui::IsItemActive())
		{
			if (enabled && g_scrubMs >= 0 && ImGui::IsItemDeactivated())
			{
				g_seekMs = g_scrubMs;
				Seek(g_seekMs, true);
			}
			g_scrubMs = -1;
		}
		ImGui::EndDisabled();
		const int ms = g_scrubMs >= 0 ? g_scrubMs : s.targetMs >= 0 ? s.targetMs : s.elapsedMs;
		const float head = left + width * (float(ms) / std::max(1, s.durationMs));
		draw->AddRectFilled(ImVec2(left, top), ImVec2(right, top + row), IM_COL32(7, 8, 10, 255));
		draw->AddRectFilled(ImVec2(left, top), ImVec2(head, top + row), IM_COL32(40, 45, 54, 255));
		draw->AddRectFilled(ImVec2(left, rail), ImVec2(right, bottom), IM_COL32(28, 29, 33, 255));
		if (!s.ready || s.durationMs <= 0)
		{
			draw->AddText(ImVec2(left + 8, top + (row - font) / 2), ImGui::GetColorU32(ImGuiCol_TextDisabled),
				"Play a local recording to use the timeline.");
			return;
		}
		const double duration = s.durationMs * .001;
		const double minStep = duration * (font * 4.5f) / width;
		double step = 1;
		while (step * 5 < minStep) step *= 10;
		if (step < minStep) step *= step * 2 < minStep ? 5 : 2;
		for (double t = 0; t < duration; t += step)
		{
			const float x = roundf(left + float(t / duration) * width);
			draw->AddLine(ImVec2(x, top), ImVec2(x, top + row), kRule);
			draw->AddLine(ImVec2(x, rail), ImVec2(x, bottom), kRule);
			char stamp[24];
			sprintf_s(stamp, "%02d:%02d", int(t) / 60, int(t) % 60);
			if (x + ImGui::CalcTextSize(stamp).x < right)
				draw->AddText(ImVec2(x, (top + row + rail - font) / 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), stamp);
		}
		draw->AddRectFilled(ImVec2(head - 2, top), ImVec2(head + 2, top + row), kAccent);
		draw->AddLine(ImVec2(head, top + row), ImVec2(head, bottom), kAccent, 1.5f);

		ImGui::SetCursorScreenPos(ImVec2(left - row / 2, rail));
		ImGui::InvisibleButton("##keyframes", ImVec2(width + row, row));
		const float center = rail + row / 2, radius = font * .4f;
		int closest = -1;
		float distance = radius * 1.5f;
		for (int i = 0; i < g_pointCount; ++i)
		{
			const auto& p = g_points[i];
			if (p.timeSeconds > duration) break;
			const float x = left + width * float(p.timeSeconds / duration);
			if (fabsf(mouse.x - x) < distance)
			{
				distance = fabsf(mouse.x - x);
				closest = i;
			}
			draw->AddQuadFilled(ImVec2(x, center - radius), ImVec2(x + radius, center),
				ImVec2(x, center + radius), ImVec2(x - radius, center),
				p.id == g_selectedPointId ? kAccent : IM_COL32(228, 230, 235, 255));
		}
		if (closest >= 0 && ImGui::IsItemHovered())
		{
			const auto& point = g_points[closest];
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			ImGui::SetTooltip("Point %d   %.3f s   %s", closest + 1, point.timeSeconds, kTransitions[point.transitionToNext]);
			if (enabled && ImGui::IsItemClicked())
			{
				SelectPoint(point, s);
				g_revealPoint = true;
				g_tab = Camera;
			}
		}
	}

	void DrawTransport(const Playback& s, float y, float width, float height)
	{
		BeginPane("##transport", 0, y, width, height, ImGuiWindowFlags_NoDecoration);
		const float font = ImGui::GetFontSize();
		const float pad = ImGui::GetStyle().WindowPadding.x;
		const float row = floorf(1.9f * font);
		const float inset = floorf((height - row * 2 - font) / 4);
		const float left = std::max(14.f * font, floorf(width * .16f));
		const float right = width - pad - font * 11;
		const float bottom = height - inset;
		ImGui::GetWindowDrawList()->AddLine(ImVec2(0, y), ImVec2(width, y), kRule);
		ImGui::SetCursorPosY(inset);
		ImGui::BeginDisabled(!s.ready || s.targetMs >= 0);
		if (ImGui::Button(g_icons ? "\xee\xa2\x92" : "|<", ImVec2(row, row)))
			Seek(0);
		ImGui::SetItemTooltip("Restart replay");
		ImGui::SameLine();
		if (ImGui::Button("-5 s", ImVec2(row * 1.5f, row)))
			Seek(std::max(0, s.elapsedMs - 5000));
		ImGui::SameLine();
		const bool play = s.paused || s.complete || !s.ready;
		ImGui::PushStyleColor(ImGuiCol_Button, kSelected);
		if (ImGui::Button(g_icons ? (play ? "\xee\x9d\xa8" : "\xee\x9d\xa9") : (play ? ">" : "||"), ImVec2(row * 1.3f, row)))
		{
			if (s.complete) Seek(0);
			else QueueConsoleCommand("demo_pause");
		}
		ImGui::PopStyleColor();
		ImGui::SetItemTooltip("%s (Space)", s.complete ? "Restart replay" : play ? "Resume" : "Pause");
		ImGui::SameLine();
		if (ImGui::Button("+5 s", ImVec2(row * 1.5f, row)))
			Seek(s.elapsedMs + std::min(5000, s.durationMs - s.elapsedMs));
		ImGui::EndDisabled();
		ImGui::SetCursorPos(ImVec2(pad, bottom - row));
		char path[48];
		sprintf_s(path, "Camera path    %d", g_pointCount);
		if (ImGui::Button(path, ImVec2(10.f * font, row)))
			g_tab = Camera;
		if (right > left + font * 3)
		{
			DrawTracks(s, left, right, y + inset, y + bottom, row);
			char now[32], total[32];
			Timecode(now, s.elapsedMs);
			Timecode(total, s.durationMs);
			const float column = right + font;
			ImGui::SetCursorPos(ImVec2(column, inset));
			ImGui::PushFont(g_bold);
			ImGui::Text("%s / %s", now, total);
			ImGui::PopFont();
			ImGui::SetCursorPosX(column);
			ImGui::TextDisabled("%s", !s.ready ? "No demo" : s.targetMs >= 0 ? "Seeking"
				: s.seekFailed ? "Seek failed" : s.complete ? "End" : s.paused ? "Paused" : "Playing");
			ImGui::SetCursorPos(ImVec2(column, bottom - row + (row - ImGui::GetFrameHeight()) / 2));
			ImGui::BeginDisabled(!s.ready || s.targetMs >= 0);
			ImGui::SetNextItemWidth(font * 5);
			ImGui::InputInt("##targetMs", &g_seekMs, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
			const bool enter = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
			ImGui::SetItemTooltip("Absolute time in milliseconds");
			g_seekMs = std::clamp(g_seekMs, 0, s.durationMs);
			ImGui::SameLine();
			if (ImGui::Button("Seek (ms)", ImVec2(-FLT_MIN, 0)) || enter)
				Seek(g_seekMs, true);
			ImGui::EndDisabled();
		}
		ImGui::End();
	}
}

void DemoPanel_RequestKeyframe()
{
	const auto live = GetPlayback();
	if (!live.freeCamera || live.driving || live.targetMs >= 0
		|| InterlockedCompareExchange(&g_poseReady, -1, 0) != 0)
		return;
	g_pendingPose = live.sample;
	InterlockedExchange(&g_poseReady, 1);
}

void DemoPanel_ApplyKeyframeRequest()
{
	if (InterlockedCompareExchange(&g_poseReady, -1, 1) != 1)
		return;
	const CameraPoint point = g_pendingPose;
	InterlockedExchange(&g_poseReady, 0);
	if (CapturePose(point))
		AddPoint();
}

DemoPreview DemoPanel_Draw(bool previewAvailable)
{
	if (InterlockedExchange(&g_commandFailed, 0))
	{
		strcpy_s(g_status, "Theater request failed. Start a recording from its local lobby.");
		g_tab = Demos;
	}
	const ImVec2 display = ImGui::GetIO().DisplaySize;
	if (display.x <= 0 || display.y <= 0)
		return {};
	const Playback s = GetPlayback();
	DrawMenu();
	const float menu = ImGui::GetFrameHeight();
	const float bar = floorf(menu * 2.3f);
	const float transport = floorf(std::max(display.y * .145f, ImGui::GetFontSize() * 6.5f));
	const float height = std::max(bar + 1, display.y - menu - transport);
	const float minTools = std::min(display.x * .58f, ImGui::GetFontSize() * 22);
	const float split = floorf(std::clamp(display.x * g_split, display.x * .4f, display.x - minTools));
	DrawPreviewBar(s, menu, split, height, bar, previewAvailable);
	DrawInspector(s, split, menu, display.x - split, height, bar);
	DrawTransport(s, menu + height, display.x, transport);

	// Center an aspect-fit image below the toolbar. Neither the controls nor
	// the letterbox margins take pixels away from the original field of view.
	const float scale = std::min((split - 1) / display.x, (height - bar) / display.y);
	const float w = roundf(display.x * scale), h = roundf(display.y * scale);
	const float x = floorf((split - 1 - w) / 2);
	return { x, menu + bar + floorf((height - bar - h) / 2), w, h, std::min(x + w, split - kResizeWidth) };
}

void DemoPanel_DispatchCommand(bool allowed)
{
	if (InterlockedCompareExchange(&g_commandBusy, 2, 1) == 1)
	{
		if (!allowed || !Demo_QueueLocalPlayback(g_pendingCommand))
			InterlockedExchange(&g_commandFailed, 1);
		InterlockedExchange(&g_commandBusy, 0);
	}
}

