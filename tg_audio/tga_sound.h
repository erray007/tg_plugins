/* The script-facing sound type.
 *
 * Volume is in dB with 0 meaning full scale, because that is what the game's
 * scripts already pass. Playback uses FMOD's own volume ramping on start and
 * stop: a channel that begins or ends at full amplitude produces a step, and
 * a step is a click.
 *
 * NOTE for scripts: NVGT has a built-in sound type of its own. A script that
 * wants THIS one must open with `#pragma namespace sound upcoming`, which
 * moves the built-in type out of the global namespace. Without that line a
 * script silently gets NVGT's sound and never touches this engine at all.
 */

#pragma once
#include <string>
#include <cmath>
#include "tga_engine.h"

static float tga_db_to_linear(double db) {
	if (db <= -100.0) return 0.0f;
	return (float)pow(10.0, db / 20.0);
}

struct tga_sound {
	int refcount;
	FMOD_SOUND* snd;
	FMOD_CHANNEL* channel;
	std::string path;
	double volume_db;

	tga_sound() : refcount(1), snd(nullptr), channel(nullptr), volume_db(0.0) {}

	void add_ref() { refcount++; }
	void release() { if (--refcount < 1) { close(); delete this; } }

	bool load(const std::string& p) {
		if (!g_tga_system) return false;
		close();
		if (FMOD_System_CreateSound(g_tga_system, p.c_str(),
			FMOD_LOOP_OFF | FMOD_2D, nullptr, &snd) != FMOD_OK) {
			snd = nullptr;
			return false;
		}
		path = p;
		return true;
	}

	bool close() {
		/* FMOD_System_Close invalidates every sound and channel the system
		owns, so once the engine is gone these handles dangle and must be
		dropped WITHOUT calling FMOD. Measured: a sound still loaded at
		shutdown threw a system exception here when the script released its
		handle at teardown. Every accessor below carries the same guard. */
		if (!g_tga_system) { channel = nullptr; snd = nullptr; path.clear(); return true; }
		if (channel) { FMOD_Channel_Stop(channel); channel = nullptr; }
		if (snd) { FMOD_Sound_Release(snd); snd = nullptr; }
		path.clear();
		return true;
	}

	bool play() {
		if (!g_tga_system || !snd) return false;
		if (FMOD_System_PlaySound(g_tga_system, snd, nullptr, true, &channel) != FMOD_OK) {
			channel = nullptr;
			return false;
		}
		FMOD_Channel_SetVolume(channel, tga_db_to_linear(volume_db));
		/* Ramp enabled: FMOD interpolates the gain over the first block rather
		than applying it as a step. */
		FMOD_Channel_SetVolumeRamp(channel, 1);
		return FMOD_Channel_SetPaused(channel, false) == FMOD_OK;
	}

	bool stop() {
		if (!g_tga_system) { channel = nullptr; return false; }
		if (!channel) return false;
		FMOD_Channel_Stop(channel);
		channel = nullptr;
		return true;
	}

	bool active() const { return snd != nullptr; }

	bool playing() const {
		if (!g_tga_system || !channel) return false;
		FMOD_BOOL p = 0;
		if (FMOD_Channel_IsPlaying(channel, &p) != FMOD_OK) return false;
		return p != 0;
	}

	double length() const {
		if (!g_tga_system || !snd) return 0.0;
		unsigned int ms = 0;
		if (FMOD_Sound_GetLength(snd, &ms, FMOD_TIMEUNIT_MS) != FMOD_OK) return 0.0;
		return (double)ms;
	}

	double position() const {
		if (!g_tga_system || !channel) return 0.0;
		unsigned int ms = 0;
		if (FMOD_Channel_GetPosition(channel, &ms, FMOD_TIMEUNIT_MS) != FMOD_OK) return 0.0;
		return (double)ms;
	}

	void set_volume(double db) {
		volume_db = db;
		if (g_tga_system && channel) FMOD_Channel_SetVolume(channel, tga_db_to_linear(db));
	}
	double get_volume() const { return volume_db; }
};

static tga_sound* tga_sound_factory() { return new tga_sound(); }
