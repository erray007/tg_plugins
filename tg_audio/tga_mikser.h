#pragma once

/* MIXER: A GROUP THAT HANGS UNDER A BUS, NEVER UNDER THE MASTER.
 *
 * Legacy had this type too and it was also an FMOD ChannelGroup
 * (king_mixer.h:78), but its parent was the master group and
 * sound.set_mixer moved the channel straight into it
 * (king_sound.h:1376). In FMOD a channel belongs to exactly ONE group,
 * and in this engine that slot is what the bus tree uses - so copying
 * legacy would take a sound OUT of the tree and silently cost it four
 * things that the game depends on:
 *
 *   - the player's slider (bus player gain, tga_dsp.h)
 *   - the sleep duck (the bus's second gain, with its own ramp)
 *   - the water and environment filter, which lives on `diegetic`
 *   - whatever a map region ducks while the player stands in it
 *
 * A "feature" that quietly subtracts four is not a feature, so the
 * group here is created as a CHILD of a bus: the chain is
 * channel -> mixer -> bus -> diegetic -> master, and every gain, duck
 * and group DSP above it still applies. The mixer only adds its own
 * knob on top, which is the thing a caller actually wants: one handle
 * for a subset of sounds (a radio station, one speaker's voice) that
 * the seven fixed buses cannot express.
 *
 * WHAT IS DELIBERATELY STILL A STUB: set_position and set_hrtf. Legacy
 * carried an HRTF DSP on the group and spatialised a whole group from
 * one direction. This engine spatialises per channel - the Steam Audio
 * DSP is attached to the channel at index 0 (tga_sound.h) - so a
 * group-level spatialiser would be a SECOND mechanism for the same
 * thing, which is the single most expensive class of bug in this
 * project's history (the per-sound HRTF fighting the pan law, and the
 * engine-local vs world wall coordinates). The per-channel path keeps
 * working for sounds inside a mixer precisely because the mixer sits
 * downstream of it; that is measured in t_mikser rather than asserted
 * here.
 *
 * UNITS ARE LEGACY'S, deliberately: volume dB clamped to <= 0
 * (king_mixer.h:310), pitch percent with 100 as normal (:338), pan
 * -100..100 (:363). Scripts written against the old engine keep their
 * numbers; the bus API is the one that speaks percent. */

#include <vector>
#include "tga_dsp.h"
#include "tga_kaydirma.h"

static float tga_mik_db_lin(float db) {
	if (db <= -100.0f) return 0.0f;
	return (float)pow(10.0, db / 20.0);
}

/* KAYDIRAN MIKSERLERIN DEFTERI. Bos oldugu surece tga_update'e bir vektor
kontrolu kadar: mikser sayisi degil KAYDIRAN mikser sayisi kadar is. Defterden
dusme uc yoldan oluyor -- kaydirma biter, set_volume onu iptal eder, ya da
mikser yok olur (yikici) -- cunku defter ham isaretci tutuyor. */
struct tga_mixer;
static void tga_mikser_kay_ekle(tga_mixer* m);
static void tga_mikser_kay_sil(tga_mixer* m);

struct tga_mixer {
	int ref = 1;
	FMOD_CHANNELGROUP* grup = nullptr;
	/* Which engine generation built `grup`. FMOD releases every group with
	the system, so after a restart the pointer dangles and releasing it would
	be worse than leaking it - the bus table keys on the same counter for the
	same reason (tga_dsp.h tga_bus_group). */
	unsigned int nesil = 0;
	int bus = TGA_BUS_WORLD;
	float volume_db = 0.0f;
	float pan = 0.0f;
	float pitch = 100.0f;
	/* Seviye kaydirmasi. YALNIZ seviye: king'in mikserinde pan ve perde
	kaydirmasi da var, ama mikserin pan'i bizde bir TUZAK tasiyor -- notr pan
	yazmak sesi 0.7071 yapiyor (dugmeleri_yaz'daki olcum), yani 0'a oturan bir
	pan kaydirmasi sessizce 3 dB goturur. Ihtiyac dogunca once o duzelecek. */
	tga_kaydirma vol_kay;

	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }

	~tga_mixer() {
		/* Defter ham isaretci tutuyor: yok olan mikser kendini dusurmezse
		bir sonraki tga_update sarkan bir isaretciyi okur. */
		tga_mikser_kay_sil(this);
		if (grup && g_tga_system && nesil == g_tga_generation) FMOD_ChannelGroup_Release(grup);
		grup = nullptr;
	}

	void dugmeleri_yaz() {
		if (!grup) return;
		FMOD_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
		float p = pitch / 100.0f;
		if (p < 0.01f) p = 0.01f;
		FMOD_ChannelGroup_SetPitch(grup, p);
		/* !!! PAN 0 ISE DOKUNULMUYOR, VE BU OLCULDU !!! SetPan bir karistirma
		matrisi kuruyor ve FMOD'un pan yasasi stereo bir sinyali merkezde
		heriki kanaldan 1/sqrt(2) ile geciriyor: notr bir miksere girmek sesi
		0.7071 yapiyordu (t_mikser ilk kosumunda tam bu sayi okundu, -3 dB).
		Mikser hicbir sey istenmeden sessiz bir boru olmali, o yuzden pan
		yalniz GERCEKTEN istenince yaziliyor. Legacy de SetPan'i ancak
		set_pan cagrilinca yaziyordu (king_mixer.h:363), yani bu fark bir
		uyumsuzluk degil ayni davranis. */
		if (pan != 0.0f) {
			float pn = pan / 100.0f;
			if (pn < -1.0f) pn = -1.0f;
			if (pn > 1.0f) pn = 1.0f;
			FMOD_ChannelGroup_SetPan(grup, pn);
		}
	}

	void ebeveyne_bagla() {
		if (!grup) return;
		/* A group has one parent and AddGroup MOVES it, so this is also how a
		bus change re-routes an existing mixer. nullptr means the bus group
		could not be built; the mixer then stays where it is rather than being
		orphaned onto the master. */
		FMOD_CHANNELGROUP* ust = tga_bus_group(bus);
		if (ust) FMOD_ChannelGroup_AddGroup(ust, grup, false, nullptr);
	}

	/* Built on first use rather than in the constructor: a script can create a
	mixer before the engine is initialised (the game declares them as globals),
	and a mixer that never carries a sound should not cost a group. */
	FMOD_CHANNELGROUP* grup_al() {
		if (!g_tga_system) return nullptr;
		if (grup && nesil != g_tga_generation) grup = nullptr;
		if (grup) return grup;
		if (FMOD_System_CreateChannelGroup(g_tga_system, "tg_audio mixer", &grup) != FMOD_OK) {
			grup = nullptr;
			return nullptr;
		}
		nesil = g_tga_generation;
		ebeveyne_bagla();
		dugmeleri_yaz();
		return grup;
	}

	void set_volume(float v) {
		/* ELLE YAZILAN DEGER KAYDIRMAYI KAZANIR (king ile ayni): yoksa
		kaydirma bir sonraki adimda yazilani ezer ve "yazdim ama olmadi"
		halini uretir. */
		vol_kay.iptal();
		tga_mikser_kay_sil(this);
		if (v < -100.0f) v = -100.0f;
		/* The upper clamp is legacy's and it is not cosmetic: this game hands
		the same number to a percent API and to a dB one, and without the clamp
		a stray 100 asks for 10^(100/20) = 100000x. It happened once and the
		menu sounds exploded (tga_sound.h set_volume carries the same note). */
		if (v > 0.0f) v = 0.0f;
		volume_db = v;
		if (grup) FMOD_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
	}
	/* Kaydirma varken ARA DEGERI donduruyor: hedefi dondurmek "kaydirma
	bitti mi" sorusunu okunan degerden cevaplanamaz yapardi. Once ilerletiyor,
	cunku kaydirmayi soran ilerletmezse bayrak hic dusmez. */
	float get_volume() {
		kaydirma_ilerlet();
		return volume_db;
	}

	/* ADIM: kaydirmayi simdiki DSP saatine getirip gruba yaziyor. Donus
	degeri "hala kaydiriyor" -- defter bununla temizleniyor. */
	bool kaydirma_ilerlet() {
		if (!vol_kay.aktif) return false;
		if (!grup || nesil != g_tga_generation || !g_tga_system) {
			vol_kay.iptal();
			return false;
		}
		volume_db = (float)vol_kay.ilerlet();
		FMOD_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
		return vol_kay.aktif;
	}

	/* GRUP SART (king: king_mixer.h:318 "if (!group) return false"). Bizde
	grup tembel kuruluyor, o yuzden once kurulmaya CALISILIYOR: motor yoksa
	istek reddediliyor, sessizce yutulmuyor. */
	bool slide_volume(float hedef, unsigned int ms) {
		if (!grup_al()) return false;
		if (hedef < -100.0f) hedef = -100.0f;
		if (hedef > 0.0f) hedef = 0.0f;
		vol_kay.basla(volume_db, hedef, ms);
		tga_mikser_kay_ekle(this);
		return true;
	}

	bool volume_sliding() {
		kaydirma_ilerlet();
		return vol_kay.aktif;
	}

	void set_pan(float v) {
		if (v < -100.0f) v = -100.0f;
		if (v > 100.0f) v = 100.0f;
		pan = v;
		if (grup) FMOD_ChannelGroup_SetPan(grup, pan / 100.0f);
	}
	float get_pan() const { return pan; }

	void set_pitch(float v) {
		if (v < 1.0f) v = 1.0f;
		if (v > 10000.0f) v = 10000.0f;
		pitch = v;
		if (grup) FMOD_ChannelGroup_SetPitch(grup, pitch / 100.0f);
	}
	float get_pitch() const { return pitch; }

	/* An unknown name is REFUSED and the mixer stays where it was. Silently
	moving it to the master would put every sound in it outside the water
	filter and the duck - the failure would be a typo and the symptom would be
	"the diving sounds dry sometimes", which is unfindable by ear. The bus
	table refuses unknown names for the same reason. */
	bool set_bus_ad(const std::string& ad) {
		const int i = tga_bus_bul(ad);
		if (i < 0) return false;
		if (i == bus) return true;
		bus = i;
		if (grup) ebeveyne_bagla();
		return true;
	}
	std::string get_bus_ad() const {
		if (bus < 0 || bus >= TGA_BUS_SAYI) return std::string();
		return std::string(g_tga_bus[bus].ad);
	}

	/* Group level effects: not wired yet. Per-sound set_fx is real (tga_fx.h)
	and covers what the game asks for today; a group variant needs tga_fx to
	address a ChannelGroup as well as a channel, and nothing calls it yet. */
	int set_fx(const std::string&, int) { tga_stub_hit("mixer.set_fx"); return -1; }
	/* Nested mixers: legacy allowed them (AddGroup onto another mixer). Left
	as a stub because the useful nesting - mixer under BUS - is what set_bus
	already does, and a tree of script-made groups would need its own cycle
	check. */
	bool set_mixer(tga_mixer*) { tga_stub_hit("mixer.set_mixer"); return false; }
	/* See the header note: these two stay stubs on purpose. */
	void set_hrtf(bool) { tga_stub_hit("mixer.set_hrtf"); }
	bool set_position(float, float, float, float, float, float) {
		tga_stub_hit("mixer.set_position");
		return false;
	}
};

static std::vector<tga_mixer*> g_tga_kay_mikserler;

static void tga_mikser_kay_ekle(tga_mixer* m) {
	if (!m) return;
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); i++) {
		if (g_tga_kay_mikserler[i] == m) return;
	}
	g_tga_kay_mikserler.push_back(m);
}

static void tga_mikser_kay_sil(tga_mixer* m) {
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); i++) {
		if (g_tga_kay_mikserler[i] == m) {
			g_tga_kay_mikserler.erase(g_tga_kay_mikserler.begin() + i);
			return;
		}
	}
}

static void tga_mikser_kaydirma_update() {
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); ) {
		if (g_tga_kay_mikserler[i]->kaydirma_ilerlet()) i++;
		else g_tga_kay_mikserler.erase(g_tga_kay_mikserler.begin() + i);
	}
}

static tga_mixer* tga_mixer_factory() { return new tga_mixer(); }

/* Script property adapters: `m.bus = "ambience"` has to be a void setter to be
a property, so the refusal is read back from the property rather than returned.
t_mikser measures both halves - that the new bus's gain arrives and that the
old one's no longer does. */
static void tga_mixer_set_bus(tga_mixer* m, const std::string& ad) {
	if (m) m->set_bus_ad(ad);
}
static std::string tga_mixer_get_bus(tga_mixer* m) {
	return m ? m->get_bus_ad() : std::string();
}
