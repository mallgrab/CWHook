#include "../camera_path.h"
#include <cassert>

using namespace theater;

int main()
{
	CameraPoint path[MaxPoints]{};
	auto load = [&](const char* body) {
		FILE* file = tmpfile();
		assert(file);
		fputs("CWHookCameraPath 1\n", file);
		fputs(body, file);
		rewind(file);
		const int count = ReadPath(file, path);
		fclose(file);
		return count;
	};
	assert(load("8 16 24 -8 540 -720 360 120 0\n4 0 0 0 0 0 0 80 1\n") == 2);
	auto at = [&](float t) { return SampleCamera(path, 2, t); };
	assert(at(0).fov == 80 && at(32).angles[1] == -720);
	const auto mid = at(6);
	assert(mid.position[0] == 8 && mid.position[1] == 12 && mid.position[2] == -4);
	assert(mid.angles[0] == 270 && mid.angles[1] == -360 && mid.angles[2] == 180);
	assert(mid.fov == 100);
	assert(at(7).fov == 110 && at(5).fov == 90 && at(6).fov == mid.fov);
	path[0].transitionToNext = Cut;
	assert(at(7.999f).angles[1] == 0 && at(8).angles[1] == -720);
	path[0].transitionToNext = EaseInOut;
	assert(at(5).fov == 86.25f && at(7).angles[2] == 303.75f);
	assert(load("0 0 0 0 0 0 0 170 0\n1 2 0 0 0 0 60 2 3\n"
		"2 6 0 0 0 0 180 2 1\n3 20 0 0 0 0 240 170 1\n") == 4);
	const auto spline = SampleCamera(path, 4, 1.5f);
	assert(spline.position[0] == 3.25f && spline.angles[2] == 120);
	assert(spline.fov > 0 && spline.fov < 2);
	assert(!load("1 0 0 0 0 0 0 80 1\n1 0 0 0 0 0 0 90 2\n"));
	assert(!load("0 0 0 0 0 0 0 180 1\n"));
	assert(!load("0 nan 0 0 0 0 0 80 1\n"));
	assert(!load("0 0 0 0 0 0 0 80 4\n"));
	assert(!load("0 0 0 0 0 0 0 80 1 extra\n"));
	assert(path[0].fov == 170 && path[1].angles[2] == 60);
	assert(load("0 0 0 0 0 0 0 80 1\r\n1 2 0 0 -450 1080 -540 40 0") == 2);
	assert(at(.5f).angles[0] == -225 && at(.5f).angles[1] == 540 && at(.5f).angles[2] == -270);
	assert(!load("-0.01 0 0 0 0 0 0 80 1\n"));
	assert(!load("1 0 0 0 0 0 0 0 1\n"));
	puts("Camera path checks passed.");
}
