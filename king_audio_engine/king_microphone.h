#pragma once
/* king_microphone.h - Microphone, input/output device functions, factories */

#include "king_common.h"
#include "king_init.h"
#include "king_mixer.h"
#include "king_sound.h"

// ============================================================================
// Factory / Globals / Registration helpers
// ============================================================================

// Out-of-line definitions for king_mixer methods that need king_sound
inline bool king_mixer::add_sound(king_sound* s) {
	if (!group || !s || !s->channel) return false;
	if (FMOD_Channel_SetChannelGroup(s->channel, group) != FMOD_OK) return false;
	s->output_mixer = this;
	return true;
}

inline bool king_mixer::remove_sound(king_sound* s) {
	if (!group || !s || !s->channel || !g_system) return false;
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (!master) return false;
	if (FMOD_Channel_SetChannelGroup(s->channel, master) != FMOD_OK) return false;
	s->output_mixer = nullptr;
	return true;
}

static king_sound* ScriptSound_Factory() { king_init(); return new king_sound(); }
static king_mixer* ScriptMixer_Factory() { king_init(); return new king_mixer(); }
static bool king_sound_available() { return king_init(); }

static void set_default_pack(pack_interface* pack) {
	if (pack) pack->duplicate();
	if (g_default_pack) g_default_pack->release();
	g_default_pack = pack;
}
static void set_default_pack_kp(king_pack* p) { set_default_pack(p); }
static void set_default_pack_vp(king_virtual_pack* p) { set_default_pack(p); }

// master volume: 0 = silent, 100 = normal, 200 = 2x amplified
static float get_master_volume() {
	if (!g_system) return 0.0f;
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (!master) return 0.0f;
	float vol = 0.0f;
	FMOD_ChannelGroup_GetVolume(master, &vol);
	return vol * 100.0f;
}

static void set_master_volume(float v) {
	if (!g_system) return;
	if (v < 0.0f) v = 0.0f;
	if (v > 100.0f) v = 100.0f;
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (master) FMOD_ChannelGroup_SetVolume(master, v / 100.0f);
}

static unsigned int get_output_device() {
	if (!g_system) return 0;
	int driver = 0; FMOD_System_GetDriver(g_system, &driver);
	return (unsigned int)driver;
}

static bool set_output_device(unsigned int device) {
	if (!g_system) king_init();
	if (!g_system) return false;
	return FMOD_System_SetDriver(g_system, (int)device) == FMOD_OK;
}

static unsigned int get_output_device_count() {
	if (!g_system) king_init();
	if (!g_system) return 0;
	int count = 0; FMOD_System_GetNumDrivers(g_system, &count);
	return (unsigned int)count;
}

static CScriptArray* get_output_devices() {
	asIScriptContext* ctx = asGetActiveContext();
	asIScriptEngine* engine = ctx->GetEngine();
	asITypeInfo* arrayType = engine->GetTypeInfoByDecl("array<string>");
	if (!g_system) king_init();
	if (!g_system) return CScriptArray::Create(arrayType, (asUINT)0);
	int count = 0;
	FMOD_System_GetNumDrivers(g_system, &count);
	CScriptArray* arr = CScriptArray::Create(arrayType, (asUINT)count);
	for (int i = 0; i < count; i++) {
		char name[256];
		if (FMOD_System_GetDriverInfo(g_system, i, name, 256, nullptr, nullptr, nullptr, nullptr) == FMOD_OK)
			((std::string*)(arr->At(i)))->assign(name);
	}
	return arr;
}

// --- Input device (recording) ---
static int g_record_device = 0;

static unsigned int get_input_device() {
	if (!g_system) king_init();
	return (unsigned int)g_record_device;
}

static bool set_input_device(unsigned int device) {
	if (!g_system) king_init();
	if (!g_system) return false;
	int numdrivers = 0, numconnected = 0;
	FMOD_System_GetRecordNumDrivers(g_system, &numdrivers, &numconnected);
	if ((int)device >= numdrivers) return false;
	g_record_device = (int)device;
	return true;
}

static unsigned int get_input_device_count() {
	if (!g_system) king_init();
	if (!g_system) return 0;
	int numdrivers = 0, numconnected = 0;
	FMOD_System_GetRecordNumDrivers(g_system, &numdrivers, &numconnected);
	return (unsigned int)numdrivers;
}

static CScriptArray* get_input_devices() {
	asIScriptContext* ctx = asGetActiveContext();
	asIScriptEngine* engine = ctx->GetEngine();
	asITypeInfo* arrayType = engine->GetTypeInfoByDecl("array<string>");
	if (!g_system) king_init();
	if (!g_system) return CScriptArray::Create(arrayType, (asUINT)0);
	int numdrivers = 0, numconnected = 0;
	FMOD_System_GetRecordNumDrivers(g_system, &numdrivers, &numconnected);
	CScriptArray* arr = CScriptArray::Create(arrayType, (asUINT)numdrivers);
	for (int i = 0; i < numdrivers; i++) {
		char name[256];
		if (FMOD_System_GetRecordDriverInfo(g_system, i, name, 256, nullptr, nullptr, nullptr, nullptr, nullptr) == FMOD_OK)
			((std::string*)(arr->At(i)))->assign(name);
	}
	return arr;
}

// --- king_microphone class ---
class king_microphone {
	int refcount;
	int device_id;
	FMOD_SOUND* rec_sound;
	FMOD_CHANNEL* playback_channel;
	bool recording;
	int sample_rate;
	int channels;
	float buffer_length;
	float vol;
	float gain_value;

public:
	unsigned int last_read_pos = 0; // track read position for incremental get_data()

	king_microphone() : refcount(1), device_id(-1), rec_sound(nullptr), playback_channel(nullptr), recording(false), sample_rate(48000), channels(1), buffer_length(2.0f), vol(1.0f), gain_value(1.0f), last_read_pos(0) {
		if (!g_system) king_init();
		if (g_system) FMOD_System_GetSoftwareFormat(g_system, &sample_rate, nullptr, nullptr);
		if (sample_rate <= 0) sample_rate = 48000;
	}
	~king_microphone() { stop(); }

	void duplicate() { ++refcount; }
	void release() { if (--refcount <= 0) delete this; }

	static king_microphone* factory() { return new king_microphone(); }
	static king_microphone* factory_device(int dev) {
		king_microphone* m = new king_microphone();
		m->device_id = dev;
		return m;
	}

	bool start() {
		if (!g_system) king_init();
		if (!g_system) return false;
		if (recording) return true;
		int dev = device_id >= 0 ? device_id : g_record_device;
		FMOD_CREATESOUNDEXINFO exinfo;
		memset(&exinfo, 0, sizeof(exinfo));
		exinfo.cbsize = sizeof(exinfo);
		exinfo.numchannels = channels;
		exinfo.defaultfrequency = sample_rate;
		exinfo.format = FMOD_SOUND_FORMAT_PCM16;
		exinfo.length = (unsigned int)(sample_rate * sizeof(short) * channels * buffer_length);
		FMOD_RESULT r = FMOD_System_CreateSound(g_system, nullptr, FMOD_OPENUSER | FMOD_LOOP_NORMAL, &exinfo, &rec_sound);
		if (r != FMOD_OK || !rec_sound) return false;
		// Zero the buffer to prevent initial static
		{
			void* p1 = nullptr; void* p2 = nullptr;
			unsigned int l1 = 0, l2 = 0;
			if (FMOD_Sound_Lock(rec_sound, 0, exinfo.length, &p1, &p2, &l1, &l2) == FMOD_OK) {
				if (p1) memset(p1, 0, l1);
				if (p2) memset(p2, 0, l2);
				FMOD_Sound_Unlock(rec_sound, p1, p2, l1, l2);
			}
		}
		r = FMOD_System_RecordStart(g_system, dev, rec_sound, 1);
		if (r != FMOD_OK) { FMOD_Sound_Release(rec_sound); rec_sound = nullptr; return false; }
		recording = true;
		last_read_pos = 0;
		return true;
	}

	bool stop() {
		if (!g_system) return false;
		if (playback_channel) {
			FMOD_Channel_Stop(playback_channel);
			playback_channel = nullptr;
		}
		if (recording) {
			int dev = device_id >= 0 ? device_id : g_record_device;
			FMOD_System_RecordStop(g_system, dev);
			recording = false;
		}
		if (rec_sound) {
			FMOD_Sound_Release(rec_sound);
			rec_sound = nullptr;
		}
		return true;
	}

	bool get_active() const { return recording; }

	// Start live monitoring: plays the recording buffer in real-time.
	// Call once to start, not every frame. The looping rec_sound provides continuous audio.
	bool play_back() {
		if (!g_system || !rec_sound) return false;
		// Already monitoring? Don't restart.
		if (playback_channel) {
			FMOD_BOOL is_playing = 0;
			FMOD_Channel_IsPlaying(playback_channel, &is_playing);
			if (is_playing) return true;
		}
		// Start playback paused, then seek to just behind recording position to avoid static
		FMOD_RESULT r = FMOD_System_PlaySound(g_system, rec_sound, nullptr, true, &playback_channel);
		if (r != FMOD_OK) { playback_channel = nullptr; return false; }
		if (playback_channel) {
			FMOD_Channel_SetVolume(playback_channel, vol);
			// Get current recording position and start playback slightly behind it
			int dev = device_id >= 0 ? device_id : g_record_device;
			unsigned int rec_pos = 0;
			FMOD_System_GetRecordPosition(g_system, dev, &rec_pos);
			// Start a small safety margin behind (e.g. 2048 samples) to avoid reading unwritten data
			unsigned int buf_samples = (unsigned int)(sample_rate * buffer_length);
			unsigned int start_pos = (rec_pos > 2048) ? rec_pos - 2048 : (buf_samples + rec_pos - 2048);
			FMOD_Channel_SetPosition(playback_channel, start_pos, FMOD_TIMEUNIT_PCM);
			FMOD_Channel_SetPaused(playback_channel, false);
		}
		return true;
	}

	bool play_back_to_mixer(king_mixer* mix) {
		if (!g_system || !rec_sound || !mix) return false;
		if (playback_channel) {
			FMOD_BOOL is_playing = 0;
			FMOD_Channel_IsPlaying(playback_channel, &is_playing);
			if (is_playing) return true;
		}
		FMOD_RESULT r = FMOD_System_PlaySound(g_system, rec_sound, mix->group, false, &playback_channel);
		if (r != FMOD_OK) { playback_channel = nullptr; return false; }
		if (playback_channel) FMOD_Channel_SetVolume(playback_channel, vol);
		return true;
	}

	void stop_playback() {
		if (playback_channel) {
			FMOD_Channel_Stop(playback_channel);
			playback_channel = nullptr;
		}
	}

	int get_device() const { return device_id; }
	void set_device(int dev) {
		bool was_recording = recording;
		if (recording) stop();
		device_id = dev;
		if (was_recording) start();
	}

	float get_volume() const { return vol; }
	void set_volume(float v) {
		vol = v;
		if (playback_channel) FMOD_Channel_SetVolume(playback_channel, vol);
	}

	int get_sample_rate() const { return sample_rate; }
	void set_sample_rate(int rate) {
		if (recording) return;
		if (rate < 8000) rate = 8000;
		if (rate > 192000) rate = 192000;
		sample_rate = rate;
	}

	int get_channels() const { return channels; }
	void set_channels(int ch) {
		if (recording) return;
		channels = (ch >= 2) ? 2 : 1;
	}

	float get_buffer_length() const { return buffer_length; }
	void set_buffer_length(float sec) {
		if (recording) return;
		if (sec < 0.5f) sec = 0.5f;
		if (sec > 300.0f) sec = 300.0f;
		buffer_length = sec;
	}

	// gain: 0 = silent, 100 = normal, 200 = 2x amplified
	float get_gain() const { return gain_value * 100.0f; }
	void set_gain(float g) {
		if (g < 0.0f) g = 0.0f;
		if (g > 200.0f) g = 200.0f;
		gain_value = g / 100.0f;
	}

private:
	// Apply gain to PCM16 data in-place
	void apply_gain(char* data, unsigned int bytes) {
		if (gain_value == 1.0f) return;
		short* samples = (short*)data;
		unsigned int count = bytes / sizeof(short);
		for (unsigned int i = 0; i < count; i++) {
			float v = (float)samples[i] * gain_value;
			if (v > 32767.0f) v = 32767.0f;
			if (v < -32768.0f) v = -32768.0f;
			samples[i] = (short)v;
		}
	}
public:

	bool save(const std::string& filename) {
		if (!rec_sound) return false;
		// Get how much data is in the buffer
		unsigned int sound_length = 0;
		FMOD_Sound_GetLength(rec_sound, &sound_length, FMOD_TIMEUNIT_PCMBYTES);
		if (sound_length == 0) return false;
		// Lock the entire sound buffer
		void* ptr1 = nullptr;
		void* ptr2 = nullptr;
		unsigned int len1 = 0, len2 = 0;
		FMOD_RESULT r = FMOD_Sound_Lock(rec_sound, 0, sound_length, &ptr1, &ptr2, &len1, &len2);
		if (r != FMOD_OK || !ptr1) return false;
		unsigned int total_bytes = len1 + len2;
		// Write WAV file
		std::ofstream out(filename, std::ios::binary);
		if (!out.is_open()) {
			FMOD_Sound_Unlock(rec_sound, ptr1, ptr2, len1, len2);
			return false;
		}
		int bits_per_sample = 16;
		int byte_rate = sample_rate * channels * (bits_per_sample / 8);
		short block_align = (short)(channels * (bits_per_sample / 8));
		// RIFF header
		out.write("RIFF", 4);
		unsigned int chunk_size = 36 + total_bytes;
		out.write((const char*)&chunk_size, 4);
		out.write("WAVE", 4);
		// fmt sub-chunk
		out.write("fmt ", 4);
		unsigned int fmt_size = 16;
		out.write((const char*)&fmt_size, 4);
		short audio_format = 1; // PCM
		out.write((const char*)&audio_format, 2);
		short num_channels = (short)channels;
		out.write((const char*)&num_channels, 2);
		out.write((const char*)&sample_rate, 4);
		out.write((const char*)&byte_rate, 4);
		out.write((const char*)&block_align, 2);
		short bps = (short)bits_per_sample;
		out.write((const char*)&bps, 2);
		// data sub-chunk (with gain applied)
		out.write("data", 4);
		out.write((const char*)&total_bytes, 4);
		if (gain_value != 1.0f) {
			// Copy and apply gain before writing
			std::string buf;
			if (len1 > 0 && ptr1) buf.append((const char*)ptr1, len1);
			if (len2 > 0 && ptr2) buf.append((const char*)ptr2, len2);
			apply_gain(buf.data(), (unsigned int)buf.size());
			out.write(buf.data(), buf.size());
		} else {
			if (len1 > 0 && ptr1) out.write((const char*)ptr1, len1);
			if (len2 > 0 && ptr2) out.write((const char*)ptr2, len2);
		}
		out.close();
		FMOD_Sound_Unlock(rec_sound, ptr1, ptr2, len1, len2);
		return true;
	}

	// get_data() -- return only NEW PCM16 data since last call (incremental read)
	std::string get_data() {
		if (!g_system || !rec_sound || !recording) return "";
		int dev = device_id >= 0 ? device_id : g_record_device;
		unsigned int rec_pos = 0;
		FMOD_System_GetRecordPosition(g_system, dev, &rec_pos);
		// Convert sample position to byte position
		unsigned int bytes_per_sample = sizeof(short) * channels;
		unsigned int rec_byte_pos = rec_pos * bytes_per_sample;
		unsigned int buf_size = 0;
		FMOD_Sound_GetLength(rec_sound, &buf_size, FMOD_TIMEUNIT_PCMBYTES);
		if (buf_size == 0) return "";
		// Calculate how many new bytes are available
		unsigned int new_bytes = 0;
		if (rec_byte_pos >= last_read_pos)
			new_bytes = rec_byte_pos - last_read_pos;
		else
			new_bytes = (buf_size - last_read_pos) + rec_byte_pos; // wrapped around
		if (new_bytes == 0) return "";
		// If the caller stalled long enough for the record cursor to lap (or nearly
		// lap) the read cursor, the unread span is no longer contiguous valid audio.
		// Drop the backlog and resume just behind the record cursor instead of
		// handing the encoder a huge spliced, out-of-order chunk.
		if (new_bytes > buf_size / 2) {
			last_read_pos = rec_byte_pos;
			return "";
		}
		// Lock only the new portion
		void* ptr1 = nullptr;
		void* ptr2 = nullptr;
		unsigned int len1 = 0, len2 = 0;
		FMOD_RESULT r = FMOD_Sound_Lock(rec_sound, last_read_pos, new_bytes, &ptr1, &ptr2, &len1, &len2);
		if (r != FMOD_OK || !ptr1) return "";
		std::string result;
		if (len1 > 0) result.append((const char*)ptr1, len1);
		if (len2 > 0 && ptr2) result.append((const char*)ptr2, len2);
		FMOD_Sound_Unlock(rec_sound, ptr1, ptr2, len1, len2);
		last_read_pos = rec_byte_pos;
		if (gain_value != 1.0f) apply_gain(result.data(), (unsigned int)result.size());
		return result;
	}

	bool is_recording() const {
		if (!g_system || !recording) return false;
		int dev = device_id >= 0 ? device_id : g_record_device;
		FMOD_BOOL rec = 0;
		FMOD_System_IsRecording(g_system, dev, &rec);
		return rec != 0;
	}
};
