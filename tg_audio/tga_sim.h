/* The Steam Audio simulator: listener frame, reflection slots and threads.
 *
 * BUILT LAZILY. Nothing is built at engine init while sound_reflections is
 * false: the simulator and its source pool are created by the first
 * sound_reflections = true (or at init when it is already true), sized from
 * the four script settings below. Changing a setting that sizes the
 * simulator (rays, duration, sources) rebuilds it on the spot; bounces is a
 * per-run input and needs nothing. 39_yansima prints the private bytes with
 * and without it.
 *
 * TWO THREADS SIMULATE, AND A GATE KEEPS THEM APART.
 *   game thread        tga_sim_update(), once per frame from tga_update and
 *                      once per call from tga_render: scene commit, simulator
 *                      commit, the nearest-N selection, publishing each slot's
 *                      position, DIRECT inputs and iplSimulatorRunDirect.
 *   reflection thread  tga_sim_thread_main(): reads the published slots and
 *                      the listener atomics, sets its own REFLECTIONS source
 *                      and shared inputs, then iplSimulatorRunReflections.
 * Steam Audio forbids iplSimulatorCommit and iplSimulatorSetScene while ANY
 * simulation runs, and the scene's meshes are traced inside a run. So every
 * structural change - mesh add/remove/release, iplSceneCommit, SetScene,
 * iplSimulatorCommit - happens on the game thread while it holds
 * g_tga_sim_gate, and the reflection thread holds the same gate for the whole
 * of each run. Scene EDITS touch no Steam Audio object at all (tga_scene.h
 * retires meshes and leaves the work to the commit), so an edit made while a
 * run is in progress is simply committed by a later update.
 *
 * REFLECTION INPUTS NEVER WAIT FOR THE GATE. Positions and owners are
 * published per slot through atomics every frame, and the reflection thread
 * hands them to Steam Audio itself right before each run (phonon.h: each
 * thread sets the inputs of its own simulation flag). An earlier version set
 * them only on frames that won a try_lock, so with long runs most frames
 * delivered nothing.
 *
 * THE GAME THREAD NEVER WAITS ON A RUN. tga_update only try_locks the gate.
 * When that fails and a commit is pending, it raises g_tga_sim_hold; the
 * reflection thread starts no run while the flag is set, so the very next
 * frame gets the gate. At most one run can still start after the flag is
 * raised, so a scene change is delayed by at most that run plus a frame -
 * never lost and never raced. tga_render (offline tests only) does lock and
 * wait, which keeps an offline render deterministic about when a commit lands.
 * The thread sleeps on a condition variable while reflections are off, the
 * scene is not committed yet or a commit is held - it does not poll.
 *
 * THE SOURCES ARE A FIXED POOL, created with the simulator and never added or
 * removed afterwards: a source built for order-2 convolution carries a large
 * impulse response, and creating one per footstep would be an allocation
 * storm plus an iplSimulatorCommit per play. Each positioned sound registers
 * its space snapshot here (tga_sim_attach) and the game thread hands the
 * nearest sound_reflection_sources of them a slot each frame. The audio
 * thread finds a sound's source as g_tga_sim_src[space->refl_slot].
 *
 * SLOT GENERATIONS. Every assignment or release of a slot takes a new number
 * from one monotonic counter (g_tga_slot_gen). The thread records the number
 * it saw for each slot when it set that slot's inputs and, after the run,
 * publishes it as the generation the slot's outputs belong to
 * (g_tga_slot_out). The audio thread trusts a slot's impulse response only
 * when the two are equal. Comparing owner pointers instead (the previous
 * version) missed a sound that got the SAME slot back - stop() then play()
 * takes the lowest free index - and an address reused by a new snapshot: the
 * slot was never republished and stayed stale for good.
 *
 * TEARING THE POOL DOWN WHILE FMOD RUNS (a rebuild). The audio thread brackets
 * every pool access with tga_sim_enter/tga_sim_leave: it counts itself in
 * (g_tga_sim_inuse) and then checks g_tga_sim_live. The game thread clears
 * live, waits for the count to reach zero - an audio callback holds it for
 * microseconds - and only then releases anything. Both sides use seq_cst, so
 * a callback that counted itself in after the wait sees live false.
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
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif
#include "tga_phonon.h"
#include "tga_scene.h"
#include "tga_space.h"

static const int TGA_SIM_SLOTS = 64;

struct tga_sim_entry {
	std::shared_ptr<tga_space_snapshot> space;
	/* The channel the spatialiser sits on. FMOD channel handles are checked
	handles, so a dead one answers with an error rather than crashing. */
	FMOD_CHANNEL* ch = nullptr;
	int slot = -1;
	float d2 = 0.0f;
};

static IPLSimulator g_tga_sim = nullptr;
/* The pool. Written only while g_tga_sim_live is false and no audio callback
is inside tga_sim_enter/leave, and while the reflection thread is joined. */
static IPLSource g_tga_sim_src[TGA_SIM_SLOTS] = {};
/* Per slot, published by the game thread for the reflection thread: position
in game units (scaled by the thread), whether an owner holds it, and the
generation of its current assignment. Position first, generation last
(release), so a thread that reads the generation (acquire) sees at least
that assignment's position. */
static std::atomic<float> g_tga_slot_x[TGA_SIM_SLOTS];
static std::atomic<float> g_tga_slot_y[TGA_SIM_SLOTS];
static std::atomic<float> g_tga_slot_z[TGA_SIM_SLOTS];
static std::atomic<bool> g_tga_slot_on[TGA_SIM_SLOTS];
static std::atomic<uint64_t> g_tga_slot_gen[TGA_SIM_SLOTS];
/* The generation the slot's simulated outputs belong to (reflection thread). */
static std::atomic<uint64_t> g_tga_slot_out[TGA_SIM_SLOTS];
/* Game thread: the monotonic generation counter and who holds each slot. */
static uint64_t g_tga_slot_next = 0;
static tga_space_snapshot* g_tga_sim_owner[TGA_SIM_SLOTS] = {};
static std::vector<tga_sim_entry> g_tga_sim_reg;
static std::vector<int> g_tga_sim_order;
static int g_tga_sim_count = 0;

static std::mutex g_tga_sim_gate;
static std::mutex g_tga_sim_cv_m;
static std::condition_variable g_tga_sim_cv;
static std::atomic<bool> g_tga_sim_hold{false};
static std::atomic<bool> g_tga_sim_quit{false};
/* Set once SetScene and a simulator commit have happened: before that nothing
may run. */
static std::atomic<bool> g_tga_sim_ready{false};
/* Audio-thread access to the pool, see the header. */
static std::atomic<bool> g_tga_sim_live{false};
static std::atomic<int> g_tga_sim_inuse{0};
/* Bumped by every build. An IR a DSP kept from an older epoch points into a
released pool and must not be used. */
static std::atomic<unsigned int> g_tga_sim_epoch{0};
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

/* ---- the reflection settings ----
 *
 * MEASURED, not taken from the plan: the plan's 2048 rays / 32 bounces /
 * 2.0 s took 1.5-2.1 s per run at 64 sources on this machine (4 cores, 2
 * simulation threads), so a sound's reflections were up to two seconds old.
 * The cost is dominated by the impulse-response length times the number of
 * sources, not by the rays: at 64 sources even 512 rays / 8 bounces took
 * ~350 ms at 1.0 s and ~660 ms at 2.0 s. The defaults, 512 / 8 / 0.5 s / 64,
 * are the cheapest point whose 64-source run stays under 250 ms (~170 ms)
 * while 39_yansima's tail and direction checks still pass; the grid is in the
 * Task 3 report.
 *
 * MEMORY scales the same way: the simulator keeps each source's IR, so 64
 * sources at 1.0 s measured +869 MB of private bytes, and every positioned
 * sound's own reflection effect holds its share of the IR length too.
 *
 * All four are script properties so the values can be tuned by ear.
 * Out-of-range values are clamped. */
static std::atomic<int> g_tga_refl_rays{512};
static std::atomic<int> g_tga_refl_bounces{8};
static std::atomic<float> g_tga_refl_duration{0.5f};
static std::atomic<int> g_tga_refl_sources{64};
/* What the live simulator was built with. The reflection thread and the
audio thread read these, never the settings above, so a setting changed
between a rebuild's join and its recreate can never exceed what was built. */
static std::atomic<int> g_tga_sim_built_rays{0};
static std::atomic<float> g_tga_sim_built_duration{0.0f};
static std::atomic<int> g_tga_sim_cap{0};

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

/* ---- the condition variable ---- */

/* Called after any change to what the thread waits for (reflections on,
ready, hold cleared, quit). Taking the mutex before notifying closes the
window in which the thread has checked the predicate but not yet slept. */
static void tga_sim_wake() {
	{ std::lock_guard<std::mutex> l(g_tga_sim_cv_m); }
	g_tga_sim_cv.notify_all();
}

/* ---- audio-thread access ---- */

static inline bool tga_sim_enter() {
	g_tga_sim_inuse.fetch_add(1, std::memory_order_seq_cst);
	if (!g_tga_sim_live.load(std::memory_order_seq_cst)) {
		g_tga_sim_inuse.fetch_sub(1, std::memory_order_seq_cst);
		return false;
	}
	return true;
}
static inline void tga_sim_leave() { g_tga_sim_inuse.fetch_sub(1, std::memory_order_seq_cst); }

/* Between tga_sim_enter and tga_sim_leave only. The slot's impulse response,
or null while the slot's outputs still belong to an earlier assignment (or
to nobody). */
static inline IPLReflectionEffectIR tga_sim_slot_ir(int slot) {
	if (slot < 0 || slot >= TGA_SIM_SLOTS) return nullptr;
	IPLSource src = g_tga_sim_src[slot];
	if (!src) return nullptr;
	const uint64_t g = g_tga_slot_gen[slot].load(std::memory_order_acquire);
	if (g == 0 || g_tga_slot_out[slot].load(std::memory_order_acquire) != g) return nullptr;
	IPLSimulationOutputs o{};
	iplSourceGetOutputs(src, IPL_SIMULATIONFLAGS_REFLECTIONS, &o);
	return o.reflections.ir;
}

/* Diagnostic (game thread): the sound holds a slot and a run has covered its
current assignment. */
static bool tga_sim_slot_ready(const tga_space_snapshot* sp) {
	if (!sp || !g_tga_sim) return false;
	const int slot = sp->refl_slot.load(std::memory_order_relaxed);
	if (slot < 0 || slot >= TGA_SIM_SLOTS) return false;
	const uint64_t g = g_tga_slot_gen[slot].load(std::memory_order_acquire);
	return g != 0 && g_tga_slot_out[slot].load(std::memory_order_acquire) == g;
}

/* ---- script settings ---- */

static void tga_sim_build();
static void tga_sim_rebuild();

static bool tga_get_reflections() { return g_tga_reflections.load(std::memory_order_relaxed); }
/* The first true builds the simulator if the engine is up; engine init builds
it otherwise. */
static void tga_set_reflections(bool v) {
	g_tga_reflections.store(v, std::memory_order_relaxed);
	if (v && !g_tga_sim && tga_phonon_ready()) tga_sim_build();
	tga_sim_wake();
}
static float tga_get_reflection_gain() { return g_tga_reflection_gain.load(std::memory_order_relaxed); }
/* Negative or non-finite is ignored, the same contract as sound_scene_scale. */
static void tga_set_reflection_gain(float g) {
	if (!std::isfinite(g) || g < 0.0f) return;
	g_tga_reflection_gain.store(g, std::memory_order_relaxed);
}

static int tga_get_reflection_rays() { return g_tga_refl_rays.load(std::memory_order_relaxed); }
static void tga_set_reflection_rays(int v) {
	v = v < 64 ? 64 : (v > 8192 ? 8192 : v);
	if (g_tga_refl_rays.exchange(v) != v) tga_sim_rebuild();
}
static int tga_get_reflection_bounces() { return g_tga_refl_bounces.load(std::memory_order_relaxed); }
static void tga_set_reflection_bounces(int v) {
	g_tga_refl_bounces.store(v < 1 ? 1 : (v > 64 ? 64 : v), std::memory_order_relaxed);
}
static float tga_get_reflection_duration() { return g_tga_refl_duration.load(std::memory_order_relaxed); }
static void tga_set_reflection_duration(float v) {
	if (!std::isfinite(v)) return;
	v = v < 0.1f ? 0.1f : (v > 2.0f ? 2.0f : v);
	if (g_tga_refl_duration.exchange(v) != v) tga_sim_rebuild();
}
static int tga_get_reflection_sources() { return g_tga_refl_sources.load(std::memory_order_relaxed); }
static void tga_set_reflection_sources(int v) {
	v = v < 1 ? 1 : (v > TGA_SIM_SLOTS ? TGA_SIM_SLOTS : v);
	if (g_tga_refl_sources.exchange(v) != v) tga_sim_rebuild();
}

static int tga_reflection_source_count() { return g_tga_sim_count; }
static uint64_t tga_sim_reflection_runs() { return g_tga_sim_runs.load(std::memory_order_acquire); }
static bool tga_sim_exists() { return g_tga_sim != nullptr; }

/* Diagnostic: this process's private bytes, MB. */
static double tga_private_mb() {
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS_EX pmc{};
	pmc.cb = sizeof(pmc);
	if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
		return (double)pmc.PrivateUsage / (1024.0 * 1024.0);
#endif
	return 0.0;
}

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
	g_tga_slot_on[e.slot].store(false, std::memory_order_relaxed);
	g_tga_slot_gen[e.slot].store(++g_tga_slot_next, std::memory_order_release);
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

static void tga_sim_publish(int slot, const tga_space_snapshot* sp) {
	g_tga_slot_x[slot].store(sp->x.load(std::memory_order_relaxed), std::memory_order_relaxed);
	g_tga_slot_y[slot].store(sp->y.load(std::memory_order_relaxed), std::memory_order_relaxed);
	g_tga_slot_z[slot].store(sp->z.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

/* The nearest g_tga_sim_cap registered sounds get a slot. Bookkeeping only;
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
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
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
	if (n > (size_t)cap) {
		g_tga_sim_order.resize(n);
		for (size_t i = 0; i < n; i++) g_tga_sim_order[i] = (int)i;
		std::nth_element(g_tga_sim_order.begin(), g_tga_sim_order.begin() + (cap - 1), g_tga_sim_order.end(),
			[](int a, int b) { return g_tga_sim_reg[a].d2 < g_tga_sim_reg[b].d2; });
		limit = g_tga_sim_reg[g_tga_sim_order[cap - 1]].d2;
		cut = true;
	}
	/* Ties at the threshold could select more than cap; the free-slot scan
	below simply runs out, which is the "beyond N gets none" rule. Losers are
	freed first so their slots are available to the winners. */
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
		while (next_free < cap && g_tga_sim_owner[next_free]) next_free++;
		if (next_free >= cap) break;
		e.slot = next_free;
		g_tga_sim_owner[next_free] = e.space.get();
		tga_sim_publish(next_free, e.space.get());
		g_tga_slot_on[next_free].store(true, std::memory_order_relaxed);
		g_tga_slot_gen[next_free].store(++g_tga_slot_next, std::memory_order_release);
		e.space->refl_slot.store(next_free, std::memory_order_relaxed);
		g_tga_sim_count++;
	}
}

/* ---- source inputs ---- */

/* Direct: occlusion, transmission and air absorption only. Distance
attenuation stays tg_audio's own curve in both direct modes. */
static void tga_sim_fill_inputs(IPLSimulationInputs& in, bool on, float x, float y, float z, float k) {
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
	if (!on || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
	in.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
	in.source.origin = IPLVector3{x * k, y * k, z * k};
}

/* ---- reflection thread ---- */

static void tga_sim_thread_main() {
	uint64_t seen[TGA_SIM_SLOTS];
	IPLSimulationInputs in;
	for (;;) {
		{
			std::unique_lock<std::mutex> l(g_tga_sim_cv_m);
			g_tga_sim_cv.wait(l, [] {
				return g_tga_sim_quit.load(std::memory_order_acquire)
					|| (g_tga_reflections.load(std::memory_order_relaxed)
						&& g_tga_sim_ready.load(std::memory_order_acquire)
						&& !g_tga_sim_hold.load(std::memory_order_acquire));
			});
		}
		if (g_tga_sim_quit.load(std::memory_order_acquire)) break;
		{
			std::lock_guard<std::mutex> lock(g_tga_sim_gate);
			if (g_tga_sim_quit.load(std::memory_order_acquire)) break;
			if (!g_tga_sim_hold.load(std::memory_order_acquire) && g_tga_sim_ready.load(std::memory_order_acquire)) {
				const float k = g_tga_sim_scale.load(std::memory_order_relaxed);
				const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
				/* REFLECTIONS inputs, this thread's own. The generation is read
				before the position, so the position is at least that
				assignment's; a newer owner's position under an older generation
				only produces outputs the audio thread will not trust. */
				for (int i = 0; i < cap; i++) {
					seen[i] = g_tga_slot_gen[i].load(std::memory_order_acquire);
					tga_sim_fill_inputs(in, g_tga_slot_on[i].load(std::memory_order_relaxed),
						g_tga_slot_x[i].load(std::memory_order_relaxed),
						g_tga_slot_y[i].load(std::memory_order_relaxed),
						g_tga_slot_z[i].load(std::memory_order_relaxed), k);
					iplSourceSetInputs(g_tga_sim_src[i], IPL_SIMULATIONFLAGS_REFLECTIONS, &in);
				}
				/* The listener is read fresh from the atomics, so a run never
				uses a stale frame. */
				IPLSimulationSharedInputs si{};
				si.listener = tga_sim_listener_space(k);
				si.numRays = g_tga_sim_built_rays.load(std::memory_order_relaxed);
				si.numBounces = g_tga_refl_bounces.load(std::memory_order_relaxed);
				si.duration = g_tga_sim_built_duration.load(std::memory_order_relaxed);
				si.order = 2;
				si.irradianceMinDistance = 1.0f;
				iplSimulatorSetSharedInputs(g_tga_sim, IPL_SIMULATIONFLAGS_REFLECTIONS, &si);
				const auto t0 = std::chrono::steady_clock::now();
				iplSimulatorRunReflections(g_tga_sim);
				g_tga_sim_run_us.store((unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
				for (int i = 0; i < cap; i++) g_tga_slot_out[i].store(seen[i], std::memory_order_release);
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

/* Joins the thread, shuts the audio thread out of the pool, frees every slot
and releases the sources and the simulator. keep_registry: a rebuild keeps
the registered sounds (their channels are alive) so the new pool can hand
them slots; an engine shutdown drops them with FMOD. */
static void tga_sim_teardown(bool keep_registry) {
	if (g_tga_sim_thread.joinable()) {
		g_tga_sim_quit.store(true, std::memory_order_release);
		tga_sim_wake();
		g_tga_sim_thread.join();
	}
	g_tga_sim_quit.store(false, std::memory_order_release);
	g_tga_sim_live.store(false, std::memory_order_seq_cst);
	while (g_tga_sim_inuse.load(std::memory_order_seq_cst) != 0) std::this_thread::yield();
	for (size_t i = 0; i < g_tga_sim_reg.size(); i++) tga_sim_free_slot(g_tga_sim_reg[i]);
	if (!keep_registry) {
		for (size_t i = 0; i < g_tga_sim_reg.size(); i++) g_tga_sim_reg[i].space->sim_reg = -1;
		g_tga_sim_reg.clear();
	}
	g_tga_sim_count = 0;
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		g_tga_sim_owner[i] = nullptr;
		g_tga_slot_on[i].store(false, std::memory_order_relaxed);
		g_tga_slot_gen[i].store(++g_tga_slot_next, std::memory_order_release);
	}
	tga_sim_release_objects();
	g_tga_sim_ready.store(false, std::memory_order_release);
	g_tga_sim_hold.store(false, std::memory_order_release);
	g_tga_sim_cap.store(0, std::memory_order_relaxed);
	g_tga_sim_scene = nullptr;
	g_tga_sim_scene_gen = 0;
	g_tga_sim_needs_commit = false;
}

/* Game thread, engine up. A simulator that cannot be built leaves the engine
working without reflections: never a failure. */
static void tga_sim_build() {
	if (g_tga_sim || !tga_phonon_ready()) return;
	const int rays = g_tga_refl_rays.load(std::memory_order_relaxed);
	const float dur = g_tga_refl_duration.load(std::memory_order_relaxed);
	const int cap = g_tga_refl_sources.load(std::memory_order_relaxed);
	IPLSimulationSettings ss{};
	ss.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
	ss.sceneType = IPL_SCENETYPE_DEFAULT;
	ss.reflectionType = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
	ss.maxNumOcclusionSamples = 16;
	ss.maxNumRays = rays;
	ss.numDiffuseSamples = 128;
	ss.maxDuration = dur;
	ss.maxOrder = 2;
	ss.maxNumSources = cap;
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
	for (int i = 0; i < cap; i++) {
		IPLSourceSettings srs{};
		srs.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_DIRECT | IPL_SIMULATIONFLAGS_REFLECTIONS);
		if (iplSourceCreate(g_tga_sim, &srs, &g_tga_sim_src[i]) != IPL_STATUS_SUCCESS) {
			g_tga_sim_src[i] = nullptr;
			tga_sim_release_objects();
			return;
		}
		/* Takes effect at the first simulator commit, which waits for a
		scene. */
		iplSourceAdd(g_tga_sim_src[i], g_tga_sim);
		g_tga_sim_owner[i] = nullptr;
		g_tga_slot_on[i].store(false, std::memory_order_relaxed);
	}
	g_tga_sim_built_rays.store(rays, std::memory_order_relaxed);
	g_tga_sim_built_duration.store(dur, std::memory_order_relaxed);
	g_tga_sim_cap.store(cap, std::memory_order_relaxed);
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
		g_tga_sim_cap.store(0, std::memory_order_relaxed);
		return;
	}
	g_tga_sim_epoch.fetch_add(1, std::memory_order_relaxed);
	g_tga_sim_live.store(true, std::memory_order_seq_cst);
}

/* A size-affecting setting changed: rebuild with the new size, keeping the
registered sounds. Blocks for at most the run in progress. */
static void tga_sim_rebuild() {
	if (!g_tga_sim) return;
	tga_sim_teardown(true);
	tga_sim_build();
}

/* Engine init: builds only when reflections are already wanted. */
static void tga_sim_start() {
	if (g_tga_reflections.load(std::memory_order_relaxed)) tga_sim_build();
}

/* Called before tga_scene_release_phonon, after FMOD_System_Close: nothing
simulates while the sources, the simulator and then the scene go. Every
registered sound loses its slot and its registration - its spatialiser is
already gone with the FMOD system. */
static void tga_sim_stop() {
	tga_sim_teardown(false);
}

/* A PROCESS THAT EXITS WITH THE ENGINE STILL UP. A game may call exit()
without tga_engine_shutdown, and a joinable std::thread destroyed by the
static destructors calls std::terminate - a crash on every such exit. By then
(ExitProcess, DLL detach) Windows has already ended the thread, and joining
under the loader lock is a deadlock hazard, so the guard detaches instead.
THIS COVERS PROCESS EXIT ONLY. A FreeLibrary of the plugin with the engine
still up is not covered: the thread would still be running code that is
being unmapped. NVGT never unloads a plugin before exit, and
tga_engine_shutdown joins the thread properly. */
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
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
	/* Every owner's position, every frame, for the reflection thread. */
	for (int i = 0; i < cap; i++)
		if (g_tga_sim_owner[i]) tga_sim_publish(i, g_tga_sim_owner[i]);

	std::unique_lock<std::mutex> gate(g_tga_sim_gate, std::defer_lock);
	if (wait) gate.lock();
	else (void)gate.try_lock();
	if (gate.owns_lock()) {
		const bool was_held = g_tga_sim_hold.exchange(false, std::memory_order_acq_rel);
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
		bool now_ready = false;
		if (commit && g_tga_sim_scene) {
			iplSimulatorCommit(g_tga_sim);
			g_tga_sim_needs_commit = false;
			now_ready = !g_tga_sim_ready.exchange(true, std::memory_order_acq_rel);
		}
		gate.unlock();
		if (was_held || now_ready) tga_sim_wake();
	} else {
		/* A run is in progress. Structural work waits for the next update and
		the thread is told not to start another run before then. */
		if (g_tga_sim_needs_commit || tga_scene_pending()) g_tga_sim_hold.store(true, std::memory_order_release);
	}

	/* DIRECT inputs and the direct simulation, on this thread, concurrently
	with a reflection run, which Steam Audio allows (per-flag inputs need no
	synchronisation between the two threads). Only the slots' sources take
	part; a free slot gets no simulation flags. */
	if (g_tga_sim_ready.load(std::memory_order_relaxed)) {
		IPLSimulationInputs in;
		for (int i = 0; i < cap; i++) {
			const tga_space_snapshot* o = g_tga_sim_owner[i];
			tga_sim_fill_inputs(in, o != nullptr,
				o ? o->x.load(std::memory_order_relaxed) : 0.0f,
				o ? o->y.load(std::memory_order_relaxed) : 0.0f,
				o ? o->z.load(std::memory_order_relaxed) : 0.0f, k);
			iplSourceSetInputs(g_tga_sim_src[i], IPL_SIMULATIONFLAGS_DIRECT, &in);
		}
		if (g_tga_sim_count > 0) {
			IPLSimulationSharedInputs si{};
			si.listener = tga_sim_listener_space(k);
			iplSimulatorSetSharedInputs(g_tga_sim, IPL_SIMULATIONFLAGS_DIRECT, &si);
			iplSimulatorRunDirect(g_tga_sim);
		}
	}
}
