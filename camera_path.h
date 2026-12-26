#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace theater
{
	enum Transition { Cut, Linear, EaseInOut, CatmullRom };
	inline constexpr int MaxPoints = 128;
	struct CameraPoint
	{
		int id;
		float timeSeconds;
		float position[3];
		float angles[3]; // unwrapped pitch, yaw, roll in degrees
		float fov;
		int transitionToNext;
	};

	inline bool ValidCameraPoint(const CameraPoint& point)
	{
		if (!std::isfinite(point.timeSeconds) || point.timeSeconds < 0
			|| !(point.fov > 0 && point.fov < 180)
			|| point.transitionToNext < Cut || point.transitionToNext > CatmullRom)
			return false;
		for (int axis = 0; axis < 3; ++axis)
			if (!std::isfinite(point.position[axis]) || !std::isfinite(point.angles[axis]))
				return false;
		return true;
	}

	inline bool Earlier(const CameraPoint& a, const CameraPoint& b)
	{
		return a.timeSeconds < b.timeSeconds;
	}

	// Both preview and live rendering evaluate at an absolute timestamp. Holding
	// pause, jumping backwards and changing playback speed need no special cases.
	inline CameraPoint SampleCamera(const CameraPoint* points, int count, float seconds)
	{
		if (!count || !std::isfinite(seconds))
			return {};
		if (seconds <= points[0].timeSeconds)
			return points[0];
		int i = 0;
		while (i + 1 < count && seconds >= points[i + 1].timeSeconds)
			++i;
		const CameraPoint& start = points[i];
		if (i + 1 == count || start.transitionToNext == Cut || seconds == start.timeSeconds)
			return start;
		const CameraPoint& end = points[i + 1];
		const CameraPoint& prev = points[i > 0 ? i - 1 : i];
		const CameraPoint& next = points[i + 2 < count ? i + 2 : i + 1];
		const double t = (double(seconds) - start.timeSeconds) / (double(end.timeSeconds) - start.timeSeconds);
		auto blend = [&](double a, double b, double c, double d) {
			if (start.transitionToNext == CatmullRom)
				return b + 0.5 * t * (c - a + t * (2*a - 5*b + 4*c - d + t * (3*(b-c) + d-a)));
			const double u = start.transitionToNext == EaseInOut ? t*t*(3 - 2*t) : t;
			return b + (c - b) * u;
		};
		CameraPoint result = start;
		result.timeSeconds = seconds;
		for (int j = 0; j < 3; ++j)
		{
			result.position[j] = float(blend(prev.position[j], start.position[j], end.position[j], next.position[j]));
			result.angles[j] = float(blend(prev.angles[j], start.angles[j], end.angles[j], next.angles[j]));
		}
		result.fov = float(std::clamp(blend(prev.fov, start.fov, end.fov, next.fov), 0.01, 179.99));
		return result;
	}

	// Parse into temporary storage. A failed load never replaces a working path.
	inline int ReadPath(FILE* file, CameraPoint (&points)[MaxPoints])
	{
		CameraPoint loaded[MaxPoints] = {};
		char line[512];
		if (!fgets(line, sizeof(line), file)
			|| (strcmp(line, "CWHookCameraPath 1\n") && strcmp(line, "CWHookCameraPath 1\r\n")))
			return 0;
		int count = 0;
		while (fgets(line, sizeof(line), file))
		{
			if (count == MaxPoints || (!strchr(line, '\n') && !feof(file)))
				return 0;
			CameraPoint& p = loaded[count];
			char transition, extra;
			if (sscanf(line, "%f %f %f %f %f %f %f %f %c %c", &p.timeSeconds,
				&p.position[0], &p.position[1], &p.position[2],
				&p.angles[0], &p.angles[1], &p.angles[2], &p.fov, &transition, &extra) != 9)
				return 0;
			p.transitionToNext = transition - '0';
			if (!ValidCameraPoint(p))
				return 0;
			p.id = ++count;
		}
		if (ferror(file) || !count)
			return 0;
		std::sort(loaded, loaded + count, Earlier);
		for (int i = 1; i < count; ++i)
			if (!Earlier(loaded[i - 1], loaded[i]))
				return 0;
		memcpy(points, loaded, count * sizeof(*loaded));
		return count;
	}
}
