#pragma once

// Theater/Demo offline support hooks.
// Installs local recording/playback hooks once Arxan startup handling is complete.
void InitializeDemoMode();

// Local, allow-listed console events. No keyboard input is generated.
bool Demo_QueueLocalPlayback(const char* command);

// Controlled from the in-game ImGui demo panel. Auto-record defaults to on so
// the previously verified recording behavior is unchanged.
bool Demo_AutoRecordEnabled();
void Demo_SetAutoRecord(bool enabled);
bool Demo_NextMatchArmed();
void Demo_ArmNextMatch();

// Monotonic counters for diagnosing recording gates without calling additional
// game functions or modifying the engine's session/cheat dvars.
long Demo_EnabledChecks();
long Demo_RecordOpens();
long Demo_StreamWrites();

// Read-only snapshot of the engine state used by its recording tick. -1 means
// unavailable; this does not change demo state or any protected dvar.
struct DemoRecordGateDiagnostics
{
	int demoState;
	int serverTickFlag;
	int startupAllowed;
	int startupCompleted;
	int startupDeferred;
};
DemoRecordGateDiagnostics Demo_ReadRecordGateDiagnostics();

// Counts calls into the already-installed Demo_IsEnabled hook from three
// statically identified engine functions. No new engine hook is installed.
struct DemoRecordCallsiteCounters
{
	long startup;
	long framePrecheck;
	long callback;
};
DemoRecordCallsiteCounters Demo_ReadRecordCallsiteCounters();
