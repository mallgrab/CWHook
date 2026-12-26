#pragma once

// Hooks DXGI Present/ResizeBuffers and the D3D12 direct command queue to draw
// ImGui inside the game's existing DX12 swap chain.
void InitializeDemoOverlay();

// Called from the ImGui panel when submitting playback input.
void DemoOverlay_SetVisible(bool visible);
// The HUD renderer uses this to avoid drawing two sets of playback controls.
bool DemoOverlay_IsVisible();
struct DemoCameraInput
{
	float mouseX, mouseY; // Relative mouse counts, or cursor delta for legacy input.
	float forward, right; // Held directions in camera space.
};
bool DemoOverlay_CameraMotion(DemoCameraInput& input);

bool DemoOverlay_PostCommand();

// Diagnostic counters: a successful private-desktop startup test does not
// establish that the game actually attempted to recenter or re-clip the mouse.
long DemoOverlay_SuppressedMouseMoves();
long DemoOverlay_SuppressedMouseClips();
