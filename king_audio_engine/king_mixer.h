#pragma once
/* king_mixer.h - king_mixer class (FMOD ChannelGroup) */

#include "king_common.h"
#include "king_hrtf.h"
#include "king_slide.h"
#include "king_fx.h"

// ============================================================================
// Mixer (FMOD ChannelGroup)
// ============================================================================

class king_mixer {
	int refcount;
	slide_state vol_slide, pitch_slide, pan_slide;
	std::vector<king_fx_entry> effects;
	float current_pan;
	FMOD_DSP* hrtf_dsp;
	hrtf_shared_data hrtf_direction;
	FMOD_DSP* convolver_dsp;
	bool reverb_is_sfx = false; // convolver_dsp is an SFXREVERB (parameter-updatable in place)
	std::vector<short> ir_pcm_data; // IR verisi bellekte kalmali, FMOD referans tutuyor
	bool use_hrtf;
	float snd_x, snd_y, snd_z;
	float lst_x, lst_y, lst_z;
	float rotation;

	void attach_hrtf() {
		if (hrtf_dsp || !group || !g_system || !g_phonon_context || !g_phonon_hrtf) return;
		FMOD_RESULT result = FMOD_System_CreateDSP(g_system, &g_hrtf_dsp_desc, &hrtf_dsp);
		if (result != FMOD_OK) { hrtf_dsp = nullptr; return; }
		// Direction data goes into the DSP userdata slot before the DSP joins the
		// group, so the mixer-thread callback reads it without any lock.
		FMOD_DSP_SetUserData(hrtf_dsp, &hrtf_direction);
		result = FMOD_ChannelGroup_AddDSP(group, 0, hrtf_dsp);
		if (result != FMOD_OK) {
			FMOD_DSP_Release(hrtf_dsp);
			hrtf_dsp = nullptr;
		}
	}

	void detach_hrtf() {
		if (!hrtf_dsp) return;
		if (group) FMOD_ChannelGroup_RemoveDSP(group, hrtf_dsp);
		FMOD_DSP_Release(hrtf_dsp);
		hrtf_dsp = nullptr;
	}

	void update_hrtf_direction() {
		if (!use_hrtf || !hrtf_dsp) return;
		float dx = snd_x - lst_x;
		float dy = snd_y - lst_y;
		float dz = snd_z - lst_z;
		float rad = deg2rad(rotation);
		float cos_r = cosf(rad);
		float sin_r = sinf(rad);
		float local_x = dx * cos_r - dy * sin_r;
		float local_y = dx * sin_r + dy * cos_r;
		float local_z = dz;
		float len = sqrtf(local_x * local_x + local_y * local_y + local_z * local_z);
		if (len > 0.0001f) {
			local_x /= len; local_y /= len; local_z /= len;
		} else {
			local_x = 0.0f; local_y = 1.0f; local_z = 0.0f;
		}
		hrtf_direction.dir_x.store(local_x, std::memory_order_relaxed);
		hrtf_direction.dir_y.store(local_z, std::memory_order_relaxed);
		hrtf_direction.dir_z.store(-local_y, std::memory_order_relaxed);
	}

public:
	FMOD_CHANNELGROUP* group;
	king_mixer* parent;

	king_mixer() : refcount(1), group(nullptr), parent(nullptr), current_pan(0.0f),
		hrtf_dsp(nullptr), use_hrtf(false), convolver_dsp(nullptr),
		snd_x(0), snd_y(0), snd_z(0), lst_x(0), lst_y(0), lst_z(0), rotation(0) {
		if (g_system) FMOD_System_CreateChannelGroup(g_system, nullptr, &group);
	}

	~king_mixer() {
		remove_reverb();
		detach_hrtf();
		fx_cleanup(effects);
		if (group) { FMOD_ChannelGroup_Release(group); group = nullptr; }
	}

	void AddRef() { asAtomicInc(refcount); }
	void Release() { if (asAtomicDec(refcount) < 1) delete this; }

	bool set_mixer(king_mixer* m) {
		if (!group) return false;
		if (parent && parent->group) {
			FMOD_CHANNELGROUP* master = nullptr;
			FMOD_System_GetMasterChannelGroup(g_system, &master);
			if (master) FMOD_ChannelGroup_AddGroup(master, group, false, nullptr);
		}
		parent = m;
		if (m && m->group) FMOD_ChannelGroup_AddGroup(m->group, group, false, nullptr);
		return true;
	}

	bool add_mixer(king_mixer* m) {
		if (!group || !m || !m->group) return false;
		if (FMOD_ChannelGroup_AddGroup(group, m->group, false, nullptr) != FMOD_OK) return false;
		m->parent = this;
		return true;
	}

	bool remove_mixer(king_mixer* m) {
		if (!group || !m || !m->group || !g_system) return false;
		FMOD_CHANNELGROUP* master = nullptr;
		FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (!master) return false;
		if (FMOD_ChannelGroup_AddGroup(master, m->group, false, nullptr) != FMOD_OK) return false;
		m->parent = nullptr;
		return true;
	}

	bool add_sound(king_sound* s);
	bool remove_sound(king_sound* s);

	bool set_reverb(float decay_time, float wet, float dry, float diffusion, float density,
	                float early_delay, float late_delay, float hf_reference, float hf_decay_ratio,
	                float low_shelf_freq, float low_shelf_gain, float high_cut, float early_late_mix) {
		if (!group || !g_system) return false;
		// The game calls this every tick while the player stands in a reverb
		// region. If an SFXREVERB is already attached, only update its parameters
		// — tearing the DSP down and rebuilding it each tick edits the live mixer
		// graph ~50x/second, which crackles and kills the reverb tail.
		bool fresh = false;
		if (!convolver_dsp || !reverb_is_sfx) {
			remove_reverb();
			FMOD_RESULT result = FMOD_System_CreateDSPByType(g_system, FMOD_DSP_TYPE_SFXREVERB, &convolver_dsp);
			if (result != FMOD_OK) { convolver_dsp = nullptr; return false; }
			reverb_is_sfx = true;
			fresh = true;
		}
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_DECAYTIME, decay_time);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_EARLYDELAY, early_delay);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_LATEDELAY, late_delay);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_HFREFERENCE, hf_reference);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_HFDECAYRATIO, hf_decay_ratio);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_DIFFUSION, diffusion);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_DENSITY, density);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_LOWSHELFFREQUENCY, low_shelf_freq);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_LOWSHELFGAIN, low_shelf_gain);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_HIGHCUT, high_cut);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_EARLYLATEMIX, early_late_mix);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_WETLEVEL, wet);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_SFXREVERB_DRYLEVEL, dry);
		// Join the mixer graph only after every parameter is in place — a fresh
		// SFXREVERB runs at its (loud) defaults for a few blocks otherwise, which
		// is heard as a burst when entering a reverb region.
		if (fresh) {
			FMOD_RESULT result = FMOD_ChannelGroup_AddDSP(group, FMOD_CHANNELCONTROL_DSP_TAIL, convolver_dsp);
			if (result != FMOD_OK) {
				FMOD_DSP_Release(convolver_dsp); convolver_dsp = nullptr;
				reverb_is_sfx = false;
				return false;
			}
		}
		return true;
	}

	// Preset reverb'ler
	bool set_reverb_preset(const std::string& preset, float wet, float dry) {
		// decay, wet, dry, diffusion, density, early_delay, late_delay, hf_ref, hf_ratio, lsf, lsg, hcut, elm
		if (preset == "room")
			return set_reverb(400, wet, dry, 80, 60, 5, 10, 5000, 50, 250, 0, 8000, 60);
		if (preset == "hall")
			return set_reverb(2500, wet, dry, 100, 100, 10, 30, 5000, 60, 250, 0, 6000, 50);
		if (preset == "cave")
			return set_reverb(4000, wet, dry, 60, 80, 15, 50, 3000, 40, 200, 0, 4000, 40);
		if (preset == "bathroom")
			return set_reverb(1200, wet, dry, 90, 90, 3, 8, 6000, 70, 300, 0, 9000, 70);
		if (preset == "arena")
			return set_reverb(5000, wet, dry, 100, 100, 20, 60, 4000, 50, 200, 0, 5000, 30);
		if (preset == "hangar")
			return set_reverb(8000, wet, dry, 80, 100, 25, 80, 3000, 30, 150, 0, 3500, 25);
		if (preset == "forest")
			return set_reverb(1500, wet, dry, 40, 30, 50, 80, 2000, 20, 150, -10, 3000, 80);
		if (preset == "tunnel")
			return set_reverb(3000, wet, dry, 50, 70, 10, 40, 4000, 45, 250, 0, 5000, 45);
		if (preset == "underwater")
			return set_reverb(2000, wet, dry, 70, 90, 5, 15, 1500, 80, 100, 0, 2000, 50);
		return false;
	}

	// Parse WAV file directly, return 16-bit PCM data
	static bool parse_wav_to_pcm16(const char* data, size_t size, std::vector<short>& out) {
		if (size < 44 || !data) return false;
		// Verify RIFF header
		if (memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) return false;
		// Find fmt and data chunks
		int channels = 0, sample_rate = 0, bits_per_sample = 0;
		const char* pcm_data = nullptr;
		uint32_t pcm_size = 0;
		size_t pos = 12;
		while (pos + 8 <= size) {
			uint32_t chunk_size = *(uint32_t*)(data + pos + 4);
			if (memcmp(data + pos, "fmt ", 4) == 0 && pos + 8 + chunk_size <= size) {
				uint16_t audio_fmt = *(uint16_t*)(data + pos + 8);
				channels = *(uint16_t*)(data + pos + 10);
				sample_rate = *(uint32_t*)(data + pos + 12);
				bits_per_sample = *(uint16_t*)(data + pos + 22);
				if (audio_fmt != 1) return false; // Only PCM
			} else if (memcmp(data + pos, "data", 4) == 0) {
				pcm_data = data + pos + 8;
				pcm_size = chunk_size;
				if (pos + 8 + pcm_size > size) pcm_size = (uint32_t)(size - pos - 8);
				break;
			}
			pos += 8 + chunk_size;
			if (chunk_size % 2) pos++; // padding
		}
		if (!pcm_data || pcm_size == 0 || channels == 0) return false;
		if (bits_per_sample == 16) {
			uint32_t n = pcm_size / sizeof(short);
			out.assign((const short*)pcm_data, (const short*)pcm_data + n);
		} else if (bits_per_sample == 24) {
			uint32_t n = pcm_size / 3;
			out.resize(n);
			const unsigned char* b = (const unsigned char*)pcm_data;
			for (uint32_t i = 0; i < n; i++) {
				int val = b[i*3] | (b[i*3+1] << 8) | ((signed char)b[i*3+2] << 16);
				out[i] = (short)(val >> 8);
			}
		} else if (bits_per_sample == 32) {
			uint32_t n = pcm_size / sizeof(int);
			out.resize(n);
			const int* d = (const int*)pcm_data;
			for (uint32_t i = 0; i < n; i++) out[i] = (short)(d[i] >> 16);
		} else {
			return false;
		}
		// FMOD's convolution reverb wants the impulse response as 16-bit PCM
		// whose FIRST value is the channel count, with the interleaved samples
		// after it. Without that prefix FMOD reads the first audio sample as a
		// channel count and sizes the IR from it -- with a real recording that
		// is a nonsense number and the DSP walks off the end of the buffer.
		out.insert(out.begin(), (short)channels);
		return true;
	}

	// Create convolution DSP from PCM16 data and attach to group
	bool apply_convolution(float wet, float dry, bool linked) {
		if (ir_pcm_data.empty() || !group || !g_system) return false;
		FMOD_RESULT result = FMOD_System_CreateDSPByType(g_system, FMOD_DSP_TYPE_CONVOLUTIONREVERB, &convolver_dsp);
		if (result != FMOD_OK) { convolver_dsp = nullptr; return false; }
		result = FMOD_DSP_SetParameterData(convolver_dsp, FMOD_DSP_CONVOLUTION_REVERB_PARAM_IR,
			ir_pcm_data.data(), (unsigned int)(ir_pcm_data.size() * sizeof(short)));
		if (result != FMOD_OK) { FMOD_DSP_Release(convolver_dsp); convolver_dsp = nullptr; return false; }
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_CONVOLUTION_REVERB_PARAM_WET, wet);
		FMOD_DSP_SetParameterFloat(convolver_dsp, FMOD_DSP_CONVOLUTION_REVERB_PARAM_DRY, dry);
		FMOD_DSP_SetParameterBool(convolver_dsp, FMOD_DSP_CONVOLUTION_REVERB_PARAM_LINKED, linked);
		result = FMOD_ChannelGroup_AddDSP(group, FMOD_CHANNELCONTROL_DSP_TAIL, convolver_dsp);
		if (result != FMOD_OK) { FMOD_DSP_Release(convolver_dsp); convolver_dsp = nullptr; return false; }
		return true;
	}

	// Load IR wav file directly (no FMOD Sound), parse WAV, feed to convolution reverb
	bool set_convolution(const std::string& filename, float wet = 0.0f, float dry = 0.0f, bool linked = false) {
		if (!group || !g_system) return false;
		remove_reverb();
		// Read file into memory
		std::ifstream f(filename, std::ios::binary | std::ios::ate);
		if (!f.is_open()) return false;
		size_t fsize = (size_t)f.tellg();
		f.seekg(0);
		std::string buf(fsize, '\0');
		f.read(&buf[0], fsize);
		f.close();
		if (!parse_wav_to_pcm16(buf.data(), buf.size(), ir_pcm_data)) return false;
		return apply_convolution(wet, dry, linked);
	}

	bool set_convolution_pack(const std::string& filename, king_pack* pack, float wet = 0.0f, float dry = 0.0f, bool linked = false) {
		if (!pack || !group || !g_system) return false;
		std::string data = pack->get_file_content(filename);
		if (data.empty()) return false;
		remove_reverb();
		if (!parse_wav_to_pcm16(data.data(), data.size(), ir_pcm_data)) return false;
		return apply_convolution(wet, dry, linked);
	}

	void remove_reverb() {
		if (convolver_dsp) {
			if (group) FMOD_ChannelGroup_RemoveDSP(group, convolver_dsp);
			FMOD_DSP_Release(convolver_dsp);
			convolver_dsp = nullptr;
		}
		reverb_is_sfx = false;
		ir_pcm_data.clear();
	}

	// volume: 0 = silent, 100 = normal, 200 = 2x amplified
	float get_volume() {
		if (vol_slide.is_active()) {
			float v = vol_slide.update();
			if (group) FMOD_ChannelGroup_SetVolume(group, db_to_linear(v));
			return v;
		}
		if (!group) return -100.0f;
		float vol = 0.0f;
		FMOD_ChannelGroup_GetVolume(group, &vol);
		return linear_to_db(vol);
	}

	void set_volume(float v) {
		vol_slide.active.store(false);
		if (v < -100.0f) v = -100.0f;
		if (v > 0.0f) v = 0.0f;
		if (group) FMOD_ChannelGroup_SetVolume(group, db_to_linear(v));
	}

	bool slide_volume(float target_vol, unsigned int time_ms) {
		if (!group) return false;
		if (target_vol < -100.0f) target_vol = -100.0f;
		if (target_vol > 0.0f) target_vol = 0.0f;
		vol_slide.begin(get_volume(), target_vol, time_ms);
		return true;
	}

	float get_pitch() {
		if (pitch_slide.is_active()) {
			float v = pitch_slide.update();
			float p = v / 100.0f; if (p < 0.01f) p = 0.01f;
			if (group) FMOD_ChannelGroup_SetPitch(group, p);
			return v;
		}
		if (!group) return 100.0f;
		float p = 1.0f;
		FMOD_ChannelGroup_GetPitch(group, &p);
		return p * 100.0f;
	}

	void set_pitch(float pitch_pct) {
		pitch_slide.active.store(false);
		if (!group) return;
		float p = pitch_pct / 100.0f; if (p < 0.01f) p = 0.01f;
		FMOD_ChannelGroup_SetPitch(group, p);
	}

	bool slide_pitch(float target_pct, unsigned int time_ms) {
		if (!group) return false;
		pitch_slide.begin(get_pitch(), target_pct, time_ms);
		return true;
	}

	float get_pan() {
		if (pan_slide.is_active()) {
			float v = pan_slide.update();
			float p = v / 100.0f;
			if (p < -1.0f) p = -1.0f; if (p > 1.0f) p = 1.0f;
			if (group) FMOD_ChannelGroup_SetPan(group, p);
			current_pan = v;
			return v;
		}
		return current_pan;
	}

	void set_pan(float pan) {
		pan_slide.active.store(false);
		current_pan = pan;
		if (!group) return;
		float p = pan / 100.0f;
		if (p < -1.0f) p = -1.0f; if (p > 1.0f) p = 1.0f;
		FMOD_ChannelGroup_SetPan(group, p);
	}

	bool slide_pan(float target_pan, unsigned int time_ms) {
		if (!group) return false;
		pan_slide.begin(get_pan(), target_pan, time_ms);
		return true;
	}

	void set_hrtf(bool enable) {
		if (use_hrtf == enable) return;
		use_hrtf = enable;
		if (group) {
			if (enable) {
				attach_hrtf();
				update_hrtf_direction();
			} else {
				detach_hrtf();
			}
		}
	}

	bool set_position(float listener_x, float listener_y, float listener_z,
	                   float sound_x, float sound_y, float sound_z, float rot) {
		if (!group) return false;
		lst_x = listener_x; lst_y = listener_y; lst_z = listener_z;
		snd_x = sound_x; snd_y = sound_y; snd_z = sound_z;
		rotation = rot;
		if (use_hrtf) update_hrtf_direction();
		return true;
	}

	int set_fx(const std::string& fx, int idx) {
		if (!group) return -1;
		return fx_set_impl(effects, group, fx_channelgroup_add_dsp, fx_channelgroup_remove_dsp, fx, idx);
	}

	// On a mixer it is READING the value that advances a slide and writes it to
	// FMOD (see get_volume). So a query has to read first: otherwise polling
	// is_volume_sliding() on its own neither moves the slide nor ever clears
	// the flag, and waiting for a mixer fade never returns.
	bool is_sliding() { get_volume(); get_pitch(); get_pan(); return vol_slide.is_active() || pitch_slide.is_active() || pan_slide.is_active(); }
	bool is_pan_sliding() { get_pan(); return pan_slide.is_active(); }
	bool is_pitch_sliding() { get_pitch(); return pitch_slide.is_active(); }
	bool is_volume_sliding() { get_volume(); return vol_slide.is_active(); }
};
