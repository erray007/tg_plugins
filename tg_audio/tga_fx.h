#pragma once

/* PER-SOUND EFFECTS: set_fx, the game's room reverb and filters.
 *
 * WHAT THE GAME SENDS. An fx zone in a map file is a line
 *     set_fx:<type>:minx:maxx:miny:maxy:minz:maxz:<param>:<param>...
 * which map_system stores and hands back as "<type>:<param>:<param>..."
 * (map_get_fx_list_from_location). sound_pool asks for the list at the
 * sound's position (fx_at -> get_fx_list_at) and calls set_fx once per
 * entry. The real maps hold two types today, reverb and lowpass; the in-game
 * editor offers nine (reverb.nvgt get_fx_params), and all nine are here
 * because a map maker can create any of them right now.
 *
 * THE PARAMETER ORDER IS NOT A CHOICE. Three places already agree on it and
 * this file is the fourth: the editor asks for the values in this order
 * (reverb.nvgt), king parses them in this order (king_fx.h), and the order is
 * FMOD's own parameter index order. A sound built from
 * "reverb:5400:20:40:5000:50:100:100:250:0:20000:50:-6:0" is thirteen
 * SFXREVERB parameters, in that sequence, and nothing may reorder them.
 *
 * !!! lowpass AND highpass DO NOT USE FMOD'S LOWPASS/HIGHPASS !!!
 *
 * FMOD_DSP_TYPE_LOWPASS is deprecated AND it self-oscillates - measured in
 * this project, on a sample the user marked as "this is the same crackle"
 * (king_environment.h:456): a resonant two-pole IIR whose coefficients move
 * while its state is full goes transiently unstable and plays at FULL SCALE
 * at the filter's resonance. The numbers from that hunt: one channel became a
 * ~8 kHz near-square wave at full scale, L/R correlation 0.10 against
 * 0.82-0.87 for real content, envelope decay 6 ms against 42-57 ms, spectral
 * flatness 0.095 against 0.03-0.05.
 *
 * So both map to MULTIBAND_EQ's 12 dB band, which is FMOD's own documented
 * replacement: the same two-pole slope, but Q is explicit and the default is
 * Butterworth (0.707), which has no resonance peak to ring on.
 *
 * THE SECOND PARAMETER IS Q, and the existing map data stays valid: the one
 * lowpass zone in the shipped maps is "lowpass:1001:1", and Q=1.0 is a
 * +1.25 dB bump at the corner - stable, and inaudibly different from the flat
 * curve it had. Q is clamped to FMOD's own range so a map cannot ask for a
 * filter that rings.
 *
 * WHERE THE DSPs LIVE. A tga_sound's channel is REPLACED on every play
 * (play_ex), so a DSP attached to the old channel cannot be carried over. The
 * spec strings are therefore the durable thing and the DSPs are rebuilt onto
 * each new channel inside play_ex's PAUSED window - the same place and the
 * same reason as the spatialiser: "Adding/removing DSPs mid-play clicks"
 * (king_environment.h:452), and a DSP attached after unpausing lets the mixer
 * run unfiltered blocks first, heard as a pop.
 *
 * This also matches how the game calls us: sound_pool sets every effect
 * BEFORE play_looped (sound_pool.nvgt:166), i.e. on a sound that has no
 * channel at all. An implementation that needed a channel would drop every
 * map effect silently.
 *
 * IDS. A spec may start with "$name", which names the effect so a later call
 * with the same id UPDATES it in place instead of stacking another DSP onto
 * the chain. sound_pool's own amp fader uses this ("$amp:fader:<db>",
 * sound_pool.nvgt:865): without the id, every amp change would add a new
 * fader and the chain would grow without bound. "$name" alone removes the
 * effects carrying that id.
 */

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct tga_fx_kayit {
	/* Null while the effect is only a spec - before the first play, or after
	a channel was retired and its DSP handed to the pending list. */
	FMOD_DSP* dsp;
	FMOD_DSP_TYPE tip;
	char id[33];
	/* The string the effect was built from. Kept because a new channel needs
	the effect built again from scratch; see WHERE THE DSPs LIVE. */
	std::string spec;
};

static std::vector<std::string> tga_fx_bol(const std::string& s) {
	std::vector<std::string> p;
	std::string t;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == ':') { p.push_back(t); t.clear(); }
		else t += s[i];
	}
	if (!t.empty()) p.push_back(t);
	return p;
}

/* Only set when the token is actually there: a short spec leaves FMOD's own
default in place rather than having this file invent one. */
static void tga_fx_f(FMOD_DSP* d, int pid, const std::vector<std::string>& a, size_t i) {
	if (i < a.size()) FMOD_DSP_SetParameterFloat(d, pid, (float)strtod(a[i].c_str(), nullptr));
}
static void tga_fx_i(FMOD_DSP* d, int pid, const std::vector<std::string>& a, size_t i) {
	if (i < a.size()) FMOD_DSP_SetParameterInt(d, pid, (int)strtol(a[i].c_str(), nullptr, 10));
}

static FMOD_DSP_TYPE tga_fx_tip(const std::string& ad) {
	if (ad == "reverb") return FMOD_DSP_TYPE_SFXREVERB;
	if (ad == "echo") return FMOD_DSP_TYPE_ECHO;
	/* Not LOWPASS/HIGHPASS on purpose; see the header note. */
	if (ad == "lowpass" || ad == "highpass") return FMOD_DSP_TYPE_MULTIBAND_EQ;
	if (ad == "chorus") return FMOD_DSP_TYPE_CHORUS;
	if (ad == "flange") return FMOD_DSP_TYPE_FLANGE;
	if (ad == "distortion") return FMOD_DSP_TYPE_DISTORTION;
	if (ad == "compressor") return FMOD_DSP_TYPE_COMPRESSOR;
	if (ad == "pitchshift") return FMOD_DSP_TYPE_PITCHSHIFT;
	if (ad == "fader") return FMOD_DSP_TYPE_FADER;
	return FMOD_DSP_TYPE_UNKNOWN;
}

/* FMOD's own range for the multiband Q. Clamped rather than passed through:
the whole reason these two types moved off FMOD's resonant filters is that a
ringing two-pole section is what produced the crackle, and a map file is not
a place to hand that back. */
static float tga_fx_q_kirp(float q) {
	if (!(q > 0.0f)) return 0.707f;
	if (q < 0.1f) q = 0.1f;
	if (q > 10.0f) q = 10.0f;
	return q;
}

/* Applies the parameters of an ALREADY CREATED DSP. Separate from creation so
an update by id can re-apply onto the live DSP without building a throwaway
one (king copies parameters off a temporary DSP; this does the same work with
no allocation). */
static void tga_fx_param_uygula(FMOD_DSP* dsp, const std::string& ad,
	const std::vector<std::string>& a, size_t b) {
	if (!dsp) return;
	if (ad == "reverb") {
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_DECAYTIME, a, b + 1);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_EARLYDELAY, a, b + 2);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_LATEDELAY, a, b + 3);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_HFREFERENCE, a, b + 4);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_HFDECAYRATIO, a, b + 5);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_DIFFUSION, a, b + 6);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_DENSITY, a, b + 7);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_LOWSHELFFREQUENCY, a, b + 8);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_LOWSHELFGAIN, a, b + 9);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_HIGHCUT, a, b + 10);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_EARLYLATEMIX, a, b + 11);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_WETLEVEL, a, b + 12);
		tga_fx_f(dsp, FMOD_DSP_SFXREVERB_DRYLEVEL, a, b + 13);
	} else if (ad == "echo") {
		tga_fx_f(dsp, FMOD_DSP_ECHO_DELAY, a, b + 1);
		tga_fx_f(dsp, FMOD_DSP_ECHO_FEEDBACK, a, b + 2);
		tga_fx_f(dsp, FMOD_DSP_ECHO_DRYLEVEL, a, b + 3);
		tga_fx_f(dsp, FMOD_DSP_ECHO_WETLEVEL, a, b + 4);
	} else if (ad == "lowpass" || ad == "highpass") {
		/* Band A carries the whole filter: the other four bands stay at their
		default (disabled), so this is a plain 12 dB/octave shelf of the type
		the name promises. */
		FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_A_FILTER,
			ad == "lowpass" ? FMOD_DSP_MULTIBAND_EQ_FILTER_LOWPASS_12DB
			                : FMOD_DSP_MULTIBAND_EQ_FILTER_HIGHPASS_12DB);
		tga_fx_f(dsp, FMOD_DSP_MULTIBAND_EQ_A_FREQUENCY, a, b + 1);
		/* The second value is Q. Clamped, and absent means Butterworth. */
		float q = (b + 2 < a.size()) ? (float)strtod(a[b + 2].c_str(), nullptr) : 0.707f;
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_Q, tga_fx_q_kirp(q));
	} else if (ad == "chorus") {
		tga_fx_f(dsp, FMOD_DSP_CHORUS_MIX, a, b + 1);
		tga_fx_f(dsp, FMOD_DSP_CHORUS_RATE, a, b + 2);
		tga_fx_f(dsp, FMOD_DSP_CHORUS_DEPTH, a, b + 3);
	} else if (ad == "flange") {
		tga_fx_f(dsp, FMOD_DSP_FLANGE_MIX, a, b + 1);
		tga_fx_f(dsp, FMOD_DSP_FLANGE_DEPTH, a, b + 2);
		tga_fx_f(dsp, FMOD_DSP_FLANGE_RATE, a, b + 3);
	} else if (ad == "distortion") {
		tga_fx_f(dsp, FMOD_DSP_DISTORTION_LEVEL, a, b + 1);
	} else if (ad == "compressor") {
		tga_fx_f(dsp, FMOD_DSP_COMPRESSOR_THRESHOLD, a, b + 1);
		tga_fx_f(dsp, FMOD_DSP_COMPRESSOR_RATIO, a, b + 2);
		tga_fx_f(dsp, FMOD_DSP_COMPRESSOR_ATTACK, a, b + 3);
		tga_fx_f(dsp, FMOD_DSP_COMPRESSOR_RELEASE, a, b + 4);
		tga_fx_f(dsp, FMOD_DSP_COMPRESSOR_GAINMAKEUP, a, b + 5);
	} else if (ad == "pitchshift") {
		tga_fx_f(dsp, FMOD_DSP_PITCHSHIFT_PITCH, a, b + 1);
		tga_fx_i(dsp, FMOD_DSP_PITCHSHIFT_FFTSIZE, a, b + 2);
		tga_fx_i(dsp, FMOD_DSP_PITCHSHIFT_OVERLAP, a, b + 3);
	} else if (ad == "fader") {
		tga_fx_f(dsp, FMOD_DSP_FADER_GAIN, a, b + 1);
	}
}

/* Creates the DSP but does NOT attach it: attaching belongs to whoever owns
the channel, and at set_fx time there may not be one. */
static FMOD_DSP* tga_fx_dsp_kur(const std::vector<std::string>& a, size_t b, FMOD_DSP_TYPE& tip_cik) {
	if (b >= a.size() || !g_tga_system) return nullptr;
	const FMOD_DSP_TYPE tip = tga_fx_tip(a[b]);
	if (tip == FMOD_DSP_TYPE_UNKNOWN) return nullptr;
	FMOD_DSP* dsp = nullptr;
	if (FMOD_System_CreateDSPByType(g_tga_system, tip, &dsp) != FMOD_OK) return nullptr;
	tga_fx_param_uygula(dsp, a[b], a, b);
	tip_cik = tip;
	return dsp;
}

/* Attaches at the END of the chain, after the spatialiser at index 0: a room
effect belongs on the already-spatialised signal, not before it. */
static bool tga_fx_takil(FMOD_CHANNEL* ch, FMOD_DSP* dsp) {
	if (!ch || !dsp) return false;
	int n = 0;
	if (FMOD_Channel_GetNumDSPs(ch, &n) != FMOD_OK) n = 1;
	return FMOD_Channel_AddDSP(ch, n, dsp) == FMOD_OK;
}

static void tga_fx_dsp_sok(FMOD_CHANNEL* ch, tga_fx_kayit& e) {
	if (!e.dsp) return;
	if (ch) FMOD_Channel_RemoveDSP(ch, e.dsp);
	tga_live_dsp_remove(e.dsp);
	FMOD_DSP_Release(e.dsp);
	e.dsp = nullptr;
}

/* Rebuilds every effect onto a fresh channel. Called from play_ex while the
channel is still paused. */
static void tga_fx_kanala_kur(std::vector<tga_fx_kayit>& liste, FMOD_CHANNEL* ch) {
	if (!ch) return;
	for (size_t i = 0; i < liste.size(); i++) {
		if (liste[i].dsp) continue;
		FMOD_DSP_TYPE tip = FMOD_DSP_TYPE_UNKNOWN;
		std::vector<std::string> a = tga_fx_bol(liste[i].spec);
		size_t b = (!a.empty() && a[0].size() && a[0][0] == '$') ? 1 : 0;
		FMOD_DSP* dsp = tga_fx_dsp_kur(a, b, tip);
		if (!dsp) continue;
		if (!tga_fx_takil(ch, dsp)) { FMOD_DSP_Release(dsp); continue; }
		liste[i].dsp = dsp;
		liste[i].tip = tip;
		tga_live_dsp_add(dsp, ch);
	}
}

/* The channel is being retired while it still fades: its DSPs go to the
pending list so they are released only after it has finished, exactly as
stop() does with the spatialiser. The specs stay, so the next play rebuilds
them. dur_saati is 0 here because the channel's own stop is already scheduled
by the entry stop() pushes - a second schedule would stop it twice. */
static void tga_fx_kanaldan_park_et(std::vector<tga_fx_kayit>& liste, FMOD_CHANNEL* ch) {
	for (size_t i = 0; i < liste.size(); i++) {
		if (!liste[i].dsp) continue;
		tga_live_dsp_remove(liste[i].dsp);
		g_tga_pending.push_back(tga_pending_release{ nullptr, liste[i].dsp, ch, 0 });
		liste[i].dsp = nullptr;
	}
}

/* Releases everything now, specs included: for close(), where the sound is
going away and nothing will be rebuilt. */
static void tga_fx_birak(std::vector<tga_fx_kayit>& liste, FMOD_CHANNEL* ch) {
	for (size_t i = 0; i < liste.size(); i++) tga_fx_dsp_sok(ch, liste[i]);
	liste.clear();
}

/*
set_fx's whole contract, mirroring king (king_fx.h fx_set_impl) because the
game was written against it:

  ""                     idx >= 0 removes that effect, idx == -1 removes all
  "$name"                removes every effect carrying that id
  "$name:type:params"    updates the effect with that id in place, or adds it
  "type:params"          adds an effect

Returns the effect's index, or -1 on failure. A type change on an existing id
is refused rather than silently rebuilt, which is king's behaviour too: the
caller asked to update something that is not there.
*/
static int tga_fx_set(std::vector<tga_fx_kayit>& liste, FMOD_CHANNEL* ch,
	const std::string& spec, int idx) {
	if (spec.empty()) {
		if (idx >= 0 && idx < (int)liste.size()) {
			tga_fx_dsp_sok(ch, liste[idx]);
			liste.erase(liste.begin() + idx);
			return 1;
		}
		if (idx == -1) { tga_fx_birak(liste, ch); return 1; }
		return -1;
	}
	std::vector<std::string> a = tga_fx_bol(spec);
	if (a.empty()) return -1;

	const bool kimlikli = a[0].size() > 0 && a[0][0] == '$';
	/* An id on its own: remove every effect wearing it. */
	if (kimlikli && a.size() == 1) {
		for (int i = (int)liste.size() - 1; i >= 0; i--) {
			if (strncmp(liste[i].id, a[0].c_str(), 32) == 0) {
				tga_fx_dsp_sok(ch, liste[i]);
				liste.erase(liste.begin() + i);
			}
		}
		return 1;
	}
	const size_t b = kimlikli ? 1 : 0;
	if (b >= a.size()) return -1;

	if (kimlikli) {
		for (size_t i = 0; i < liste.size(); i++) {
			if (strncmp(liste[i].id, a[0].c_str(), 32) != 0) continue;
			if (liste[i].tip != tga_fx_tip(a[b])) return -1;
			/* IN PLACE: the DSP stays in the chain and only its parameters
			move. That is what keeps sound_pool's per-frame amp changes from
			growing the chain, and what keeps them from clicking - removing
			and adding a DSP mid-play does. */
			liste[i].spec = spec;
			tga_fx_param_uygula(liste[i].dsp, a[b], a, b);
			return (int)i;
		}
	}

	tga_fx_kayit e;
	e.dsp = nullptr;
	e.tip = tga_fx_tip(a[b]);
	e.spec = spec;
	memset(e.id, 0, sizeof(e.id));
	if (kimlikli) strncpy(e.id, a[0].c_str(), 32);
	if (e.tip == FMOD_DSP_TYPE_UNKNOWN) return -1;

	/* With a live channel the DSP is built and attached now; without one the
	record waits for play_ex, which builds it from the spec.

	!!! SINIR: ARADA load/stream VARSA BELIRTIM GITMIS OLUR !!! Onlar
	close() uzerinden listeyi temizliyor, ve bu KASITLI: sound_pool
	efektleri eklerken temizlemiyor (sound_pool.nvgt:575, :865), yani
	yuklemenin silmesine guveniyor -- korunsaydi yeniden kullanilan slot
	efektleri ust uste bindirirdi. Yani 'calmadan once ayarla' yalnizca
	YUKLENMIS bir ses icin gecerli. push_memory tersine koruyor, cunku
	ses sohbetinde oyun efekti akis kurulmadan once veriyor (gerekcesi
	tga_sound.h push_memory icinde). */
	if (ch) {
		FMOD_DSP_TYPE tip = FMOD_DSP_TYPE_UNKNOWN;
		FMOD_DSP* dsp = tga_fx_dsp_kur(a, b, tip);
		if (!dsp) return -1;
		if (!tga_fx_takil(ch, dsp)) { FMOD_DSP_Release(dsp); return -1; }
		tga_live_dsp_add(dsp, ch);
		e.dsp = dsp;
		e.tip = tip;
	}
	liste.push_back(e);
	return (int)liste.size() - 1;
}
