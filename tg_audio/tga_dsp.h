/* Per-sound DSP: mono downmix, then the binaural effect.
 *
 * WHY THE DSP IS HERE AND NOT IN THE GAME: the game updates positions on its
 * own thread and only when something changed - measured in this game, a walk
 * past a source ticked the sound pool 636 times and reached the engine 19
 * times, once per footstep. The DSP runs every mixer block. Anything that has
 * to change smoothly over time has to live here, because out there it simply
 * is not called.
 *
 * WHAT IS DELIBERATELY ABSENT: no distance curve of our own, no occlusion
 * filter of our own, no blend smoothing, no threshold bypass, no ring buffer.
 * Each of those existed in the previous engine and each was either eliminated
 * as a suspect or found guilty. Steam Audio owns these jobs.
 *
 * The input is downmixed to mono because that is what the chain feeds the
 * binaural effect, matching legacy_sound/sound.cpp:232 - the implementation
 * that sounded clean in this game.
 *
 * STATE OWNERSHIP: FMOD's DSP create callback takes no user argument, so the
 * state cannot be handed to it. The state is therefore built in
 * tga_dsp_create and attached with FMOD_DSP_SetUserData; the callbacks read
 * it back with FMOD_DSP_GETUSERDATA. There is no create callback at all.
 */

#pragma once
#include <fmod.h>
#include <string.h>
#include <atomic>
#include "tga_phonon.h"
#include "tga_space.h"

/* How many blocks took the pass-through branch.
 *
 * The pass-through is a safety net, not a mode: a positioned sound that keeps
 * landing there is playing with no direction at all. That exact failure
 * already happened once - a mono source gave FMOD a 1-channel chain, the
 * branch fired on every block, and the sound played dead centre while every
 * other test passed. A counter turns that silent degradation into something a
 * test can assert on. */
static std::atomic<unsigned int> g_tga_passthrough{0};

struct tga_dsp_state {
	tga_space_snapshot* space;
	IPLBinauralEffect binaural;
	IPLAudioBuffer mono_in;
	IPLAudioBuffer stereo_out;
	int frame;

	tga_dsp_state() : space(nullptr), binaural(nullptr), mono_in{}, stereo_out{}, frame(0) {}
};

static FMOD_RESULT F_CALL tga_dsp_release_cb(FMOD_DSP_STATE* dsp_state) {
	tga_dsp_state* st = nullptr;
	if (FMOD_DSP_GETUSERDATA(dsp_state, (void**)&st) != FMOD_OK || !st) return FMOD_OK;
	if (st->mono_in.data) iplAudioBufferFree(g_tga_ipl, &st->mono_in);
	if (st->stereo_out.data) iplAudioBufferFree(g_tga_ipl, &st->stereo_out);
	if (st->binaural) iplBinauralEffectRelease(&st->binaural);
	delete st;
	return FMOD_OK;
}

static FMOD_RESULT F_CALL tga_dsp_read_cb(FMOD_DSP_STATE* dsp_state,
	float* inbuffer, float* outbuffer, unsigned int length,
	int inchannels, int* outchannels) {

	tga_dsp_state* st = nullptr;
	FMOD_DSP_GETUSERDATA(dsp_state, (void**)&st);

	const int outch = (outchannels && *outchannels > 0) ? *outchannels : 0;
	if (!st || !st->binaural || !g_tga_hrtf || outch != 2 || (int)length > st->frame) {
		/* PASS THROUGH, never silence. If an assumption here is wrong the
		result should be an unspatialised sound - audible as "no direction" -
		rather than a dropout. A dropout in a game played by ear reads as the
		source vanishing, which is worse than it being in the wrong place, and
		it is also far harder to diagnose. */
		g_tga_passthrough.fetch_add(1, std::memory_order_relaxed);
		if (outch > 0) {
			const int n = (inchannels < outch) ? inchannels : outch;
			for (unsigned int i = 0; i < length; i++) {
				for (int c = 0; c < outch; c++) {
					outbuffer[i * outch + c] =
						(c < n) ? inbuffer[i * inchannels + c] : 0.0f;
				}
			}
		}
		return FMOD_OK;
	}

	/* Downmix to mono. */
	const float inv = (inchannels > 0) ? (1.0f / (float)inchannels) : 1.0f;
	for (unsigned int i = 0; i < length; i++) {
		float acc = 0.0f;
		for (int c = 0; c < inchannels; c++) acc += inbuffer[i * inchannels + c];
		st->mono_in.data[0][i] = acc * inv;
	}
	st->mono_in.numSamples = (int)length;
	st->stereo_out.numSamples = (int)length;

	float dx = 0.0f, dy = 0.0f, dz = -1.0f;
	if (st->space) {
		tga_relative_direction(
			st->space->x.load(std::memory_order_relaxed),
			st->space->y.load(std::memory_order_relaxed),
			st->space->z.load(std::memory_order_relaxed),
			dx, dy, dz);
	}

	IPLBinauralEffectParams bp{};
	bp.direction = IPLVector3{ dx, dy, dz };
	bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
	/* Fixed at 1: there is no blend parameter in this engine. The previous one
	drove spatialBlend from distance and smoothed it, and that smoothing was
	the first confirmed cause of the crackle. */
	bp.spatialBlend = 1.0f;
	bp.hrtf = g_tga_hrtf;
	iplBinauralEffectApply(st->binaural, &bp, &st->mono_in, &st->stereo_out);

	for (unsigned int i = 0; i < length; i++) {
		outbuffer[i * 2 + 0] = st->stereo_out.data[0][i];
		outbuffer[i * 2 + 1] = st->stereo_out.data[1][i];
	}
	return FMOD_OK;
}

static unsigned int tga_passthrough_count() {
	return g_tga_passthrough.load(std::memory_order_relaxed);
}
static void tga_passthrough_reset() {
	g_tga_passthrough.store(0, std::memory_order_relaxed);
}

static FMOD_DSP_DESCRIPTION g_tga_dsp_desc{};

static void tga_dsp_init_desc() {
	g_tga_dsp_desc = FMOD_DSP_DESCRIPTION{};
	g_tga_dsp_desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
	strncpy(g_tga_dsp_desc.name, "tg_audio spatialiser", sizeof(g_tga_dsp_desc.name) - 1);
	g_tga_dsp_desc.version = 1;
	g_tga_dsp_desc.numinputbuffers = 1;
	g_tga_dsp_desc.numoutputbuffers = 1;
	/* No create callback; see the state ownership note at the top. */
	g_tga_dsp_desc.create = nullptr;
	g_tga_dsp_desc.release = tga_dsp_release_cb;
	g_tga_dsp_desc.read = tga_dsp_read_cb;
}

static bool tga_dsp_create(FMOD_DSP** out, tga_space_snapshot* space) {
	if (!g_tga_system || !tga_phonon_ready() || !out) return false;
	tga_dsp_state* st = new tga_dsp_state();
	st->space = space;
	st->frame = g_tga_ipl_settings.frameSize;

	IPLBinauralEffectSettings bs{};
	bs.hrtf = g_tga_hrtf;
	if (iplBinauralEffectCreate(g_tga_ipl, &g_tga_ipl_settings, &bs, &st->binaural)
		!= IPL_STATUS_SUCCESS) {
		delete st;
		return false;
	}
	iplAudioBufferAllocate(g_tga_ipl, 1, st->frame, &st->mono_in);
	iplAudioBufferAllocate(g_tga_ipl, 2, st->frame, &st->stereo_out);

	FMOD_DSP* dsp = nullptr;
	if (FMOD_System_CreateDSP(g_tga_system, &g_tga_dsp_desc, &dsp) != FMOD_OK) {
		iplAudioBufferFree(g_tga_ipl, &st->mono_in);
		iplAudioBufferFree(g_tga_ipl, &st->stereo_out);
		iplBinauralEffectRelease(&st->binaural);
		delete st;
		return false;
	}
	FMOD_DSP_SetUserData(dsp, st);
	/* FORCE STEREO OUTPUT.
	
	Without this a mono sound is never spatialised. FMOD gives a plugin DSP
	the channel count its chain computed, and for a mono source that is 1, so
	the read callback took its pass-through branch every block and the sound
	played dead centre. Measured: a mono source at 10 units to the right came
	out at +0.00 dB left-to-right while the same test with a stereo file
	showed the direction correctly.
	
	A binaural effect always produces 2 channels, so the DSP's output format
	is stereo by nature and this just tells FMOD so. */
	FMOD_DSP_SetChannelFormat(dsp, 0, 2, FMOD_SPEAKERMODE_STEREO);
	*out = dsp;
	return true;
}
