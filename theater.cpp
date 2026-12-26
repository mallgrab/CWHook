#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include "libs/minhook/include/MinHook.h"
#include "demo_mode.h"
#include "demo_overlay.h"
#include "theater.h"

extern FILE* logFile;

namespace theater
{
	namespace
	{
		// Local client zero, Cold War build used by demo_mode.cpp. The timeline
		// subtracts summary.startTime from cg->time, not from the wall clock.
		constexpr uintptr_t State = 0x117b5f80, Context = 0x117b5f98;
		constexpr uintptr_t Summary = 0x11814f20, SessionMode = 0x18a5c7f8;
		constexpr uintptr_t ClientTime = 0x5bcf30, View = 0x26e58;
		constexpr uintptr_t CameraMode = 0xac0370, FreeMode = 0xac0374, FreePose = 0x103291c;
		constexpr uintptr_t Completed = 0x881940, JumpCount = 0x8817b8;
		constexpr uintptr_t Keyframes = 0x87cd70, KeyStride = 0x4c;
		using FrameFn = void(__fastcall*)(unsigned char*);
		using BuildViewFn = uintptr_t(__fastcall*)(uintptr_t);
		using PlacementFn = void(__fastcall*)(uintptr_t, void*, void*, void*, float*, float*);
		using ModelHiddenFn = bool(__fastcall*)(uintptr_t, float*);
		using DrawWeaponHudFn = bool(__fastcall*)(uintptr_t, const void*);
		using RootFn = void(__fastcall*)(int, void*, uintptr_t, void*);
		using JumpFn = void(__fastcall*)(int);
		using CopyLightFn = float*(__fastcall*)(float*, const float*);
		using AtmosphereFn = void(__fastcall*)(uintptr_t, uintptr_t);
		using AnglesToAxisFn = void(__fastcall*)(const float*, float*);
		using SpeedFn = void(__fastcall*)(float);
		using IsPausedFn = bool(__fastcall*)();
		using ShutdownFn = void(__fastcall*)();
		FrameFn originalFrame;
		BuildViewFn originalSceneView;
		BuildViewFn originalBuildView;
		PlacementFn originalPlacement;
		ModelHiddenFn originalHidden;
		DrawWeaponHudFn originalWeaponHud;
		RootFn originalRoot;
		JumpFn originalJump;
		CopyLightFn originalLight;
		AtmosphereFn originalAtmosphere;
		ShutdownFn originalShutdown;
		uintptr_t image;
		volatile LONG generation;
		bool trace;

		template<typename T> T get(uintptr_t address)
		{
			return *reinterpret_cast<const T*>(address);
		}

		struct ViewFrame
		{
			float tanX, tanY, scaledY, fov;
			float origin[3], axis[9];
		};
		static_assert(offsetof(ViewFrame, axis) == 0x40 - 0x24);

		// The panel publishes a path by value. Render callbacks never inspect
		// ImGui state or mutate the editor, including when the panel is closed.
		SRWLOCK lock = SRWLOCK_INIT;
		Playback playback;
		Visuals visuals;
		CameraPoint path[MaxPoints];
		int pathCount;
		float rollDelta;
		struct SeekRequest
		{
			int target = -1;
			bool pause;
			CameraPoint point;
		};
		SeekRequest pending;
		volatile LONG rewindMs = -1;
		struct Frame
		{
			uintptr_t cg, context;
			LONG generation;
			Playback state;
			Visuals options;
		};
		thread_local Frame frame;

		struct SeekState : SeekRequest
		{
			int jumps;
			int lastTime;
			int switchingFrom = -1;
			int switches;
			ULONGLONG deadline;
			bool waiting;
			bool fast;
			bool failed;
			bool reached;
		};
		SeekState seek; // game thread only

		bool LocalPlayback()
		{
			return generation && get<int>(image + State) == 2
				&& (get<unsigned>(image + SessionMode) & 0xf0) != 0x20;
		}

		// In the local lobby the normal shutdown can return early. In that
		// case the CRT destroys a dependency (d75ac2c) before its still-live
		// owner (d758ba0), causing a pure virtual call after closing the
		// recording. Finish the same native cleanup at the game's quit site,
		// while both objects are alive. It clears the owner's state itself.
		void __fastcall LocalShutdown()
		{
			originalShutdown();
			if (uintptr_t(_ReturnAddress()) != image + 0xcc55909
				|| (get<unsigned>(image + SessionMode) & 0xf0) == 0x20)
				return;
			const auto owner = image + 0x1a61a520;
			const auto state = get<unsigned>(owner + 0x38);
			if (state && state <= 6 && get<uintptr_t>(image + 0x1a981fe0))
			{
				if (logFile)
				{
					fprintf(logFile, "[theater] completing local shutdown (state %u)\n", state);
					fflush(logFile);
				}
				reinterpret_cast<void(__fastcall*)(uintptr_t)>(image + 0xcc1f370)(owner);
			}
		}

		void SetSpeed(float speed)
		{
			reinterpret_cast<SpeedFn>(image + 0x72ef040)(speed);
		}

		void __fastcall JumpToFrame(int index)
		{
			// The built-in command picks the start of the active player's
			// round. Local recordings can include an earlier pre-match intro.
			const int target = InterlockedExchange(&rewindMs, -1);
			if (target >= 0 && LocalPlayback())
			{
				const auto context = get<uintptr_t>(image + Context);
				const int start = get<int>(image + Summary);
				int best = -1;
				if (context)
				{
					for (int i = 0; i < 250; ++i)
					{
						const auto key = context + Keyframes + i * KeyStride;
						// Like Demo_GetNextKeyFrame, use snapshotTime for
						// validity. Unused and evicted entries are marked -1.
						const int at = get<int>(key + 12);
						if (at < 0)
							continue;
						if (at - start <= target && at > best)
						{
							best = at;
							index = i;
						}
					}
				}
				if (trace && logFile)
					fprintf(logFile, "[theater] jump frame=%d t=%d\n", index, best - start);
				if (best < 0)
					return;
			}
			originalJump(index);
		}

		void UpdateSeek(Playback& s, const SeekRequest& request, int jumps, CameraPoint& focus)
		{
			const ULONGLONG now = GetTickCount64();
			if (request.target >= 0)
			{
				seek = { request };
				seek.waiting = seek.target < s.elapsedMs;
				seek.lastTime = s.elapsedMs;
				seek.deadline = now + 5000;
				seek.jumps = jumps;
				if (seek.waiting)
				{
					InterlockedExchange(&rewindMs, seek.target);
					seek.failed = !originalJump || !Demo_QueueLocalPlayback("demo_jumptostart");
				}
				else if (s.paused && (seek.target > s.elapsedMs || !seek.pause))
					seek.failed = !Demo_QueueLocalPlayback("demo_pause");
				if (trace && logFile)
				{
					fprintf(logFile, "[theater] seek from=%d target=%d jumps=%d\n", s.elapsedMs, seek.target, jumps);
					fflush(logFile);
				}
			}
			s.seekFailed = seek.failed;
			if (seek.target < 0)
				return;
			if (seek.waiting && jumps != seek.jumps)
				seek.waiting = false;
			if (!seek.waiting && !seek.reached && seek.lastTime != s.elapsedMs)
			{
				seek.lastTime = s.elapsedMs;
				seek.deadline = now + 5000;
			}
			// A missing snapshot, rejected command or pause from native
			// controls must not leave the panel permanently in Seeking.
			if (seek.failed || now >= seek.deadline)
			{
				if (seek.fast)
					SetSpeed(1.f);
				InterlockedExchange(&rewindMs, -1);
				seek = {};
				seek.failed = s.seekFailed = true;
				return;
			}
			if (seek.waiting)
			{
				s.targetMs = seek.target;
				return;
			}
			const int remaining = seek.target - s.elapsedMs;
			if (!seek.reached && remaining > 250 && !s.complete && !s.paused && !seek.fast)
			{
				SetSpeed(std::min(4.0f, reinterpret_cast<float(__fastcall*)()>(image + 0x7217100)()));
				seek.fast = true;
			}
			if (seek.fast && (remaining <= 250 || s.complete || s.paused))
			{
				SetSpeed(1.0f);
				seek.fast = false;
			}
			if (!seek.reached && (remaining <= 0 || s.complete))
			{
				// demo_pause is a toggle. Send it exactly once, then wait for
				// the game to acknowledge it before re-enabling the controls.
				seek.reached = true;
				seek.deadline = now + 5000;
				if (seek.pause && !s.paused && !s.complete)
					seek.failed = !Demo_QueueLocalPlayback("demo_pause");
			}
			if (seek.reached && (!seek.pause || s.paused || s.complete))
			{
				// A snapshot can restore camera state. Switch only after the
				// jump, one native transition per observed mode change.
				if (seek.point.id && !s.freeCamera)
				{
					if (seek.switchingFrom != s.cameraMode)
					{
						seek.switchingFrom = s.cameraMode;
						seek.failed = ++seek.switches > 3 || !Demo_QueueLocalPlayback("demo_switchcamera");
					}
					s.targetMs = seek.target;
					return;
				}
				focus = seek.point;
				if (trace && logFile)
				{
					fprintf(logFile, "[theater] landed target=%d actual=%d jumps=%d paused=%d point=%d\n",
						seek.target, s.elapsedMs, jumps, s.paused, focus.id);
					fflush(logFile);
				}
				seek = {};
			}
			s.targetMs = seek.target;
		}

		// Free-camera pose and its movement velocity in the playback context.
		struct DemoFreeCameraPose
		{
			float position[3], angles[3], velocity[3];
		};
		struct FreeCamera
		{
			bool active;
			CameraPoint pose;
			LARGE_INTEGER lastFrame;
		};
		FreeCamera camera; // Owned by ClientFrame, never touched by the UI thread.

		void MoveCamera(CameraPoint& pose, DemoFreeCameraPose& native, const DemoCameraInput& input, LONGLONG ticks)
		{
			const auto axes = reinterpret_cast<AnglesToAxisFn>(image + 0x1a85c90);
			float distance[3] = {};
			if (input.forward || input.right)
			{
				// Fly along the rendered axes even beyond vertical. Use real
				// time so pause and replay speed don't affect the controls.
				LARGE_INTEGER frequency;
				QueryPerformanceFrequency(&frequency);
				const float dt = float(ticks) / float(frequency.QuadPart);
				const float length = sqrtf(input.forward * input.forward + input.right * input.right);
				const float step = 240.f * std::min(dt, .05f) / length;
				distance[0] = step * input.forward;
				distance[1] = -step * input.right; // Axis 1 points left.
				memset(native.velocity, 0, sizeof(native.velocity));
			}
			else
			{
				// Keep native flight from other bindings relative to the lens.
				if (!memcmp(native.position, pose.position, sizeof(pose.position)))
					return;
				float from[9];
				axes(native.angles, from);
				for (int axis = 0; axis < 3; ++axis)
					for (int i = 0; i < 3; ++i)
						distance[axis] += from[axis * 3 + i] * (native.position[i] - pose.position[i]);
			}
			float to[9];
			axes(pose.angles, to);
			for (int axis = 0; axis < 3; ++axis)
				for (int i = 0; i < 3; ++i)
					pose.position[i] += to[axis * 3 + i] * distance[axis];
		}

		void UpdateFreeCamera(Playback& s, uintptr_t context, const CameraPoint& focus,
			bool looking, const DemoCameraInput& input)
		{
			if (!s.freeCamera)
			{
				camera = {};
				rollDelta = 0;
				return;
			}
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			auto& native = *reinterpret_cast<DemoFreeCameraPose*>(context + FreePose);
			auto& pose = camera.pose;
			if (focus.id)
			{
				pose = focus;
				visuals.fov = focus.fov;
				visuals.overrideFov = true;
			}
			else if (!camera.active)
			{
				memcpy(pose.position, native.position, sizeof(pose.position));
				memcpy(pose.angles, native.angles, sizeof(pose.angles));
			}
			else if (looking && !pathCount && s.targetMs < 0 && frame.state.targetMs < 0)
			{
				// The native pose contains absolute, already clamped command
				// angles. Accumulate relative motion before that limit instead.
				// Match the measured 0.0967 degrees/pixel at the stock 105.6 FOV.
				const float sensitivity = .0967f * (visuals.overrideFov ? visuals.fov : s.fov) / 105.6f;
				pose.angles[0] += input.mouseY * sensitivity;
				pose.angles[1] -= input.mouseX * sensitivity;
				MoveCamera(pose, native, input, now.QuadPart - camera.lastFrame.QuadPart);
			}
			camera.active = true;
			camera.lastFrame = now;
			pose.angles[2] += rollDelta;
			rollDelta = 0;
			pose.fov = visuals.overrideFov ? visuals.fov : s.fov;
			pose.timeSeconds = s.elapsedMs * .001f;
			s.sample = pose;
			memcpy(native.position, pose.position, sizeof(native.position));
			if (focus.id || !looking || pathCount)
				memset(native.velocity, 0, sizeof(native.velocity));
			if (trace && logFile && (focus.id || !frame.state.freeCamera
				|| memcmp(pose.angles, frame.state.sample.angles, sizeof(pose.angles)) != 0
				|| pose.fov != frame.state.fov) && !pathCount)
			{
				fprintf(logFile, "[theater] free time=%d pos=%.3f,%.3f,%.3f angles=%.3f,%.3f,%.3f fov=%.3f\n",
					s.elapsedMs, pose.position[0], pose.position[1], pose.position[2],
					pose.angles[0], pose.angles[1], pose.angles[2], pose.fov);
				fflush(logFile);
			}
		}

		void __fastcall ClientFrame(unsigned char* client)
		{
			originalFrame(client);
			const uintptr_t context = LocalPlayback() ? get<uintptr_t>(image + Context) : 0;
			if (!context || !get<bool>(context + 0x30) || get<int>(context + 0x34) != 0)
			{
				frame = {};
				return;
			}
			const uintptr_t cg = reinterpret_cast<uintptr_t>(client);
			const int start = get<int>(image + Summary), end = get<int>(image + Summary + 4);
			const int time = get<int>(cg + ClientTime);
			if (start < 0 || end <= start || time < 0)
				return;

			Playback s = {};
			s.ready = true;
			s.durationMs = end - start;
			s.complete = get<bool>(context + Completed);
			s.elapsedMs = s.complete ? s.durationMs : std::clamp(time - start, 0, s.durationMs);
			s.paused = reinterpret_cast<IsPausedFn>(image + 0x7265880)();
			s.cameraMode = get<int>(context + CameraMode);
			s.freeCamera = s.cameraMode == 2 && get<int>(context + FreeMode) == 0;
			s.fov = atanf(get<float>(cg + View + 0x24)) * 114.591559f;
			if (frame.generation != generation || frame.context != context)
			{
				seek = {};
				camera = {};
			}

			AcquireSRWLockExclusive(&lock);
			const SeekRequest request = pending;
			pending = {};
			ReleaseSRWLockExclusive(&lock);
			const int jumps = get<int>(context + JumpCount);
			CameraPoint focus = {};
			UpdateSeek(s, request, jumps, focus);
			DemoCameraInput input = {};
			const bool looking = s.freeCamera && DemoOverlay_CameraMotion(input);

			AcquireSRWLockExclusive(&lock);
			if (!s.freeCamera && !seek.waiting)
				pathCount = 0;
			UpdateFreeCamera(s, context, focus, looking, input);
			if (pathCount && s.freeCamera)
			{
				s.sample = SampleCamera(path, pathCount, s.elapsedMs * 0.001f);
				s.driving = ValidCameraPoint(s.sample);
			}
			if (s.driving || visuals.overrideFov)
				s.fov = s.driving ? s.sample.fov : visuals.fov;
			const Visuals options = visuals;
			playback = s;
			// A new seek may have arrived during UpdateSeek.
			if (pending.target >= 0)
				playback.targetMs = pending.target;
			ReleaseSRWLockExclusive(&lock);
			if (trace && logFile && (!frame.state.ready || s.elapsedMs / 500 != frame.state.elapsedMs / 500
				|| s.paused != frame.state.paused || s.cameraMode != frame.state.cameraMode
				|| s.freeCamera != frame.state.freeCamera || s.targetMs != frame.state.targetMs
				|| s.driving != frame.state.driving || s.complete != frame.state.complete))
			{
				fprintf(logFile, "[theater] time=%d duration=%d paused=%d done=%d camera=%d/%d fov=%.2f drive=%d target=%d jumps=%d key=%d start=%d\n",
					s.elapsedMs, s.durationMs, s.paused, s.complete, get<int>(context + CameraMode),
					get<int>(context + FreeMode), s.fov, s.driving, s.targetMs, jumps,
					get<int>(context + 0x87cd7c), start);
				fflush(logFile);
			}
			frame = { cg, context, generation, s, options };
		}

		void SetProjection(ViewFrame& view, float fov)
		{
			if (!(view.tanX > 0 && view.tanY > 0 && fov > 0 && fov < 180))
				return;
			const float tangent = tanf(fov * 0.00872664626f);
			const float ratio = tangent / view.tanX;
			view.tanX = tangent;
			view.tanY *= ratio;
			view.scaledY *= ratio;
			view.fov = fov;
			*reinterpret_cast<float*>(frame.cg + View + 0xd0) = view.tanY;
		}

		void ApplyCamera(uintptr_t refdef)
		{
			if (!frame.state.ready || refdef != frame.cg + View || frame.generation != generation || !LocalPlayback()
				|| frame.context != get<uintptr_t>(image + Context))
				return;
			auto& view = *reinterpret_cast<ViewFrame*>(refdef + 0x24);
			if (!frame.state.freeCamera)
			{
				if (frame.options.overrideFov)
					SetProjection(view, frame.options.fov);
				return;
			}
			const auto& point = frame.state.sample;
			memcpy(view.origin, point.position, sizeof(view.origin));
			reinterpret_cast<AnglesToAxisFn>(image + 0x1a85c90)(point.angles, view.axis);
			if (frame.state.driving || frame.options.overrideFov)
				SetProjection(view, point.fov);
			if (!frame.state.driving)
				return;
			static int lastMs = -1;
			if (trace && logFile && lastMs != frame.state.elapsedMs / 500)
			{
				lastMs = frame.state.elapsedMs / 500;
				fprintf(logFile, "[theater] view=%d pos=%.2f,%.2f,%.2f angles=%.2f,%.2f,%.2f fov=%.2f up=%.3f,%.3f,%.3f\n",
					frame.state.elapsedMs, view.origin[0], view.origin[1], view.origin[2],
					point.angles[0], point.angles[1], point.angles[2], view.fov, view.axis[6], view.axis[7], view.axis[8]);
				fflush(logFile);
			}
		}

		uintptr_t __fastcall SceneView(uintptr_t refdef)
		{
			// Native freecam rebuilds its axes before both scene setup and
			// projection. Apply the same sample at each consumer.
			ApplyCamera(refdef);
			return originalSceneView(refdef);
		}

		uintptr_t __fastcall BuildView(uintptr_t refdef)
		{
			if (frame.state.ready && frame.generation == generation && refdef == frame.cg + View && LocalPlayback())
			{
				ApplyCamera(refdef);
				// CG copies these lens fields into refdef each frame, after
				// computing its FOV. Keep the two controls independent.
				auto& flags = *reinterpret_cast<unsigned*>(refdef + 0x80);
				auto* lens = reinterpret_cast<float*>(refdef + 0x84);
				const auto& v = frame.options;
				if (v.dof)
				{
					flags = (flags & ~0x30000u) | (v.dof == 1 ? 0x10000u : 0u);
					if (v.dof == 1)
					{
						lens[0] = v.focalLength;
						lens[1] = std::max(v.focus, v.focalLength / 25.4f + 0.1f);
						lens[2] = v.fStop;
					}
				}
			}
			return originalBuildView(refdef);
		}

		bool __fastcall ModelHidden(uintptr_t cg, float* blend)
		{
			// Only the two viewmodel submission passes consume this result as
			// a visibility flag. The other callers use the ADS blend itself.
			const auto caller = uintptr_t(_ReturnAddress()) - image;
			const bool hidden = originalHidden(cg, blend);
			return hidden || ((caller == 0x547e266 || caller == 0x51f4eec) && frame.cg == cg
				&& !frame.options.showGun && frame.generation == generation && LocalPlayback());
		}

		void __fastcall WeaponPlacement(uintptr_t cg, void* state, void* baseAxis,
			void* angles, float* origin, float* rotation)
		{
			originalPlacement(cg, state, baseAxis, angles, origin, rotation);
			if (cg != frame.cg || !frame.state.ready || frame.generation != generation || !LocalPlayback())
				return;
			// Apply the offset once to the computed placement, before the
			// renderer consumes it for both the update and the draw pass.
			const auto& view = *reinterpret_cast<ViewFrame*>(cg + View + 0x24);
			const auto& options = frame.options;
			for (int i = 0; i < 3; ++i)
				origin[i] += options.gun[0] * view.axis[i] - options.gun[1] * view.axis[3 + i]
					+ options.gun[2] * view.axis[6 + i];
		}

		// Copy of one GfxGlobalLightSettings from the active sun volume,
		// consumed by the r_sunColor/r_sunStops synchronizer and the view.
		// Adjust the temporary copy so the map's lighting stays intact.
		float* __fastcall CopyLight(float* dest, const float* src)
		{
			auto* result = originalLight(dest, src);
			if (uintptr_t(_ReturnAddress()) != image + 0x8cbb76c || !LocalPlayback())
				return result;
			const auto v = GetVisuals();
			if (v.sun)
			{
				dest[0] = v.sunYaw;
				dest[1] = v.sunPitch;
				for (int i = 0; i < 3; ++i)
					dest[4 + i] *= v.sunTint[i];
				dest[7] *= exp2f(v.sunExposure);
			}
			return result;
		}

		void __fastcall Atmosphere(uintptr_t scene, uintptr_t refdef)
		{
			originalAtmosphere(scene, refdef);
			if (!LocalPlayback())
				return;
			const auto v = GetVisuals();
			// R_SetupView recomputes both RGB triplets for the selected
			// volume and clears them when the volumetric lighting dvar is off.
			float* fog = reinterpret_cast<float*>(scene + 0x9c8);
			if (v.fog)
			{
				const float scale = v.fog == 1 ? 0 : v.fogDensity;
				for (int i = 0; i < 3; ++i)
				{
					fog[4 + i] *= scale;
					fog[8 + i] *= scale;
				}
			}
		}

		// The native reticle pass is separate from LUI. Only mask the
		// visibility query in that pass; other consumers still need the
		// normal weapon state, including in first-person playback.
		bool __fastcall DrawWeaponHud(uintptr_t cg, const void* playerState)
		{
			if (uintptr_t(_ReturnAddress()) == image + 0x911b50f
				&& LocalPlayback() && GetVisuals().hud != Hud::Full)
				return false;
			return originalWeaponHud(cg, playerState);
		}

		// LUI lays out widgets in virtual units. Select groups by their
		// layout and children, not by volatile pool indices or screen pixels.
		uintptr_t Child(uintptr_t e) { return get<uintptr_t>(e + 0x18); }
		uintptr_t Next(uintptr_t e) { return get<uintptr_t>(e + 0x10); }
		bool SizeIs(uintptr_t e, float width, float height)
		{
			const auto* rect = reinterpret_cast<const float*>(e + 0xc8);
			return fabsf(rect[2] - rect[0] - width) < 1.f && fabsf(rect[3] - rect[1] - height) < 1.f;
		}

		struct HudMask
		{
			struct Saved { unsigned char* alpha; unsigned char value; };
			Saved hidden[256];
			unsigned count = 0;
			int feed = 0, points = 0, feedLabels = 0;

			void Hide(uintptr_t e)
			{
				auto* alpha = reinterpret_cast<unsigned char*>(e + 0x106);
				if (*alpha && count < std::size(hidden))
				{
					hidden[count++] = { alpha, *alpha };
					*alpha = 0;
				}
			}

			~HudMask()
			{
				for (unsigned i = 0; i < count; ++i)
					*hidden[i].alpha = hidden[i].value;
			}

			bool Select(uintptr_t group, Hud mode, int depth, uintptr_t parent = 0)
			{
				if (depth > 8 || !Child(group))
					return false;
				if (mode == Hud::Killfeed && SizeIs(group, 500, 210)
					&& (get<unsigned>(Child(group) + 0x4c) & 0x80000))
				{
					++feed;
					if (trace)
						for (auto row = Child(group); row; row = Next(row))
							for (auto label = Child(row); label; label = Next(label))
								if (get<uintptr_t>(label + 0x110) == image + 0xa1feab0
									&& get<unsigned char>(label + 0x106) >= 180)
									++feedLabels;
					return true;
				}
				if (mode == Hud::Points && SizeIs(group, 250, 100) && SizeIs(Child(group), 250, 80))
				{
					// The match clock is nested inside the MP team scores.
					for (auto part = Child(Child(group)); part; part = Next(part))
						if (SizeIs(part, 205, 40))
							Hide(part);
					++points;
					return true;
				}
				// The Zombies essence amount is the only text child of
				// this box in the player card. Health and name are siblings.
				if (mode == Hud::Points && parent && SizeIs(parent, 358, 112) && SizeIs(group, 129, 47)
					&& get<uintptr_t>(Child(group) + 0x110) == image + 0xa1feab0
					&& !Next(Child(group)))
				{
					++points;
					return true;
				}
				if (mode == Hud::Points && (SizeIs(group, 610, 26) || SizeIs(group, 150, 38))
					&& SizeIs(Child(group), 110, 50))
				{
					++points;
					return true;
				}
				// Don't alter descendants of rejected groups. Only mask
				// siblings on the paths leading to selected widgets.
				uintptr_t selected[8];
				unsigned kept = 0;
				for (auto node = Child(group); node; node = Next(node))
					if (kept < std::size(selected) && Select(node, mode, depth + 1, group))
						selected[kept++] = node;
				if (!kept)
					return false;
				unsigned i = 0;
				for (auto node = Child(group); node; node = Next(node))
					if (i < kept && node == selected[i])
						++i;
					else
						Hide(node);
				return true;
			}

			void Apply(uintptr_t root, Hud mode)
			{
				for (auto layer = Child(root); layer; layer = Next(layer))
				{
					const bool spectator = (get<unsigned>(layer + 0x4c) & 0x2000000) != 0;
					if (spectator)
					{
						for (auto widget = Child(layer); widget; widget = Next(widget))
							for (auto row = Child(widget); row; row = Next(row))
								for (auto item = Child(row); item; item = Next(item))
									if (get<uintptr_t>(item + 0x110) == image + 0xa1c0770)
										Hide(widget); // Theater transport, not its menus
									else if (mode != Hud::Full && SizeIs(item, 163, 262)
										&& Child(item) && SizeIs(Child(item), 163, 262))
										Hide(item); // spectator's scorestreak tray
					}
					// The editor supplies its own transport. Full keeps all
					// gameplay widgets, including the score, minimap and gun.
					if (mode == Hud::Full)
						continue;
					// Zombies draws the tutorial and downed-player overlays
					// in their own layers, separate from the main HUD.
					const auto first = Child(layer);
					if (first && IsPromptLayer(first))
					{
						Hide(layer);
						continue;
					}
					// Local playback also draws a separate 1x1 loading layer.
					// Its 60x60 spinner straddles the left edge of the view.
					const bool loading = SizeIs(layer, 1, 1);
					for (auto widget = first; widget; widget = Next(widget))
					{
						const uintptr_t render = get<uintptr_t>(widget + 0x110);
						if (loading && render == image + 0xa1f40a0 && SizeIs(widget, 60, 60))
							Hide(widget);
						if (render == image + 0x93a4c70 || render == image + 0x9382480)
						{
							if (mode == Hud::Hidden || !Select(layer, mode, 0))
								Hide(layer);
							break;
						}
						if (SizeIs(widget, 82, 20) && get<float>(widget + 0xc8) == 0)
						{
							Hide(layer); // counters and build label
							break;
						}
						// Zombies draws the objective under a separate layer.
						// The progress bar and objective label are siblings.
						const auto bar = Child(widget);
						if (bar && SizeIs(bar, 216, 16) && Next(bar)
							&& get<uintptr_t>(Next(bar) + 0x110) == image + 0xa1feab0
							&& !Next(Next(bar)))
							Hide(widget);
						if (bar && SizeIs(widget, 600, 80) && SizeIs(bar, 480, 18))
							Hide(widget); // interaction prompts and progress bars
					}
				}
			}

			static bool IsHintLabel(uintptr_t label)
			{
				const auto plate = Child(label);
				return get<uintptr_t>(label + 0x110) == image + 0xa1feab0
					&& plate && !Next(plate) && Child(plate) && !Next(Child(plate))
					&& get<uintptr_t>(Child(plate) + 0x110) == image + 0xa1f40a0;
			}

			static bool IsPromptLayer(uintptr_t label)
			{
				const auto second = Next(label);
				if (!second || get<uintptr_t>(label + 0x110) != image + 0xa1feab0)
					return false;
				const auto third = Next(second);
				if (!third)
					return IsHintLabel(label) && IsHintLabel(second); // crossfading tutorial
				// Bleeding Out is followed by the border and fill of the
				// revive meter. The prompt itself is a sibling of the meter.
				return SizeIs(second, 508, 34) && SizeIs(third, 490, 22)
					&& get<uintptr_t>(second + 0x110) == image + 0xa1f4330
					&& get<uintptr_t>(third + 0x110) == image + 0xa1f4330;
			}
		};

		void __fastcall DrawRoot(int client, void* draw, uintptr_t root, void* vm)
		{
			HudMask mask;
			if (!client && root && LocalPlayback())
			{
				const auto state = GetPlayback();
				const auto mode = GetVisuals().hud;
				if (state.ready && (mode != Hud::Full || DemoOverlay_IsVisible()))
				{
					mask.Apply(root, mode);
					static Hud last = Hud::Full;
					static int labels = 0;
					if (trace && logFile && mask.feed && mask.feedLabels != labels)
					{
						labels = mask.feedLabels;
						fprintf(logFile, "[theater] feed labels=%d time=%d\n", labels, state.elapsedMs);
						fflush(logFile);
					}
					if (trace && logFile && mask.count && last != mode
						&& (mask.feed || mask.points || mode == Hud::Hidden))
					{
						last = mode;
						fprintf(logFile, "[theater] hud=%d masked=%u feed=%d points=%d\n",
							int(mode), mask.count, mask.feed, mask.points);
					}
				}
			}
			originalRoot(client, draw, root, vm);
		}

		template<typename T> bool Install(uintptr_t rva, T replacement, T& original)
		{
			auto target = reinterpret_cast<void*>(image + rva);
			return MH_CreateHook(target, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&original)) == MH_OK
				&& MH_EnableHook(target) == MH_OK;
		}
	}

	void Initialize(uintptr_t base)
	{
		image = base;
		char test[2] = {};
		trace = GetEnvironmentVariableA("CWHOOK_OFFSCREEN_NATIVE_PLAY", test, 2) == 1 && *test == '1';
		const bool clock = Install(0x8c4b8f0, ClientFrame, originalFrame);
		if (clock && !Install(0x7265b30, JumpToFrame, originalJump))
			originalJump = nullptr;
		const bool view = clock && Install(0x8cc6160, SceneView, originalSceneView);
		const bool scene = clock && Install(0x8cc8300, BuildView, originalBuildView);
		const bool model = clock && Install(0x52686f0, WeaponPlacement, originalPlacement)
			&& Install(0x91a5b80, ModelHidden, originalHidden);
		const bool hud = clock && Install(0xade0400, DrawRoot, originalRoot)
			&& Install(0x91af620, DrawWeaponHud, originalWeaponHud);
		const bool light = clock && Install(0x8c790f0, CopyLight, originalLight);
		const bool fog = clock && Install(0x8cfc800, Atmosphere, originalAtmosphere);
		const bool shutdown = Install(0xcaf8050, LocalShutdown, originalShutdown);
		if (logFile)
			fprintf(logFile, "[theater] clock=%d view=%d scene=%d model=%d hud=%d light=%d fog=%d shutdown=%d\n",
				clock, view, scene, model, hud, light, fog, shutdown);
	}

	void FileLoaded()
	{
		AcquireSRWLockExclusive(&lock);
		playback = {};
		visuals = {};
		pending = {};
		rollDelta = 0;
		InterlockedExchange(&rewindMs, -1);
		pathCount = 0;
		InterlockedIncrement(&generation);
		ReleaseSRWLockExclusive(&lock);
	}

	Playback GetPlayback()
	{
		if (!image || !LocalPlayback())
			return {};
		AcquireSRWLockShared(&lock);
		const auto result = playback;
		ReleaseSRWLockShared(&lock);
		return result;
	}

	Visuals GetVisuals()
	{
		AcquireSRWLockShared(&lock);
		const auto result = LocalPlayback() ? visuals : Visuals{};
		ReleaseSRWLockShared(&lock);
		return result;
	}

	void SetVisuals(const Visuals& settings)
	{
		AcquireSRWLockExclusive(&lock);
		if (playback.ready && LocalPlayback())
			visuals = settings;
		ReleaseSRWLockExclusive(&lock);
		if (trace && logFile)
		{
			fprintf(logFile, "[theater] visuals hud=%d model=%d (%.1f,%.1f,%.1f) fov=%.1f film=%d brightness=%.2f fog=%d/%.2f dof=%d/%.1f/%.1f/%.1f sun=%d/%.2f/%.2f/%.2f\n",
				int(settings.hud), settings.showGun, settings.gun[0], settings.gun[1], settings.gun[2],
				settings.overrideFov ? settings.fov : 0, settings.film, settings.brightness, settings.fog, settings.fogDensity,
				settings.dof, settings.focus, settings.focalLength, settings.fStop,
				settings.sun, settings.sunYaw, settings.sunPitch, settings.sunExposure);
			fflush(logFile);
		}
	}

	bool Drive(const CameraPoint* points, int count)
	{
		if (!points || count < 1 || count > MaxPoints || !originalSceneView || !originalBuildView)
			return false;
		for (int i = 0; i < count; ++i)
			if (!ValidCameraPoint(points[i]) || (i && !Earlier(points[i - 1], points[i])))
				return false;
		AcquireSRWLockExclusive(&lock);
		const bool ok = playback.freeCamera && LocalPlayback();
		if (ok)
		{
			memcpy(path, points, count * sizeof(*points));
			pathCount = count;
		}
		ReleaseSRWLockExclusive(&lock);
		return ok;
	}

	void Release()
	{
		AcquireSRWLockExclusive(&lock);
		pathCount = 0;
		ReleaseSRWLockExclusive(&lock);
	}

	bool Seek(int elapsedMs, bool pauseOnArrival, const CameraPoint* point)
	{
		if (point && (!point->id || !ValidCameraPoint(*point)))
			return false;
		AcquireSRWLockExclusive(&lock);
		const bool ok = playback.ready && LocalPlayback() && elapsedMs >= 0 && playback.targetMs < 0;
		if (ok)
		{
			pending.target = std::min(elapsedMs, playback.durationMs);
			pending.pause = pauseOnArrival || point != nullptr;
			// Block a second click or a Space toggle until ClientFrame has
			// processed the request and published the new playback state.
			playback.targetMs = pending.target;
			if (point)
			{
				pending.point = *point;
				pathCount = 0;
			}
		}
		ReleaseSRWLockExclusive(&lock);
		return ok;
	}

	bool AdjustCamera(float rollDegrees, float fovDegrees)
	{
		AcquireSRWLockExclusive(&lock);
		const bool ok = playback.ready && LocalPlayback() && !pathCount
			&& playback.targetMs < 0 && (!rollDegrees || playback.freeCamera);
		if (ok)
		{
			rollDelta += rollDegrees;
			if (fovDegrees)
			{
				const float start = visuals.overrideFov ? visuals.fov : playback.fov;
				visuals.fov = std::clamp(start + fovDegrees, 1.f, 179.f);
				visuals.overrideFov = true;
			}
		}
		ReleaseSRWLockExclusive(&lock);
		return ok;
	}
}
