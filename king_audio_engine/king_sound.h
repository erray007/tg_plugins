#pragma once
/* king_sound.h - king_sound class */

#include "king_common.h"
#include "king_hrtf.h"
#include "king_slide.h"
#include "king_fx.h"
#include "king_mixer.h"

// ============================================================================
// Sound
// ============================================================================

// Ramps a channel to silence over a few milliseconds and lets FMOD stop it once
// the ramp has played out.
//
// Stopping or pausing a channel outright cuts the waveform wherever it happens
// to be. If that is anywhere near a peak, the output steps from a large value
// to zero between one sample and the next, which is heard as a click - the
// "pop when a sound starts or stops". The same applies to starting a sound at
// full volume from silence.
//
// The fade is scheduled on the mixer's own DSP clock rather than performed by
// the calling thread, so this returns immediately and the game does not stall
// for the length of the fade. FMOD_CHANNELCONTROL_CALLBACK is not needed: with
// stopchannels set, FMOD releases the channel itself when the last fade point
// is reached.
static const unsigned int KING_FADE_SAMPLES = 240; // 5 ms at 48 kHz

// The earliest parent-group clock value a ramp scheduled right now can safely
// use.
//
// getDSPClock reports where the mixer has already got to, and the mixer advances
// in whole blocks. A fade point placed at that reading, or anywhere inside the
// block that follows it, can be behind the mixer by the time FMOD registers it -
// and a fade point in the past is skipped, not applied late. One whole block of
// headroom puts the ramp in front of the mixer whatever it was doing when the
// clock was read.
//
// The cost is that a sound starts one mixer block later than it otherwise would
// (21 ms at FMOD's default buffer, and it is the buffer size that sets that, not
// this code). What it buys is a ramp that runs every time instead of most of the
// time: without it the same short sound came out at 0.036 peak on one trigger
// and 0.292 on the next, purely on where the mixer happened to be.
static unsigned long long fade_safe_start(FMOD_CHANNEL* channel) {
	unsigned long long dsp_clock = 0;
	// Fade points and setDelay are both in PARENT channel group clock, not the
	// channel's own head-DSP clock. getDSPClock returns the head clock first and
	// the parent clock second; passing the head clock put every point in the
	// parent's distant past, so the envelope was already at its end value before
	// playback reached it and none of these ramps ever ran.
	if (!channel || FMOD_Channel_GetDSPClock(channel, nullptr, &dsp_clock) != FMOD_OK) return 0;
	return dsp_clock + g_mix_block;
}

// Ramps a channel up from silence, and holds playback back to the same clock
// value so that the ramp and the first sample line up exactly.
//
// Audio begins at whatever value the first sample holds, and for anything that
// does not start at silence that is a step away from zero - a click, and the
// louder the sound the louder the click. FMOD's own volume ramp does not cover
// it: that smooths volume CHANGES, and the channel is already at its target
// volume when playback begins.
//
// Returns the clock the ramp starts at. stop() needs it to work out how far up
// the ramp had got if the sound is cut short.
static unsigned long long fade_in_channel(FMOD_CHANNEL* channel) {
	if (!channel || !g_system) return 0;
	unsigned long long start = fade_safe_start(channel);
	if (start == 0) return 0;
	// The end point must be 1.0, not the channel's current volume.
	//
	// Fade points are a multiplier applied on top of Channel::setVolume, and
	// after the last point FMOD holds that multiplier forever. Reading the
	// volume here and using it as the end point therefore froze the level the
	// channel happened to have at the moment it started, and every later
	// setVolume was scaled by it for the life of the channel.
	//
	// That is not a corner case for 3D loops: play() runs apply_position with
	// whatever position was last stored, and a sound_pool source is started
	// before its ranges are applied, so a source whose box origin is far from
	// the listener is born with a distance amplitude of nearly (or exactly)
	// zero. The multiplier pinned it there, and the source stayed silent even
	// when the listener walked into the middle of its box -- only destroying
	// and respawning it (a map update) brought it back. Measured: born at
	// 0.0015, output stuck 56 dB down; born at 0.0, output digital silence.
	//
	// 1.0 is the neutral multiplier, so the ramp does its anti-click job and
	// leaves the level entirely to setVolume.
	//
	// Clearing first matters: a channel may still carry fade points from an
	// earlier ramp, and FMOD would interpolate between the old set and the new.
	FMOD_Channel_RemoveFadePoints(channel, 0, (unsigned long long)-1);
	// An anchor BEFORE the ramp as well as at it.
	//
	// FMOD holds the multiplier at 1.0 until playback reaches the first fade
	// point, so any audio that comes out before `start` comes out at full level.
	// That is not hypothetical: with a DSP on the channel the sound was heard to
	// begin about a millisecond early, and that millisecond was at full scale -
	// a burst measured at 0.153 against the 0.147 the sound settles to, sitting
	// immediately before a textbook 5 ms ramp up from zero. One block earlier is
	// as early as playback can possibly start, given `start` is one block ahead
	// of the mixer.
	unsigned long long anchor = (start > g_mix_block) ? start - g_mix_block : 0;
	FMOD_Channel_AddFadePoint(channel, anchor, 0.0f);
	FMOD_Channel_AddFadePoint(channel, start, 0.0f);
	FMOD_Channel_AddFadePoint(channel, start + KING_FADE_SAMPLES, 1.0f);
	// Playback starts exactly where the ramp does. Without this the audio begins
	// at the next mixer block whatever the fade points say, and if that block is
	// already past `start` the ramp is behind it and does nothing.
	FMOD_Channel_SetDelay(channel, start, 0, false);
	return start;
}

// Schedules a stop time on a channel WITHOUT discarding its start time.
//
// setDelay takes both ends at once, so passing 0 as the start - which reads as
// "no delay" - throws away the start fade_in_channel set. A channel whose ramp
// had not begun yet was then released to play immediately, ahead of its own fade
// points, and came in at full level: measured as a 17% of full scale step at the
// end of every other short sound.
static void set_stop_clock(FMOD_CHANNEL* channel, unsigned long long stop_clock) {
	if (!channel) return;
	unsigned long long start = 0, end = 0;
	FMOD_BOOL stopchannels = 0;
	FMOD_Channel_GetDelay(channel, &start, &end, &stopchannels);
	FMOD_Channel_SetDelay(channel, start, stop_clock, true);
}

// Ramps a channel to silence over a few milliseconds and returns the clock at
// which it will have finished, for handing to set_stop_clock().
//
// Stopping or pausing a channel outright cuts the waveform wherever it happens
// to be. If that is anywhere near a peak, the output steps from a large value to
// zero between one sample and the next, which is heard as a click.
//
// The fade is scheduled on the mixer's own DSP clock rather than performed by
// the calling thread, so this returns immediately and the game does not stall
// for the length of the fade. FMOD_CHANNELCONTROL_CALLBACK is not needed: with
// stopchannels set, FMOD releases the channel itself when the last fade point is
// reached.
//
// fade_in_clock is what fade_in_channel returned for this channel, or 0 if it
// was never ramped in.
static unsigned long long fade_out_channel(FMOD_CHANNEL* channel, unsigned long long fade_in_clock) {
	if (!channel || !g_system) return 0;
	unsigned long long start = fade_safe_start(channel);
	if (start == 0) return 0;
	// Never earlier than the end of the play-in ramp.
	//
	// Playback is held back to the start of that ramp, so a sound stopped within
	// a mixer block of being played has not begun yet. Ramping it down from
	// where it "is" would then mean ramping down from zero - the sound would be
	// scheduled, faded out before it started, and never heard at all. Waiting
	// for the ramp to finish means a sound asked to stop almost immediately
	// still comes out, just at the shortest length the ramps allow (about 10 ms)
	// instead of vanishing.
	if (fade_in_clock != 0 && start < fade_in_clock + KING_FADE_SAMPLES)
		start = fade_in_clock + KING_FADE_SAMPLES;
	// Where the play-in ramp will be when the fade-out starts.
	//
	// A sound stopped before its ramp finished is only part of the way up, and
	// starting the ramp down from 1.0 steps it up to full scale first. That step
	// is the bang a very short sound made: measured over eight identical
	// triggers of a 3 ms sound, peaks came out 0.036 / 0.288 / 0.038 / 0.283 /
	// 0.038 / 0.038 / 0.292 / 0.038 - the loud ones are the ones that got jumped
	// to full before being taken back down.
	float from = 1.0f;
	if (fade_in_clock != 0 && start < fade_in_clock + KING_FADE_SAMPLES)
		from = (start <= fade_in_clock) ? 0.0f
			: (float)(start - fade_in_clock) / (float)KING_FADE_SAMPLES;
	// Down at the same slope it went up, so a sound caught half way up takes
	// half as long to come back down: the two ramps meet at a point instead of a
	// corner, and a sound too short to have reached full level never gets there.
	unsigned int len = (unsigned int)(KING_FADE_SAMPLES * from);
	if (len < 1) len = 1;
	// Only points from `start` onwards. The play-in ramp's points are behind the
	// mixer and clearing them would leave FMOD interpolating this ramp from
	// whatever it found before it instead of from `from`.
	FMOD_Channel_RemoveFadePoints(channel, start, (unsigned long long)-1);
	FMOD_Channel_AddFadePoint(channel, start, from);
	FMOD_Channel_AddFadePoint(channel, start + len, 0.0f);
	return start + len + 1;
}

class king_sound {
	friend class king_mixer;
	int refcount;
	FMOD_SOUND* fmod_sound;
	FMOD_CHANNEL* channel;
	FMOD_DSP* hrtf_dsp;
	// On the heap, and shared with any DSP that is still fading out. A DSP left
	// running through its fade-out reads this block from the mixer thread, so it
	// must not die with the sound object or be reused by the next channel.
	std::shared_ptr<hrtf_shared_data> hrtf_direction;
	/* Steam Audio kaynagi (devretme yolu, king_phonon_scene.h). Omru sesin
	omru: ilk konum guncellemesinde kuruluyor, close()'da birakiliyor. DSP onu
	hrtf_direction->ipl_source uzerinden yalniz OKUYOR. */
	IPLSource ipl_src = nullptr;
	king_mixer* output_mixer;
	bool paused;
	bool looping;
	slide_state vol_slide, pitch_slide, pan_slide;
	std::string pack_data_buffer; // Holds data for FMOD_OPENMEMORY lifetime
	// Set when this sound streams directly out of a pack. FMOD's file callbacks
	// read it from their own thread, so it has to stay alive as long as the
	// sound does - close() hands it to the pending-release queue with the sound.
	std::shared_ptr<king_pack_stream_info> stream_info;
	std::vector<king_fx_entry> effects;

	// 3D positioning state
	float snd_x, snd_y, snd_z;
	float lst_x, lst_y, lst_z;
	float rotation;
	float pan_step, volume_step;
	// FMOD Core has Channel::setPan but no getPan -- panning is a mix matrix,
	// not a readable scalar -- so the last value set is kept here. Without it
	// get_pan() cannot answer, and slide_pan() (which starts from get_pan())
	// would begin every slide at centre instead of where the sound actually
	// is. king_mixer already does this; sound was the one that did not.
	float current_pan;
	// The distance attenuation from the last apply_position. The channel's
	// volume is base_volume_db combined with this, and it has to be kept
	// because a volume change can arrive between two position updates -- or
	// on a sound that is never positioned at all.
	float last_dist_amp;
	float base_volume_db; // user-set volume in dB (-100 to 0, legacy compatible)
	bool use_hrtf;
	// The clock fade_in_channel() scheduled the play-in ramp at, so that a stop
	// arriving before the ramp finished can pick up from where it actually is.
	unsigned long long fade_in_clock;
	// The channel that is ramping out, if any. Its DSPs are still attached to it
	// so the ramp covers them; this handle is kept only so they can be taken back
	// off if the sound is played again before the ramp has finished. FMOD returns
	// an invalid-handle error once the channel has gone, which is the normal case
	// and is harmless.
	FMOD_CHANNEL* fading_channel;
	// Effects live here, not on the channel.
	//
	// A channel is created afresh by every play() and destroyed when the sound
	// stops, so an effect attached to a channel has to be re-attached on every
	// start - and re-attaching one is audible in its own right. Measured on a
	// reverbed sound restarted ten times, every restart put a burst of
	// high-frequency energy into the output up to 400 times the level that same
	// reverb sits at when it is left alone, while the identical restarts with
	// the reverb on a mixer produced none at all. It leaves no step in the
	// waveform, which is why it reads as clean by that measure and is still
	// plainly audible as a tick.
	//
	// This group sits between the channel and whatever the sound outputs to, and
	// outlives every channel the sound ever gets, so the effect chain is built
	// once and then left alone.
	FMOD_CHANNELGROUP* fx_group;
	// Where pause() stopped, in ms. pause() lets the channel go rather than
	// freezing it, so the place in the sound has to be kept here.
	float paused_position_ms;
	// Selects the mode used when the data comes from memory. It does NOT affect
	// spatialisation - an older comment here claimed streams played as 2D
	// without HRTF, and nothing in the code has ever done that.
	bool is_stream;
	bool positioned; // true after external set_position call — triggers 3D mode switch

	// Writes base_volume_db, combined with the last distance attenuation, to
	// the channel. Every path that changes the volume has to end here:
	// leaving it to apply_position means a volume set while a sound plays is
	// inaudible until something moves, and on a sound that never calls
	// set_position it is inaudible for good.
	void push_channel_volume() {
		if (!channel) return;
		/*
		MESAFE KAZANCI ARTIK DSP'DE. Kanala yazilan sey yalnizca sesin kendi
		seviyesi; mesafe carpani hrtf_direction->dist_amp uzerinden DSP'ye
		gidiyor ve orada ornek ornek rampalaniyor (gerekcesi
		king_hrtf.h hrtf_shared_data::dist_amp notunda).

		DSP TAKILAMAMISSA kanala yaziliyor: yoksa uzaktaki bir ses tam
		seviyede calardi. Bir kurtarma yolunun sessizce ses seviyesi hatasina
		donusmesi, kurtarmanin kendisinden daha kotu olurdu.
		*/
		FMOD_Channel_SetVolume(channel, db_to_linear(base_volume_db) * (hrtf_dsp ? 1.0f : last_dist_amp));
	}

	void update_slides() {
		if (!channel) return;
		if (vol_slide.is_active()) {
			float v = vol_slide.update();
			base_volume_db = v;
			push_channel_volume();
		}
		if (pitch_slide.is_active()) {
			float v = pitch_slide.update();
			float p = v / 100.0f; if (p < 0.01f) p = 0.01f;
			FMOD_Channel_SetPitch(channel, p);
		}
		if (pan_slide.is_active()) {
			float v = pan_slide.update();
			current_pan = v;
			float p = v / 100.0f;
			if (p < -1.0f) p = -1.0f; if (p > 1.0f) p = 1.0f;
			FMOD_Channel_SetPan(channel, p);
		}
	}

	// Attaches the spatialisation DSP. It serves BOTH paths: with HRTF on it runs
	// the binaural effect, with HRTF off it pans. Positioned sound goes through
	// it either way, because the DSP is the only place the direction can be eased
	// per mixer block - the game only calls in when something changed, and with
	// integer player coordinates that is once a footstep.
	// Where this sound's channels are routed. The fx group if there is one, the
	// mixer's group otherwise, and null for the master.
	FMOD_CHANNELGROUP* channel_target() {
		if (fx_group) return fx_group;
		if (output_mixer && output_mixer->group) return output_mixer->group;
		return nullptr;
	}

	// Hangs the fx group under the mixer the sound is assigned to, or the master.
	void route_fx_group() {
		if (!fx_group || !g_system) return;
		FMOD_CHANNELGROUP* parent = (output_mixer && output_mixer->group) ? output_mixer->group : nullptr;
		if (!parent) FMOD_System_GetMasterChannelGroup(g_system, &parent);
		if (parent) FMOD_ChannelGroup_AddGroup(parent, fx_group, false, nullptr);
	}

	// Created on demand: a sound with no effects never pays for one.
	FMOD_CHANNELGROUP* ensure_fx_group() {
		if (fx_group || !g_system) return fx_group;
		if (FMOD_System_CreateChannelGroup(g_system, "king_sound_fx", &fx_group) != FMOD_OK) {
			fx_group = nullptr;
			return nullptr;
		}
		route_fx_group();
		// A channel that is already playing moves under it, so effects added
		// mid-play take effect without restarting anything.
		if (channel) FMOD_Channel_SetChannelGroup(channel, fx_group);
		return fx_group;
	}

	void attach_hrtf() {
		if (!channel || !g_system) return;
		// Only the binaural path needs Steam Audio.
		if (use_hrtf && (!g_phonon_context || !g_phonon_hrtf)) return;
		// The DSP is built once and moved from channel to channel. Building a new
		// one for every play() is audible: measured on a reverbed sound started
		// and stopped ten times, every restart put a burst of high-frequency
		// energy into the output 113 times the level the same reverb sits at when
		// it is left alone - inaudible as a waveform step, plainly audible as a
		// tick. An undisturbed reverb produced none at all.
		if (!hrtf_dsp) {
			FMOD_RESULT result = FMOD_System_CreateDSP(g_system, &g_hrtf_dsp_desc, &hrtf_dsp);
			if (result != FMOD_OK) { hrtf_dsp = nullptr; return; }
			FMOD_DSP_SetUserData(hrtf_dsp, hrtf_direction.get());
		}
		hrtf_direction->pan_only.store(!use_hrtf, std::memory_order_relaxed);
		// Direction data goes into the DSP userdata slot before the DSP joins the
		// channel, so the mixer-thread callback reads it without any lock.
		// The direction is worked out BEFORE the DSP starts processing, not after.
		//
		// hrtf_shared_data starts out pointing straight ahead, and the position is
		// applied a moment later - so the first block of every sound used to be
		// spatialized as if the source were in front, whatever direction it was
		// really in. For a long sound that is one wrong block at the very start
		// and nobody notices. For a minigun it is fifty wrong blocks a second,
		// each one a short shot whose direction snaps from "front" to its real
		// position partway through - heard as crackling and as the fire sliding
		// between the ears.
		//
		// Seeded here, before the first block is ever processed, so a shot is in
		// the right place from its first sample.
		seed_hrtf_direction();
		// And the effect starts clean rather than carrying the tail of whatever
		// it processed last.
		hrtf_direction->want_reset.store(true, std::memory_order_relaxed);
		if (FMOD_Channel_AddDSP(channel, 0, hrtf_dsp) != FMOD_OK) {
			FMOD_DSP_Release(hrtf_dsp);
			hrtf_dsp = nullptr;
		}
	}

	// The direction and blend a sound should start at, applied outright rather
	// than slid into from a default. Sliding is right when a source MOVES; it is
	// wrong at the moment a sound begins, when there is no previous position to
	// move from.
	void seed_hrtf_direction() {
		if (!hrtf_dsp) return;
		float dx = snd_x - lst_x;
		float dy = snd_y - lst_y;
		float dz = snd_z - lst_z;
		float dist = sqrtf(dx*dx + dy*dy + dz*dz);
		hrtf_blend_smooth = (dist < 0.5f) ? (dist / 0.5f) : 1.0f;
		hrtf_direction->blend.store(hrtf_blend_smooth, std::memory_order_relaxed);
		if (dist < 0.001f) return;
		float rad = deg2rad(rotation);
		IPLVector3 dir = g_phonon_context
			? iplCalculateRelativeDirection(
				g_phonon_context,
				IPLVector3{snd_x, snd_y, snd_z},
				IPLVector3{lst_x, lst_y, lst_z},
				IPLVector3{sinf(rad), cosf(rad), 0},
				IPLVector3{0, 0, 1}
			)
			: relative_direction_fallback(snd_x, snd_y, snd_z, lst_x, lst_y, lst_z, rotation);
		hrtf_direction->dir_x.store(dir.x, std::memory_order_relaxed);
		hrtf_direction->dir_y.store(dir.y, std::memory_order_relaxed);
		hrtf_direction->dir_z.store(dir.z, std::memory_order_relaxed);

		/*
		DEVRETME YOLU: kaynagin DUNYA konumu cozucuye verilir. Burasi dogru yer
		cunku bu fonksiyon her konum guncellemesinde kosuyor; kare basina bir
		kez kosan simulasyon adimi ise king_system_update icinde.

		Dikkat: buraya yazilan konum HAM dunya konumu (snd_x/y/z), yukarida
		hesaplanan yon degil. Yonu Steam Audio kendisi dinleyiciye gore
		turetiyor; ona zaten turetilmis bir yon vermek iki kez donusturmek olurdu.
		*/
		if (g_phonon_propagation) {
			if (ipl_source_ensure(ipl_src)) {
				ipl_source_set_inputs(ipl_src, snd_x, snd_y, snd_z);
				hrtf_direction->ipl_source.store((void*)ipl_src, std::memory_order_relaxed);
			}
		} else if (ipl_src) {
			/* Anahtar kosarken kapatildi: DSP'nin elinden kaynagi ONCE al, sonra
			birak. Ters sirada ses ipligi serbest birakilmis bir kaynagi okur. */
			hrtf_direction->ipl_source.store(nullptr, std::memory_order_relaxed);
			ipl_source_drop(ipl_src);
		}
	}

	void detach_hrtf() {
		if (!hrtf_dsp) return;
		if (channel) FMOD_Channel_RemoveDSP(channel, hrtf_dsp);
		FMOD_DSP_Release(hrtf_dsp);
		hrtf_dsp = nullptr;
	}

	// The channel has gone by itself: the sound reached its end, or FMOD took the
	// channel back to give to something else.
	//
	// The HRTF DSP has to go with it. It was attached to that channel, and
	// leaving it behind means the next play() finds hrtf_dsp already set, skips
	// attaching anything, and plays through a DSP that is not on the channel at
	// all - carrying the filter state of whatever was playing before. Measured
	// on a stream of short shots left to finish naturally, that was 13 to 18
	// audible discontinuities in four seconds; shots that were stopped by hand
	// instead - which did clean up - produced none.
	void channel_gone() {
		detach_hrtf();
		channel = nullptr;
		fade_in_clock = 0;
		paused = false;
		paused_position_ms = 0.0f;
	}

	// Lets go of the channel this sound is on, ramping it down first.
	//
	// Stopping outright cuts the waveform wherever it happens to be. Caught near
	// a peak that is a step from full amplitude to zero in one sample - a click,
	// and the louder the sound the louder the click. A few milliseconds of fade
	// costs nothing audible and removes it.
	//
	// The channel is handed to FMOD to stop when the fade reaches zero and this
	// object lets go of it now: the DSPs have to come off before then, and
	// nothing here may touch the channel once it is released. A push stream is
	// the exception - its buffer is reset by the caller straight afterwards, so
	// it is stopped outright rather than left playing into a buffer that is
	// about to change underneath it.
	// Returns the clock the ramp finishes at, or 0 if the channel was cut instead
	// (a push stream, or no clock available). close() needs it to know when the
	// sound underneath may be freed.
	unsigned long long release_channel_faded() {
		if (!channel) return 0;
		// The ramp is scheduled FIRST and the spatialisation DSP is left on the
		// channel for the whole of it.
		//
		// Taking the DSP off first - which is what this used to do - is audible
		// in its own right: the instant it comes off, the sound stops being
		// spatialised and its level and channel layout change between one sample
		// and the next. The ramp then starts from after that step and never
		// covers it. Measured over ten stop/play cycles on a steady tone, every
		// cycle left a step of 21 to 36 percent of full scale; leaving the DSP
		// attached through the ramp took that to zero, and it is what was heard
		// as a pop whenever a sound was turned off and on again.
		unsigned long long stop_clock = 0;
		if (push_mode) {
			FMOD_Channel_Stop(channel);
		} else {
			stop_clock = fade_out_channel(channel, fade_in_clock);
			if (stop_clock != 0) set_stop_clock(channel, stop_clock);
			else FMOD_Channel_Stop(channel);
		}
		// The DSPs stay exactly where they are, on a channel that is ramping out.
		// They are neither detached nor rebuilt: this handle is kept so play()
		// can take them off if it comes back before the ramp finishes, and by
		// then FMOD has usually reclaimed the channel and done it already.
		fading_channel = (stop_clock != 0) ? channel : nullptr;
		if (stop_clock == 0 && hrtf_dsp) {
			// Cut rather than ramped, so there is nothing to wait for.
			FMOD_Channel_RemoveDSP(channel, hrtf_dsp);
		}
		channel = nullptr;
		fade_in_clock = 0;
		return stop_clock;
	}

	float hrtf_blend_smooth = 1.0f;

	// Listener-relative direction in Steam Audio's axes (x right, y up, z back),
	// for when Steam Audio itself is not available to work it out. The pan path
	// does not need Steam Audio for anything else, so it must not need it here.
	static IPLVector3 relative_direction_fallback(float sx, float sy, float sz,
	                                              float lx, float ly, float lz, float rot_deg) {
		float dx = sx - lx, dy = sy - ly, dz = sz - lz;
		float rad = deg2rad(rot_deg);
		float fx = sinf(rad), fy = cosf(rad);
		IPLVector3 v;
		v.x = dx * fy - dy * fx;     // right of the listener
		v.y = dz;                    // up
		v.z = -(dx * fx + dy * fy);  // Steam Audio's -Z is straight ahead
		return v;
	}

	void update_hrtf_direction() {
		if (!hrtf_dsp) return;
		float dx = snd_x - lst_x;
		float dy = snd_y - lst_y;
		float dz = snd_z - lst_z;
		float dist = sqrtf(dx*dx + dy*dy + dz*dz);
		// Fade HRTF out gradually as the source reaches the listener instead of
		// snapping between full spatialization and dry — walking over a sound
		// with an instant 1<->0 blend switch pops audibly.
		//
		// Full HRTF everywhere except the last half tile. legacy_sound instead
		// ties the blend to distance for the whole near field
		// ((|x|+|y|+|z|)*pan_step/3, so a third of the way at one tile and not
		// fully spatialized until three), and that was considered here and
		// deliberately not adopted: it would leave a source one tile away
		// mostly dry, and a sound the player cannot place is a worse trade in a
		// game played entirely by ear than a slightly overdone HRTF is.
		// Measured walking a source in from 4 tiles to 0.1, this ramp holds the
		// left/right balance steady at 0.20 all the way in and only softens it
		// (to 0.11) on the last step, where the source is effectively inside
		// the listener's head and there is no direction left to convey.
		float target_blend = 1.0f;
		if (g_hrtf_blend_distance > 0.0f) {
			target_blend = dist / g_hrtf_blend_distance;
			if (target_blend > 1.0f) target_blend = 1.0f;
			if (target_blend < 0.0f) target_blend = 0.0f;
		}
		hrtf_blend_smooth += (target_blend - hrtf_blend_smooth) * 0.3f;
		hrtf_direction->blend.store(hrtf_blend_smooth, std::memory_order_relaxed);
		if (dist < 0.001f) {
			// Source exactly at the listener: keep the last direction, dry mix.
			return;
		}
		float rad = deg2rad(rotation);
		// Let Steam Audio calculate relative direction (handles coordinate transform + normalization)
		// NVGT coords: X=right, Y=forward, Z=up
		IPLVector3 dir = g_phonon_context
			? iplCalculateRelativeDirection(
				g_phonon_context,
				IPLVector3{snd_x, snd_y, snd_z},        // source position
				IPLVector3{lst_x, lst_y, lst_z},         // listener position
				IPLVector3{sinf(rad), cosf(rad), 0},     // listener ahead (+Y = forward)
				IPLVector3{0, 0, 1}                       // listener up (+Z = up)
			)
			: relative_direction_fallback(snd_x, snd_y, snd_z, lst_x, lst_y, lst_z, rotation);
		if (g_hrtf_near_radius > 0.0f && dist < g_hrtf_near_radius) {
			// Yakin alanda yanal yonu one dogru cek (Steam Audio'da -Z = on).
			// pull merkeze yaklastikca 0'dan 1'e cikar; tam merkezde kaynak
			// onde duruyor, yani sag<->sol gecisi bir SICRAMA degil bir YAY.
			float t = dist / g_hrtf_near_radius;
			float pull = 1.0f - t;
			float nx = dir.x, ny = dir.y, nz = dir.z - pull;
			float len = sqrtf(nx*nx + ny*ny + nz*nz);
			if (len > 1.0e-6f) { dir.x = nx/len; dir.y = ny/len; dir.z = nz/len; }
		}
		hrtf_direction->dir_x.store(dir.x, std::memory_order_relaxed);
		hrtf_direction->dir_y.store(dir.y, std::memory_order_relaxed);
		hrtf_direction->dir_z.store(dir.z, std::memory_order_relaxed);
	}

public:
	std::string loaded_filename;

	king_sound() : refcount(1), hrtf_direction(std::make_shared<hrtf_shared_data>()),
		fmod_sound(nullptr), channel(nullptr), hrtf_dsp(nullptr),
		output_mixer(nullptr), paused(false), looping(false),
		snd_x(0), snd_y(0), snd_z(0),
		lst_x(0), lst_y(0), lst_z(0),
		rotation(0), pan_step(1.0f), volume_step(1.0f), current_pan(0.0f), last_dist_amp(1.0f),
		base_volume_db(0.0f), use_hrtf(false), fade_in_clock(0), fading_channel(nullptr), fx_group(nullptr),
		paused_position_ms(0.0f),
		is_stream(false), positioned(false) {}

	~king_sound() {
		/* Kaynak DSP'den ONCE koparilir: close() kanali ve DSP'yi yikiyor ama
		ses ipligi o anda hala son bloklari isliyor olabilir ve serbest
		birakilmis bir IPLSource okumak cokmek demek. Sira: paylasilan isaretciyi
		sifirla, sonra birak. */
		if (hrtf_direction) hrtf_direction->ipl_source.store(nullptr, std::memory_order_relaxed);
		ipl_source_drop(ipl_src);
		close();
	}

	void AddRef() { asAtomicInc(refcount); }
	void Release() { if (asAtomicDec(refcount) < 1) delete this; }

	bool close() {
		env_remove_sound((void*)this, channel);
		// Ramped out rather than cut. sound_pool calls close() on a looping
		// source the moment it leaves range, which for a walking player happens
		// constantly, and cutting the waveform there is a click like any other.
		unsigned long long free_after = release_channel_faded();
		// The sound is going away for good, so its DSPs go too - but not before
		// the ramp has run, for the same reason they are left attached above.
		if (hrtf_dsp) {
			if (free_after != 0)
				king_queue_release(nullptr, hrtf_dsp, hrtf_direction, std::string(), free_after + g_mix_block);
			else
				FMOD_DSP_Release(hrtf_dsp);
			hrtf_dsp = nullptr;
		}
		// The effects and the group they live on go together, and only once the
		// ramp has run: releasing the group takes the ramping channel with it.
		if (free_after != 0) {
			for (auto& e : effects)
				if (e.dsp) { king_queue_release(nullptr, e.dsp, nullptr, std::string(), free_after + g_mix_block); e.dsp = nullptr; }
			if (fx_group) {
				king_queue_release(nullptr, nullptr, nullptr, std::string(), free_after + g_mix_block * 2, fx_group);
				fx_group = nullptr;
			}
		} else if (fx_group) {
			FMOD_ChannelGroup_Release(fx_group);
			fx_group = nullptr;
		}
		fading_channel = nullptr;
		fx_cleanup(effects);
		if (fmod_sound) {
			if (free_after != 0) {
				// Freed by king_system_update() once the ramp has played out;
				// releasing it now would stop the channel and cut that ramp.
				// A block of margin covers the clock being read a little behind.
				king_queue_release(fmod_sound, nullptr, stream_info, std::move(pack_data_buffer), free_after + g_mix_block);
			} else {
				FMOD_Sound_Release(fmod_sound);
			}
			fmod_sound = nullptr;
		}
		stream_info.reset();
		loaded_filename.clear();
		pack_data_buffer.clear();
		pack_data_buffer.shrink_to_fit();
		push_write_pos = 0;
		push_total_written = 0;
		push_mode = false;
		push_prebuffering = false;
		paused = false; looping = false; is_stream = false; positioned = false;
		// Reset HRTF state
		hrtf_direction->dir_x.store(0.0f, std::memory_order_relaxed);
		hrtf_direction->dir_y.store(0.0f, std::memory_order_relaxed);
		hrtf_direction->dir_z.store(-1.0f, std::memory_order_relaxed);
		hrtf_direction->blend.store(1.0f, std::memory_order_relaxed);
		hrtf_blend_smooth = 1.0f;
		vol_slide.active.store(false);
		pitch_slide.active.store(false);
		pan_slide.active.store(false);
		current_pan = 0.0f;
		last_dist_amp = 1.0f;
		if (hrtf_direction) hrtf_direction->dist_amp.store(1.0f, std::memory_order_relaxed);
		return true;
	}

	// Opens a sound whose bytes FMOD pulls out of the pack itself, through the
	// file callbacks, rather than the caller copying the whole entry into memory
	// first. Used for both streams and samples; the mode decides which.
	//
	// For a STREAM this is the whole point: FMOD reads as it plays, and only the
	// bytes it reads get decrypted. For a SAMPLE the file is read once and
	// decoded, so the win is smaller, but it is still real - the entry no longer
	// has to be decrypted in one lump on the game thread and, more importantly,
	// the raw copy is never made at all. FMOD_OPENMEMORY (which the old path
	// used) copies the data into FMOD anyway, so that raw buffer was pure waste
	// for the life of the sound.
	//
	// Returns false when this pack cannot do it - a virtual pack, or the name is
	// not in it - and the caller falls back to the old path.
	bool open_from_pack(pack_interface* pi, const std::string& filename, FMOD_MODE mode) {
		auto* kp = dynamic_cast<king_pack*>(pi);
		if (!kp || !kp->get_is_active()) return false;
		auto info = std::make_shared<king_pack_stream_info>();
		if (!kp->get_stream_info(filename, info->path, info->password, info->encrypted,
		                         info->offset, info->size))
			return false;
		if (info->size == 0) return false;
		FMOD_CREATESOUNDEXINFO exinfo;
		memset(&exinfo, 0, sizeof(exinfo));
		exinfo.cbsize = sizeof(exinfo);
		exinfo.fileuseropen = king_pack_file_open;
		exinfo.fileuserclose = king_pack_file_close;
		exinfo.fileuserread = king_pack_file_read;
		exinfo.fileuserseek = king_pack_file_seek;
		exinfo.fileuserdata = info.get();
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, filename.c_str(),
			mode | FMOD_LOOP_OFF | FMOD_2D, &exinfo, &fmod_sound);
		if (result != FMOD_OK) { fmod_sound = nullptr; return false; }
		// A stream keeps reading, so the info has to live as long as the sound.
		// A sample has already been read and decoded by the time CreateSound
		// returns, so nothing needs to be kept.
		if (mode & FMOD_CREATESTREAM) stream_info = info;
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	bool load_from_memory(const std::string& filename, FMOD_MODE extra_flags = 0) {
		FMOD_CREATESOUNDEXINFO exinfo;
		memset(&exinfo, 0, sizeof(exinfo));
		exinfo.cbsize = sizeof(exinfo);
		exinfo.length = (unsigned int)pack_data_buffer.size();
		// Stream mode: avoid full PCM decode and point at our buffer (kept alive by close())
		FMOD_MODE mem_mode = is_stream
			? (FMOD_OPENMEMORY_POINT | FMOD_CREATESTREAM)
			: (FMOD_OPENMEMORY | FMOD_CREATESAMPLE);
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, pack_data_buffer.data(),
			mem_mode | FMOD_LOOP_OFF | FMOD_2D | extra_flags, &exinfo, &fmod_sound);
		if (result != FMOD_OK) { pack_data_buffer.clear(); return false; }
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	// load() streams too.
	//
	// FMOD_CREATESAMPLE decodes the entire file to PCM up front, and for
	// compressed audio that is the dominant cost of opening a sound by a wide
	// margin: measured on a 4.5 MB ogg, 565 ms and 44 MB of memory, against
	// 2 ms and 0.26 MB for the same file opened as a stream. Twenty-four of them
	// came to 1.2 GB loaded against 54 MB streamed, and the loading path spent
	// 13.6 seconds pinning a core while it decoded - which is exactly the pause
	// heard when a map's music loads.
	//
	// The cost of streaming is paid back during playback instead, and it is
	// modest: those same 24 sounds playing at once measured 19% of one core
	// streamed against 8% loaded.
	//
	// This is also what legacy_sound does. Its load() and stream() are the same
	// thing - every path in it calls BASS_StreamCreateFile and there is no
	// BASS_SampleLoad anywhere in the file.
	//
	// load_samples()/load_pcm() are not affected: they are already raw PCM, so
	// there is nothing to decode and nothing to gain.
	bool load(const std::string& filename, king_pack* pack_file = nullptr) {
		if (!g_system) return false;
		close();
		is_stream = true;
		pack_interface* effective = pack_file ? static_cast<pack_interface*>(pack_file) : g_default_pack;
		// Let FMOD read it out of the pack rather than copying the entry here.
		if (open_from_pack(effective, filename, FMOD_CREATESTREAM)) return true;
		if (try_load_from_pack(effective, filename, pack_data_buffer))
			return load_from_memory(filename);
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, filename.c_str(),
			FMOD_CREATESTREAM | FMOD_LOOP_OFF | FMOD_2D, nullptr, &fmod_sound);
		if (result != FMOD_OK) return false;
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	// See load(): this streams for the same reasons.
	bool load_vp(const std::string& filename, king_virtual_pack* pack_file = nullptr) {
		if (!g_system) return false;
		close();
		is_stream = true;
		pack_interface* effective = pack_file ? static_cast<pack_interface*>(pack_file) : g_default_pack;
		if (open_from_pack(effective, filename, FMOD_CREATESTREAM)) return true;
		if (try_load_from_pack(effective, filename, pack_data_buffer))
			return load_from_memory(filename);
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, filename.c_str(),
			FMOD_CREATESTREAM | FMOD_LOOP_OFF | FMOD_2D, nullptr, &fmod_sound);
		if (result != FMOD_OK) return false;
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	bool stream(const std::string& filename, king_pack* pack_file = nullptr) {
		if (!g_system) return false;
		close();
		is_stream = true;
		pack_interface* effective = pack_file ? static_cast<pack_interface*>(pack_file) : g_default_pack;
		// Read out of the pack as it plays where possible; only fall back to
		// copying the whole entry into memory when that cannot be done.
		if (open_from_pack(effective, filename, FMOD_CREATESTREAM)) return true;
		if (try_load_from_pack(effective, filename, pack_data_buffer))
			return load_from_memory(filename);
		FMOD_RESULT result = FMOD_System_CreateStream(g_system, filename.c_str(),
			FMOD_LOOP_OFF | FMOD_2D, nullptr, &fmod_sound);
		if (result != FMOD_OK) return false;
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	bool stream_vp(const std::string& filename, king_virtual_pack* pack_file = nullptr) {
		if (!g_system) return false;
		close();
		is_stream = true;
		pack_interface* effective = pack_file ? static_cast<pack_interface*>(pack_file) : g_default_pack;
		// Read out of the pack as it plays where possible; only fall back to
		// copying the whole entry into memory when that cannot be done.
		if (open_from_pack(effective, filename, FMOD_CREATESTREAM)) return true;
		if (try_load_from_pack(effective, filename, pack_data_buffer))
			return load_from_memory(filename);
		FMOD_RESULT result = FMOD_System_CreateStream(g_system, filename.c_str(),
			FMOD_LOOP_OFF | FMOD_2D, nullptr, &fmod_sound);
		if (result != FMOD_OK) return false;
		loaded_filename = filename;
		/* Ad tablosuna kaydet: tepeyi kiran sesin adini bildirmek icin
		(king_common.h). Yalniz oyun ipligi, yalniz yukleme aninda. */
		if (hrtf_direction) hrtf_direction->snd_id.store(king_ad_kaydet(filename), std::memory_order_relaxed);
		return true;
	}

	bool load_url(const std::string& url) {
		if (!g_system) return false;
		close();
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, url.c_str(),
			FMOD_CREATESTREAM | FMOD_NONBLOCKING | FMOD_2D, nullptr, &fmod_sound);
		if (result != FMOD_OK) return false;
		loaded_filename = url;
		return true;
	}

	bool load_samples(CScriptArray* samples, int pcm_rate, int pcm_chans) {
		if (!g_system) king_init();
		if (!g_system || !samples) return false;
		close();
		unsigned int count = samples->GetSize();
		if (count == 0) return false;
		pack_data_buffer.resize(count * sizeof(short));
		for (unsigned int i = 0; i < count; i++) {
			short val = *(short*)samples->At(i);
			memcpy(&pack_data_buffer[i * sizeof(short)], &val, sizeof(short));
		}
		FMOD_CREATESOUNDEXINFO exinfo;
		memset(&exinfo, 0, sizeof(exinfo));
		exinfo.cbsize = sizeof(exinfo);
		exinfo.numchannels = pcm_chans > 0 ? pcm_chans : 1;
		exinfo.defaultfrequency = pcm_rate > 0 ? pcm_rate : 44100;
		exinfo.format = FMOD_SOUND_FORMAT_PCM16;
		exinfo.length = (unsigned int)pack_data_buffer.size();
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, pack_data_buffer.data(),
			FMOD_OPENMEMORY | FMOD_OPENRAW | FMOD_CREATESAMPLE | FMOD_LOOP_OFF | FMOD_2D, &exinfo, &fmod_sound);
		if (result != FMOD_OK) { pack_data_buffer.clear(); return false; }
		loaded_filename = "pcm_samples";
		return true;
	}

	bool load_pcm(const std::string& data, int pcm_rate, int pcm_chans) {
		if (!g_system) king_init();
		if (!g_system || data.empty()) return false;
		close();
		pack_data_buffer = data;
		FMOD_CREATESOUNDEXINFO exinfo;
		memset(&exinfo, 0, sizeof(exinfo));
		exinfo.cbsize = sizeof(exinfo);
		exinfo.numchannels = pcm_chans > 0 ? pcm_chans : 1;
		exinfo.defaultfrequency = pcm_rate > 0 ? pcm_rate : 44100;
		exinfo.format = FMOD_SOUND_FORMAT_PCM16;
		exinfo.length = (unsigned int)pack_data_buffer.size();
		FMOD_RESULT result = FMOD_System_CreateSound(g_system, pack_data_buffer.data(),
			FMOD_OPENMEMORY | FMOD_OPENRAW | FMOD_CREATESAMPLE | FMOD_LOOP_OFF | FMOD_2D, &exinfo, &fmod_sound);
		if (result != FMOD_OK) { pack_data_buffer.clear(); return false; }
		loaded_filename = "pcm_data";
		return true;
	}

	unsigned int push_write_pos = 0;
	unsigned int push_total_written = 0; // bytes written since the current burst started (reset by stop())
	int push_channels = 1;
	int push_rate = 44100;
	bool push_mode = false;         // this sound is a push-stream (circular buffer fed by push_string)
	bool push_prebuffering = false; // channel paused after underrun, waiting for the writer to get ahead again

	unsigned int push_sec_to_bytes(float sec) const {
		return (unsigned int)(push_rate * sizeof(short) * push_channels * sec);
	}

	// Reset the push stream to a clean state: cursors to zero, buffer silenced.
	// Without this, a restarted burst plays from position 0 while writes continue
	// at a stale mid-buffer offset — the read/write cursors start desynchronized
	// and the stream stutters more with every burst.
	void reset_push_stream() {
		push_write_pos = 0;
		push_total_written = 0;
		push_prebuffering = false;
		if (!fmod_sound) return;
		unsigned int buf_size = 0;
		FMOD_Sound_GetLength(fmod_sound, &buf_size, FMOD_TIMEUNIT_PCMBYTES);
		if (buf_size == 0) return;
		void* p1 = nullptr; void* p2 = nullptr;
		unsigned int l1 = 0, l2 = 0;
		if (FMOD_Sound_Lock(fmod_sound, 0, buf_size, &p1, &p2, &l1, &l2) == FMOD_OK) {
			if (p1) memset(p1, 0, l1);
			if (p2) memset(p2, 0, l2);
			FMOD_Sound_Unlock(fmod_sound, p1, p2, l1, l2);
		}
	}

	bool push_string(const std::string& data, bool end_stream, int pcm_rate, int pcm_chans) {
		if (!g_system) return false;
		if (!fmod_sound) {
			push_channels = pcm_chans > 0 ? pcm_chans : 1;
			push_rate = pcm_rate > 0 ? pcm_rate : 44100;
			FMOD_CREATESOUNDEXINFO exinfo;
			memset(&exinfo, 0, sizeof(exinfo));
			exinfo.cbsize = sizeof(exinfo);
			exinfo.numchannels = push_channels;
			exinfo.defaultfrequency = push_rate;
			exinfo.format = FMOD_SOUND_FORMAT_PCM16;
			// 500ms circular buffer (tight for low latency)
			exinfo.length = push_sec_to_bytes(0.5f);
			exinfo.decodebuffersize = push_rate / 10;
			FMOD_RESULT result = FMOD_System_CreateSound(g_system, nullptr,
				FMOD_OPENUSER | FMOD_LOOP_NORMAL | FMOD_2D, &exinfo, &fmod_sound);
			if (result != FMOD_OK) return false;
			push_mode = true;
			reset_push_stream();
		}
		if (data.empty()) return true;
		// Write PCM data into the circular sound buffer
		unsigned int buf_size = 0;
		FMOD_Sound_GetLength(fmod_sound, &buf_size, FMOD_TIMEUNIT_PCMBYTES);
		if (buf_size == 0) return false;
		unsigned int write_len = (unsigned int)data.size();
		if (write_len > buf_size) write_len = buf_size;
		void* ptr1 = nullptr;
		void* ptr2 = nullptr;
		unsigned int len1 = 0, len2 = 0;
		FMOD_RESULT r = FMOD_Sound_Lock(fmod_sound, push_write_pos, write_len, &ptr1, &ptr2, &len1, &len2);
		if (r != FMOD_OK) return false;
		if (ptr1 && len1 > 0) memcpy(ptr1, data.data(), len1);
		if (ptr2 && len2 > 0) memcpy(ptr2, data.data() + len1, len2);
		FMOD_Sound_Unlock(fmod_sound, ptr1, ptr2, len1, len2);
		push_write_pos = (push_write_pos + write_len) % buf_size;
		push_total_written += write_len;
		// Zero out a region ahead of write position to prevent old data crackling
		unsigned int silence_len = (unsigned int)(push_rate * sizeof(short) * push_channels * 0.04f); // 40ms silence ahead
		if (silence_len > buf_size / 2) silence_len = buf_size / 2;
		{
			void* sp1 = nullptr; void* sp2 = nullptr;
			unsigned int sl1 = 0, sl2 = 0;
			if (FMOD_Sound_Lock(fmod_sound, push_write_pos, silence_len, &sp1, &sp2, &sl1, &sl2) == FMOD_OK) {
				if (sp1) memset(sp1, 0, sl1);
				if (sp2) memset(sp2, 0, sl2);
				FMOD_Sound_Unlock(fmod_sound, sp1, sp2, sl1, sl2);
			}
		}
		// Playback cursor management. The reader must stay inside a window behind
		// the writer: too far behind adds latency, at/past the writer means underrun
		// (it plays the silence pad and stale data). Both directions are corrected.
		unsigned int prebuffer = push_sec_to_bytes(0.1f);  // start/resume 100ms behind the writer
		unsigned int low_water = push_sec_to_bytes(0.02f); // reader within 20ms of writer = imminent underrun
		unsigned int max_lag = push_sec_to_bytes(0.2f);    // reader more than 200ms behind = resync
		unsigned int overshoot_win = push_sec_to_bytes(0.1f);
		if (channel) {
			FMOD_BOOL is_playing = 0;
			FMOD_RESULT pr = FMOD_Channel_IsPlaying(channel, &is_playing);
			if (pr == FMOD_ERR_INVALID_HANDLE || pr == FMOD_ERR_CHANNEL_STOLEN) {
				// Channel was stolen or died; forget it and let the restart path below take over.
				channel_gone();
				push_prebuffering = false;
			} else {
				unsigned int play_pos = 0;
				FMOD_Channel_GetPosition(channel, &play_pos, FMOD_TIMEUNIT_PCMBYTES);
				// Forward distance from reader to writer in the circular buffer
				unsigned int dist = (push_write_pos + buf_size - play_pos) % buf_size;
				if (push_prebuffering) {
					// Paused after an underrun: resume once the writer is far enough ahead.
					if (dist >= prebuffer) {
						if (dist > max_lag) {
							unsigned int new_pos = (push_write_pos + buf_size - prebuffer) % buf_size;
							FMOD_Channel_SetPosition(channel, new_pos, FMOD_TIMEUNIT_PCMBYTES);
						}
						FMOD_Channel_SetPaused(channel, false);
						push_prebuffering = false;
					}
				} else if (is_playing) {
					if (dist > max_lag) {
						// Either the reader fell far behind, or it overran the writer
						// (overrun makes the forward distance wrap to nearly buf_size).
						unsigned int overrun = (play_pos + buf_size - push_write_pos) % buf_size;
						if (overrun < overshoot_win) {
							// Underrun: hold the reader at the write cursor and refill.
							FMOD_Channel_SetPaused(channel, true);
							FMOD_Channel_SetPosition(channel, push_write_pos, FMOD_TIMEUNIT_PCMBYTES);
							push_prebuffering = true;
						} else {
							// Genuine lag: jump to a fixed distance behind the writer.
							unsigned int new_pos = (push_write_pos + buf_size - prebuffer) % buf_size;
							FMOD_Channel_SetPosition(channel, new_pos, FMOD_TIMEUNIT_PCMBYTES);
						}
					} else if (dist < low_water) {
						// About to catch the writer: pause before we hit the silence pad.
						FMOD_Channel_SetPaused(channel, true);
						push_prebuffering = true;
					}
				}
			}
		}
		if (!channel && push_total_written >= prebuffer) {
			FMOD_CHANNELGROUP* target = channel_target();
			FMOD_System_PlaySound(g_system, fmod_sound, target, true, &channel);
			if (channel) {
				// Snap the initial volume instead of ramping from full (see play()).
				FMOD_Channel_SetVolumeRamp(channel, 0);
				{
					FMOD_MODE cur_mode;
					FMOD_Channel_GetMode(channel, &cur_mode);
					cur_mode = (cur_mode & ~(FMOD_3D | FMOD_3D_WORLDRELATIVE | FMOD_3D_HEADRELATIVE | FMOD_3D_CUSTOMROLLOFF)) | FMOD_2D;
					FMOD_Channel_SetMode(channel, cur_mode);
				}
				FMOD_Channel_SetVolume(channel, 1.0f);
				if (use_hrtf) {
					attach_hrtf();
				}
				// Effects stay on fx_group; nothing to re-attach.
				// Apply stored 3D position to the new channel
				apply_position(lst_x, lst_y, lst_z, snd_x, snd_y, snd_z, rotation, pan_step, volume_step);
				// Start the reader a fixed distance behind the writer regardless of
				// where the write cursor is (it is not 0 after a mid-burst restart,
				// e.g. when the channel was stolen).
				unsigned int start_pos = (push_write_pos + buf_size - prebuffer) % buf_size;
				FMOD_Channel_SetPosition(channel, start_pos, FMOD_TIMEUNIT_PCMBYTES);
				push_prebuffering = false;
				FMOD_Channel_SetVolumeRamp(channel, 1);
				FMOD_Channel_SetPaused(channel, false);
			}
		}
		return true;
	}

	bool play(bool reset_loop_state) {
		if (!fmod_sound || !g_system) return false;

		// A channel that ended on its own is only noticed when something asks,
		// and nothing has to ask. Checking here means a sound played again after
		// finishing gets a fresh HRTF DSP rather than the stale one left over
		// from its previous run.
		if (channel) {
			FMOD_BOOL still = 0;
			FMOD_RESULT pr = FMOD_Channel_IsPlaying(channel, &still);
			if (pr == FMOD_ERR_INVALID_HANDLE || pr == FMOD_ERR_CHANNEL_STOLEN || (pr == FMOD_OK && !still && !paused))
				channel_gone();
		}

		// A paused push stream still holds its channel, so it really is unpaused.
		if (paused && channel && push_mode) {
			FMOD_Channel_SetPaused(channel, false);
			paused = false;
			return true;
		}
		// Resuming an ordinary sound: pause() ramped the old channel away, so a
		// new one is started below and seeked back to where it stopped.
		bool resuming = paused;
		float resume_at = paused_position_ms;
		paused = false;

		// Take the DSPs back off whatever was ramping out before reattaching them
		// here. Normally that channel is already gone and FMOD returns an
		// invalid-handle error, which is fine; the call matters only for a
		// re-trigger that arrives inside the few milliseconds of the ramp.
		if (fading_channel) {
			if (hrtf_dsp) FMOD_Channel_RemoveDSP(fading_channel, hrtf_dsp);
			fading_channel = nullptr;
		}

		// Anything still playing has to be let go of before another channel is
		// started on the same sound.
		//
		// PlaySound writes its new handle over `channel`, so a sound re-triggered
		// while it was still running simply lost track of the old one: that
		// channel kept playing to the end, and the HRTF DSP attached to it was
		// never removed and never released - one leaked per trigger. Measured on
		// 20 triggers 45 ms apart, the overlap took the peak from 0.29 to 0.61,
		// twice the level of a single shot, which is the "bang" of rapid fire.
		//
		// Ramped down rather than cut, so re-triggering does not click, and the
		// tail of the outgoing shot overlaps the start of the new one by the few
		// milliseconds of the ramp - which is what a real repeated sound does.
		if (channel) release_channel_faded();

		if (reset_loop_state && !looping)
			FMOD_Sound_SetMode(fmod_sound, FMOD_LOOP_OFF);

		FMOD_CHANNELGROUP* target = channel_target();

		// Start paused so we can attach DSP before audio flows
		FMOD_RESULT result = FMOD_System_PlaySound(g_system, fmod_sound, target, true, &channel);
		if (result != FMOD_OK) { channel = nullptr; return false; }

		// A fresh channel starts at full volume and FMOD ramps volume changes.
		// Without disabling the ramp for the initial SetVolume, a distant (quiet)
		// sound audibly blasts at full level for the first ramp period before
		// settling. Snap the first volume, then restore ramping for smooth
		// per-tick updates.
		FMOD_Channel_SetVolumeRamp(channel, 0);

		// Force 2D: FMOD defaults to 3D when sound created without FMOD_2D flag.
		// set_position() will switch to 3D later for spatial sounds.
		{
			FMOD_MODE cur_mode;
			FMOD_Channel_GetMode(channel, &cur_mode);
			cur_mode = (cur_mode & ~(FMOD_3D | FMOD_3D_WORLDRELATIVE | FMOD_3D_HEADRELATIVE | FMOD_3D_CUSTOMROLLOFF)) | FMOD_2D;
			FMOD_Channel_SetMode(channel, cur_mode);
		}

		// HRTF: attach DSP, keep channel 2D (HRTF DSP handles spatialization)
		// Non-HRTF: channel stays 2D here; set_position switches to 3D on first call
		// Direct sounds (UI, preview) that never call set_position stay plain 2D
		if (use_hrtf || positioned) {
			attach_hrtf();
			// attach_hrtf only does this for a DSP it has just created; a sound
			// played again through the DSP it already had needs it too, or it
			// starts with the tail of its own previous run.
			hrtf_direction->want_reset.store(true, std::memory_order_relaxed);
		}

		// Re-attach any existing effects to the new channel
		// Effects are NOT re-attached here: they live on fx_group and were never
		// taken off it. See the note on fx_group.

		// Flush any pre-set 3D position now that channel exists
		apply_position(lst_x, lst_y, lst_z, snd_x, snd_y, snd_z, rotation, pan_step, volume_step);

		// Still paused at this point, so the seek lands before a sample is heard.
		if (resuming && resume_at > 0.0f)
			FMOD_Channel_SetPosition(channel, (unsigned int)resume_at, FMOD_TIMEUNIT_MS);

		// Initial volume is in place — turn ramping back on and unpause.
		FMOD_Channel_SetVolumeRamp(channel, 1);
		fade_in_clock = fade_in_channel(channel);
		FMOD_Channel_SetPaused(channel, false);
		paused = false;
		return true;
	}

	bool play_looped() {
		if (!fmod_sound) return false;
		looping = true;
		FMOD_Sound_SetMode(fmod_sound, FMOD_LOOP_NORMAL);
		FMOD_Sound_SetLoopCount(fmod_sound, -1);
		return play(false);
	}

	bool play_wait() {
		if (!play(true)) return false;
		while (is_playing()) {
			nvgt_wait(5);
			if (g_system) FMOD_System_Update(g_system);
		}
		return true;
	}

	bool pause() {
		if (!channel) return false;
		// A push stream has to keep its channel: its read cursor is managed
		// against a circular buffer that push_memory() keeps writing into, and
		// restarting the channel would lose that relationship.
		if (push_mode) {
			FMOD_Channel_SetPaused(channel, true);
			paused = true;
			return true;
		}
		// Everything else is ramped down and the channel let go, with the
		// position remembered so play() can pick it up again.
		//
		// SetPaused stops a channel between one sample and the next, and unless
		// the waveform happens to be at zero just then, that step is a click.
		// Measured over ten pause/resume cycles on a steady tone, every single
		// one left a step of 18 to 43 percent of full scale in the output, going
		// down AND coming back up - twenty clicks from ten pauses. There is no
		// way to schedule a pause on the mixer clock, so the only way to ramp it
		// is to treat pause as "fade out and remember where we were".
		unsigned int pos_ms = 0;
		FMOD_Channel_GetPosition(channel, &pos_ms, FMOD_TIMEUNIT_MS);
		paused_position_ms = (float)pos_ms;
		release_channel_faded();
		paused = true;
		return true;
	}

	bool stop() {
		if (!channel && !push_mode && !paused) return false;
		release_channel_faded();
		paused = false; looping = false;
		// A stopped sound is not sliding. Without this the flags survive the stop
		// and, with no channel left, update_slides() can never clear them.
		vol_slide.active.store(false);
		pitch_slide.active.store(false);
		pan_slide.active.store(false);
		// A push-stream must restart from a clean buffer, otherwise the next burst
		// begins with the read/write cursors at a stale, arbitrary offset.
		if (push_mode) reset_push_stream();
		return true;
	}

	bool seek(float position_ms) {
		if (!channel) return false;
		return FMOD_Channel_SetPosition(channel, (unsigned int)position_ms, FMOD_TIMEUNIT_MS) == FMOD_OK;
	}

	bool is_active() { return fmod_sound != nullptr; }

	bool is_playing() {
		if (!channel) return false;
		FMOD_BOOL playing = false;
		FMOD_RESULT result = FMOD_Channel_IsPlaying(channel, &playing);
		if (result == FMOD_ERR_INVALID_HANDLE || result == FMOD_ERR_CHANNEL_STOLEN) {
			channel_gone();
			return false;
		}
		if (channel) update_slides();
		return playing && !paused;
	}

	// True while paused, whether or not a channel is still held: pause() gives the
	// channel up for everything except a push stream.
	bool is_paused() { return paused; }

	float get_length_ms() {
		if (!fmod_sound) return 0.0f;
		unsigned int len = 0;
		FMOD_Sound_GetLength(fmod_sound, &len, FMOD_TIMEUNIT_MS);
		return (float)len;
	}

	float get_position_ms() {
		if (!channel) return 0.0f;
		unsigned int pos = 0;
		if (FMOD_Channel_GetPosition(channel, &pos, FMOD_TIMEUNIT_MS) != FMOD_OK) return 0.0f;
		return (float)pos;
	}

	// volume: -100 = silent, 0 = full (legacy dB scale)
	float get_volume() {
		if (vol_slide.is_active()) return vol_slide.update();
		return base_volume_db;
	}

	void set_volume(float v) {
		vol_slide.active.store(false);
		if (v < -100.0f) v = -100.0f;
		if (v > 0.0f) v = 0.0f;
		base_volume_db = v;
		push_channel_volume();
	}

	bool slide_volume(float target_vol, unsigned int time_ms) {
		if (!channel) return false;
		if (target_vol < -100.0f) target_vol = -100.0f;
		if (target_vol > 0.0f) target_vol = 0.0f;
		vol_slide.begin(base_volume_db, target_vol, time_ms);
		return true;
	}

	float get_pitch() {
		if (pitch_slide.is_active()) return pitch_slide.update();
		if (!channel) return 100.0f;
		float p = 1.0f;
		FMOD_Channel_GetPitch(channel, &p);
		return p * 100.0f;
	}

	void set_pitch(float pitch_pct) {
		pitch_slide.active.store(false);
		if (!channel) return;
		if (pitch_pct <= 0.0f) pitch_pct = 100.0f;
		float p = pitch_pct / 100.0f;
		FMOD_Channel_SetPitch(channel, p);
	}

	bool slide_pitch(float target_pct, unsigned int time_ms) {
		if (!channel) return false;
		pitch_slide.begin(get_pitch(), target_pct, time_ms);
		return true;
	}

	float get_pan() {
		if (pan_slide.is_active()) return pan_slide.update();
		return current_pan;
	}

	void set_pan(float pan) {
		pan_slide.active.store(false);
		if (pan < -100.0f) pan = -100.0f;
		if (pan > 100.0f) pan = 100.0f;
		// Remembered even when there is no channel yet, so a pan set before
		// play() still reads back and still anchors the next slide.
		current_pan = pan;
		if (!channel) return;
		float p = pan / 100.0f;
		if (p < -1.0f) p = -1.0f; if (p > 1.0f) p = 1.0f;
		FMOD_Channel_SetPan(channel, p);
	}

	bool slide_pan(float target_pan, unsigned int time_ms) {
		if (!channel) return false;
		pan_slide.begin(get_pan(), target_pan, time_ms);
		return true;
	}

	void set_hrtf(bool enable) {
		if (use_hrtf == enable) return;
		use_hrtf = enable;
		if (!channel) return;
		if (hrtf_dsp) {
			// The DSP serves both paths, so switching only changes which one it
			// runs. Rebuilding it would drop a block of audio and restart the
			// direction easing from nothing.
			hrtf_direction->pan_only.store(!use_hrtf, std::memory_order_relaxed);
			hrtf_direction->want_reset.store(true, std::memory_order_relaxed);
			update_hrtf_direction();
			// A sound that is not positioned has no use for the DSP once the
			// binaural effect is switched off.
			if (!use_hrtf && !positioned) detach_hrtf();
		} else if (use_hrtf || positioned) {
			attach_hrtf();
			update_hrtf_direction();
		}
	}

	void set_length(float len_ms) {
		if (!channel || !g_system) return;
		if (len_ms <= 0.0f) {
			// Remove the scheduled stop, keeping the start time: see set_stop_clock.
			unsigned long long start = 0, end = 0;
			FMOD_BOOL stopchannels = 0;
			FMOD_Channel_GetDelay(channel, &start, &end, &stopchannels);
			FMOD_Channel_SetDelay(channel, start, 0, false);
			return;
		}
		int rate = 0;
		FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
		if (rate <= 0) return;
		unsigned long long dspclock = 0;
		FMOD_Channel_GetDSPClock(channel, nullptr, &dspclock);
		unsigned long long stop_clock = dspclock + (unsigned long long)((double)rate * (double)len_ms / 1000.0);
		set_stop_clock(channel, stop_clock);
	}

	int set_fx(const std::string& fx, int idx) {
		// Effects go on the group, which outlives the channels; see fx_group.
		FMOD_CHANNELGROUP* target = ensure_fx_group();
		if (!target) return -1;
		return fx_set_impl(effects, target, fx_channelgroup_add_dsp, fx_channelgroup_remove_dsp, fx, idx);
	}

	bool set_mixer(king_mixer* m) {
		output_mixer = m;
		if (fx_group) {
			// The group moves under the new mixer; the channel stays where it is,
			// under the group.
			route_fx_group();
		} else if (channel && m && m->group) {
			FMOD_Channel_SetChannelGroup(channel, m->group);
		}
		return true;
	}

	bool set_position(float listener_x, float listener_y, float listener_z,
	                  float sound_x, float sound_y, float sound_z,
	                  float rot, float p_step, float v_step) {
		// Mark as explicitly positioned (enables 3D mode switch)
		positioned = true;
		return apply_position(listener_x, listener_y, listener_z,
		                      sound_x, sound_y, sound_z, rot, p_step, v_step);
	}

private:
	bool apply_position(float listener_x, float listener_y, float listener_z,
	                    float sound_x, float sound_y, float sound_z,
	                    float rot, float p_step, float v_step) {
		lst_x = listener_x; lst_y = listener_y; lst_z = listener_z;
		snd_x = sound_x; snd_y = sound_y; snd_z = sound_z;
		rotation = rot; pan_step = p_step; volume_step = v_step;

		if (!g_system) return false;

		// Environment occlusion: raycast + lowpass filter (no volume change)
		env_apply_occlusion((void*)this, channel,
			listener_x, listener_y, listener_z,
			sound_x, sound_y, sound_z);

		if (channel) {
			// Distance attenuation (shared by HRTF and non-HRTF paths)
			float dx = snd_x - lst_x;
			float dy = snd_y - lst_y;
			float dz = snd_z - lst_z;
			float dist = sqrtf(dx*dx + dy*dy + dz*dz);
			/*
			MESAFE KUANTALAMASI -- legacy'nin yaptigi, king'in yapmadigi sey.

			legacy (sound.cpp:219):
			    volume = 1.0 - floorf(sqrt(x*x+y*y+z*z)) / (125.0/volume_step)
			floorf yuzunden kazanc ancak TAM BIR BIRIM mesafe gecilince degisir,
			yani yururken saniyede birkac kez. King'de ise dist HAM float ve
			HER KARE degisiyor: havuzun konum yumusatmasi (sound_pool.nvgt:221,
			sm_sx += (sound_x-sm_sx)*0.35) kaynagi gecikmeli surukluyor ve
			dinleyici DONERKEN havuzun onbellek kapisi her kare aciliyor, yani
			set_position atlanmiyor. Sonuc: kazanc kare hizinda (~60 Hz)
			salinan bir deger -- tam puruzluluk bandinin (15-80 Hz) icinde.

			Bu, bu projede daha once de suphelenilmis bir fark
			(sound_pool.nvgt:212 notu: "legacy'de de olmamasinin sebebi
			muhtemelen kuantalama"). Anahtar oldugu icin kulakla sinanabiliyor:
			citirti kapaninca giderse sebep budur.

			VARSAYILAN KAPALI: acmak mesafe duyusunu KABALASTIRIR (kazanc birim
			birim ziplar) ve bu oyun tamamen kulakla oynaniyor, yani ses
			kalitesiyle mesafe cozunurlugu arasinda gercek bir takas var.
			Karari olcum degil kullanici verecek.
			*/
			if (g_distance_quantize) dist = floorf(dist);
			float dist_amp = 0.0f;
			if (g_realistic_distance) {
				float ref = (volume_step > 0.0f) ? (15.0f / volume_step) : 15.0f;
				dist_amp = ref / (ref + dist);
			} else {
				float max_dist = (volume_step > 0.0f) ? (125.0f / volume_step) : 125.0f;
				float volume = 1.0f - dist / max_dist;
				if (volume < 0.0f) volume = 0.0f;
				if (volume > 1.0f) volume = 1.0f;
				if (volume > 0.0f)
					dist_amp = powf(10.0f, (volume * 100.0f - 100.0f) / 20.0f);
			}
			// DENENDI VE GERI ALINDI (2026-08-25): ses seviyesini fade point'lerle
			// ~20 ms boyunca kaydirmak. Sentetik olcumde zarf dalgalanmasinin
			// yuksek harmonikleri dusmustu (60 Hz -19.6 dB), ama oyunda CIZIRTI
			// ARTTI ve kapanista "pat" sesi cikti. Iki nedeni var ve ikisi de
			// yapisal:
			//   1) Her konum guncellemesinde RemoveFadePoints(su an -> ileri)
			//      cagirmak, stop()'un planladigi KAPANIS rampasini da siliyor.
			//      Ses tam seviyesine geri donup SetDelay ile aniden kesiliyor:
			//      duyulan "pat" tam olarak bu.
			//   2) Kaydirma bitmeden yeni guncelleme gelince referans olarak
			//      last_amp kullaniliyor, ama kanalin O ANKI degeri rampanin
			//      ortasinda bir yerde. Yani her guncelleme yeni bir sicrama
			//      ekliyor -- cizirtiyi azaltmak yerine cogaltiyor.
			// Duzgun cozumu, kanalin anlik carpanini bilmeyi ya da seviyeyi blok
			// basina yurutmeyi gerektirir; fade point'lerle yapilamaz.
			last_dist_amp = dist_amp;
			if (hrtf_direction) hrtf_direction->dist_amp.store(dist_amp, std::memory_order_relaxed);
			push_channel_volume();

			// One path for everything positioned: the DSP does the work and the
			// channel stays 2D.
			//
			// This used to fork - HRTF through the DSP, everything else handed to
			// FMOD's own 3D panner - and the two behaved differently for a reason
			// that had nothing to do with binaural rendering. The DSP eases the
			// direction once per mixer block, whatever the game does; the FMOD
			// panner gets whatever arrives and has one block to ramp to it. With
			// the player's coordinates being integers, what arrives is a whole
			// unit at a time, once per footstep. Measured walking past a source
			// two units away, driven by the game's own sound_pool, the largest
			// left/right jump in any 5 ms was 0.149 without the DSP and 0.089
			// with it: the same walk, and the fork was the only difference.
			if (positioned && !hrtf_dsp) attach_hrtf();
			if (hrtf_dsp) update_hrtf_direction();
			// If not positioned and not HRTF: channel stays 2D (UI/preview sounds)
		}

		return true;
	}
public:

	// Each query advances the slides first. slide_state only clears its flag
	// inside update(), so without this a script that polls volume_sliding and
	// never reads volume -- the obvious way to wait for a fade -- would wait
	// forever, and the slide's final value would never be committed either.
	bool is_sliding() { update_slides(); return vol_slide.is_active() || pitch_slide.is_active() || pan_slide.is_active(); }
	bool is_pan_sliding() { update_slides(); return pan_slide.is_active(); }
	bool is_pitch_sliding() { update_slides(); return pitch_slide.is_active(); }
	bool is_volume_sliding() { update_slides(); return vol_slide.is_active(); }
	double pitch_lower_limit() { return 1.0; }
};
