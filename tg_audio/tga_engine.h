/* FMOD system ownership.
 *
 * The master channel group is left EMPTY on purpose: no EQ, no limiter, no
 * sanitizer. The previous engine put a three-band EQ and a one-second-release
 * limiter here, and a single peak reaching the limiter ducked the entire mix
 * for a second. legacy_sound, which sounded clean in this game, has nothing
 * on its master either. Nothing in this file attaches a DSP to the master,
 * and nothing later should.
 */

#pragma once
#include <fmod.h>
#include <fmod_errors.h>
#include <vector>
#include <thread>
#include <chrono>
#include "tga_phonon.h"

FMOD_SYSTEM* g_tga_system = nullptr;
static int g_tga_rate = 0;
static int g_tga_block = 0;

/* DEFERRED SOUND RELEASE.
 *
 * close() has to fade the channel for the same reason stop() does (measured:
 * a close while playing left a 0.4754 step where the legitimate maximum was
 * 0.0484), but releasing the FMOD_SOUND cuts the fading channel off and the
 * step comes straight back. So the sound is parked here with the channel that
 * is still fading on it, and released once that channel reports it has
 * stopped.
 *
 * The DSP is parked here too, and for a sharper reason. A DSP belongs to the
 * channel it was added to, so when stop() ends a channel the spatialiser has
 * to go with it. It cannot be released immediately - the channel is still
 * fading and would lose its spatialiser mid-fade - so it waits here with the
 * sound.
 *
 * MEASURED, and this is why it matters: keeping the DSP across a stop meant
 * that play() created a fresh channel while attach_dsp() saw a non-null dsp
 * and returned early, so the second and every later playback of a sound ran
 * with NO spatialiser at all - full level, no direction, no distance. Twenty
 * out-of-range sources churned through stop/play peaked at FULL SCALE where
 * they should have been silent. In a game that is every footstep, every shot
 * and every animal voice after its first play.
 *
 * Drained from load, play, close and tga_render. A game loop that only plays
 * and never loads would hold a few sounds longer than necessary; that is a
 * bounded delay, not a leak, and Phase 3 gives the game a per-frame call that
 * drains it.
 */
struct tga_pending_release {
	FMOD_SOUND* snd;
	FMOD_DSP* dsp;
	FMOD_CHANNEL* ch;
};
static std::vector<tga_pending_release> g_tga_pending;

static void tga_drain_pending(bool zorla) {
	if (!g_tga_system) { g_tga_pending.clear(); return; }
	for (size_t i = 0; i < g_tga_pending.size(); ) {
		bool bitti = zorla;
		if (!bitti) {
			FMOD_BOOL p = 0;
			if (!g_tga_pending[i].ch) bitti = true;
			else if (FMOD_Channel_IsPlaying(g_tga_pending[i].ch, &p) != FMOD_OK || !p) bitti = true;
		}
		if (bitti) {
			if (g_tga_pending[i].snd) FMOD_Sound_Release(g_tga_pending[i].snd);
			if (g_tga_pending[i].dsp) FMOD_DSP_Release(g_tga_pending[i].dsp);
			g_tga_pending.erase(g_tga_pending.begin() + i);
		} else {
			i++;
		}
	}
}

/* One init path for both the real device and the offline renderer, so the two
cannot drift apart. A test that ran through a different init than the game
would be measuring a different engine. */
static bool tga_engine_init_ex(FMOD_OUTPUTTYPE cikis, const char* wav) {
	if (g_tga_system) return true;
	if (FMOD_System_Create(&g_tga_system, FMOD_VERSION) != FMOD_OK) {
		g_tga_system = nullptr;
		return false;
	}
	if (FMOD_System_SetOutput(g_tga_system, cikis) != FMOD_OK) {
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return false;
	}
	/* The 512 here is MAXCHANNELS, not the block size. The block size is read
	back below with GetDSPBufferSize, and it is read rather than assumed
	because every Steam Audio effect is created for that many samples:
	guessing it would mean every effect in the engine is built for the wrong
	frame length. */
	if (FMOD_System_Init(g_tga_system, 512, FMOD_INIT_NORMAL, (void*)wav) != FMOD_OK) {
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return false;
	}
	FMOD_System_GetSoftwareFormat(g_tga_system, &g_tga_rate, nullptr, nullptr);
	unsigned int blocksize = 0;
	int numblocks = 0;
	FMOD_System_GetDSPBufferSize(g_tga_system, &blocksize, &numblocks);
	g_tga_block = (int)blocksize;
	/* Steam Audio is brought up with the engine, from the engine's real rate
	and block size. If it cannot be created the whole init fails: an engine
	that came up without a spatialiser would play everything flat and the only
	symptom would be "the HRTF stopped working", with no error anywhere. */
	if (!tga_phonon_init(g_tga_rate, g_tga_block)) {
		FMOD_System_Close(g_tga_system);
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		g_tga_rate = 0;
		g_tga_block = 0;
		return false;
	}
	return true;
}

static bool tga_engine_init() {
	return tga_engine_init_ex(FMOD_OUTPUTTYPE_AUTODETECT, nullptr);
}

/* Fades the master bus to silence before the engine goes away.
 *
 * MEASURED: shutting down while a sound played left a 0.4826 jump to zero at
 * exactly the moment shutdown was called, where the signal's own largest
 * legitimate per-sample change was 0.0484 - ten times the maximum, the same
 * defect class as an unfaded stop. The user reported this on the previous
 * engine as a pop when the game closed.
 *
 * This is a fade on the MASTER group, which is the one and only thing ever
 * attached there, and it is torn down immediately afterwards - the empty
 * master rule in the header comment is about the signal path of a RUNNING
 * engine, and this is the engine ending.
 *
 * The loop both advances the mixer and sleeps: update() is what renders the
 * fade in NRT mode, and the sleep is what lets a real device's audio thread
 * consume it. Doing only one of the two would work in only one of the two
 * modes - and an offline test that could not see the fade would have reported
 * this as still broken.
 */
static void tga_master_fade_out(int ms) {
	if (!g_tga_system || g_tga_rate <= 0 || ms <= 0) return;
	FMOD_CHANNELGROUP* master = nullptr;
	if (FMOD_System_GetMasterChannelGroup(g_tga_system, &master) != FMOD_OK || !master) return;
	unsigned long long clock = 0;
	if (FMOD_ChannelGroup_GetDSPClock(master, &clock, nullptr) != FMOD_OK) return;
	const unsigned long long n =
		(unsigned long long)g_tga_rate * (unsigned long long)ms / 1000ULL;
	FMOD_ChannelGroup_AddFadePoint(master, clock, 1.0f);
	FMOD_ChannelGroup_AddFadePoint(master, clock + n, 0.0f);
	int adim = 2;
	if (g_tga_block > 0) adim = (int)(n / (unsigned long long)g_tga_block) + 2;
	for (int i = 0; i < adim; i++) {
		FMOD_System_Update(g_tga_system);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
}

static void tga_engine_shutdown() {
	if (!g_tga_system) return;
	tga_master_fade_out(10);
	/* Force-release anything still waiting on a fade: FMOD_System_Close would
	invalidate those sounds and the pending entries would dangle. */
	tga_drain_pending(true);
	FMOD_System_Close(g_tga_system);
	FMOD_System_Release(g_tga_system);
	g_tga_system = nullptr;
	g_tga_rate = 0;
	g_tga_block = 0;
	/* After FMOD, because a DSP callback can still be running until the system
	is closed and it reads these objects. */
	tga_phonon_shutdown();
}

static bool tga_available() { return g_tga_system != nullptr; }
static int tga_sample_rate() { return g_tga_rate; }
static int tga_block_size() { return g_tga_block; }
