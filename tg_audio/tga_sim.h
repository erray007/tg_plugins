/* The Steam Audio simulator: listener frame, reflection slots and threads.
 *
 * TWO THREADS SIMULATE, AND A GATE KEEPS THEM APART.
 *   game thread        tga_sim_update(), once per frame from tga_update and
 *                      once per call from tga_render: scene commit, simulator
 *                      commit, source inputs, the nearest-64 selection and
 *                      iplSimulatorRunDirect.
 *   reflection thread  tga_sim_thread_main(): its own shared inputs and
 *                      iplSimulatorRunReflections, about every 10 ms.
 * Steam Audio forbids iplSimulatorCommit and iplSimulatorSetScene while ANY
 * simulation runs, and the scene's meshes are traced inside a run. So every
 * structural change - mesh add/remove/release, iplSceneCommit, SetScene,
 * iplSimulatorCommit - happens on the game thread while it holds
 * g_tga_sim_gate, and the reflection thread holds the same gate for the whole
 * of each run. Scene EDITS touch no Steam Audio object at all (tga_scene.h
 * retires meshes and leaves the work to the commit), so an edit made while a
 * run is in progress is simply committed by a later update.
 *
 * THE GAME THREAD NEVER WAITS ON A RUN. tga_update only try_locks the gate.
 * When that fails and a commit is pending, it raises g_tga_sim_hold; the
 * reflection thread checks the flag before starting its next run and skips
 * runs while it is set, so the very next frame gets the gate. At most one run
 * can still start after the flag is raised (the thread checked just before),
 * so a scene change is delayed by at most that run plus a frame - never lost
 * and never raced. tga_render (offline tests only) does lock and wait, which
 * keeps an offline render deterministic about when a commit lands.
 *
 * THE SOURCES ARE A FIXED POOL OF 64, created with the simulator and never
 * added or removed afterwards. maxNumSources is 64 anyway, and a source built
 * for 2 s order-2 convolution carries a large impulse response: creating one
 * per footstep would be an allocation storm and an iplSimulatorCommit per
 * play. Instead each positioned sound registers its space snapshot here
 * (tga_sim_attach) and the game thread hands the nearest 64 a slot each
 * frame. A slot without an owner gets inputs with no simulation flags.
 * The audio thread finds a sound's source as g_tga_sim_src[space->refl_slot]:
 * the pool outlives every DSP callback (the simulator is torn down after
 * FMOD_System_Close), so an index is all that crosses threads.
 *
 * A reassigned slot still holds its previous owner's impulse response until a
 * run has seen the new inputs. g_tga_sim_fresh[slot] is the reflection run
 * count from which the slot's outputs belong to its current owner; the audio
 * thread compares it with g_tga_sim_runs before trusting them.
 *
 * WORLD FRAME: raw game coordinates times sound_scene_scale, z up, right-
 * handed, the same frame tga_scene.h builds the geometry in. No y-up
 * conversion anywhere: Steam Audio only needs the listener basis to be
 * orthonormal and right-handed (right = ahead x up), which it is. */

#pragma once
#include <phonon.h>
#include <fmod.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "tga_phonon.h"
#include "tga_scene.h"
#include "tga_space.h"

static const int TGA_SIM_SLOTS = 64;
static const uint64_t TGA_SIM_NOT_FRESH = ~(uint64_t)0;

struct tga_sim_entry {
	std::shared_ptr<tga_space_snapshot> space;
	/* The channel the spatialiser sits on. FMOD channel handles are checked
	handles, so a dead one answers with an error rather than crashing. */
	FMOD_CHANNEL* ch = nullptr;
	int slot = -1;
	float d2 = 0.0f;
};

static IPLSimulator g_tga_sim = nullptr;
/* The pool. Written only while no reflection thread or DSP can read it. */
static IPLSource g_tga_sim_src[TGA_SIM_SLOTS] = {};
static std::atomic<uint64_t> g_tga_sim_fresh[TGA_SIM_SLOTS];
/* Game thread: who holds each slot, and whose inputs a gated write last gave
the slot (to know when its outputs start belonging to the new owner). */
static tga_space_snapshot* g_tga_sim_owner[TGA_SIM_SLOTS] = {};
static const tga_space_snapshot* g_tga_sim_written[TGA_SIM_SLOTS] = {};
static std::vector<tga_sim_entry> g_tga_sim_reg;
static std::vector<int> g_tga_sim_order;
static int g_tga_sim_count = 0;

static std::mutex g_tga_sim_gate;
static std::atomic<bool> g_tga_sim_hold{false};
static std::atomic<bool> g_tga_sim_quit{false};
/* Set once SetScene and a simulator commit have happened: before that nothing
may run. */
static std::atomic<bool> g_tga_sim_ready{false};
/* Completed reflection runs. Monotonic across engine restarts. */
static std::atomic<uint64_t> g_tga_sim_runs{0};
/* How long the last reflection run took, microseconds. The cost of the
reflection settings has to be measured on the machine, not assumed. */
static std::atomic<unsigned int> g_tga_sim_run_us{0};
static unsigned int tga_sim_reflection_run_us() { return g_tga_sim_run_us.load(std::memory_order_relaxed); }
static std::thread g_tga_sim_thread;
/* Game thread: the scene and generation the simulator was last committed with. */
static IPLScene g_tga_sim_scene = nullptr;
static uint64_t g_tga_sim_scene_gen = 0;
static bool g_tga_sim_needs_commit = false;
/* The scene scale, copied for the reflection thread (the store's own copy is
game-thread state). */
static std::atomic<float> g_tga_sim_scale{1.0f};

static std::atomic<bool> g_tga_reflections{false};
static std::atomic<float> g_tga_reflection_gain{1.0f};

/* ---- listener frame ---- */

/* The listener basis in the world frame, for rotation `rot`: ahead =
(sin rot, cos rot, 0), up = (0, 0, 1), right = ahead x up = (cos rot,
-sin rot, 0). It ROTATES - legacy kept right = {1,0,0}, which is orthogonal
to ahead only at rot 0 and puts every reflection on the wrong side once the
player turns. A non-finite rotation is read as 0 rather than producing a NaN
basis, which would poison the simulation. */
static void tga_listener_frame(float rot, float& rx, float& ry, float& rz, float& ax, float& ay, float& az) {
	if (!std::isfinite(rot)) rot = 0.0f;
	const float s = sinf(rot), c = cosf(rot);
	ax = s; ay = c; az = 0.0f;
	rx = c; ry = -s; rz = 0.0f;
}

/* Diagnostic: unit lengths, right . ahead == 0 and right == ahead x up, each
within 1e-5. */
static bool tga_listener_frame_check(float rot) {
	float rx, ry, rz, ax, ay, az;
	tga_listener_frame(rot, rx, ry, rz, ax, ay, az);
	const double e = 1e-5;
	const double lr = std::sqrt((double)rx * rx + (double)ry * ry + (double)rz * rz);
	const double la = std::sqrt((double)ax * ax + (double)ay * ay + (double)az * az);
	const double dot = (double)rx * ax + (double)ry * ay + (double)rz * az;
	/* ahead x up with up = (0, 0, 1). */
	const double cx = (double)ay, cy = -(double)ax, cz = 0.0;
	return std::fabs(lr - 1.0) < e && std::fabs(la - 1.0) < e && std::fabs(dot) < e
		&& std::fabs(cx - rx) < e && std::fabs(cy - ry) < e && std::fabs(cz - rz) < e;
}

static IPLCoordinateSpace3 tga_sim_listener_space(float k) {
	IPLCoordinateSpace3 cs{};
	float rx, ry, rz, ax, ay, az;
	tga_listener_frame(g_tga_lrot.load(std::memory_order_relaxed), rx, ry, rz, ax, ay, az);
	cs.right = IPLVector3{rx, ry, rz};
	cs.up = IPLVector3{0.0f, 0.0f, 1.0f};
	cs.ahead = IPLVector3{ax, ay, az};
	float x = g_tga_lx.load(std::memory_order_relaxed);
	float y = g_tga_ly.load(std::memory_order_relaxed);
	float z = g_tga_lz.load(std::memory_order_relaxed);
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) x = y = z = 0.0f;
	cs.origin = IPLVector3{x * k, y * k, z * k};
	return cs;
}

/* ---- script settings ---- */

static bool tga_get_reflections() { return g_tga_reflections.load(std::memory_order_relaxed); }
static void tga_set_reflections(bool v) { g_tga_reflections.store(v, std::memory_order_relaxed); }
static float tga_get_reflection_gain() { return g_tga_reflection_gain.load(std::memory_order_relaxed); }
/* Negative or non-finite is ignored, the same contract as sound_scene_scale. */
static void tga_set_reflection_gain(float g) {
	if (!std::isfinite(g) || g < 0.0f) return;
	g_tga_reflection_gain.store(g, std::memory_order_relaxed);
}
static int tga_reflection_source_count() { return g_tga_sim_count; }
static uint64_t tga_sim_reflection_runs() { return g_tga_sim_runs.load(std::memory_order_acquire); }

/* Whether slots are handed out at all. Task 4's steam direct mode joins this. */
static bool tga_sim_wanted() { return g_tga_sim && g_tga_reflections.load(std::memory_order_relaxed); }

/* ---- registry (game thread) ---- */

/* Called when a sound's spatialiser is attached: the sound is positioned and
has a live channel. Costs a push; no Steam Audio call. */
static void tga_sim_attach(const std::shared_ptr<tga_space_snapshot>& sp, FMOD_CHANNEL* ch) {
	if (!sp || sp->sim_reg >= 0) return;
	sp->sim_reg = (int)g_tga_sim_reg.size();
	tga_sim_entry e;
	e.space = sp;
	e.ch = ch;
	g_tga_sim_reg.push_back(std::move(e));
}

static void tga_sim_free_slot(tga_sim_entry& e) {
	if (e.slot < 0) return;
	g_tga_sim_owner[e.slot] = nullptr;
	g_tga_sim_fresh[e.slot].store(TGA_SIM_NOT_FRESH, std::memory_order_relaxed);
	e.slot = -1;
	e.space->refl_slot.store(-1, std::memory_order_relaxed);
	g_tga_sim_count--;
}

/* Called wherever the sound's spatialiser leaves its channel (stop, close, a
dead engine). Swap-remove, O(1). */
static void tga_sim_detach(const std::shared_ptr<tga_space_snapshot>& sp) {
	if (!sp || sp->sim_reg < 0) return;
	const size_t i = (size_t)sp->sim_reg;
	if (i >= g_tga_sim_reg.size() || g_tga_sim_reg[i].space.get() != sp.get()) { sp->sim_reg = -1; return; }
	tga_sim_free_slot(g_tga_sim_reg[i]);
	sp->sim_reg = -1;
	if (i + 1 != g_tga_sim_reg.size()) {
		g_tga_sim_reg[i] = std::move(g_tga_sim_reg.back());
		g_tga_sim_reg[i].space->sim_reg = (int)i;
	}
	g_tga_sim_reg.pop_back();
}

/* The nearest TGA_SIM_SLOTS registered sounds get a slot. Bookkeeping only;
no Steam Audio call, no allocation once the vectors have grown.

A sound already holding a slot competes at 0.9 of its distance, so two
sounds at nearly the same range do not trade a slot every frame - each trade
costs the new owner a run before its reflections are its own. A non-finite
position never gets a slot. */
static void tga_sim_select(bool on) {
	const size_t n = g_tga_sim_reg.size();
	if (!on) {
		for (size_t i = 0; i < n; i++) tga_sim_free_slot(g_tga_sim_reg[i]);
		return;
	}
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		/* Only a sounding channel competes. A one-shot that ended by itself
		keeps its spatialiser until the script stops, replays or closes it,
		and a paused one keeps its channel - neither may hold a slot a playing
		sound could use. Two cheap FMOD queries per sound, paid only while
		slots are being handed out. */
		FMOD_BOOL playing = 0, paused = 0;
		if (!e.ch || FMOD_Channel_IsPlaying(e.ch, &playing) != FMOD_OK || !playing
			|| FMOD_Channel_GetPaused(e.ch, &paused) != FMOD_OK || paused) {
			e.d2 = INFINITY;
			continue;
		}
		const float dx = e.space->x.load(std::memory_order_relaxed) - lx;
		const float dy = e.space->y.load(std::memory_order_relaxed) - ly;
		const float dz = e.space->z.load(std::memory_order_relaxed) - lz;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (!std::isfinite(d2)) d2 = INFINITY;
		else if (e.slot >= 0) d2 *= 0.81f;
		e.d2 = d2;
	}
	/* The selection threshold: everything at or under it wins. With no more
	candidates than slots, every finite one wins. */
	float limit = INFINITY;
	bool cut = false;
	if (n > (size_t)TGA_SIM_SLOTS) {
		g_tga_sim_order.resize(n);
		for (size_t i = 0; i < n; i++) g_tga_sim_order[i] = (int)i;
		std::nth_element(g_tga_sim_order.begin(), g_tga_sim_order.begin() + (TGA_SIM_SLOTS - 1), g_tga_sim_order.end(),
			[](int a, int b) { return g_tga_sim_reg[a].d2 < g_tga_sim_reg[b].d2; });
		limit = g_tga_sim_reg[g_tga_sim_order[TGA_SIM_SLOTS - 1]].d2;
		cut = true;
	}
	/* Ties at the threshold could select more than TGA_SIM_SLOTS; the free-slot
	scan below simply runs out, which is the "beyond 64 gets none" rule. Losers
	are freed first so their slots are available to the winners. */
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		const bool win = std::isfinite(e.d2) && (!cut || e.d2 <= limit);
		if (!win) tga_sim_free_slot(e);
	}
	int next_free = 0;
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		if (e.slot >= 0) continue;
		const bool win = std::isfinite(e.d2) && (!cut || e.d2 <= limit);
		if (!win) continue;
		while (next_free < TGA_SIM_SLOTS && g_tga_sim_owner[next_free]) next_free++;
		if (next_free >= TGA_SIM_SLOTS) break;
		e.slot = next_free;
		g_tga_sim_owner[next_free] = e.space.get();
		g_tga_sim_fresh[next_free].store(TGA_SIM_NOT_FRESH, std::memory_order_relaxed);
		e.space->refl_slot.store(next_free, std::memory_order_relaxed);
		g_tga_sim_count++;
	}
}

/* ---- source inputs ---- */

/* Direct: occlusion, transmission and air absorption only. Distance
attenuation stays tg_audio's own curve in both direct modes. */
static void tga_sim_fill_inputs(IPLSimulationInputs& in, const tga_space_snapshot* sp, float k) {
	in = IPLSimulationInputs{};
	in.directFlags = IPLDirectSimulationFlags(IPL_DIRECTSIMULATIONFLAGS_OCCLUSION
		| IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION | IPL_DIRECTSIMULATIONFLAGS_AIRABSORPTION);
	in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_DEFAULT;
	in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
	in.occlusionType = IPL_OCCLUSIONTYPE_RAYCAST;
	in.numTransmissionRays = 2;
	in.reverbScale[0] = in.reverbScale[1] = in.reverbScale[2] = 1.0f;
	in.source.right = IPLVector3{1.0f, 0.0f, 0.0f};
	in.source.up = IPLVector3{0.0f, 0.0f, 1.0f};
	in.source.ahead = IPLVector3{0.0f, 1.0f, 0.0f};
	if (!sp) return;
	const float x = sp->x.load(std::memory_order_relaxed);
	const float y = sp->y.load(std::memory_order_relaxed);
	const float z = sp->z.load(std::memory_order_relaxed);
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
	in.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
	in.source.origin = IPLVector3{x * k, y * k, z * k};
}

/* ---- reflection thread ---- */

static void tga_sim_thread_main() {
	while (!g_tga_sim_quit.load(std::memory_order_acquire)) {
		if (!g_tga_reflections.load(std::memory_order_relaxed) || !g_tga_sim_ready.load(std::memory_order_acquire)
			|| g_tga_sim_hold.load(std::memory_order_acquire)) {
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			continue;
		}
		{
			std::lock_guard<std::mutex> lock(g_tga_sim_gate);
			if (g_tga_sim_quit.load(std::memory_order_acquire)) break;
			if (!g_tga_sim_hold.load(std::memory_order_acquire) && g_tga_sim_ready.load(std::memory_order_acquire)) {
				/* Reflection shared inputs belong to this thread (phonon.h:
				each thread sets its own flag's inputs). The listener is read
				fresh from the atomics, so a run never uses a stale frame. */
				IPLSimulationSharedInputs si{};
				si.listener = tga_sim_listener_space(g_tga_sim_scale.load(std::memory_order_relaxed));
				si.numRays = 2048;
				si.numBounces = 32;
				si.duration = 2.0f;
				si.order = 2;
				si.irradianceMinDistance = 1.0f;
				iplSimulatorSetSharedInputs(g_tga_sim, IPL_SIMULATIONFLAGS_REFLECTIONS, &si);
				const auto t0 = std::chrono::steady_clock::now();
				iplSimulatorRunReflections(g_tga_sim);
				g_tga_sim_run_us.store((unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
				g_tga_sim_runs.fetch_add(1, std::memory_order_acq_rel);
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

/* ---- lifetime ---- */

static void tga_sim_release_objects() {
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		if (g_tga_sim_src[i]) {
			if (g_tga_sim) iplSourceRemove(g_tga_sim_src[i], g_tga_sim);
			iplSourceRelease(&g_tga_sim_src[i]);
		}
		g_tga_sim_src[i] = nullptr;
	}
	if (g_tga_sim) iplSimulatorRelease(&g_tga_sim);
	g_tga_sim = nullptr;
}

/* Called from engine init once Steam Audio is up. A simulator that cannot be
built leaves the engine working without reflections: never a failed init. */
static void tga_sim_start() {
	if (g_tga_sim || !tga_phonon_ready()) return;
	IPLSimulationSettings ss{};
	ss.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
	ss.sceneType = IPL_SCENETYPE_DEFAULT;
	ss.reflectionType = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
	ss.maxNumOcclusionSamples = 16;
	ss.maxNumRays = 2048;
	ss.numDiffuseSamples = 128;
	ss.maxDuration = 2.0f;
	ss.maxOrder = 2;
	ss.maxNumSources = TGA_SIM_SLOTS;
	/* Half the cores, 1..8: the reflection run must not starve the game or
	the mixer. */
	unsigned int hw = std::thread::hardware_concurrency() / 2;
	ss.numThreads = (int)(hw < 1 ? 1 : (hw > 8 ? 8 : hw));
	ss.samplingRate = tga_phonon_sample_rate();
	ss.frameSize = tga_phonon_frame_size();
	if (iplSimulatorCreate(g_tga_ipl, &ss, &g_tga_sim) != IPL_STATUS_SUCCESS) {
		g_tga_sim = nullptr;
		return;
	}
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		IPLSourceSettings srs{};
		srs.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
		if (iplSourceCreate(g_tga_sim, &srs, &g_tga_sim_src[i]) != IPL_STATUS_SUCCESS) {
			g_tga_sim_src[i] = nullptr;
			tga_sim_release_objects();
			return;
		}
		/* Takes effect at the first simulator commit, which waits for a
		scene. Until then no input is written to it. */
		iplSourceAdd(g_tga_sim_src[i], g_tga_sim);
		g_tga_sim_owner[i] = nullptr;
		g_tga_sim_written[i] = nullptr;
		g_tga_sim_fresh[i].store(TGA_SIM_NOT_FRESH, std::memory_order_relaxed);
	}
	g_tga_sim_scene = nullptr;
	g_tga_sim_scene_gen = 0;
	g_tga_sim_needs_commit = true;
	g_tga_sim_ready.store(false, std::memory_order_release);
	g_tga_sim_hold.store(false, std::memory_order_release);
	g_tga_sim_quit.store(false, std::memory_order_release);
	try {
		g_tga_sim_thread = std::thread(tga_sim_thread_main);
	} catch (...) {
		tga_sim_release_objects();
	}
}

/* Called before tga_scene_release_phonon, after FMOD_System_Close: the
thread is joined first, so nothing simulates while the sources, the simulator
and then the scene go. Every registered sound loses its slot and its
registration - its spatialiser is already gone with the FMOD system. */
static void tga_sim_stop() {
	if (g_tga_sim_thread.joinable()) {
		g_tga_sim_quit.store(true, std::memory_order_release);
		g_tga_sim_thread.join();
	}
	g_tga_sim_quit.store(false, std::memory_order_release);
	for (size_t i = 0; i < g_tga_sim_reg.size(); i++) {
		g_tga_sim_reg[i].space->refl_slot.store(-1, std::memory_order_relaxed);
		g_tga_sim_reg[i].space->sim_reg = -1;
	}
	g_tga_sim_reg.clear();
	g_tga_sim_count = 0;
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		g_tga_sim_owner[i] = nullptr;
		g_tga_sim_written[i] = nullptr;
		g_tga_sim_fresh[i].store(TGA_SIM_NOT_FRESH, std::memory_order_relaxed);
	}
	tga_sim_release_objects();
	g_tga_sim_ready.store(false, std::memory_order_release);
	g_tga_sim_hold.store(false, std::memory_order_release);
	g_tga_sim_scene = nullptr;
	g_tga_sim_scene_gen = 0;
	g_tga_sim_needs_commit = false;
}

/* A PROCESS THAT EXITS WITH THE ENGINE STILL UP. A game may call exit()
without tga_engine_shutdown, and a joinable std::thread destroyed by the
static destructors calls std::terminate - a crash on every such exit. By then
(ExitProcess, DLL detach) Windows has already ended the thread, and joining
under the loader lock is a deadlock hazard, so the guard detaches instead. */
struct tga_sim_exit_guard {
	~tga_sim_exit_guard() {
		if (g_tga_sim_thread.joinable()) {
			g_tga_sim_quit.store(true, std::memory_order_release);
			g_tga_sim_thread.detach();
		}
	}
};
static tga_sim_exit_guard g_tga_sim_exit_guard;

/* ---- per-frame update (game thread) ---- */

/* wait = false from tga_update (never blocks on a run), true from tga_render
(offline, deterministic). */
static void tga_sim_update(bool wait) {
	if (!g_tga_sim) {
		/* Nothing simulates, so the scene can commit freely. */
		tga_scene_commit_if_dirty();
		return;
	}
	const float k = tga_scene_get_scale();
	g_tga_sim_scale.store(k, std::memory_order_relaxed);
	tga_sim_select(tga_sim_wanted());

	IPLSimulationInputs in;
	std::unique_lock<std::mutex> gate(g_tga_sim_gate, std::defer_lock);
	if (wait) gate.lock();
	else (void)gate.try_lock();
	if (gate.owns_lock()) {
		g_tga_sim_hold.store(false, std::memory_order_release);
		bool commit = g_tga_sim_needs_commit;
		tga_scene_commit_if_dirty();
		IPLScene sc = tga_scene_current();
		const uint64_t gen = tga_scene_generation();
		if (sc && (sc != g_tga_sim_scene || gen != g_tga_sim_scene_gen)) {
			if (sc != g_tga_sim_scene) iplSimulatorSetScene(g_tga_sim, sc);
			g_tga_sim_scene = sc;
			g_tga_sim_scene_gen = gen;
			commit = true;
		}
		/* ONE simulator commit per update, whatever changed. */
		if (commit && g_tga_sim_scene) {
			iplSimulatorCommit(g_tga_sim);
			g_tga_sim_needs_commit = false;
			g_tga_sim_ready.store(true, std::memory_order_release);
		}
		/* Every slot gets both halves of its inputs; a free slot gets no
		simulation flags. The next run to start sees them, so it is the first
		run whose outputs belong to a new owner. */
		if (g_tga_sim_ready.load(std::memory_order_relaxed)) {
			const uint64_t next = g_tga_sim_runs.load(std::memory_order_acquire) + 1;
			for (int i = 0; i < TGA_SIM_SLOTS; i++) {
				tga_sim_fill_inputs(in, g_tga_sim_owner[i], k);
				iplSourceSetInputs(g_tga_sim_src[i], IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS), &in);
				if (g_tga_sim_written[i] != g_tga_sim_owner[i]) {
					g_tga_sim_written[i] = g_tga_sim_owner[i];
					if (g_tga_sim_owner[i]) g_tga_sim_fresh[i].store(next, std::memory_order_release);
				}
			}
		}
		gate.unlock();
	} else {
		/* A run is in progress. Structural work waits for the next update and
		the thread is told not to start another run before then. Direct inputs
		may be written meanwhile (phonon.h: per-flag inputs need no
		synchronisation between the direct and reflection threads). */
		if (g_tga_sim_needs_commit || tga_scene_pending()) g_tga_sim_hold.store(true, std::memory_order_release);
		if (g_tga_sim_ready.load(std::memory_order_relaxed)) {
			for (int i = 0; i < TGA_SIM_SLOTS; i++) {
				if (!g_tga_sim_owner[i]) continue;
				tga_sim_fill_inputs(in, g_tga_sim_owner[i], k);
				iplSourceSetInputs(g_tga_sim_src[i], IPL_SIMULATIONFLAGS_DIRECT, &in);
			}
		}
	}

	/* Direct simulation on this thread, concurrently with a reflection run,
	which Steam Audio allows. Only the slots' sources take part. */
	if (g_tga_sim_ready.load(std::memory_order_relaxed) && g_tga_sim_count > 0) {
		IPLSimulationSharedInputs si{};
		si.listener = tga_sim_listener_space(k);
		iplSimulatorSetSharedInputs(g_tga_sim, IPL_SIMULATIONFLAGS_DIRECT, &si);
		iplSimulatorRunDirect(g_tga_sim);
	}
}
