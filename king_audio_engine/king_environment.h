#pragma once
/* king_environment.h - Simple raycast-based sound environment
 * Occlusion: ray between listener and source hits wall → lowpass filter
 * Reflection: walls near source reflect sound (mirror-source method)
 * No Phonon simulation needed - pure geometry + FMOD DSP.
 */

#include "king_common.h"

// ============================================================================
// Wall / Box geometry
// ============================================================================

struct env_material {
	float absorption;    // 0..1, how much sound the material absorbs (higher = deader)
	float transmission;  // 0..1, how much sound passes through (higher = more transparent)
	float reflection;    // 0..1, how much sound bounces back (higher = more reflective)
	float lowpass_freq;  // cutoff frequency when occluded (Hz), lower = more muffled
	// Per-band transmission. -1 means "no band detail, use `transmission` for
	// all three". The presets below are aggregate-initialised with four values,
	// so they keep the sentinel and behave exactly as they did before.
	float trans_low  = -1.0f;
	float trans_mid  = -1.0f;
	float trans_high = -1.0f;
	// Optional linear-strength model (see g_env_strength_base). 0 = this
	// material does not take part, which is what every preset gets.
	float strength = 0.0f;

	float band_low()  const { return trans_low  < 0.0f ? transmission : trans_low;  }
	float band_mid()  const { return trans_mid  < 0.0f ? transmission : trans_mid;  }
	float band_high() const { return trans_high < 0.0f ? transmission : trans_high; }
};

struct env_wall {
	float minx, maxx, miny, maxy, minz, maxz;
	std::string material_name;
	env_material mat;
	int id;
};

// ============================================================================
// Global State
// ============================================================================

static std::vector<env_wall> g_env_walls;
static std::unordered_map<std::string, env_material> g_env_materials;
static bool g_env_active = false;
static std::mutex g_env_mutex;

// Listener cache
static float g_env_lx = 0, g_env_ly = 0, g_env_lz = 0, g_env_lrot = 0;

// ============================================================================
// Material Presets
// ============================================================================

static void env_init_materials() {
	// {absorption, transmission, reflection, lowpass_freq}
	// Walls - low transmission (blocks sound), high reflection
	g_env_materials["stone"]     = {0.05f, 0.02f, 0.90f, 400.0f};
	g_env_materials["concrete"]  = {0.06f, 0.02f, 0.88f, 500.0f};
	g_env_materials["brick"]     = {0.05f, 0.03f, 0.85f, 450.0f};
	g_env_materials["metal"]     = {0.10f, 0.04f, 0.95f, 600.0f};
	g_env_materials["wood"]      = {0.10f, 0.08f, 0.70f, 800.0f};
	g_env_materials["glass"]     = {0.04f, 0.10f, 0.60f, 1200.0f};
	g_env_materials["plaster"]   = {0.10f, 0.06f, 0.65f, 700.0f};
	g_env_materials["ceramic"]   = {0.02f, 0.05f, 0.80f, 500.0f};
	g_env_materials["fence"]     = {0.15f, 0.50f, 0.30f, 3000.0f};  // open, lots passes through
	g_env_materials["branch"]    = {0.20f, 0.40f, 0.20f, 2500.0f};
	g_env_materials["tree"]      = {0.20f, 0.30f, 0.25f, 2000.0f};
	g_env_materials["ice"]       = {0.02f, 0.03f, 0.92f, 500.0f};

	// Floors - higher absorption
	g_env_materials["sand"]      = {0.50f, 0.02f, 0.30f, 600.0f};
	g_env_materials["mud"]       = {0.45f, 0.02f, 0.25f, 500.0f};
	g_env_materials["dirt"]      = {0.40f, 0.03f, 0.30f, 600.0f};
	g_env_materials["clay"]      = {0.25f, 0.02f, 0.50f, 500.0f};
	g_env_materials["grass"]     = {0.50f, 0.02f, 0.20f, 700.0f};
	g_env_materials["gravel"]    = {0.60f, 0.03f, 0.25f, 800.0f};
	g_env_materials["rocks"]     = {0.20f, 0.02f, 0.70f, 450.0f};
	g_env_materials["leaves"]    = {0.50f, 0.10f, 0.15f, 1500.0f};
	g_env_materials["snow"]      = {0.60f, 0.02f, 0.10f, 600.0f};
	g_env_materials["carpet"]    = {0.60f, 0.02f, 0.15f, 500.0f};
	g_env_materials["weed"]      = {0.45f, 0.10f, 0.15f, 1500.0f};
	g_env_materials["water"]     = {0.05f, 0.03f, 0.60f, 400.0f};
	g_env_materials["underwater"]= {0.40f, 0.01f, 0.30f, 300.0f};
	g_env_materials["fire"]      = {0.00f, 1.00f, 0.00f, 22000.0f}; // no occlusion
	g_env_materials["air"]       = {0.00f, 1.00f, 0.00f, 22000.0f};
	g_env_materials["generic"]   = {0.15f, 0.05f, 0.60f, 600.0f};
}

// ============================================================================
// Ray-Box Intersection (slab method)
// ============================================================================

// Returns true if ray from (ox,oy,oz) in direction (dx,dy,dz) hits the AABB.
// t_near/t_far are the entry/exit parameters along ray. Only hits with t in [0, max_t] count.
static bool ray_box_intersect(
	float ox, float oy, float oz,
	float dx, float dy, float dz,
	const env_wall& w,
	float max_t,
	float& t_near_out, float& t_far_out)
{
	float t_near = -1e30f, t_far = 1e30f;

	// X slab
	if (fabsf(dx) < 1e-8f) {
		if (ox < w.minx || ox > w.maxx) return false;
	} else {
		float t1 = (w.minx - ox) / dx;
		float t2 = (w.maxx - ox) / dx;
		if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > t_near) t_near = t1;
		if (t2 < t_far) t_far = t2;
		if (t_near > t_far || t_far < 0) return false;
	}

	// Y slab
	if (fabsf(dy) < 1e-8f) {
		if (oy < w.miny || oy > w.maxy) return false;
	} else {
		float t1 = (w.miny - oy) / dy;
		float t2 = (w.maxy - oy) / dy;
		if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > t_near) t_near = t1;
		if (t2 < t_far) t_far = t2;
		if (t_near > t_far || t_far < 0) return false;
	}

	// Z slab
	if (fabsf(dz) < 1e-8f) {
		if (oz < w.minz || oz > w.maxz) return false;
	} else {
		float t1 = (w.minz - oz) / dz;
		float t2 = (w.maxz - oz) / dz;
		if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > t_near) t_near = t1;
		if (t2 < t_far) t_far = t2;
		if (t_near > t_far || t_far < 0) return false;
	}

	if (t_near > max_t) return false;
	t_near_out = t_near;
	t_far_out = t_far;
	return true;
}

// ============================================================================
// Occlusion Query: which walls block direct path between listener and source?
// Returns combined lowpass cutoff and volume factor.
// ============================================================================

struct env_occlusion_result {
	float lowpass_cutoff;  // combined cutoff (Hz) - lower = more muffled
	float volume_factor;   // 0..1 volume multiplier from transmission
	int wall_count;        // how many walls block the path
	// Per-band transmission accumulated over every wall on the path.
	float tl, tm, th;
};

// Linear-strength occlusion model, off by default.
//
// Some games express a wall as "how many Hz of the filter it eats" and add
// those numbers up along the path, instead of treating transmission as a
// fraction. With a base set, a path whose walls ALL carry a strength is
// resolved as `base - sum(strength)`, clamped at `floor`. Anything else --
// no base, a preset material, a mixed path -- keeps the transmission model
// untouched.
static float g_env_strength_base = 0.0f;   // <= 0 disables the model entirely
static float g_env_strength_floor = 1200.0f;

/*
GUVENLI KESIM FREKANSI. Biquad katsayilari normalize frekans Nyquist'e
yaklasinca bozulur, o yuzden kesim ornekleme hizinin %40'ina kirpiliyor
(48 kHz'de 19200 Hz). Ustunde zaten duyulur bir sey yok -- bu oyunun butun
sesleri 44.1 kHz dosyalar, yani icerik 22 kHz'de bitiyor ve 19.2 kHz'in
ustunu kesmek hicbir sey eksiltmiyor. Alt sinir 20 Hz: FMOD'un kendi
parametre araligi.
*/
static float env_guvenli_kesim(float hz) {
	int rate = 48000;
	if (g_system) FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
	if (rate <= 0) rate = 48000;
	const float ust = (float)rate * 0.40f;
	if (hz > ust) hz = ust;
	if (hz < 20.0f) hz = 20.0f;
	return hz;
}

static env_occlusion_result env_query_occlusion(float lx, float ly, float lz, float sx, float sy, float sz) {
	env_occlusion_result result;
	result.lowpass_cutoff = 22000.0f;
	result.volume_factor = 1.0f;
	result.wall_count = 0;
	result.tl = result.tm = result.th = 1.0f;

	// Base cutoff = the narrowest wall on the path (old behaviour); `extra` =
	// product of the other walls' transmission.
	float min_cutoff = 22000.0f, min_t = 1.0f, extra = 1.0f;
	float sum_strength = 0.0f;
	int strength_walls = 0;

	float dx = sx - lx, dy = sy - ly, dz = sz - lz;
	float len = sqrtf(dx*dx + dy*dy + dz*dz);
	if (len < 0.001f) return result;

	// Normalize direction
	float inv_len = 1.0f / len;
	dx *= inv_len; dy *= inv_len; dz *= inv_len;

	std::lock_guard<std::mutex> lock(g_env_mutex);
	for (const auto& w : g_env_walls) {
		// Skip walls that enclose both listener and source (same "room" / boundary box)
		bool listener_inside = (lx >= w.minx && lx <= w.maxx &&
		                        ly >= w.miny && ly <= w.maxy &&
		                        lz >= w.minz && lz <= w.maxz);
		bool source_inside   = (sx >= w.minx && sx <= w.maxx &&
		                        sy >= w.miny && sy <= w.maxy &&
		                        sz >= w.minz && sz <= w.maxz);
		if (listener_inside && source_inside) continue;

		float tn, tf;
		if (ray_box_intersect(lx, ly, lz, dx, dy, dz, w, len, tn, tf)) {
			// This wall blocks the direct path
			result.wall_count++;
			// Walls on the same path ACCUMULATE. This used to be
			// fminf(cutoff, wall_cutoff), which meant two thin walls muffled
			// exactly as much as the thinner one alone -- standing behind two
			// fences sounded like standing behind one. Transmission is a
			// fraction of the sound that gets through, so the physical
			// combination is a product, and the cutoff is derived from it
			// below.
			result.tl *= w.mat.band_low();
			result.tm *= w.mat.band_mid();
			result.th *= w.mat.band_high();
			result.volume_factor *= w.mat.transmission;
			if (w.mat.strength > 0.0f) { sum_strength += w.mat.strength; strength_walls++; }

			// The narrowest wall keeps deciding the base cutoff, exactly as
			// before. `extra` collects the transmission of every OTHER wall so
			// additional walls can push that base further down without
			// changing what a single wall does.
			if (w.mat.lowpass_freq < min_cutoff) {
				extra *= min_t;                 // the previous holder becomes an extra
				min_cutoff = w.mat.lowpass_freq;
				min_t = w.mat.band_mid();
			} else {
				extra *= w.mat.band_mid();
			}
		}
	}

	// !!! ESKI DAVRANIS KORUNUYOR !!! Tek duvarda sonuc o duvarin kendi
	// lowpass_freq'i -- yani onceki `fminf` ile birebir ayni. Preset
	// materyallerin (stone 400 Hz, brick 450 Hz...) elle yazilmis degerleri
	// formulle uyusmuyor, bu yuzden onlari formulden turetmek tg gibi preset
	// kullanan oyunlarda tek duvarda bile sesi degistirirdi.
	//
	// Ikinci ve sonraki duvarlar tabani asagi itiyor: iki ince cit artik tek
	// citten daha cok boguyor.
	if (result.wall_count > 0) {
		if (extra < 0.0f) extra = 0.0f;
		if (extra > 1.0f) extra = 1.0f;
		result.lowpass_cutoff = 200.0f + (min_cutoff - 200.0f) * extra;

		// Linear-strength model wins only when it can answer for the WHOLE
		// path. A single preset wall in the way and we fall back above, so a
		// game that never sets a base can never reach this.
		if (g_env_strength_base > 0.0f && strength_walls == result.wall_count) {
			float c = g_env_strength_base - sum_strength;
			if (c < g_env_strength_floor) c = g_env_strength_floor;
			if (c > 22000.0f) c = 22000.0f;
			result.lowpass_cutoff = c;
		}
	}

	// Clamp
	if (result.volume_factor < 0.01f) result.volume_factor = 0.01f;
	return result;
}

// ============================================================================
// Reflection Query: find mirror-source positions from nearby walls
// Returns up to max_reflections mirror points + their gain.
// ============================================================================

struct env_reflection {
	float x, y, z;   // reflected (mirror) source position
	float gain;       // 0..1, how loud the reflection is
};

// Mirror a point across the nearest face of a wall box
static bool env_mirror_point(float px, float py, float pz, const env_wall& w, float& mx, float& my, float& mz, float& face_dist) {
	// Find which face of the box is closest to the point
	float dists[6] = {
		fabsf(px - w.minx), // left   (X-)
		fabsf(px - w.maxx), // right  (X+)
		fabsf(py - w.miny), // back   (Y-)
		fabsf(py - w.maxy), // front  (Y+)
		fabsf(pz - w.minz), // bottom (Z-)
		fabsf(pz - w.maxz), // top    (Z+)
	};

	int best = 0;
	for (int i = 1; i < 6; i++) {
		if (dists[i] < dists[best]) best = i;
	}

	face_dist = dists[best];
	mx = px; my = py; mz = pz;

	switch (best) {
		case 0: mx = 2.0f * w.minx - px; break; // mirror across X-
		case 1: mx = 2.0f * w.maxx - px; break; // mirror across X+
		case 2: my = 2.0f * w.miny - py; break; // mirror across Y-
		case 3: my = 2.0f * w.maxy - py; break; // mirror across Y+
		case 4: mz = 2.0f * w.minz - pz; break; // mirror across Z-
		case 5: mz = 2.0f * w.maxz - pz; break; // mirror across Z+
	}

	// Only reflect if point is outside the box
	bool inside = (px >= w.minx && px <= w.maxx &&
	               py >= w.miny && py <= w.maxy &&
	               pz >= w.minz && pz <= w.maxz);
	return !inside;
}

static int env_query_reflections(float sx, float sy, float sz, float lx, float ly, float lz,
                                  env_reflection* out, int max_reflections, float max_distance = 50.0f) {
	int count = 0;
	std::lock_guard<std::mutex> lock(g_env_mutex);

	for (const auto& w : g_env_walls) {
		if (count >= max_reflections) break;

		float mx, my, mz, face_dist;
		if (!env_mirror_point(sx, sy, sz, w, mx, my, mz, face_dist)) continue;

		// Distance from source to wall face
		if (face_dist > max_distance) continue;

		// Distance from mirror point to listener
		float dx = mx - lx, dy = my - ly, dz = mz - lz;
		float mirror_dist = sqrtf(dx*dx + dy*dy + dz*dz);
		if (mirror_dist > max_distance * 2.0f) continue;

		// Reflection gain: material reflection * distance falloff
		float dist_factor = 1.0f - (mirror_dist / (max_distance * 2.0f));
		if (dist_factor < 0.0f) dist_factor = 0.0f;
		float gain = w.mat.reflection * dist_factor * (1.0f - w.mat.absorption);
		if (gain < 0.02f) continue; // too quiet, skip

		out[count].x = mx;
		out[count].y = my;
		out[count].z = mz;
		out[count].gain = gain;
		count++;
	}
	return count;
}

// ============================================================================
// Per-Sound Environment State (managed by king_sound)
// ============================================================================

struct king_env_sound {
	FMOD_DSP* lowpass_dsp;   // for occlusion
	FMOD_CHANNEL* attached_channel; // channel the DSP is currently attached to
	float current_cutoff;     // current lowpass frequency (smoothed)
	float target_cutoff;      // target lowpass frequency
	float current_vol_factor; // smoothed volume factor
	float target_vol_factor;
	bool lowpass_active;
	/*
	Bu sesin okluzyon suzgeci ESKI rezonansli FMOD_DSP_TYPE_LOWPASS mi, yoksa
	kararli MULTIBAND_EQ mi? Parametre INDEKSLERI farkli (eski: 0=cutoff,
	1=resonance; yeni: 0=A_FILTER, 1=A_FREQUENCY, 2=A_Q), o yuzden tip SESIN
	OMRU BOYUNCA sabit kalmali. Anahtar kosarken degisirse yalniz yeni sesler
	yeni tipi alir; var olan sesin indeksleri bozulmaz.
	*/
	bool lowpass_resonant;
	/* MULTIBAND_EQ A_FILTER in o anki degeri. Her karede SetParameterInt
	cagirmamak icin: parametre degismediyse dokunmamak gerekiyor, yoksa DSP
	katsayilarini her blokta yeniden hesaplar. -1 = henuz yazilmadi. */
	int lowpass_filter_mode;

	// Three-band shaping. This DSP is only ever created if a wall on this
	// sound's path actually carries per-band transmission; a game that
	// registers plain materials never pays for it and never hears a
	// difference.
	FMOD_DSP* eq_dsp;
	float cur_gl, cur_gm, cur_gh;   // current band gains, dB (smoothed)

	king_env_sound() : lowpass_dsp(nullptr), attached_channel(nullptr),
	                   current_cutoff(22000.0f), target_cutoff(22000.0f),
	                   current_vol_factor(1.0f), target_vol_factor(1.0f), lowpass_active(false),
	                   lowpass_resonant(false),
	                   lowpass_filter_mode(-1),
	                   eq_dsp(nullptr), cur_gl(0.0f), cur_gm(0.0f), cur_gh(0.0f) {}
};

static std::unordered_map<void*, king_env_sound*> g_env_sounds;
static std::mutex g_env_sounds_mutex;

static king_env_sound* env_get_or_create_sound(void* key) {
	std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
	auto it = g_env_sounds.find(key);
	if (it != g_env_sounds.end()) return it->second;
	auto* s = new king_env_sound();
	g_env_sounds[key] = s;
	return s;
}

static void env_remove_sound(void* key, FMOD_CHANNEL* channel) {
	std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
	auto it = g_env_sounds.find(key);
	if (it == g_env_sounds.end()) return;
	king_env_sound* s = it->second;
	if (s->lowpass_dsp) {
		if (channel) FMOD_Channel_RemoveDSP(channel, s->lowpass_dsp);
		FMOD_DSP_Release(s->lowpass_dsp);
	}
	if (s->eq_dsp) {
		if (channel) FMOD_Channel_RemoveDSP(channel, s->eq_dsp);
		FMOD_DSP_Release(s->eq_dsp);
	}
	delete s;
	g_env_sounds.erase(it);
}

// A band's gain relative to the loudest band, in dB. Floored at -40 dB, well
// inside THREE_EQ's -80..10 dB range.
static inline float env_band_db(float ratio) {
	if (ratio < 0.01f) ratio = 0.01f;
	return 20.0f * log10f(ratio);
}

// Apply occlusion to a sound channel. Called from set_position.
// Only applies/removes lowpass DSP, no volume change.
static void env_apply_occlusion(void* key, FMOD_CHANNEL* channel,
                                 float lx, float ly, float lz,
                                 float sx, float sy, float sz) {
	if (!g_env_active || !channel) return;

	env_occlusion_result occ = env_query_occlusion(lx, ly, lz, sx, sy, sz);
	king_env_sound* es = env_get_or_create_sound(key);

	// The filter is attached once per channel (ideally while the channel is
	// still paused, i.e. the first apply_position inside play()) and stays for
	// the sound's lifetime; occlusion only moves its cutoff. Adding/removing
	// DSPs mid-play clicks, and an instant cutoff jump (22 kHz <-> a few
	// hundred Hz) at a wall boundary is itself an audible burst while moving.
	if (!es->lowpass_dsp) {
		/*
		!!! REZONANSLI FMOD_DSP_TYPE_LOWPASS KENDI KENDINE SALINIYOR !!! (2026-10-05)

		Eskiden burada FMOD_DSP_TYPE_LOWPASS yaratiliyordu (resonance=1.0) ve
		kesim frekansi her konum guncellemesinde oynatiliyordu (asagidaki
		glide). Bu tip FMOD tarafindan KULLANIMDAN KALDIRILMIS, cunku rezonansli
		iki kutuplu bir IIR: durumu dolu bir IIR'in katsayilarini hizla
		oynatmak gecici KARARSIZLIK uretir ve suzgec rezonansinda tam genlikte
		calmaya baslar.

		OLCULDU (kullanicinin isaretledigi ornek, client/parca_B_40_48.wav --
		kullanici "citirtinin aynisi bu" dedi, digerleri carpma ve adim sesi):
		    SOL kanal: -32000 -388 32000 32000 4004 -31056 -32000 2280 32000 ...
		    SAG kanal:   3120  4112  1112 -3468 -5624 -3848    200  3004 ...
		Sol kanal ~6 ornek periyotlu (≈8 kHz) kare dalgaya yakin, TAM OLCEKTE;
		sag kanal normal. Olcumler:
		    L/R korelasyon   icerik 0.82-0.87   ARTEFAKT 0.10
		    zarf dusme       icerik 42-57 ms    ARTEFAKT 6 ms
		    spektral duzluk  icerik 0.03-0.05   ARTEFAKT 0.095
		Tek kanalda olmasi da bunu dogruluyor: kanal basina ayri DURUM tutan
		tek sey suzgectir, biri patlarken obüru saglam kalir.

		Ayrica okluzyon YOKKEN kesim 22000 Hz'e kuruluyordu ve 48 kHz'de
		Nyquist 24000 -- rezonansli bir suzgec icin tam kararsizlik bolgesi.

		YERINE: MULTIBAND_EQ'nun LOWPASS_12DB bandi. FMOD'un belgelenmis yerine
		geceni, ayni iki kutuplu egim, ama Q=0.707 (Butterworth) ile rezonans
		tepesi YOK -- ne salinabilir ne de kesimde islik calar.
		Parametreler: 0=A_FILTER, 1=A_FREQUENCY, 2=A_Q.

		Eski tip g_occlusion_resonant ile geri aciliyor: kulakla kiyaslamak
		bu projede isleyen yontem oldu ve karari olcum degil kullanici veriyor.
		*/
		es->lowpass_resonant = g_occlusion_resonant;
		FMOD_DSP_TYPE tip = es->lowpass_resonant ? FMOD_DSP_TYPE_LOWPASS : FMOD_DSP_TYPE_MULTIBAND_EQ;
		if (FMOD_System_CreateDSPByType(g_system, tip, &es->lowpass_dsp) != FMOD_OK) {
			es->lowpass_dsp = nullptr;
			return;
		}
		es->current_cutoff = occ.wall_count > 0 ? occ.lowpass_cutoff : 22000.0f;
		if (es->lowpass_resonant) {
			FMOD_DSP_SetParameterFloat(es->lowpass_dsp, 1, 1.0f); // resonance, set once
			FMOD_DSP_SetParameterFloat(es->lowpass_dsp, 0, es->current_cutoff);
		} else {
			FMOD_DSP_SetParameterInt(es->lowpass_dsp, FMOD_DSP_MULTIBAND_EQ_A_FILTER,
				FMOD_DSP_MULTIBAND_EQ_FILTER_LOWPASS_12DB);
			FMOD_DSP_SetParameterFloat(es->lowpass_dsp, FMOD_DSP_MULTIBAND_EQ_A_Q, 0.707f);
			FMOD_DSP_SetParameterFloat(es->lowpass_dsp, FMOD_DSP_MULTIBAND_EQ_A_FREQUENCY, env_guvenli_kesim(es->current_cutoff));
		}
		FMOD_Channel_AddDSP(channel, 1, es->lowpass_dsp);
		es->attached_channel = channel;
	} else if (es->attached_channel != channel) {
		// The sound was restarted on a new channel; the old channel's DSP
		// chain died with it, so re-attach to the new one.
		FMOD_Channel_AddDSP(channel, 1, es->lowpass_dsp);
		if (es->eq_dsp) FMOD_Channel_AddDSP(channel, 1, es->eq_dsp);
		es->attached_channel = channel;
	}

	es->target_cutoff = occ.wall_count > 0 ? occ.lowpass_cutoff : 22000.0f;
	es->lowpass_active = occ.wall_count > 0;
	// Exponential glide toward the target, one step per position update
	// (~one game tick): fast enough to feel immediate, slow enough that a
	// wall boundary is a quick sweep instead of a step.
	float diff = es->target_cutoff - es->current_cutoff;
	if (fabsf(diff) > 1.0f) {
		es->current_cutoff += diff * 0.25f;
		/* Parametre indeksi tipe gore: eski LOWPASS'ta 0=cutoff, MULTIBAND_EQ'da
		1=A_FREQUENCY. Sabit 0 yazmak yeni tipte A_FILTER'i ezerdi ve suzgeci
		sessizce devre disi birakirdi. */
		FMOD_DSP_SetParameterFloat(es->lowpass_dsp,
			es->lowpass_resonant ? 0 : FMOD_DSP_MULTIBAND_EQ_A_FREQUENCY,
			env_guvenli_kesim(es->current_cutoff));
	}

	/*
	!!! OKLUZYON YOKKEN SUZGEC KAPATILIR, NYQUIST'E AYARLANMAZ !!! (2026-10-05)

	Eskiden okluzyon olmadiginda kesim 22000 Hz'e kuruluyordu, yani "hemen hemen
	hicbir sey kesme" niyetiyle. 48 kHz'de Nyquist 24000 ve 22000/48000 = 0.458
	-- normalize frekans Nyquist'in dibinde. Bir biquad'in katsayilari orada
	sayisal olarak bozulur ve suzgec kendi rezonansinda calmaya baslar; Q=0.707
	(Butterworth) bile bunu garanti etmez.

	OLCULDU (kullanicinin oyun ici gozcusu, ses_uyari.txt):
	    kare=17093  TEK_KAYNAK=28.457   master tepe 28.51
	    kare=17094  TEK_KAYNAK=31.518   master tepe 31.699
	Tek bir sesin HRTF cikisi tam olcegin 28-31 KATINA ulasmis ve master
	toplami neredeyse ayni sayi -- yani 70 kaynagin toplami DEGIL, tek kaynak
	patlamasi. 415 ve 147 ornek (8.6 ve 3 ms). Ve parca_B'deki imza da buydu:
	tek kanalda ~8 kHz'de tam olcekte salinim, yani suzgec cinlamasi.

	Dogru davranis: okluzyon yoksa bandi DISABLED yapmak. Gercek bir bypass --
	ne hesap ne kararsizlik. Okluzyon varken de kesim guvenli bir orana
	kirpiliyor (env_guvenli_kesim).

	Eski rezonansli tipte bu dal atlanir: orada DISABLED diye bir secenek yok ve
	o tip zaten yalnizca kiyas icin duruyor.
	*/
	if (!es->lowpass_resonant) {
		const int istenen = (occ.wall_count > 0)
			? FMOD_DSP_MULTIBAND_EQ_FILTER_LOWPASS_12DB
			: FMOD_DSP_MULTIBAND_EQ_FILTER_DISABLED;
		if (es->lowpass_filter_mode != istenen) {
			es->lowpass_filter_mode = istenen;
			FMOD_DSP_SetParameterInt(es->lowpass_dsp, FMOD_DSP_MULTIBAND_EQ_A_FILTER, istenen);
		}
	}

	// Three-band shaping. The EQ is created lazily, the first time a wall on
	// this sound's path actually carries per-band transmission -- a game whose
	// materials leave the bands at the sentinel never gets this DSP and so
	// sounds exactly as it did before per-band support existed.
	if (!es->eq_dsp && occ.wall_count > 0 &&
	    (fabsf(occ.tl - occ.tm) > 0.01f || fabsf(occ.tm - occ.th) > 0.01f)) {
		if (FMOD_System_CreateDSPByType(g_system, FMOD_DSP_TYPE_THREE_EQ, &es->eq_dsp) == FMOD_OK) {
			FMOD_DSP_SetParameterFloat(es->eq_dsp, 3, 250.0f);  // low/mid crossover
			FMOD_DSP_SetParameterFloat(es->eq_dsp, 4, 4000.0f); // mid/high crossover
			FMOD_DSP_SetParameterInt(es->eq_dsp, 5, 1);         // 24 dB/oct
			FMOD_Channel_AddDSP(channel, 1, es->eq_dsp);
		} else es->eq_dsp = nullptr;
	}

	// Gains are relative to the LOUDEST band, so the EQ only changes the
	// balance between bands and never the overall level -- that stays the
	// lowpass's and the distance model's job. Equal bands give 0/0/0 dB, i.e.
	// a transparent filter, which is what an unoccluded sound gets too.
	if (es->eq_dsp) {
		float tl = 1.0f, tm = 1.0f, th = 1.0f;
		if (occ.wall_count > 0) { tl = occ.tl; tm = occ.tm; th = occ.th; }
		float top = tl;
		if (tm > top) top = tm;
		if (th > top) top = th;
		if (top < 0.0001f) top = 0.0001f;
		es->cur_gl += (env_band_db(tl / top) - es->cur_gl) * 0.25f;
		es->cur_gm += (env_band_db(tm / top) - es->cur_gm) * 0.25f;
		es->cur_gh += (env_band_db(th / top) - es->cur_gh) * 0.25f;
		FMOD_DSP_SetParameterFloat(es->eq_dsp, 0, es->cur_gl);
		FMOD_DSP_SetParameterFloat(es->eq_dsp, 1, es->cur_gm);
		FMOD_DSP_SetParameterFloat(es->eq_dsp, 2, es->cur_gh);
	}
}

// ============================================================================
// Environment Init / Shutdown / Management
// ============================================================================

static void env_init() {
	if (g_env_active) return;
	env_init_materials();
	g_env_active = true;
}

static void env_shutdown() {
	if (!g_env_active) return;
	{
		std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
		for (auto& pair : g_env_sounds) {
			if (pair.second->lowpass_dsp) FMOD_DSP_Release(pair.second->lowpass_dsp);
			if (pair.second->eq_dsp) FMOD_DSP_Release(pair.second->eq_dsp);
			delete pair.second;
		}
		g_env_sounds.clear();
	}
	{
		std::lock_guard<std::mutex> lock(g_env_mutex);
		g_env_walls.clear();
	}
	g_env_materials.clear();
	g_env_active = false;
}

static env_material env_get_material(const std::string& name) {
	auto it = g_env_materials.find(name);
	if (it != g_env_materials.end()) return it->second;
	it = g_env_materials.find("generic");
	if (it != g_env_materials.end()) return it->second;
	return {0.15f, 0.05f, 0.60f, 600.0f};
}

// ============================================================================
// Script-facing functions
// ============================================================================

static bool script_env_add_wall(float minx, float maxx, float miny, float maxy, float minz, float maxz, const std::string& type, int id = -1) {
	if (!g_env_active) env_init();

	// Ensure min < max
	if (minx > maxx) { float t = minx; minx = maxx; maxx = t; }
	if (miny > maxy) { float t = miny; miny = maxy; maxy = t; }
	if (minz > maxz) { float t = minz; minz = maxz; maxz = t; }

	// Minimum thickness
	const float min_thick = 0.25f;
	if (maxx - minx < 0.01f) { minx -= min_thick; maxx += min_thick; }
	if (maxy - miny < 0.01f) { miny -= min_thick; maxy += min_thick; }
	if (maxz - minz < 0.01f) { minz -= min_thick; maxz += min_thick; }

	env_wall w;
	w.minx = minx; w.maxx = maxx;
	w.miny = miny; w.maxy = maxy;
	w.minz = minz; w.maxz = maxz;
	w.material_name = type;
	w.mat = env_get_material(type);
	w.id = id;

	/* DEVRETME YOLU da ayni duvari aliyor. Iki sahne YAN YANA tutuluyor ki
	anahtar (king_phonon_propagation) tek bir deger degisikligiyle iki yol
	arasinda gecebilsin; yoksa anahtari acmak icin oyunun butun geometrisini
	yeniden gondermesi gerekirdi. Ayni kutu, ayni id, ayni malzeme adi.
	BOYUTLAR YUKARIDA DUZELTILDIKTEN SONRA gonderiliyor (min<max ve en az
	kalinlik): sifir kalinlikta bir kutu 12 dejenere ucgen demek ve Steam
	Audio'nun isin-ucgen kesisimi onu hic bulamaz. */
	ipl_scene_add_wall(id, minx, maxx, miny, maxy, minz, maxz, type);

	std::lock_guard<std::mutex> lock(g_env_mutex);
	g_env_walls.push_back(w);
	return true;
}

static bool script_env_add_platform(float minx, float maxx, float miny, float maxy, float minz, float maxz, const std::string& type, int id = -1) {
	return script_env_add_wall(minx, maxx, miny, maxy, minz, maxz, type, id);
}

static bool script_env_remove_wall(int id) {
	if (id < 0) return false;
	/* Devretme yolu KILIDIN DISINDA cagriliyor: ipl_scene_remove_wall kendi
	kilidini aliyor ve iki kilidi ic ice almak kilitlenme riski demek. Sira
	da onemli degil, iki sahne birbirinden bagimsiz. */
	ipl_scene_remove_wall(id);
	std::lock_guard<std::mutex> lock(g_env_mutex);
	bool removed = false;
	for (auto it = g_env_walls.begin(); it != g_env_walls.end();) {
		if (it->id == id) { it = g_env_walls.erase(it); removed = true; }
		else ++it;
	}
	return removed;
}

static bool script_env_add_material(const std::string& name, float abs_low, float abs_mid, float abs_high, float scattering, float trans_low, float trans_mid, float trans_high, float strength) {
	if (!g_env_active) env_init();
	/* DEVRETME YOLU: bu imza zaten IPLMaterial'in alan duzeni
	(absorption[3], scattering, transmission[3]), yani hicbir donusum yok --
	degerler oldugu gibi gidiyor. `strength` yalnizca elle yazilan yolun
	lineer modeline ait (g_env_strength_base) ve Steam Audio'da karsiligi yok.
	Malzeme ONCE eklenmeli: ipl_scene_add_wall taninmayan malzemede duvari
	REDDEDIYOR, ve oyun zaten malzemeleri geometriden once kuruyor
	(extra_functions.nvgt env_init_materials_once). */
	ipl_material_set(name, abs_low, abs_mid, abs_high, scattering, trans_low, trans_mid, trans_high);
	// Convert 3-band format to simple values
	float absorption = (abs_low + abs_mid + abs_high) / 3.0f;
	float transmission = (trans_low + trans_mid + trans_high) / 3.0f;
	// The three bands used to be averaged away here; they are kept now so the
	// occlusion filter can shape the spectrum instead of only moving a single
	// cutoff. `transmission` stays as the average because the lowpass cutoff
	// and the material presets are still expressed in those terms.
	float reflection = 1.0f - absorption - transmission;
	if (reflection < 0.0f) reflection = 0.0f;
	// Estimate lowpass from transmission: less transmission = lower cutoff
	float lowpass = 200.0f + transmission * 21800.0f; // 200..22000 Hz range
	std::lock_guard<std::mutex> lock(g_env_mutex);
	env_material m = {absorption, transmission, reflection, lowpass};
	m.trans_low = trans_low; m.trans_mid = trans_mid; m.trans_high = trans_high;
	m.strength = strength;
	g_env_materials[name] = m;
	return true;
}

static void script_env_reset() {
	{
		std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
		for (auto& pair : g_env_sounds) {
			if (pair.second->lowpass_dsp) FMOD_DSP_Release(pair.second->lowpass_dsp);
			if (pair.second->eq_dsp) FMOD_DSP_Release(pair.second->eq_dsp);
			delete pair.second;
		}
		g_env_sounds.clear();
	}
	{
		std::lock_guard<std::mutex> lock(g_env_mutex);
		g_env_walls.clear();
	}
	/* Devretme yolunun sahnesi de bosalsin, yoksa reset sonrasi eski geometri
	orada yasamaya devam eder ve iki yol farkli dunya gorur. */
	ipl_scene_reset();
}

static void script_env_commit() {
	// Elle yazilan yolda duvarlar zaten aninda etkin, yapacak is yok.
	/* Devretme yolunda ise commit GERCEK bir adim: iplSceneCommit sahneyi
	yeniden insa ediyor. Oyun bu fonksiyonu geometriyi yazdiktan sonra
	cagiriyor, yani dogru yer burasi. Geometri degismediyse ipl_scene_commit
	kendisi cikiyor. */
	ipl_scene_commit();
}

static bool script_env_is_active() {
	return g_env_active;
}

static void env_update_listener(float x, float y, float z, float rotation) {
	g_env_lx = x; g_env_ly = y; g_env_lz = z; g_env_lrot = rotation;
}

// Compatibility stubs for old code
static void env_detach_sound(void* key) {
	// Will be called from king_sound destructor - just remove tracking
	std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
	auto it = g_env_sounds.find(key);
	if (it == g_env_sounds.end()) return;
	if (it->second->lowpass_dsp) FMOD_DSP_Release(it->second->lowpass_dsp);
	delete it->second;
	g_env_sounds.erase(it);
}

// Check if any wall blocks the line between two points. Returns wall count (0 = no wall).
static int script_env_check_wall(float lx, float ly, float lz, float sx, float sy, float sz) {
	if (!g_env_active) return 0;
	env_occlusion_result r = env_query_occlusion(lx, ly, lz, sx, sy, sz);
	return r.wall_count;
}

// Turn the linear-strength model on (base > 0) or off (base <= 0).
static void script_env_set_strength_model(float base, float floor_hz) {
	if (!g_env_active) env_init();
	g_env_strength_base = base;
	g_env_strength_floor = floor_hz;
}

// Diagnostic: what the occlusion query decides for one listener->source path.
// Purely additive; nothing in the engine calls it. Useful for tuning wall
// strengths from script, and for proving a change did not move an existing
// material's cutoff.
static std::string script_env_occlusion_info(float lx, float ly, float lz, float sx, float sy, float sz) {
	if (!g_env_active) return "inactive";
	env_occlusion_result r = env_query_occlusion(lx, ly, lz, sx, sy, sz);
	return "walls=" + std::to_string(r.wall_count) +
	       " cutoff=" + std::to_string(r.lowpass_cutoff) +
	       " low=" + std::to_string(r.tl) +
	       " mid=" + std::to_string(r.tm) +
	       " high=" + std::to_string(r.th);
}

// Diagnostic: per-sound filter state read back FROM FMOD, not from our own
// cached copy. Answers "is the lowpass actually on the channel and at the
// cutoff we think it is", which no other query can.
static std::string script_env_sounds_debug() {
	std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
	const char nl = 10;
	std::string r = "tracked=" + std::to_string(g_env_sounds.size());
	int i = 0;
	for (auto& pair : g_env_sounds) {
		king_env_sound* s = pair.second;
		r += nl; r += "  [" + std::to_string(i++) + "]";
		if (!s->lowpass_dsp) { r += " lowpass=YOK"; }
		else {
			float hz = -1.0f;
			FMOD_DSP_GetParameterFloat(s->lowpass_dsp, 0, &hz, nullptr, 0);
			FMOD_BOOL act = 0, byp = 0;
			FMOD_DSP_GetActive(s->lowpass_dsp, &act);
			FMOD_DSP_GetBypass(s->lowpass_dsp, &byp);
			r += " lowpass fmod=" + std::to_string((int)hz) + "Hz bizim=" + std::to_string((int)s->current_cutoff) + "Hz";
			r += " aktif=" + std::to_string(act ? 1 : 0) + " bypass=" + std::to_string(byp ? 1 : 0);
			int numdsp = -1;
			FMOD_BOOL playing = 0;
			if (s->attached_channel) {
				FMOD_Channel_GetNumDSPs(s->attached_channel, &numdsp);
				FMOD_Channel_IsPlaying(s->attached_channel, &playing);
			}
			r += " kanal_dsp=" + std::to_string(numdsp) + " caliyor=" + std::to_string(playing ? 1 : 0);
		}
		if (s->eq_dsp) {
			r += " eq=" + std::to_string((int)s->cur_gl) + "/" + std::to_string((int)s->cur_gm) + "/" + std::to_string((int)s->cur_gh) + "dB";
		}
	}
	return r;
}

static std::string script_env_debug() {
	std::string r;
	r += "active=" + std::to_string(g_env_active ? 1 : 0);
	r += " walls=" + std::to_string(g_env_walls.size());
	r += " sounds=" + std::to_string(g_env_sounds.size());
	r += " listener=(" + std::to_string(g_env_lx) + "," + std::to_string(g_env_ly) + "," + std::to_string(g_env_lz) + ")";

	// Test occlusion for first tracked sound
	std::lock_guard<std::mutex> lock(g_env_sounds_mutex);
	for (auto& pair : g_env_sounds) {
		king_env_sound* s = pair.second;
		r += " cutoff=" + std::to_string((int)s->current_cutoff);
		r += " vol_factor=" + std::to_string(s->current_vol_factor);
		r += " lp_active=" + std::to_string(s->lowpass_active ? 1 : 0);
		break;
	}
	return r;
}
