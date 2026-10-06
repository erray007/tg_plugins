/* Position state shared between the game thread and the audio thread.
 *
 * This file knows nothing about FMOD or Steam Audio. The game thread writes;
 * the audio thread reads. Nothing is smoothed or filtered here: the previous
 * engine kept its own smoothing layer between the game and the spatialiser,
 * and every layer of that kind was eliminated as a suspect or found guilty.
 *
 * Atomics rather than a mutex, deliberately. The audio thread must never wait
 * on a lock the game thread holds - that is how an audio callback turns into a
 * hang. A relaxed load of a float is a read of whatever the game last wrote,
 * which is exactly what a spatialiser wants: the newest position, never a
 * blocked mixer.
 */

#pragma once
#include <atomic>
#include <cmath>

struct tga_space_snapshot {
	std::atomic<float> x{0.0f};
	std::atomic<float> y{0.0f};
	std::atomic<float> z{0.0f};
	std::atomic<bool> positioned{false};
};

static std::atomic<float> g_tga_lx{0.0f};
static std::atomic<float> g_tga_ly{0.0f};
static std::atomic<float> g_tga_lz{0.0f};
static std::atomic<float> g_tga_lrot{0.0f};

static void tga_set_listener(double x, double y, double z, double rotation) {
	g_tga_lx.store((float)x, std::memory_order_relaxed);
	g_tga_ly.store((float)y, std::memory_order_relaxed);
	g_tga_lz.store((float)z, std::memory_order_relaxed);
	g_tga_lrot.store((float)rotation, std::memory_order_relaxed);
}

static double tga_listener_x() { return g_tga_lx.load(std::memory_order_relaxed); }
static double tga_listener_y() { return g_tga_ly.load(std::memory_order_relaxed); }
static double tga_listener_z() { return g_tga_lz.load(std::memory_order_relaxed); }
static double tga_listener_rotation() { return g_tga_lrot.load(std::memory_order_relaxed); }

/* Source direction in listener space, as a UNIT vector.
 *
 * Steam Audio's binaural effect takes a unit direction; handing it an
 * unnormalised vector makes its gain depend on the vector's length, which is
 * the direct effect's job and would then be applied twice.
 *
 * Axes: Steam Audio uses +x right, +y up, -z ahead. The listener's basis comes
 * from the game's own convention - ahead is {sin(rot), cos(rot), 0} and up is
 * {0, 0, 1}, so with rotation 0 the game's +y is forward and +x is to the
 * right.
 *
 * A source exactly at the listener has no direction at all: the difference
 * vector is zero and normalising it yields NaN. That matters more than it
 * sounds - a NaN entering a convolution poisons its internal state for good,
 * and it cannot be detected by a range check afterwards because every
 * comparison against NaN is false. Straight ahead is returned instead.
 */
static void tga_relative_direction(float sx, float sy, float sz,
	float& ox, float& oy, float& oz) {
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	const float rot = g_tga_lrot.load(std::memory_order_relaxed);

	const float dx = sx - lx;
	const float dy = sy - ly;
	const float dz = sz - lz;

	const float ax = sinf(rot), ay = cosf(rot);
	/* right = ahead rotated -90 degrees in the xy plane */
	const float rx = ay, ry = -ax;

	const float px = dx * rx + dy * ry;
	const float py = dz;
	const float pz = -(dx * ax + dy * ay);

	const float len = sqrtf(px * px + py * py + pz * pz);
	/* Written as !(len > eps) so a NaN length also takes the safe branch:
	NaN > eps is false, and so is NaN <= eps. */
	if (!(len > 1e-6f)) { ox = 0.0f; oy = 0.0f; oz = -1.0f; return; }
	ox = px / len; oy = py / len; oz = pz / len;
}

/* Script-facing single components of the direction.
 *
 * Test and diagnostic surface. A test that had to infer the direction from a
 * rendered stereo file would be reading HRTF gains, not the vector, and could
 * not distinguish a wrong axis from a quiet one. The game also wants this: the
 * previous engine needed a dump key added mid-hunt to answer "where does the
 * engine think this sound is", and it is cheaper to have the query from the
 * start than to add it under pressure. */
static double tga_dir_x(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return a;
}
static double tga_dir_y(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return b;
}
static double tga_dir_z(double sx, double sy, double sz) {
	float a, b, c;
	tga_relative_direction((float)sx, (float)sy, (float)sz, a, b, c);
	return c;
}
