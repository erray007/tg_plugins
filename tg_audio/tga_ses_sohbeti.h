#pragma once

/* VOICE CHAT AND DEVICE SELECTION -- stubs, so the game can COMPILE and RUN.
 *
 * The user's plan: write the requirements as stubs, check that the game stands
 * up, then fill them in one at a time. This is the second half of that, and it
 * came out of actually compiling the game against tg_audio - the first error
 * was "Identifier 'king_microphone' is not a data type", which no amount of
 * reading would have produced as reliably as the compiler did.
 *
 * NOTHING HERE WORKS YET, and that is stated rather than hidden:
 *   - voice chat will be silent in both directions (no capture, no opus)
 *   - the device pickers in the options menu will list nothing
 * Both are counted, so after a session we know whether the game reached them.
 *
 * SIGNATURES ARE COPIED EXACTLY from king's registrations, because a mismatch
 * is a compile error in the GAME, not here - and chasing those one at a time
 * through a 208-file tree is the slow way to do this.
 *
 * get_data() RETURNS AN EMPTY STRING rather than silence-shaped bytes. The
 * network layer sends whatever it gets; handing it a plausible-looking buffer
 * of zeros would put silent voice packets on the wire and look like a working
 * system that nobody can hear. Empty is a failure the caller can see. */

#include <string>

struct tga_microphone {
	int ref = 1;
	int device = 0;
	float volume = 1.0f;
	int sample_rate = 48000;
	int channels = 1;
	float buffer_length = 0.1f;
	float gain = 1.0f;

	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }

	bool start() { tga_stub_hit("microphone.start"); return false; }
	bool stop() { tga_stub_hit("microphone.stop"); return false; }
	bool active() const { return false; }
	bool play_back() { tga_stub_hit("microphone.play_back"); return false; }
	bool play_back_mixer(tga_mixer*) { tga_stub_hit("microphone.play_back"); return false; }
	void stop_playback() { tga_stub_hit("microphone.stop_playback"); }
	bool save(const std::string&) { tga_stub_hit("microphone.save"); return false; }
	std::string data() { tga_stub_hit("microphone.data"); return std::string(); }
	bool is_recording() const { return false; }

	int get_device() const { return device; }
	void set_device(int v) { tga_stub_hit("microphone.device"); device = v; }
	float get_volume() const { return volume; }
	void set_volume(float v) { volume = v; }
	int get_sample_rate() const { return sample_rate; }
	void set_sample_rate(int v) { sample_rate = v; }
	int get_channels() const { return channels; }
	void set_channels(int v) { channels = v; }
	float get_buffer_length() const { return buffer_length; }
	void set_buffer_length(float v) { buffer_length = v; }
	float get_gain() const { return gain; }
	void set_gain(float v) { gain = v; }
};

static tga_microphone* tga_microphone_factory() { return new tga_microphone(); }
static tga_microphone* tga_microphone_factory_device(int d) {
	tga_microphone* m = new tga_microphone();
	m->device = d;
	return m;
}

/* ---- output and input device selection ----
 *
 * Stored so the options menu can read back what it wrote; FMOD is not told,
 * so changing the device has no effect yet. The game persists this in its
 * settings, and a setter that forgot would make the menu disagree with the
 * file. */
static unsigned int g_tga_out_device = 0;
static unsigned int g_tga_in_device = 0;

static unsigned int tga_get_out_device() { return g_tga_out_device; }
static void tga_set_out_device(unsigned int v) {
	tga_stub_hit("sound_output_device(set)");
	g_tga_out_device = v;
}
static unsigned int tga_out_device_count() { tga_stub_hit("sound_output_device_count"); return 0; }
static unsigned int tga_get_in_device() { return g_tga_in_device; }
static void tga_set_in_device(unsigned int v) {
	tga_stub_hit("sound_input_device(set)");
	g_tga_in_device = v;
}
static unsigned int tga_in_device_count() { tga_stub_hit("sound_input_device_count"); return 0; }

/* An EMPTY array, not a null handle. The game indexes the result to build its
 * menu; null would crash it, and an empty list is the honest answer for a
 * device enumeration that does not exist yet. */
static CScriptArray* tga_device_list() {
	tga_stub_hit("sound_devices(list)");
	asIScriptEngine* e = g_tga_as_engine;
	if (!e) return nullptr;
	asITypeInfo* ti = e->GetTypeInfoByDecl("array<string>");
	if (!ti) return nullptr;
	return CScriptArray::Create(ti, (asUINT)0);
}

/* ---- recording the engine's output ----
 *
 * The game already has a feature for this and tg_audio now has a real capture
 * (tga_capture.h), so these forward to it instead of being dead stubs - which
 * also means the game's own recording key can produce a file to measure. The
 * length argument is ignored: capture writes until it is stopped. */
static bool tga_sc_start(const std::string& dosya, float saniye) {
	return tga_capture_start(dosya, (double)saniye);
}
static bool tga_sc_stop() { return tga_capture_stop(); }
static bool tga_sc_full() { return false; }
static bool tga_sc_recording() { return tga_capture_running(); }
static float tga_sc_elapsed() {
	const double k = tga_capture_frames();
	return (g_tga_rate > 0) ? (float)(k / (double)g_tga_rate) : 0.0f;
}

/* ---- opus ----
 *
 * Returning 0 handles and empty strings: voice chat is silent, not broken in
 * some subtler way. The encoder side is what the game calls per frame while
 * the user talks, so these are the counters that will say whether voice chat
 * is even exercised in a test session. */
static int tga_opus_encoder_create(int, int, int, int) {
	tga_stub_hit("opus_encoder_create");
	/* Zero is a VALID id in this API, so a caller cannot tell failure from
	success by the handle alone - but every call that uses the id returns
	failure or an empty buffer, so nothing silently appears to work. */
	return 0;
}
static bool tga_opus_encoder_destroy(int) { tga_stub_hit("opus_encoder_destroy"); return false; }
static std::string tga_opus_encode(int, const std::string&) {
	tga_stub_hit("opus_encode");
	return std::string();
}
static bool tga_opus_enc_set_i(int, int) { tga_stub_hit("opus_encoder_set"); return false; }
static bool tga_opus_enc_set_b(int, bool) { tga_stub_hit("opus_encoder_set"); return false; }
static bool tga_opus_encoder_reset(int) { tga_stub_hit("opus_encoder_reset"); return false; }
static int tga_opus_decoder_create(int, int, int) {
	tga_stub_hit("opus_decoder_create");
	return 0;
}
static bool tga_opus_decoder_destroy(int) { tga_stub_hit("opus_decoder_destroy"); return false; }
static std::string tga_opus_decode(int, const std::string&) {
	tga_stub_hit("opus_decode");
	return std::string();
}
static bool tga_opus_decoder_reset(int) { tga_stub_hit("opus_decoder_reset"); return false; }
