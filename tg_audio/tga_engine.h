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

FMOD_SYSTEM* g_tga_system = nullptr;
static int g_tga_rate = 0;
static int g_tga_block = 0;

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
	return true;
}

static bool tga_engine_init() {
	return tga_engine_init_ex(FMOD_OUTPUTTYPE_AUTODETECT, nullptr);
}

static void tga_engine_shutdown() {
	if (!g_tga_system) return;
	FMOD_System_Close(g_tga_system);
	FMOD_System_Release(g_tga_system);
	g_tga_system = nullptr;
	g_tga_rate = 0;
	g_tga_block = 0;
}

static bool tga_available() { return g_tga_system != nullptr; }
static int tga_sample_rate() { return g_tga_rate; }
static int tga_block_size() { return g_tga_block; }
