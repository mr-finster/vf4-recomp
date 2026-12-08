// Picture shapes (Display > Picture shape, as VF1-VF3 Recomp's): the arcade's 4:3 and three wider ones. In a wider
// shape the game's own aspect ratio is set to it (vf4_patch.h), so it draws and culls its 3D for the wider screen,
// and the renderer draws 480 lines at the shape's width with the game's 640-wide screen in the middle (render.h).
#pragma once
#include <atomic>
#include <cmath>

namespace naomi2 {

// SHAPE_FIT (past the four): Fit the window, as VF1-VF3 Recomp's: the window's own shape, whatever it is (set_fit_aspect:
// 4:3 at the narrowest, 3.6 at the widest), the game's aspect set to it as to the others'. Played alone only: an
// online match takes the nearest of the four (both boards must be the same).
enum Shape { SHAPE_4_3, SHAPE_16_10, SHAPE_16_9, SHAPE_21_9, SHAPE_COUNT, SHAPE_FIT = SHAPE_COUNT };

inline std::atomic<float> &fit_aspect_ref() { static std::atomic<float> a{16.f / 9.f}; return a; }
inline void set_fit_aspect(float a) { fit_aspect_ref() = a < 4.f / 3.f ? 4.f / 3.f : a > 3.6f ? 3.6f : a; }

inline float shape_aspect(int s)
{
	switch (s)
	{
	case SHAPE_FIT: return fit_aspect_ref().load();
	case SHAPE_16_10: return 16.f / 10.f;
	case SHAPE_16_9: return 16.f / 9.f;
	case SHAPE_21_9: return 64.f / 27.f;   // (the 21:9 of monitors: 2560 x 1080, 3440 x 1440)
	default: return 4.f / 3.f;
	}
}

// The picture's width at 480 lines (even)
inline int shape_width(int s)
{
	switch (s)
	{
	case SHAPE_FIT: return int(std::lround(480 * fit_aspect_ref().load())) & ~1;
	case SHAPE_16_10: return 768;
	case SHAPE_16_9: return 854;
	case SHAPE_21_9: return 1138;
	default: return 640;
	}
}

inline const char *shape_name(int s)
{
	static const char *const N[SHAPE_COUNT] = {"4:3", "16:10", "16:9", "21:9"};
	if (s == SHAPE_FIT) return "fit";
	return s >= 0 && s < SHAPE_COUNT ? N[s] : "4:3";
}

// The shape nearest a window's (width over height)
inline int shape_nearest(float aspect)
{
	int best = SHAPE_4_3;
	for (int s = 1; s < SHAPE_COUNT; s++)
	{
		const float d = shape_aspect(s) - aspect, b = shape_aspect(best) - aspect;
		if ((d < 0 ? -d : d) < (b < 0 ? -b : b)) best = s;
	}
	return best;
}

} // namespace naomi2
