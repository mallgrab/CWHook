#pragma once

// The workspace leaves this rectangle clear for the live game frame.
struct DemoPreview
{
	float x, y, width, height;
	float lookRight; // Client-space right edge excluding the resize handle.
};

// Called only on the DX12 Present thread. Register fonts before atlas upload.
void DemoPanel_Initialize(float width, float height);
void DemoPanel_Refresh();
DemoPreview DemoPanel_Draw(bool previewAvailable);
// Snapshot on key-down; only the Present thread may edit the path.
void DemoPanel_RequestKeyframe();
void DemoPanel_ApplyKeyframeRequest();

// Called by the game's window thread after the panel publishes a request.
void DemoPanel_DispatchCommand(bool allowed);
