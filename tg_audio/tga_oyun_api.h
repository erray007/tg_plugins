#pragma once

/* THE GAME-FACING API: aliases where the work already exists, loud stubs where
 * it does not.
 *
 * Scope was measured, not guessed. sound_pool.nvgt is 987 lines and the game's
 * main consumer of the engine, so its call sites define Phase 3's first step -
 * the user's shortcut: solve sound_pool and the body of the API is done,
 * leaving voice chat. Counted at the call sites:
 *
 *     listener_x / y / z              67 / 51 / 34 times
 *     stream, pan, pitch, seek, set_fx, play_looped, set_mixer,
 *     set_hrtf, push_memory           on sound
 *     the whole mixer type
 *     set_listener, king_system_update, and three hrtf settings
 *
 * TWO KINDS OF ENTRY, deliberately separated.
 *
 * Aliases are implemented for real, because stubbing them would be actively
 * harmful rather than merely incomplete. listener_x already exists as
 * tga_listener_x; a stub returning zero would move every sound in the game to
 * the origin and produce a confusing wrongness instead of an obvious gap -
 * exactly the kind of fault the stub-first plan exists to avoid.
 *
 * Stubs are everything that needs real design: effects, mixers, streaming,
 * packs. Each one records that it was reached (tga_stub.h), so after a run we
 * know which the game actually EXERCISES rather than merely mentions - and
 * filling in a stub nothing calls would be work for nobody.
 *
 * COMPILE-TIME DEPENDENCY, found by reading the call sites rather than
 * assuming: sound_pool's own function signatures take mixer@ and king_pack@
 * parameters, so those types must exist for the script to COMPILE at all, not
 * merely to run. That is why they are registered here as stub types even
 * though nothing behind them works yet. */

#include <string>

/* ---- aliases: real, because the work is already done ---- */

static float tga_oyun_listener_x() { return (float)tga_listener_x(); }
static float tga_oyun_listener_y() { return (float)tga_listener_y(); }
static float tga_oyun_listener_z() { return (float)tga_listener_z(); }
static float tga_oyun_listener_rotation() { return (float)tga_listener_rotation(); }

/* king's name for what tga_set_listener already does. Registered under both
 * names so a script written against either engine works unchanged. */
static void tga_oyun_set_listener(float x, float y, float z, float rot) {
	tga_set_listener(x, y, z, rot);
}

/* king's name for the per-frame hook. */
static void tga_oyun_system_update() { tga_update(); }

/* ---- settings: stored and counted, not yet acted on ---- */

/* Held rather than discarded: the game sets these at startup and then reads
 * them back to decide what to pass to set_hrtf, so a setter that forgot its
 * value would make the game disagree with itself. Whether they DO anything is
 * a separate question, and the counter is what says they were set at all. */
static bool g_tga_oyun_global_hrtf = true;
static float g_tga_oyun_blend_distance = 3.0f;
static float g_tga_oyun_direction_ease = 0.0f;

static void tga_oyun_set_global_hrtf(bool v) {
	tga_stub_hit("king_global_hrtf(set)");
	g_tga_oyun_global_hrtf = v;
}
static bool tga_oyun_get_global_hrtf() { return g_tga_oyun_global_hrtf; }

static void tga_oyun_set_blend_distance(float v) {
	tga_stub_hit("king_hrtf_blend_distance(set)");
	g_tga_oyun_blend_distance = v;
}
static float tga_oyun_get_blend_distance() { return g_tga_oyun_blend_distance; }

static void tga_oyun_set_direction_ease(float v) {
	tga_stub_hit("king_hrtf_direction_ease(set)");
	g_tga_oyun_direction_ease = v;
}
static float tga_oyun_get_direction_ease() { return g_tga_oyun_direction_ease; }

/* ---- mixer: stub type ----
 *
 * A compile-time requirement first of all: sound_pool declares mixer@
 * parameters on its own public functions. At runtime a sound whose mixer is a
 * no-op still plays; what does NOT work is group volume, so the game's master
 * and category sliders will not move anything yet. That is a real gap and it
 * is named here rather than left for someone to discover by ear. */
struct tga_mixer {
	int ref = 1;
	float volume_db = 0.0f;
	float pan = 0.0f;
	float pitch = 100.0f;
	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }

	void set_volume(float v) { tga_stub_hit("mixer.volume"); volume_db = v; }
	float get_volume() const { return volume_db; }
	void set_pan(float v) { tga_stub_hit("mixer.pan"); pan = v; }
	float get_pan() const { return pan; }
	void set_pitch(float v) { tga_stub_hit("mixer.pitch"); pitch = v; }
	float get_pitch() const { return pitch; }
	int set_fx(const std::string&, int) { tga_stub_hit("mixer.set_fx"); return -1; }
	bool set_mixer(tga_mixer*) { tga_stub_hit("mixer.set_mixer"); return false; }
	void set_hrtf(bool) { tga_stub_hit("mixer.set_hrtf"); }
	bool set_position(float, float, float, float, float, float) {
		tga_stub_hit("mixer.set_position");
		return false;
	}
};
static tga_mixer* tga_mixer_factory() { return new tga_mixer(); }

/* ---- packs: stub types ----
 *
 * The game's sounds live in encrypted packs, so until these work the game is
 * SILENT for packed material even though it runs. That matters for what comes
 * next: the point of running the game on tg_audio is to look for the artefact
 * with the capture, and a silent game cannot show it. Pack support is
 * therefore a prerequisite for that test, not an optional extra - a finding
 * from this pass rather than something known in advance.
 *
 * open() deliberately returns FALSE. The old engine's virtual pack returned
 * TRUE for a directory that did not exist and created it, which hid a missing
 * path behind a success; a stub that lies the same way would be worse than one
 * that admits it does nothing. */
struct tga_pack {
	int ref = 1;
	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }

	bool open(const std::string&, const std::string&) {
		tga_stub_hit("king_pack.open");
		return false;
	}
	bool open_one(const std::string&) { tga_stub_hit("king_pack.open"); return false; }
	void close() { tga_stub_hit("king_pack.close"); }
	bool active() const { return false; }
	bool add_file(const std::string&, const std::string&) {
		tga_stub_hit("king_pack.add_file");
		return false;
	}
	bool extract_file(const std::string&, const std::string&) {
		tga_stub_hit("king_pack.extract_file");
		return false;
	}
	bool file_exists(const std::string&) {
		tga_stub_hit("king_pack.file_exists");
		return false;
	}
};
static tga_pack* tga_pack_factory() { return new tga_pack(); }

/* ---- sound members the game calls ----
 *
 * Free functions rather than methods, registered with asCALL_CDECL_OBJFIRST:
 * stream() takes a king_pack@, whose type is declared above and therefore
 * after tga_sound.h, and keeping the stubs together is worth more than
 * reordering headers for them.
 *
 * WHERE A STUB CAN BE AUDIBLE, IT IS. A no-op play_looped would make every
 * ambient source silent, and a silent game cannot show the artefact the
 * capture was built to find - which is the whole reason for running the game
 * on tg_audio. So play_looped plays once and stream() without a pack loads
 * normally; the missing part (looping, packs) is counted and named instead of
 * being hidden behind silence. Looping is the first thing to fill in.
 *
 * RETURN VALUES ARE HONEST. Where the game ignores the result, a stub returns
 * failure rather than pretending; push_memory is the one whose result the game
 * actually reads (sound_pool.nvgt:772), and it reports false because it really
 * did nothing. Claiming success is how a missing feature turns into a mystery
 * three layers away. */

static bool tga_oyun_stream_pack(tga_sound* s, const std::string& dosya, tga_pack*) {
	tga_stub_hit("sound.stream(pack)");
	/* Not routed to load(): a pack path is not a filesystem path, so loading
	it would fail in a way that looks like a missing file. */
	(void)dosya;
	(void)s;
	return false;
}

static bool tga_oyun_stream(tga_sound* s, const std::string& dosya) {
	tga_stub_hit("sound.stream");
	/* Streaming is not implemented, but a plain path can still be loaded, so
	the sound is audible rather than absent. The difference that remains is
	memory use, not behaviour. */
	return s ? s->load(dosya) : false;
}

static bool tga_oyun_play_looped(tga_sound* s) {
	tga_stub_hit("sound.play_looped");
	/* Plays ONCE. An ambient source will therefore stop after one pass, which
	is wrong but obvious; silence would be equally wrong and much harder to
	notice. */
	return s ? s->play() : false;
}

static bool tga_oyun_seek(tga_sound*, float) { tga_stub_hit("sound.seek"); return false; }

static void tga_oyun_sound_set_pan(tga_sound* s, float v) {
	tga_stub_hit("sound.pan");
	if (s) s->oyun_pan = v;
}
static float tga_oyun_sound_get_pan(tga_sound* s) { return s ? s->oyun_pan : 0.0f; }

static void tga_oyun_sound_set_pitch(tga_sound* s, float v) {
	tga_stub_hit("sound.pitch");
	if (s) s->oyun_pitch = v;
}
static float tga_oyun_sound_get_pitch(tga_sound* s) { return s ? s->oyun_pitch : 100.0f; }

static int tga_oyun_set_fx(tga_sound*, const std::string&, int) {
	tga_stub_hit("sound.set_fx");
	return -1;
}

static bool tga_oyun_sound_set_mixer(tga_sound*, tga_mixer*) {
	tga_stub_hit("sound.set_mixer");
	return false;
}

static void tga_oyun_sound_set_hrtf(tga_sound*, bool) { tga_stub_hit("sound.set_hrtf"); }

static bool tga_oyun_push_memory(tga_sound*, const std::string&, bool, int, int) {
	tga_stub_hit("sound.push_memory");
	return false;
}
