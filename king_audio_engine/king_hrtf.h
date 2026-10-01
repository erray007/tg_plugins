#pragma once
/* king_hrtf.h - Steam Audio HRTF DSP */

#include "king_common.h"

// Shared direction data: king_sound owns this, the DSP callback reads it via the
// DSP's userdata slot (set once at attach time). No locks: the mixer thread must
// never block on a mutex the game thread also holds — with many sounds that
// serializes the whole mix and causes crackling under load.
struct hrtf_shared_data {
	std::atomic<float> dir_x{0.0f};
	std::atomic<float> dir_y{0.0f};
	std::atomic<float> dir_z{-1.0f}; // default: sound in front (Steam Audio Z = -forward)
	std::atomic<float> blend{1.0f};  // 0 = dry (no HRTF), 1 = full HRTF spatialization
	// Raised by the game thread when a sound starts, cleared by the DSP once it
	// has cleared the binaural effect's internal state. A binaural effect is a
	// convolution and carries the tail of whatever it processed last; starting
	// new audio into it mixes the previous sound's tail into the new one's first
	// milliseconds. Reusing an effect without this is audible as a click at the
	// start of every sound - worst on rapid fire, where it happens continuously.
	std::atomic<bool> want_reset{false};
	// Set when a sound wants positioning but not binaural rendering. The DSP then
	// pans instead of running the HRTF.
	//
	// The point of routing that case through the DSP at all is WHERE the DSP
	// lives. A game positions its sounds from the game thread, and it only calls
	// in when something changed: measured with this game's own sound_pool,
	// walking past a source, the pool ticked 636 times and exactly 19 of those
	// reached the engine - one per footstep, because the player's coordinates are
	// integers and only move on a step. There is no sequence of calls to smooth
	// across; the position simply jumps once and then nothing arrives for 180 ms.
	//
	// Inside the DSP there is: it runs every mixer block whether the game called
	// or not, so the direction can be eased over several blocks. That is exactly
	// what the HRTF path already did, and why it lurched less than the non-HRTF
	// path did on the same walk - 0.089 against 0.149 peak left/right jump per
	// 5 ms. Handing the position straight to FMOD's own 3D panner, as this path
	// used to, gives it the raw jump and one block to ramp it.
	std::atomic<bool> pan_only{false};
};

struct hrtf_dsp_instance {
	IPLBinauralEffect effect_l;
	IPLAudioBuffer in_buffer_l;
	// Two-channel input buffer, for feeding a stereo source to one binaural
	// effect. Steam Audio accepts a 1- or 2-channel input, so the channels do
	// not have to be summed before the HRTF.
	IPLAudioBuffer in_buffer_st;
	IPLAudioBuffer out_buffer_l;
	int frame_size;
	// Yonun blok basina yumusatilmis hali (asagidaki nota bak).
	float sm_x, sm_y, sm_z;
	bool sm_valid;
	// Girisler susunca HRTF suzgecinin ARTCI yaniti hala devam ediyor olabilir;
	// bu bayrak onu bosaltmayi surdurmek icin.
	IPLAudioEffectState last_state;
};

static FMOD_RESULT F_CALL hrtf_dsp_create(FMOD_DSP_STATE* state) {
	auto* inst = new hrtf_dsp_instance();
	// Zero FIRST, then set the fields. The other way round the memset wiped what
	// had just been assigned, and IPL_AUDIOEFFECTSTATE_TAILREMAINING is 0, so
	// every effect was born claiming to have a tail: the QUERY branch below then
	// refused to report itself idle and the DSP kept being run on silence for
	// the life of the channel.
	memset(inst, 0, sizeof(hrtf_dsp_instance));
	inst->last_state = IPL_AUDIOEFFECTSTATE_TAILCOMPLETE;
	inst->sm_valid = false;
	inst->frame_size = g_phonon_audio_settings.frameSize;

	if (g_phonon_context && g_phonon_hrtf && inst->frame_size > 0) {
		IPLBinauralEffectSettings es{};
		es.hrtf = g_phonon_hrtf;
		iplBinauralEffectCreate(g_phonon_context, &g_phonon_audio_settings, &es, &inst->effect_l);
		iplAudioBufferAllocate(g_phonon_context, 1, inst->frame_size, &inst->in_buffer_l);
		iplAudioBufferAllocate(g_phonon_context, 2, inst->frame_size, &inst->in_buffer_st);
		iplAudioBufferAllocate(g_phonon_context, 2, inst->frame_size, &inst->out_buffer_l);
	}

	// Prime the binaural effects with a silent buffer so the first real audio
	// frame doesn't produce artifacts from uninitialized interpolation state.
	if (inst->effect_l && inst->frame_size > 0) {
		IPLBinauralEffectParams prime_params{};
		prime_params.direction = IPLVector3{0.0f, 0.0f, -1.0f}; // front
		prime_params.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
		prime_params.spatialBlend = 1.0f;
		prime_params.hrtf = g_phonon_hrtf;
		// Fill input with silence
		memset(inst->in_buffer_l.data[0], 0, inst->frame_size * sizeof(float));
		inst->in_buffer_l.numSamples = inst->frame_size;
		inst->out_buffer_l.numSamples = inst->frame_size;
		iplBinauralEffectApply(inst->effect_l, &prime_params, &inst->in_buffer_l, &inst->out_buffer_l);
	}

	state->plugindata = inst;
	return FMOD_OK;
}

static FMOD_RESULT F_CALL hrtf_dsp_release(FMOD_DSP_STATE* state) {
	auto* inst = (hrtf_dsp_instance*)state->plugindata;
	if (inst) {
		if (inst->effect_l) iplBinauralEffectRelease(&inst->effect_l);
		if (inst->in_buffer_l.data) iplAudioBufferFree(g_phonon_context, &inst->in_buffer_l);
		if (inst->in_buffer_st.data) iplAudioBufferFree(g_phonon_context, &inst->in_buffer_st);
		if (inst->out_buffer_l.data) iplAudioBufferFree(g_phonon_context, &inst->out_buffer_l);
		delete inst;
	}
	return FMOD_OK;
}

static FMOD_RESULT F_CALL hrtf_dsp_process(FMOD_DSP_STATE* state, unsigned int length,
	const FMOD_DSP_BUFFER_ARRAY* inbufferarray, FMOD_DSP_BUFFER_ARRAY* outbufferarray,
	FMOD_BOOL inputsidle, FMOD_DSP_PROCESS_OPERATION op) {

	if (op == FMOD_DSP_PROCESS_QUERY) {
		if (outbufferarray) {
			outbufferarray->speakermode = FMOD_SPEAKERMODE_STEREO;
			outbufferarray->buffernumchannels[0] = 2;
		}
		// Girisler sustu diye hemen cekilme: HRTF bir FIR suzgeci ve son bloktan
		// sonra hala artci yaniti var. DONTPROCESS dondurmek onu ortasindan
		// kesiyordu -- kisa seslerin (ayak sesi gibi) BITISINDE duyulan
		// citirtinin kaynagi bu. Valve'in kendi eklentisi ayni sebeple kuyrugu
		// acikca render ediyor (hasTail / iplBinauralEffectGetTail).
		if (inputsidle) {
			auto* qi = (hrtf_dsp_instance*)state->plugindata;
			if (qi && qi->last_state == IPL_AUDIOEFFECTSTATE_TAILREMAINING) return FMOD_OK;
			return FMOD_ERR_DSP_DONTPROCESS;
		}
		return FMOD_OK;
	}

	auto* inst = (hrtf_dsp_instance*)state->plugindata;
	if (!inst || !inbufferarray->buffers || !outbufferarray->buffers || length == 0) return FMOD_OK;

	float* inbuffer = inbufferarray->buffers[0];
	float* outbuffer = outbufferarray->buffers[0];
	int inchannels = inbufferarray->buffernumchannels[0];

	// Girisler susmus ama suzgecin kuyrugu duruyorsa: girisi beslemeden yalniz
	// artciyi cikar. Boylece ses kesilmek yerine kendi dogal kuyruguyla biter.
	if (inputsidle && inst->effect_l && inst->last_state == IPL_AUDIOEFFECTSTATE_TAILREMAINING) {
		int oc = outbufferarray->buffernumchannels[0];
		if (oc == 2) {
			// Pulled in frame_size pieces, for the reason given at the main
			// processing loop below: the effect works a frame at a time, and a
			// block longer than one frame used to have its remainder filled with
			// silence rather than with the rest of the tail.
			for (unsigned int done = 0; done < length; ) {
				unsigned int tf = length - done;
				if (tf > (unsigned int)inst->frame_size) tf = (unsigned int)inst->frame_size;
				inst->out_buffer_l.numSamples = tf;
				inst->last_state = iplBinauralEffectGetTail(inst->effect_l, &inst->out_buffer_l);
				float* dst = outbuffer + (size_t)done * 2;
				for (unsigned int i = 0; i < tf; i++) {
					dst[i * 2 + 0] = inst->out_buffer_l.data[0][i];
					dst[i * 2 + 1] = inst->out_buffer_l.data[1][i];
				}
				done += tf;
			}
		} else {
			for (unsigned int i = 0; i < length * (unsigned int)oc; i++) outbuffer[i] = 0.0f;
		}
		return FMOD_OK;
	}
	int outchannels = outbufferarray->buffernumchannels[0];

	// Shared direction data lives in the DSP userdata slot, set by attach_hrtf
	// before the DSP is added to the channel. Lock-free read on the mixer thread.
	hrtf_shared_data* shared = nullptr;
	{
		void* ud = nullptr;
		if (state->functions && state->functions->getuserdata &&
			state->functions->getuserdata(state, &ud) == FMOD_OK)
			shared = (hrtf_shared_data*)ud;
	}

	// Clear the convolution state before the first block of a new sound, so it
	// does not begin with the tail of the last one. Done here rather than from
	// the game thread because the effect must not be touched while the mixer is
	// using it.
	if (shared && shared->want_reset.exchange(false, std::memory_order_relaxed)) {
		inst->sm_valid = false;
		if (inst->effect_l) iplBinauralEffectReset(inst->effect_l);
	}

	bool pan_only = shared && shared->pan_only.load(std::memory_order_relaxed);

	if (!shared || (!pan_only && (!inst->effect_l || !g_phonon_hrtf))) {
		// Passthrough: no HRTF processing (source at listener, or not initialized)
		for (unsigned int i = 0; i < length; i++) {
			if (outchannels == 2) {
				outbuffer[i * 2 + 0] = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				outbuffer[i * 2 + 1] = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : outbuffer[i * 2 + 0];
			} else {
				for (int c = 0; c < outchannels; c++) {
					outbuffer[i * outchannels + c] = (inchannels > 0) ? inbuffer[i * inchannels + (c % inchannels)] : 0.0f;
				}
			}
		}
		return FMOD_OK;
	}

	float spatial_blend = shared->blend.load(std::memory_order_relaxed);

	// spatialBlend=0: source at listener, bypass HRTF and pass stereo through directly
	if (!pan_only && spatial_blend < 0.01f) {
		for (unsigned int i = 0; i < length; i++) {
			if (outchannels == 2) {
				outbuffer[i * 2 + 0] = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				outbuffer[i * 2 + 1] = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : outbuffer[i * 2 + 0];
			} else {
				for (int c = 0; c < outchannels; c++)
					outbuffer[i * outchannels + c] = (inchannels > 0) ? inbuffer[i * inchannels + (c % inchannels)] : 0.0f;
			}
		}
		return FMOD_OK;
	}

	// Prepare parameters
	IPLBinauralEffectParams params_l{};
	// (pan_only does not touch these; see the block after the easing below)
	// Yon BLOK BASINA hedefe dogru kaydirilir.
	//
	// Oyun yonu kare basina bir kez yaziyor; blok icinde sabit kalip sonra
	// sicriyor. Kulakla dogrulandi: sesin "adim adim ilerlemesi" ile duyulan
	// citirti ayni seyin iki yuzu -- parametre blok sinirinda sicrayinca hem
	// uzamsal goruntu zipliyor hem dalga formunda sureksizlik olusuyor.
	// Valve'in kendi spatializer'i ayni testte "kayarak" gidiyor.
	//
	// Bu daha once denenip birakilmis; buradaki eski not sebebini de yaziyordu:
	// "hedefe hic tam ulasmayan bir yon, sabit kaynakta filtreyi bos yere
	// surekli degistiriyor". Eksik olan OLU BANT'ti: yeterince yaklasinca tam
	// hedefe otur, boylece sabit kaynak yerlesir ve filtre degismeyi birakir.
	float tgt_x = shared->dir_x.load(std::memory_order_relaxed);
	float tgt_y = shared->dir_y.load(std::memory_order_relaxed);
	float tgt_z = shared->dir_z.load(std::memory_order_relaxed);
	if (!inst->sm_valid) {
		// Ilk blok ve her yeniden calisma: dogru yonden basla, onceki sesin
		// yonunden kayarak gelme.
		inst->sm_x = tgt_x; inst->sm_y = tgt_y; inst->sm_z = tgt_z;
		inst->sm_valid = true;
	} else {
		const float ease = 0.35f; // 512 orneklik blokta ~3-4 blok = ~35 ms
		inst->sm_x += (tgt_x - inst->sm_x) * ease;
		inst->sm_y += (tgt_y - inst->sm_y) * ease;
		inst->sm_z += (tgt_z - inst->sm_z) * ease;
		float ex = tgt_x - inst->sm_x, ey = tgt_y - inst->sm_y, ez = tgt_z - inst->sm_z;
		if (ex * ex + ey * ey + ez * ez < 1.0e-6f) {
			inst->sm_x = tgt_x; inst->sm_y = tgt_y; inst->sm_z = tgt_z;
		}
	}
	float dir_x = inst->sm_x, dir_y = inst->sm_y, dir_z = inst->sm_z;
	{
		float len = sqrtf(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z);
		if (len > 1.0e-6f) { dir_x /= len; dir_y /= len; dir_z /= len; }
	}

	// Pan-only path: no binaural rendering, just a stereo balance taken from the
	// same eased direction. The reset, the per-block easing and the dead band
	// above are all shared with the HRTF path, which is the entire reason this
	// case comes through the DSP instead of going to FMOD's 3D panner.
	if (pan_only) {
		// spatial_blend pulls the image to centre in the near field, exactly as
		// it pulls the HRTF towards dry, so both paths behave the same as a
		// source arrives at the listener.
		float p = dir_x * spatial_blend;
		if (p < -1.0f) p = -1.0f;
		if (p > 1.0f) p = 1.0f;
		float gl, gr;
		if (inchannels >= 2) {
			// Stereo source: a BALANCE, so a centred source is left exactly as it
			// was recorded. Turning it into a constant-power pan would take 3 dB
			// off every stereo ambience the moment it is positioned.
			gl = (p > 0.0f) ? (1.0f - p) : 1.0f;
			gr = (p < 0.0f) ? (1.0f + p) : 1.0f;
		} else {
			// Mono source: constant power, so the loudness does not dip as the
			// source crosses the centre.
			float a = (p * 0.5f + 0.5f) * 1.57079632679f;
			gl = cosf(a);
			gr = sinf(a);
			// A mono source at the listener has no side to be on; take it to
			// unity in both ears there rather than leaving it 3 dB down on the
			// same sound one step away. spatial_blend is already 0 at the
			// listener and 1 beyond king_hrtf_blend_distance.
			float centre = 1.0f - spatial_blend;
			gl += (1.0f - gl) * centre;
			gr += (1.0f - gr) * centre;
		}
		if (outchannels == 2) {
			for (unsigned int i = 0; i < length; i++) {
				float l = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				float r = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : l;
				outbuffer[i * 2 + 0] = l * gl;
				outbuffer[i * 2 + 1] = r * gr;
			}
		} else {
			for (unsigned int i = 0; i < length * (unsigned int)outchannels; i++) outbuffer[i] = 0.0f;
		}
		// Nothing convolutional here, so there is no tail to drain afterwards.
		inst->last_state = IPL_AUDIOEFFECTSTATE_TAILCOMPLETE;
		return FMOD_OK;
	}

	params_l.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
	params_l.spatialBlend = spatial_blend;
	params_l.hrtf = g_phonon_hrtf;

	// One binaural effect, given the source's channels as they are. Steam Audio
	// takes a 1- or 2-channel input, so a stereo source does not have to be
	// reduced to mono first, and this is what legacy_sound does whenever it has
	// no sound_environment to run its direct/reflection chain through.
	//
	// This replaces a version that ran TWO effects for a stereo source, aimed
	// 20 degrees either side of the true direction, and added their outputs.
	// Measured across eight directions at a constant distance, on a real game
	// sound, the difference between the loudest and the quietest direction was:
	//
	//     one effect, stereo in       18%   <- this
	//     two effects, 20 deg apart   39%
	//
	// That spread is a sound changing loudness as it moves around the player
	// while its distance never changes, which in a game played by ear reads as
	// the source drifting nearer and further. Half the Steam Audio work per
	// sound comes with it.
	//
	// One thing that did NOT distinguish them, and is worth recording so it is
	// not re-tested: the 20 degree spread makes no difference to where the
	// sound is heard. The interaural time difference - the dominant direction
	// cue - measured +/-0.71 ms at the sides and 0.00 dead ahead under both, and
	// the left/right balance was identical at all eight directions.
	//
	// Do not "simplify" this by summing the channels to mono before the effect.
	// That was tried: this game's stereo files are real stereo recordings whose
	// channels correlate at 0.78, not a duplicated mono sound, so summing them
	// cancels wherever they disagree - and because the cancellation is
	// frequency-dependent while the HRTF emphasises different frequencies in
	// different directions, the loss varies with direction. It measured 53%.
	params_l.direction = IPLVector3{ dir_x, dir_y, dir_z };

	// The block is processed in frame_size pieces.
	//
	// The binaural effect was built for exactly frame_size samples, and FMOD is
	// under no obligation to hand this callback that many. The previous code
	// took min(length, frame_size) and, when the block was LONGER, filled the
	// remainder with silence - the audio past the first frame_size samples was
	// dropped outright, which is a hole in the waveform and heard as a click.
	// Handing the effect a SHORTER buffer than it was built for is wrong the
	// other way: its interpolation state advances one frame per call, so a part
	// frame leaves it out of step with everything that follows.
	//
	// The direction was settled once for the whole block above and every piece
	// reuses it, so splitting changes nothing about the spatialisation.
	if (outchannels == 2) {
		for (unsigned int done = 0; done < length; ) {
			unsigned int frames = length - done;
			if (frames > (unsigned int)inst->frame_size) frames = (unsigned int)inst->frame_size;
			const float* srcp = inbuffer + (size_t)done * inchannels;
			IPLAudioBuffer* in = nullptr;
			if (inchannels >= 2) {
				for (unsigned int i = 0; i < frames; i++) {
					inst->in_buffer_st.data[0][i] = srcp[i * inchannels + 0];
					inst->in_buffer_st.data[1][i] = srcp[i * inchannels + 1];
				}
				inst->in_buffer_st.numSamples = frames;
				in = &inst->in_buffer_st;
			} else {
				for (unsigned int i = 0; i < frames; i++)
					inst->in_buffer_l.data[0][i] = (inchannels >= 1) ? srcp[i * inchannels] : 0.0f;
				inst->in_buffer_l.numSamples = frames;
				in = &inst->in_buffer_l;
			}
			inst->out_buffer_l.numSamples = frames;
			// Donen durum kuyrugun surup surmedigini soyler; idle olunca onu bosaltiyoruz.
			inst->last_state = iplBinauralEffectApply(inst->effect_l, &params_l, in, &inst->out_buffer_l);
			float* dst = outbuffer + (size_t)done * 2;
			for (unsigned int i = 0; i < frames; i++) {
				dst[i * 2 + 0] = inst->out_buffer_l.data[0][i];
				dst[i * 2 + 1] = inst->out_buffer_l.data[1][i];
			}
			done += frames;
		}
	} else {
		// The QUERY branch asks FMOD for a stereo output, so this should not
		// happen; leaving the buffer untouched would pass whatever it held on.
		for (unsigned int i = 0; i < length * (unsigned int)outchannels; i++) outbuffer[i] = 0.0f;
	}

	// There is deliberately NO tone or level correction after the HRTF.
	//
	// Two corrections used to live here and both have been removed on the
	// strength of measurement:
	//
	//  - A high shelf that brightened anything not out to the side, on the
	//    grounds that the HRTF muffles it. Its gain followed the direction
	//    (1 - |dir_x|), and although the coefficients were normalised so it
	//    should not have changed the level, in practice it did: measured across
	//    eight directions at constant distance, it took the spread between the
	//    loudest and quietest direction from 19% to 53%. A correction that
	//    varies with direction cannot help but modulate the level of a broadband
	//    signal, because normalising one pole against another only balances at
	//    one frequency.
	//
	//  - A `level_fix` that multiplied those coefficients to undo an apparent
	//    43% drop in front of the listener. That 43% was not real: it came from
	//    a mono tone read through a harness that sliced the recording at fixed
	//    intervals, and since the wav writer does not advance at the same rate
	//    as the script's wait() calls, the slices drifted by most of a second
	//    and were reporting the wrong direction. Measured properly - segments
	//    located in the recording itself, on a real stereo game sound - the
	//    front sits at 91%, and correcting it made things worse (33%, and 46%
	//    when aimed at the front only using dir_z).
	//
	// What is left is Steam Audio's output as it comes: 18% spread across all
	// eight directions, which is the flattest of everything tried, with the
	// interaural time difference intact (+/-0.71 ms at the sides, 0.00 in front).
	//
	// legacy_sound reaches the same arrangement, and it is the older and
	// better-proven implementation: its phonon_dsp (sound.cpp, around line 190)
	// applies distance attenuation, optionally a direct effect and reflections,
	// then the binaural effect - and hands the binaural output straight back
	// with nothing after it. No shelf, no tone correction of any kind. The
	// shelf that used to live here was never inherited from it; it was added to
	// king separately.
	//
	// If a future change reintroduces a direction-dependent filter here, measure
	// the level across directions before and after. That is the failure mode
	// this comment exists to prevent.

	return FMOD_OK;
}

static FMOD_DSP_DESCRIPTION g_hrtf_dsp_desc = {};

static void init_hrtf_dsp_desc() {
	memset(&g_hrtf_dsp_desc, 0, sizeof(g_hrtf_dsp_desc));
	strncpy(g_hrtf_dsp_desc.name, "King HRTF", sizeof(g_hrtf_dsp_desc.name) - 1);
	g_hrtf_dsp_desc.version = 0x00010000;
	g_hrtf_dsp_desc.numinputbuffers = 1;
	g_hrtf_dsp_desc.numoutputbuffers = 1;
	g_hrtf_dsp_desc.process = hrtf_dsp_process;
	g_hrtf_dsp_desc.create = hrtf_dsp_create;
	g_hrtf_dsp_desc.release = hrtf_dsp_release;
}
