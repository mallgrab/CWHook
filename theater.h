#pragma once

#include "camera_path.h"
#include <stdint.h>

namespace theater
{
	enum class Hud { Full, Hidden, Killfeed, Points };
	struct Visuals
	{
		Hud hud = Hud::Full;
		bool showGun = true;
		bool overrideFov = false;
		float fov = 80;
		float gun[3] = {};
		bool film = false;
		float brightness = 0;
		float contrast[3] = { 1, 1, 1 };
		float saturation[3] = { 1, 1, 1 };
		int dof = 0; // 0: recorded lens, 1: manual, 2: off
		float focus = 180, focalLength = 50, fStop = 2.8f;
		int fog = 0; // recorded, off, manual
		float fogDensity = 2;
		bool sun = false;
		float sunYaw = 90, sunPitch = 40, sunExposure = 0;
		float sunTint[3] = { 1, 1, 1 };
	};

	struct Playback
	{
		bool ready, paused, complete, freeCamera, driving, seekFailed;
		int elapsedMs, durationMs, cameraMode;
		int targetMs = -1;
		float fov;
		CameraPoint sample; // Free camera or path pose, sampled at elapsedMs.
	};

	void Initialize(uintptr_t base);
	void FileLoaded();
	Playback GetPlayback();
	Visuals GetVisuals();
	void SetVisuals(const Visuals& settings);
	bool Drive(const CameraPoint* points, int count);
	void Release();
	bool Seek(int elapsedMs, bool pauseOnArrival = false, const CameraPoint* point = nullptr);
	bool AdjustCamera(float rollDegrees, float fovDegrees);
}
