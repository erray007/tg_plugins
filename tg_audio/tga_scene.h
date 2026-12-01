/* The Steam Audio scene: axis-aligned boxes with acoustic materials.
 *
 * This is the geometry reflections and Steam Audio occlusion are traced
 * against. The game describes its map as boxes addressed by an int id; each
 * box becomes its OWN IPLStaticMesh. A door that opens is one
 * iplStaticMeshRemove and a door that closes is one new mesh - the rest of the
 * scene is never rebuilt. Ids are any int: darkness_and_dead object ids run to
 * about 1e9 for static objects with dynamic ids above that, and -5 is as valid
 * as 5.
 *
 * STORE AND MESHES ARE SEPARATE. The definitions (game units, acoustic name)
 * live in the store whether or not Steam Audio exists yet; meshes are built
 * from them only at commit, on a live context. So:
 *   - a map can load before the audio engine comes up,
 *   - an engine restart rebuilds the same scene on the new context,
 *   - five replaces of one id inside a frame cost one mesh build, not five.
 * Only boxes marked stale are rebuilt, and the stale list holds ids, so a
 * commit costs what changed, never what exists.
 *
 * SCALE is applied here and only here, when vertices are built. Changing it
 * marks every box stale. Redefining an acoustic marks the boxes that use that
 * name stale, which also covers a box that named an acoustic before it was
 * defined: it is built as generic first and picks the real values up once the
 * name arrives.
 *
 * THREADING: every function here runs on the game thread, and the audio
 * thread never touches this file. The mutex is not for re-entry (a std::mutex
 * taken twice on one thread deadlocks); it keeps the store consistent should a
 * script ever edit it from a second thread, and no function here calls back
 * into script while holding it. The generation is atomic so it can be read
 * from anywhere.
 *
 * NO EDIT TOUCHES A STEAM AUDIO OBJECT. The reflection thread traces this
 * scene inside iplSimulatorRunReflections, so a mesh removed at edit time
 * would be pulled out from under a running ray trace. An edit only changes the
 * store: a removed box's mesh is RETIRED to a list, and the one place that
 * adds, removes, releases and commits meshes is tga_scene_commit_if_dirty().
 * tga_sim_update (tga_sim.h) calls that only while it holds the simulator
 * gate, so the reflection thread is never inside a run when the scene changes.
 * A burst of edits in one frame is still one iplSceneCommit. */

#pragma once
#include <phonon.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "tga_phonon.h"

struct tga_scene_box {
	float minx = 0, maxx = 0, miny = 0, maxy = 0, minz = 0, maxz = 0;
	std::string acoustic;
	IPLStaticMesh mesh = nullptr;
	bool stale = true;
};

static std::mutex g_tga_scene_mutex;
static IPLScene g_tga_scene = nullptr;
static std::unordered_map<int, tga_scene_box> g_tga_scene_boxes;
static std::unordered_map<std::string, IPLMaterial> g_tga_scene_acoustics;
/* Ids whose mesh must be (re)built at the next commit. May hold an id twice or
an id since removed; the commit checks each against the store. */
static std::vector<int> g_tga_scene_stale;
/* Meshes of removed boxes, still in the scene until the next commit removes
and releases them. See THREADING above. */
static std::vector<IPLStaticMesh> g_tga_scene_retired;
static float g_tga_scene_scale = 1.0f;
static bool g_tga_scene_dirty = false;

/* THE COMMITTED BOXES, FOR POINT LOOKUPS (tga_scene_kutudan_cikar). A copy of
the boxes that have a mesh in the committed scene, in game units, rebuilt at
each commit, so a lookup sees exactly the geometry the simulators trace. Boxes
are bucketed into a 2D grid of TGA_SCENE_HUCRE game units, so a lookup checks
only the boxes in the source's own cell; a box spanning more than
TGA_SCENE_BUYUK cells (a floor, a map-wide slab) goes on a short list that is
checked for every lookup instead of filling thousands of cells. */
struct tga_scene_aabb { float x0, x1, y0, y1, z0, z1; };
static const float TGA_SCENE_HUCRE = 4.0f;
static const long long TGA_SCENE_BUYUK = 64;
static std::vector<tga_scene_aabb> g_tga_scene_kutular;
static std::unordered_map<long long, std::vector<int>> g_tga_scene_izgara;
static std::vector<int> g_tga_scene_buyuk;

/* Clamped before the cast: a huge finite (or NaN) coordinate must not be an
out-of-range float-to-integer conversion. */
static inline long long tga_scene_hucre(float v) {
	const float c = v / TGA_SCENE_HUCRE;
	if (!(c > -1.0e12f)) return -1000000000000LL;
	if (!(c < 1.0e12f)) return 1000000000000LL;
	return (long long)std::floor(c);
}
static inline long long tga_scene_anahtar(long long ix, long long iy) {
	return (ix << 32) ^ (iy & 0xffffffffLL);
}

/* Caller holds the mutex. */
static void tga_scene_izgara_kur() {
	g_tga_scene_kutular.clear();
	g_tga_scene_izgara.clear();
	g_tga_scene_buyuk.clear();
	for (const auto& kv : g_tga_scene_boxes) {
		const tga_scene_box& b = kv.second;
		if (!b.mesh) continue;
		const int i = (int)g_tga_scene_kutular.size();
		g_tga_scene_kutular.push_back(tga_scene_aabb{b.minx, b.maxx, b.miny, b.maxy, b.minz, b.maxz});
		const long long x0 = tga_scene_hucre(b.minx), x1 = tga_scene_hucre(b.maxx);
		const long long y0 = tga_scene_hucre(b.miny), y1 = tga_scene_hucre(b.maxy);
		/* Each span against the limit first: the product of two huge spans would
		overflow, and a cell loop over them would never end. */
		const long long sx = x1 - x0 + 1, sy = y1 - y0 + 1;
		if (sx > TGA_SCENE_BUYUK || sy > TGA_SCENE_BUYUK || sx * sy > TGA_SCENE_BUYUK) {
			g_tga_scene_buyuk.push_back(i);
			continue;
		}
		for (long long x = x0; x <= x1; x++)
			for (long long y = y0; y <= y1; y++)
				g_tga_scene_izgara[tga_scene_anahtar(x, y)].push_back(i);
	}
}

/* Moves p out of the first committed box containing it, along the segment
toward the listener l (all game units): to where that segment leaves the box,
plus eps. Returns false when p is in no box, or when the segment never leaves
it (the listener is inside the same box: no face of it lies between them). */
static bool tga_scene_kutudan_cikar_bir(float& px, float& py, float& pz, float lx, float ly, float lz, float eps) {
	const std::vector<int>* listeler[2] = {nullptr, &g_tga_scene_buyuk};
	auto it = g_tga_scene_izgara.find(tga_scene_anahtar(tga_scene_hucre(px), tga_scene_hucre(py)));
	if (it != g_tga_scene_izgara.end()) listeler[0] = &it->second;
	for (int li = 0; li < 2; li++) {
		if (!listeler[li]) continue;
		for (int i : *listeler[li]) {
			const tga_scene_aabb& k = g_tga_scene_kutular[i];
			if (px < k.x0 || px > k.x1 || py < k.y0 || py > k.y1 || pz < k.z0 || pz > k.z1) continue;
			const float d[3] = {lx - px, ly - py, lz - pz};
			const float p[3] = {px, py, pz};
			const float lo[3] = {k.x0, k.y0, k.z0}, hi[3] = {k.x1, k.y1, k.z1};
			float t = INFINITY;
			for (int a = 0; a < 3; a++) {
				if (d[a] > 0.0f) t = std::fmin(t, (hi[a] - p[a]) / d[a]);
				else if (d[a] < 0.0f) t = std::fmin(t, (lo[a] - p[a]) / d[a]);
			}
			if (!(t < 1.0f)) return false;
			const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
			if (!(len > 0.0f)) return false;
			t += eps / len;
			if (t > 1.0f) t = 1.0f;
			px += d[0] * t;
			py += d[1] * t;
			pz += d[2] * t;
			return true;
		}
	}
	return false;
}

/* A SOUND INSIDE A BOX IS NOT OCCLUDED BY IT. A door's own sound plays in the
door's cell, which the closed door's box fills; a source in a wall, or a
player stuck in one, is the same case. Traced from inside, the ray to the
listener crosses the box's face and the box muffles its own sound. So the
position handed to the simulators is moved, along the line to the listener,
to just outside the face that line leaves through (eps game units beyond it),
repeated for a box the new point lands in (adjacent walls), at most four
times. Game thread; costs one grid lookup when the point is in no box. */
static void tga_scene_kutudan_cikar(float& px, float& py, float& pz, float lx, float ly, float lz, float eps) {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (g_tga_scene_kutular.empty()) return;
	for (int n = 0; n < 4; n++)
		if (!tga_scene_kutudan_cikar_bir(px, py, pz, lx, ly, lz, eps)) return;
}
/* The scene once it has been committed at least once - the only state a
simulator may trace. */
static IPLScene g_tga_scene_committed = nullptr;
static std::atomic<uint64_t> g_tga_scene_gen{0};

/* Steam Audio's own "generic" material, used for an unknown acoustic name. An
unknown name is accepted rather than refused because the game's type tables
and the acoustic table are filled separately; a refused box would be a hole in
the wall, which is a worse failure than a wall of the wrong material. */
static const IPLMaterial g_tga_scene_generic = {{0.10f, 0.20f, 0.30f}, 0.05f, {0.100f, 0.050f, 0.030f}};

/* 12 outward-wound triangles over the 8 corners below, two per face, in face
order minz, maxz, miny, maxy, minx, maxx. Outward means the normal
cross(v1 - v0, v2 - v0) points out of the box: transmission is applied by which
side of a face a ray crosses, and a wall wound inward is one a listener inside
it never hears. */
static const IPLTriangle g_tga_scene_box_tris[12] = {
	{{0, 2, 1}}, {{0, 3, 2}},
	{{4, 5, 6}}, {{4, 6, 7}},
	{{0, 1, 5}}, {{0, 5, 4}},
	{{3, 7, 6}}, {{3, 6, 2}},
	{{0, 4, 7}}, {{0, 7, 3}},
	{{1, 2, 6}}, {{1, 6, 5}},
};

static bool tga_scene_unit(float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }

static void tga_scene_mark_stale(int id, tga_scene_box& b) {
	if (!b.stale) {
		b.stale = true;
		g_tga_scene_stale.push_back(id);
	}
	g_tga_scene_dirty = true;
}

/* Commit-time only: takes a mesh out of the scene and releases it. */
static void tga_scene_drop_mesh_now(IPLStaticMesh& mesh) {
	if (!mesh) return;
	if (g_tga_scene) iplStaticMeshRemove(mesh, g_tga_scene);
	iplStaticMeshRelease(&mesh);
	mesh = nullptr;
}

/* Edit-time: the box gives its mesh up to the retired list and the next
commit removes it. Sets the dirty flag so that commit happens. */
static void tga_scene_retire_mesh(tga_scene_box& b) {
	if (!b.mesh) return;
	g_tga_scene_retired.push_back(b.mesh);
	b.mesh = nullptr;
	g_tga_scene_dirty = true;
}

static void tga_scene_drop_retired() {
	for (size_t i = 0; i < g_tga_scene_retired.size(); i++) tga_scene_drop_mesh_now(g_tga_scene_retired[i]);
	g_tga_scene_retired.clear();
}

/* Builds one box's mesh at the current scale, or nullptr when it has no area
or Steam Audio refuses it. A face whose two spanning axes are not both
positive has zero area and is left out: a flat floor (minz == maxz) keeps its
two coincident, opposite faces - a proper two-sided plane - and drops the four
degenerate side faces rather than handing the ray tracer zero-area triangles.
iplStaticMeshCreate copies everything, so the arrays are locals. */
static IPLStaticMesh tga_scene_build(const tga_scene_box& b) {
	const float k = g_tga_scene_scale;
	const float x0 = b.minx * k, x1 = b.maxx * k;
	const float y0 = b.miny * k, y1 = b.maxy * k;
	const float z0 = b.minz * k, z1 = b.maxz * k;
	const bool dx = x1 > x0, dy = y1 > y0, dz = z1 > z0;
	const bool face[6] = {dx && dy, dx && dy, dx && dz, dx && dz, dy && dz, dy && dz};
	IPLTriangle tris[12];
	IPLint32 mats[12];
	int n = 0;
	for (int f = 0; f < 6; f++) {
		if (!face[f]) continue;
		tris[n] = g_tga_scene_box_tris[f * 2];
		mats[n++] = 0;
		tris[n] = g_tga_scene_box_tris[f * 2 + 1];
		mats[n++] = 0;
	}
	if (n == 0) return nullptr;
	IPLVector3 verts[8] = {
		{x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
		{x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
	};
	auto it = g_tga_scene_acoustics.find(b.acoustic);
	IPLMaterial m = it != g_tga_scene_acoustics.end() ? it->second : g_tga_scene_generic;
	IPLStaticMeshSettings ms{};
	ms.numVertices = 8;
	ms.numTriangles = n;
	ms.numMaterials = 1;
	ms.vertices = verts;
	ms.triangles = tris;
	ms.materialIndices = mats;
	ms.materials = &m;
	IPLStaticMesh mesh = nullptr;
	if (iplStaticMeshCreate(g_tga_scene, &ms, &mesh) != IPL_STATUS_SUCCESS) return nullptr;
	return mesh;
}

/* Lazily creates the scene on the live context. Caller holds the mutex. A new
scene is marked dirty, so it is committed before anything can simulate in it:
a scene that exists but was never committed is not one Steam Audio may trace. */
static bool tga_scene_ensure() {
	if (g_tga_scene) return true;
	if (!g_tga_ipl) return false;
	IPLSceneSettings ss{};
	ss.type = IPL_SCENETYPE_DEFAULT;
	if (iplSceneCreate(g_tga_ipl, &ss, &g_tga_scene) != IPL_STATUS_SUCCESS) {
		g_tga_scene = nullptr;
		return false;
	}
	g_tga_scene_dirty = true;
	return true;
}

/* ---- C++ interface (game thread) ---- */

static IPLScene tga_scene_get() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	tga_scene_ensure();
	return g_tga_scene;
}

static uint64_t tga_scene_generation() { return g_tga_scene_gen.load(std::memory_order_acquire); }

/* The scene as it stands, WITHOUT creating one. The simulator reads this
right after a commit, so whatever it gets has been committed. */
static IPLScene tga_scene_current() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	return g_tga_scene;
}

/* The scene if it has been committed at least once on this context, else
nullptr (the steam direct path, tga_sim.h, traces only a committed scene). */
static IPLScene tga_scene_committed() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	return (g_tga_scene && g_tga_scene == g_tga_scene_committed) ? g_tga_scene : nullptr;
}

/* True when an edit is waiting for a commit. */
static bool tga_scene_pending() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	return g_tga_scene_dirty;
}

/* Rebuilds the stale boxes and commits, only when something changed. Returns
true when a commit happened; the generation then rises by one. A box Steam
Audio refuses is left without a mesh and not retried until it is edited again,
so one bad box cannot turn every frame into a rebuild.

The caller guarantees no simulation is running in this scene: tga_sim_update
calls it under the simulator gate, and without a simulator nothing runs. */
static bool tga_scene_commit_if_dirty() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (!g_tga_scene_dirty) return false;
	if (!tga_scene_ensure()) return false;
	tga_scene_drop_retired();
	for (size_t i = 0; i < g_tga_scene_stale.size(); i++) {
		auto it = g_tga_scene_boxes.find(g_tga_scene_stale[i]);
		if (it == g_tga_scene_boxes.end() || !it->second.stale) continue;
		tga_scene_box& b = it->second;
		tga_scene_drop_mesh_now(b.mesh);
		b.mesh = tga_scene_build(b);
		if (b.mesh) iplStaticMeshAdd(b.mesh, g_tga_scene);
		b.stale = false;
	}
	g_tga_scene_stale.clear();
	iplSceneCommit(g_tga_scene);
	tga_scene_izgara_kur();
	g_tga_scene_committed = g_tga_scene;
	g_tga_scene_dirty = false;
	g_tga_scene_gen.fetch_add(1, std::memory_order_acq_rel);
	return true;
}

/* Called from tga_phonon_shutdown before the context goes, after the
simulator and its thread are gone (tga_sim_stop). Meshes and the scene are
released; the definitions stay and are all marked stale, so the next context
rebuilds the same scene on its first commit. */
static void tga_scene_release_phonon() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	g_tga_scene_stale.clear();
	tga_scene_drop_retired();
	for (auto& kv : g_tga_scene_boxes) {
		tga_scene_drop_mesh_now(kv.second.mesh);
		kv.second.stale = true;
		g_tga_scene_stale.push_back(kv.first);
	}
	if (g_tga_scene) iplSceneRelease(&g_tga_scene);
	g_tga_scene = nullptr;
	g_tga_scene_committed = nullptr;
	g_tga_scene_kutular.clear();
	g_tga_scene_izgara.clear();
	g_tga_scene_buyuk.clear();
	/* Only boxes need a rebuild: with none, the next context gets a scene
	when the first box arrives, not an empty one at its first update (an
	empty committed scene would build the steam direct simulator for
	nothing). */
	g_tga_scene_dirty = !g_tga_scene_boxes.empty();
}

/* ---- script interface ---- */

static bool tga_scene_add_acoustic(const std::string& name, float abs_low, float abs_mid, float abs_high,
	float scattering, float trans_low, float trans_mid, float trans_high) {
	if (name.empty()) return false;
	if (!tga_scene_unit(abs_low) || !tga_scene_unit(abs_mid) || !tga_scene_unit(abs_high)) return false;
	if (!tga_scene_unit(scattering)) return false;
	if (!tga_scene_unit(trans_low) || !tga_scene_unit(trans_mid) || !tga_scene_unit(trans_high)) return false;
	const IPLMaterial m = {{abs_low, abs_mid, abs_high}, scattering, {trans_low, trans_mid, trans_high}};
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	auto it = g_tga_scene_acoustics.find(name);
	if (it != g_tga_scene_acoustics.end()) {
		const IPLMaterial& o = it->second;
		if (o.absorption[0] == m.absorption[0] && o.absorption[1] == m.absorption[1] && o.absorption[2] == m.absorption[2]
			&& o.scattering == m.scattering && o.transmission[0] == m.transmission[0]
			&& o.transmission[1] == m.transmission[1] && o.transmission[2] == m.transmission[2])
			return true;
		it->second = m;
	} else {
		g_tga_scene_acoustics.emplace(name, m);
	}
	/* New or changed values: every box that names this acoustic, including one
	built as generic while the name was unknown, takes the new material. */
	for (auto& kv : g_tga_scene_boxes)
		if (kv.second.acoustic == name) tga_scene_mark_stale(kv.first, kv.second);
	return true;
}

/* Same id replaces. An identical re-add is a no-op, so a game that re-sends
its whole map every frame costs a lookup per box and no rebuild. */
static bool tga_scene_add_box(int id, float minx, float maxx, float miny, float maxy,
	float minz, float maxz, const std::string& acoustic) {
	if (!std::isfinite(minx) || !std::isfinite(maxx) || !std::isfinite(miny) || !std::isfinite(maxy)
		|| !std::isfinite(minz) || !std::isfinite(maxz)) return false;
	if (maxx < minx || maxy < miny || maxz < minz) return false;
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	auto ins = g_tga_scene_boxes.try_emplace(id);
	tga_scene_box& b = ins.first->second;
	if (!ins.second && b.minx == minx && b.maxx == maxx && b.miny == miny && b.maxy == maxy
		&& b.minz == minz && b.maxz == maxz && b.acoustic == acoustic) return true;
	b.minx = minx; b.maxx = maxx;
	b.miny = miny; b.maxy = maxy;
	b.minz = minz; b.maxz = maxz;
	b.acoustic = acoustic;
	if (ins.second) {
		/* A new entry starts stale but is not yet on the list. */
		g_tga_scene_stale.push_back(id);
		g_tga_scene_dirty = true;
	} else {
		tga_scene_mark_stale(id, b);
	}
	return true;
}

static bool tga_scene_remove_box(int id) {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	auto it = g_tga_scene_boxes.find(id);
	if (it == g_tga_scene_boxes.end()) return false;
	tga_scene_retire_mesh(it->second);
	g_tga_scene_boxes.erase(it);
	g_tga_scene_dirty = true;
	return true;
}

/* Removes every box and keeps the acoustics: a map change brings new walls,
not new materials. */
static void tga_scene_reset() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (g_tga_scene_boxes.empty()) return;
	for (auto& kv : g_tga_scene_boxes) tga_scene_retire_mesh(kv.second);
	g_tga_scene_boxes.clear();
	g_tga_scene_stale.clear();
	g_tga_scene_dirty = true;
}

static int tga_scene_box_count() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	return (int)g_tga_scene_boxes.size();
}

static float tga_scene_get_scale() { return g_tga_scene_scale; }

/* Zero, negative or non-finite is ignored and the property reads back
unchanged, the same contract as mixer.bus. */
static void tga_scene_set_scale(float k) {
	if (!std::isfinite(k) || k <= 0.0f) return;
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (k == g_tga_scene_scale) return;
	g_tga_scene_scale = k;
	for (auto& kv : g_tga_scene_boxes) tga_scene_mark_stale(kv.first, kv.second);
}
