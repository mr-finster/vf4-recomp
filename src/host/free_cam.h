// The free camera (Tab while paused, as VF1-VF3 Recomp's): the paused picture flown around, FPS style. Only the
// picture: the frame the game last drew is drawn again with view space moved (Renderer::free_view), so the board,
// its RAM and its inputs are never touched and the game resumes exactly as it stopped. Never online.
//
// The camera is kept in the terms of the game's view when it started (E0: looking down -z, +y up, +x right): a
// place and a look (yaw about E0's up, pitch, no roll). Its matrix takes E0's view space to its own. What the game
// left out of its own picture (behind its camera, past its sides) isn't there to be seen.
#pragma once
#include <algorithm>
#include <cmath>

namespace freecam {

constexpr float PI = 3.14159265358979f;
constexpr float DEG = PI / 180.0f;

// What moves it this step: move (right, up, forward: -1 to 1), look in degrees (this step's), speed's multiplier
struct Step
{
	float move[3] = {};
	float yaw = 0, pitch = 0;
	float speed = 1;
};

struct Cam
{
	// View units a second (VF4's are about a meter: a ring some 10 across, crossed in about 3 s)
	static constexpr float BASE_SPEED = 3.0f, SPEED_MIN = BASE_SPEED / 16, SPEED_MAX = BASE_SPEED * 16;
	bool on = false;
	float speed = BASE_SPEED;
	float p[3] = {};
	float yaw = 0, pitch = 0;

	void reset() { p[0] = p[1] = p[2] = 0; yaw = pitch = 0; }

	// The camera's own axes in E0: right, up, back (the columns of its turn)
	void axes(float r[3], float u[3], float b[3]) const
	{
		const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
		// R = Ry(yaw) * Rx(pitch)
		r[0] = cy; r[1] = 0; r[2] = -sy;
		u[0] = sy * sp; u[1] = cp; u[2] = cy * sp;
		b[0] = sy * cp; b[1] = -sp; b[2] = cy * cp;
	}

	// One step of dt seconds; true if it moved
	bool step(const Step &s, float dt)
	{
		bool moved = s.yaw != 0 || s.pitch != 0;
		yaw -= s.yaw * DEG;   // (right: turning clockwise seen from above)
		pitch = std::clamp(pitch + s.pitch * DEG, -89 * DEG, 89 * DEG);
		float r[3], u[3], b[3];
		axes(r, u, b);
		const float d = speed * s.speed * dt;
		for (int k = 0; k < 3; k++)
		{
			const float m = (s.move[0] * r[k] + s.move[1] * (k == 1 ? 1.0f : 0.0f) - s.move[2] * b[k]) * d;
			if (m != 0) moved = true;
			p[k] += m;
		}
		return moved;
	}

	// E0's view space to the camera's (column-major 4x4): R^T (x - p)
	void matrix(float m[16]) const
	{
		float r[3], u[3], b[3];
		axes(r, u, b);
		for (int c = 0; c < 3; c++)
		{
			m[c * 4 + 0] = r[c];
			m[c * 4 + 1] = u[c];
			m[c * 4 + 2] = b[c];
			m[c * 4 + 3] = 0;
		}
		m[12] = -(r[0] * p[0] + r[1] * p[1] + r[2] * p[2]);
		m[13] = -(u[0] * p[0] + u[1] * p[1] + u[2] * p[2]);
		m[14] = -(b[0] * p[0] + b[1] * p[1] + b[2] * p[2]);
		m[15] = 1;
	}
};

} // namespace freecam
