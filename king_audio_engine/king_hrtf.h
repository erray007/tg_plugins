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
	/*
	MESAFE KAZANCI -- oyun ipligi yazar, DSP ornek ornek yurutur.

	Eskiden bu kazanc FMOD_Channel_SetVolume ile kanala yaziliyordu
	(king_sound.h push_channel_volume). Sorun kazancin kendisi degil, NE ZAMAN
	degistigi: oyun her set_position cagrisinda yeni bir hedef yaziyor ve
	kanalin fader'i onu BIR MIKS BLOGU boyunca rampaliyor, yani kazanc blok
	cozunurlugunde (10.7 ms, ~93 Hz) kirilan parcali-dogrusal bir zarf
	oluyor.

	Bunun neden duyuldugu olculdu: havuz bir adimda ~636 kez tikliyor ama
	motora adim basina bir cagri ulasiyor (asagidaki pan_only notu); ARDINDAN
	havuzun konum yumusatmasi (sound_pool.nvgt, sm_sx += (sound_x-sm_sx)*0.35)
	~10 kare boyunca yakinsiyor ve onbellek kapisi o kareler boyunca acik
	kaliyor. Yani her adimda 60 Hz'de ~10 basamakli bir merdiven. 15-80 Hz
	puruzluluk bandinin tam ortasi ve zincirdeki EN BUYUK kazanc bu.

	legacy'de ayni havuz kullaniliyor ama iki sey farkli:
	  * sound.cpp:219 kazanci floorf(mesafe) ile kuantalıyor, yani 10 basamak
	    1-2'ye dusuyor
	  * sound_environment kuruluyken (tg'de HER ZAMAN) kazanci hic kendisi
	    uygulamiyor; iplDirectEffect uyguluyor ve o kazancini efektin ICINDE
	    ornek ornek interpolе ediyor
	Yani legacy'de merdiven ya cok seyrek ya hic yok.

	Cozum kuantalamak DEGIL -- o mesafe duyusunu kabalastirir. Kazanc DSP'nin
	icine alindi ve blok boyunca ornek ornek rampalaniyor: hedef ne sikliste
	degisirse degissin cikan zarf SUREKLI. Valve'in entegrasyonundaki
	applyVolumeRamp ile ayni sey.
	*/
	std::atomic<float> dist_amp{1.0f};
	/*
	STEAM AUDIO KAYNAGI (devretme yolu, king_phonon_scene.h). Oyun ipligi
	kurar ve buraya yazar; DSP onu iplSourceGetOutputs ile OKUR.

	NEDEN DSP ICINDE OKUNUYOR: boluşum legacy ile ayni (sound.cpp:228).
	Simulasyon adimi (iplSourceSetInputs + iplSimulatorRunDirect) oyun
	ipliginde kosar, cikti okumasi ses ipliginde. Araya kendi anlik
	goruntumuzu koymak bir katman daha parametre demek olurdu ve bu dosyanin
	butun gerekcesi o katmanlardan kurtulmak.

	Ham pointer, cunku IPLSource'un omru sesin omrune bagli ve release
	king_sound tarafinda yapiliyor; DSP onu yalniz okuyor.
	*/
	std::atomic<void*> ipl_source{nullptr};
	/* Bu sesin ad tablosundaki kimligi (king_common.h). DSP ipligi yalnizca
	bu INT i okuyup tepe rekoru kirildiginda saklar; string e hic dokunmaz. */
	std::atomic<int> snd_id{-1};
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
	/*
	=========================================================================
	VALVE DISIPLINI: KESINTISIZ, TAM KARE  (2026-10-05)
	=========================================================================

	Steam Audio'nun kendi FMOD entegrasyonu (steamaudio_fmod,
	spatialize_effect.cpp) efektleri HER ZAMAN tam frame_size ornekle ve
	KESINTISIZ suruyor. Bizim eski yolumuz iki yerde bunu bozuyordu ve
	ikisi de olculen arizalara ciktı:

	1) KISMI KARE: dongu `frames = min(length - done, frame_size)` ile
	   son parcayi KISA veriyordu. Kodun kendi yorumu bunu uyariyor:
	   "its interpolation state advances one frame per call, so a part frame
	   leaves it out of step with everything that follows".

	2) UYKU: kuru hizli yol ve pan yolu return ettikleri icin
	   iplBinauralEffectApply HIC CAGRILMIYORDU. Su altinda oyuncu underwater
	   src kutusunun icinde kaldigi sure boyunca (dakikalarca) efekt binlerce
	   cagri atliyor, sonra yuzeye cikinca yeniden sürülüyordu. Olculen sonuc:
	   giris 0.219 -> cikis 15.864 (72 kat), hep hareketli seslerde, ve
	   kullanicinin tarifi birebir: "su yuzune cikip yaklastigimda surekli
	   uyari verdi ve cizirtilar asiri oldu". Uykudan donuste sifirlama
	   denendi, ISE YARAMADI (iraksama hemen tekrar etti).

	COZUM: giris halka tamponunda biriktiriliyor; tam frame_size doldukca
	zincir (direct -> binaural) KOSULSUZ kosuyor ve cikti halka tamponuna
	yaziliyor; cikis tamponundan `length` ornek bosaltiliyor. Boylece:
	  * efekte her zaman TAM kare gidiyor
	  * efekt blend/bypass durumundan BAGIMSIZ olarak her kare cagriliyor,
	    yani asla uykuya girmiyor
	  * kuru/binaural karisimi ciktida ornek ornek rampalanarak yapiliyor
	Bedeli frame_size kadar gecikme (48 kHz'de 10.7 ms) -- Valve'in
	entegrasyonunda da ayni bedel var.
	*/
	float in_ring[2048 * 2];      // giris birikimi (kare x 2 kanal)
	float out_ring[2048 * 2];     // islenmis cikti
	float dry_ring[2048 * 2];     // AYNI gecikmeyle geciktirilmis KURU sinyal
	int ring_in_adet;             // in_ring'de bekleyen kare
	int ring_out_bas, ring_out_adet;
	bool valve_hazir;
	/* Mesafe kazancinin SON ornekteki degeri. Blok basinda hedefe dogru
	rampalanmaya buradan devam ediliyor, yani bloklar arasinda da sureklilik var. */
	float dist_w;
	bool dist_w_valid;             // tamponlar frame_size'a gore kuruldu mu
	/*
	MONO PAN ARTIK MOTORA DEVREDILDI (2026-10-05). Steam Audio'nun kendi panlama
	efekti; girdisi TEK KANAL olmak zorunda (phonon.h: "Must be 1-channel"), o
	yuzden yalniz mono kaynaklarda kullaniliyor. Kazanclari kendi icinde
	interpole ediyor, yani blok sinirinda basamak URETMIYOR.
	*/
	/*
	STEAM AUDIO DIRECT EFEKTI (devretme yolu). Mesafe sonumlemesi, hava emilimi,
	okluzyon ve transmission -- dordu de king_environment.h icinde ELLE yaziliydi
	ve her biri blok basina ziplayabilen bir parametreydi. Burasi onlari Steam
	Audio'ya devreden yer.
	
	KANAL SAYISI KAYNAGIN KENDISI: legacy bu efekti mono tamponla suruyor
	(sound.cpp mono_inbuffer) ama bu oyunun stereo dosyalari gercek stereo
	kayitlar ve mono'ya toplamak OLCULDU: yone gore degisen %53 kayip
	(gerekce asagida, binaural cagrisinin ustundeki notta). numChannels kaynagin
	kanal sayisi olarak kuruluyor, yani downmix hic olmuyor.
	*/
	IPLDirectEffect direct_effect;
	int direct_channels;
	IPLAudioBuffer dir_out_l;
	IPLAudioBuffer dir_out_st;
	IPLPanningEffect pan_effect;
	/*
	STEREO PAN icin SON KAZANC. Stereo devredilemiyor: iplPanningEffect mono
	istiyor ve stereo'yu mono'ya indirmek asagida gerekcesi yazili olan DENGE
	karanini bozar (her stereo ortam sesinden 3 dB alir). O yuzden stereo yolu
	bizde kaliyor ama kazanc artik blok BOYUNCA rampalaniyor -- Steam Audio'nun
	resmi FMOD entegrasyonundaki applyVolumeRamp deseninin aynisi
	(steamaudio_fmod_src/spatialize_effect.cpp:1215).

	OLCULDU (2026-10-05, tests/zz_citirti_olcum.nvgt + citirti_analiz.py):
	rampa yokken saf ton kaydinda sureksizlikler TAM 512 ORNEKTE kumeleniyordu
	(4.5 sn'de 103-106 olay, 44-47'si 512 adimli; tepe artik 0.231, gurultu
	tabani 0.000017). 512 = mikserin blok boyu, yani sebep sinyal degil BLOK
	SINIRIYDI.
	*/
	float last_gl, last_gr;
	bool last_g_valid;
	// Yonun blok basina yumusatilmis hali (asagidaki nota bak).
	float sm_x, sm_y, sm_z;
	bool sm_valid;
	/*
	BYPASS AGIRLIGI: 1 = kuru passthrough, 0 = binaural. Esikli SERT bypass
	yerine bu agirlik blok boyunca ORNEK ORNEK rampalaniyor.

	NEDEN (2026-10-05, OLCULDU): asagidaki bypass bir ESIK ustundeydi
	(spatial_blend < 0.01) ve spatial_blend'in kendisi GECIKMELI bir deger
	(king_sound.h:514 hrtf_blend_smooth += (target-smooth)*0.3, ve bu adim
	set_position cagrisi basina ilerliyor). Gecikmeli bir degere esik koymak
	onu esigin ETRAFINDA SALINDIRIR, ve bypass ile binaural AYNI SINYAL DEGIL
	(binaural tarafi HRIR kadar gecikmeli ve artci yanitli). Iki sinyal
	arasinda blok sinirinda atlamak sert bir sureksizlik uretiyordu.

	OLCUM (client/tools/zz_ikiz_king.nvgt, dinleyici su alti src kutusunun
	ICINDE -- yani mesafe ~0, esigin tam ustunde -- dikey hareket + kare
	basina yon degisimi, blok hizali basamak sayisi):
	    king_hrtf_blend_distance=3 (varsayilan)   29 / 27   <- esik bolgesi
	    =0   (blend kalici 1, hep binaural)        3 /  2
	    =400 (blend kalici ~0, hep bypass)         1 /  2
	Iki ucta da cokuyor, ortada 30 kat: suclu esik GECISININ kendisi.
	Ayrica HRTF kapaliyken (pan yolu, zaten ornek ornek rampali) 1 / 2 cikti
	ve king_hrtf_direction_ease'in HICBIR etkisi olmadi (0.35/0.05/0 -> 33/33/28),
	yani sebep yon yumusatmasi DEGILDI.

	Kullanicinin gercek oyun kaydindaki imza da ayni: sureksizlikler FMOD'un
	512 ornekli blok sinirlarina tam oturuyor (98304=192*512, 124928=244*512,
	147968=289*512, ...).

	legacy_sound AYNI ISI yapiyor ama ne gecikme ne esik var: blend konumun
	ANLIK fonksiyonu ve bypass kosulu TAM (0,0,0) (legacy sound.cpp:197,238).
	Kullanici legacy'de hic citirti olmadigini bildiriyor -- bu fark tam da o.
	*/
	float bypass_w;
	bool bypass_w_valid;
	/*
	!!! BINAURAL EFEKT UYKUDA MIYDI? !!! (2026-10-05, kullanicinin tarifi
	mekanizmayi verdi: "su yuzune cikip yaklastigimda surekli uyari verdi ve
	cizirtilar asiri oldu")

	Su altinda oyuncu underwater src kutusunun ICINDE (z -100..-1). Havuz
	kaynagi dinleyiciye TAM oturtuyor, yani mesafe 0, yani spatial_blend ~0,
	yani DSP KURU HIZLI YOLA dusuyor. O yol return ediyor ve
	iplBinauralEffectApply HIC CAGRILMIYOR -- su altinda kaldigin sure boyunca,
	dakikalarca.

	Sonra yuzeye cikinca mesafe sifirdan cikiyor, blend yukseliyor ve efekt
	UZUN BIR ARADAN SONRA yeniden cagriliyor. Steam Audio'nun binaural efekti
	overlap-add yapiyor ve kodun kendi yorumunun dedigi gibi "interpolation
	state advances one frame per call" -- yani surekli cagrilmayi varsayiyor.
	Binlerce cagri atlanmis bir efekti yeniden surmek tam olarak ic durum
	bozulmasi demek, ve olculen sey de bu: giris 0.219, cikis 15.864 (72 kat).

	Bu bayrak efektin cagrilmadigi her blokta kalkiyor; yeniden cagrilmadan
	ONCE efekt sifirlanip bayrak indiriliyor. Boylece uykudan her donus temiz
	bir durumla basliyor.
	*/
	bool effect_idle;
	/*
	!!! BU SESIN BINAURAL EFEKTI BOZUK -- PAN YOLUNA DUS !!! (2026-10-05)

	Iraksama korumasi (asagida) efekti sifirlayip o blogu kuru verince ariza
	BITMEDI: kullanici "yine ayni, iraksama yakalandi dedi" bildirdi. Yani
	iplBinauralEffectReset bozulan seyi temizlemiyor ve efekt bir sonraki
	blokta yine iraksiyor. Sonuc, tek bir 72 katlik patlama yerine arka arkaya
	onlarca kuru blok -- duyulan sey ayni.

	O yuzden efekti kurtarmaya calismiyoruz: bir kez iraksayan ses, OMRUNUN
	KALANINDA pan yoluna dusuyor. Pan yolu yonu koruyor (ayni yumusatilmis
	yon vektorunu kullaniyor ve kazanci ornek ornek rampaliyor), yalnizca HRTF
	suzgeci yok. Takas acik: o ses icin kafa-ici goruntu yerine stereo balans.
	Alternatifi surekli citirti.

	Sesler kisa omurlu (ayi sesleri tek atimli, saniyeler icinde yenileniyor)
	ve her yeni ses TAZE bir effect_l ile dogdugu icin bu kalici bir kayip
	degil: yalnizca bozulan ornek etkileniyor.
	*/
	bool binaural_bozuk;
	/* Valve yolunda iraksama ust uste kac kez yakalandi. Tek olay kurtarilir
	(o kare kuru calar); ust uste 8 olay "sifirlama ise yaramiyor" demek ve ses
	kalici olarak pan yoluna dusuyor. Boylece Valve disiplini once SANS buluyor,
	ama kalici kuru ses asla sevk edilmiyor. */
	int iraksama_strike;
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
		/* Direct efektin ciktisi icin ayri tampon: efekt yerinde calismaz,
		girdiyi ve ciktiyi ayri tampon ister. Ikisi de burada ayriliyor cunku
		ses ipliginde ayirma yapmak kaydin ve miksin kendisini bozar. */
		iplAudioBufferAllocate(g_phonon_context, 1, inst->frame_size, &inst->dir_out_l);
		iplAudioBufferAllocate(g_phonon_context, 2, inst->frame_size, &inst->dir_out_st);
		/* Mono pan efekti: cikis duzeni STEREO, cunku bu motor stereo cikisa
		miksliyor. Girdisi in_buffer_l (1 kanal), cikisi out_buffer_l (2 kanal)
		-- ikisi de yukarida ayrilmis durumda, ek tampon gerekmiyor. */
		IPLPanningEffectSettings ps{};
		ps.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
		iplPanningEffectCreate(g_phonon_context, &g_phonon_audio_settings, &ps, &inst->pan_effect);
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
		if (inst->pan_effect) iplPanningEffectRelease(&inst->pan_effect);
		if (inst->in_buffer_l.data) iplAudioBufferFree(g_phonon_context, &inst->in_buffer_l);
		if (inst->in_buffer_st.data) iplAudioBufferFree(g_phonon_context, &inst->in_buffer_st);
		if (inst->out_buffer_l.data) iplAudioBufferFree(g_phonon_context, &inst->out_buffer_l);
		if (inst->direct_effect) iplDirectEffectRelease(&inst->direct_effect);
		if (inst->dir_out_l.data) iplAudioBufferFree(g_phonon_context, &inst->dir_out_l);
		if (inst->dir_out_st.data) iplAudioBufferFree(g_phonon_context, &inst->dir_out_st);
		delete inst;
	}
	return FMOD_OK;
}

/*
CIKIS TEPESI OLCUMU -- HER CIKIS YOLUNDA cagrilmali.

NEDEN AYRI FONKSIYON: olcum eskiden yalnizca binaural yolun sonunda vardi ve
KURU HIZLI YOL ile ARTCI (tail) YOLU return ettikleri icin hic olculmuyordu.
Sonucu olculdu ve yanilticiydi:
    kare=3612  OLAY_TEPESI=23.034  TEK_KAYNAK=0.15
Master 23 kat, ama "en gurultulu tek kaynak" 0.15 -- 47 msound'un toplami bile
7 eder. Fark, olculmeyen yollardan gecen seslerdi: durağan sesler (ayak sesi,
arayuz) dist=0 oldugu icin blend=0 ile kuru yola dusuyor ve olcum deligine
giriyordu. Yani "hicbir kaynak patlamiyor" sonucu, patlayanin GORULMEDIGI
anlamina geliyordu.
*/
static void hrtf_cikis_bitir(hrtf_dsp_instance* inst, float* outbuffer, unsigned int length,
	int outchannels, hrtf_shared_data* shared) {

	/*
	MESAFE KAZANCI -- ORNEK ORNEK. Gerekcesi hrtf_shared_data::dist_amp
	notunda. Burada oldugunun sebebi KAPSAM: bu fonksiyon zaten her cikis
	yolunda cagriliyor (yukaridaki nota bak, olcum deligi tam bunu atlayarak
	olusmustu). Kazanci da buraya koymak, kuru hizli yolun, pan yolunun,
	artci yolun ve binaural yolun AYNI kazanci almasini yapisal olarak
	garanti ediyor -- dort yere ayri ayri yazip birini atlamak degil.
	*/
	const float hedef = shared ? shared->dist_amp.load(std::memory_order_relaxed) : 1.0f;
	if (inst) {
		if (!inst->dist_w_valid) { inst->dist_w = hedef; inst->dist_w_valid = true; }
		if (inst->dist_w != hedef || hedef != 1.0f) {
			const float inv = (length > 0) ? (1.0f / (float)length) : 0.0f;
			const float dw = (hedef - inst->dist_w) * inv;
			float w = inst->dist_w;
			const int kn = (outchannels > 0 ? outchannels : 1);
			for (unsigned int i = 0; i < length; i++) {
				for (int c = 0; c < kn; c++) outbuffer[i * kn + c] *= w;
				w += dw;
			}
			inst->dist_w = hedef;
		}
	}

	float en = 0.0f;
	const unsigned int n = length * (unsigned int)(outchannels > 0 ? outchannels : 1);
	for (unsigned int i = 0; i < n; i++) {
		const float a = outbuffer[i] < 0.0f ? -outbuffer[i] : outbuffer[i];
		if (a > en) en = a;
	}
	if (en > g_hrtf_out_peak.load(std::memory_order_relaxed)) {
		g_hrtf_out_peak.store(en, std::memory_order_relaxed);
		g_peak_sound_id.store(shared ? shared->snd_id.load(std::memory_order_relaxed) : -1,
			std::memory_order_relaxed);
	}
}

/*
=============================================================================
VALVE DISIPLINIYLE ISLEME -- kesintisiz, tam kare, rampali karisim
=============================================================================

Gerekcesi hrtf_dsp_instance icindeki "VALVE DISIPLINI" notunda. Ozet: Steam
Audio'nun efektleri surekli cagrilmayi ve tam frame_size ornek almayi
varsayiyor; eski yol ikisini de bozuyordu ve olculen 72 katlik iraksamanin
sebebi buydu.

AKIS:
  1) gelen `length` kare in_ring'e EKLENIR
  2) in_ring'de tam frame_size birikince zincir KOSULSUZ kosar:
       (varsa) iplDirectEffectApply -> iplBinauralEffectApply
     cikti out_ring'e, AYNI karelerin kuru hali dry_ring'e yazilir
  3) out_ring/dry_ring'den `length` kare bosaltilir ve kuru/islenmis karisimi
     ORNEK ORNEK rampalanarak outbuffer'a yazilir
  4) henuz yeterli cikti yoksa (ilk frame_size kare) SESSIZLIK verilir --
     bu, sistemin kacinilmaz gecikmesi (48 kHz'de 10.7 ms), Valve'in
     entegrasyonunda da ayni

KURU SINYAL NEDEN GECIKTIRILIYOR: islenmis cikti frame_size gecikmeli geliyor.
Kuru sinyali gecikmesiz karistirmak iki farkli zamani ustuste bindirmek olurdu
ve karisim oraninin her degisimi bir tarak filtresi uretirdi. dry_ring ayni
gecikmeyi uyguluyor, yani iki taraf HIZALI.
*/
static void hrtf_valve_isle(hrtf_dsp_instance* inst, hrtf_shared_data* shared,
	const float* inbuffer, float* outbuffer, unsigned int length,
	int inchannels, int outchannels,
	float dir_x, float dir_y, float dir_z, float spatial_blend, float dry_hedef) {

	const int fs = inst->frame_size;
	const int kap = 2048;
	if (fs <= 0 || fs > kap) return;

	/* 1) GIRISI BIRIKTIR. in_ring lineer: bekleyen kareler basta duruyor. */
	for (unsigned int i = 0; i < length; i++) {
		if (inst->ring_in_adet >= kap) break;      /* tasma: yeni geleni at */
		const int w = inst->ring_in_adet * 2;
		const float l = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
		const float r = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : l;
		inst->in_ring[w + 0] = l;
		inst->in_ring[w + 1] = r;
		inst->ring_in_adet++;
	}

	/* 2) TAM KARELERI ISLE -- blend/bypass durumuna BAKMADAN. Efektin asla
	uykuya girmemesinin tek yolu bu. */
	IPLBinauralEffectParams bp{};
	bp.direction = IPLVector3{ dir_x, dir_y, dir_z };
	bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
	/* spatialBlend 1 sabit: kuru/islenmis karisimini BIZ yapiyoruz ve ornek
	ornek rampaliyoruz. Efekte degisken bir karisim orani vermek, blok basina
	sabit uygulanan bir parametre daha demek olurdu. */
	bp.spatialBlend = 1.0f;
	bp.hrtf = g_phonon_hrtf;

	while (inst->ring_in_adet >= fs) {
		/* Deinterleave: Steam Audio kanal basina ayri dizi istiyor. */
		for (int i = 0; i < fs; i++) {
			inst->in_buffer_st.data[0][i] = inst->in_ring[i * 2 + 0];
			inst->in_buffer_st.data[1][i] = inst->in_ring[i * 2 + 1];
		}
		inst->in_buffer_st.numSamples = fs;
		IPLAudioBuffer* in = &inst->in_buffer_st;

		/* DIRECT EFEKT (devretme yolu acikken): mesafe, hava emilimi,
		okluzyon, transmission -- hepsi Steam Audio'da. */
		if (g_phonon_propagation) {
			IPLSource src = (IPLSource)shared->ipl_source.load(std::memory_order_relaxed);
			if (src) {
				if (!inst->direct_effect || inst->direct_channels != 2) {
					if (inst->direct_effect) iplDirectEffectRelease(&inst->direct_effect);
					IPLDirectEffectSettings ds{};
					ds.numChannels = 2;
					if (iplDirectEffectCreate(g_phonon_context, &g_phonon_audio_settings, &ds, &inst->direct_effect) == IPL_STATUS_SUCCESS)
						inst->direct_channels = 2;
					else
						inst->direct_effect = nullptr;
				}
				if (inst->direct_effect) {
					IPLSimulationOutputs so{};
					iplSourceGetOutputs(src, IPL_SIMULATIONFLAGS_DIRECT, &so);
					IPLDirectEffectParams dp = so.direct;
					dp.flags = (IPLDirectEffectFlags)(IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION
						| IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION
						| IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION
						| IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION);
					inst->dir_out_st.numSamples = fs;
					iplDirectEffectApply(inst->direct_effect, &dp, in, &inst->dir_out_st);
					in = &inst->dir_out_st;
				}
			}
		}

		inst->out_buffer_l.numSamples = fs;
		inst->last_state = iplBinauralEffectApply(inst->effect_l, &bp, in, &inst->out_buffer_l);

		/* IRAKSAMA KORUMASI -- KARE BASINA. Eski yolda blok basina yapiliyordu
		ve Valve yoluna gecerken kaybolmamasi gerekiyor: olculen 72 katlik
		patlamayi tek kurtaran sey bu. Sinir giris tepesinin 4 kati (mutlak
		taban 1.5); gerekcesi iraksama notunda. */
		float g_tepe = 0.0f, c_tepe = 0.0f;
		for (int i = 0; i < fs; i++) {
			float a = in->data[0][i]; if (a < 0.0f) a = -a;
			if (a > g_tepe) g_tepe = a;
			if (in->numChannels >= 2) { a = in->data[1][i]; if (a < 0.0f) a = -a; if (a > g_tepe) g_tepe = a; }
			float l = inst->out_buffer_l.data[0][i]; if (l < 0.0f) l = -l;
			float r = inst->out_buffer_l.data[1][i]; if (r < 0.0f) r = -r;
			if (l > c_tepe) c_tepe = l;
			if (r > c_tepe) c_tepe = r;
		}
		float snr = g_tepe * 4.0f;
		if (snr < 1.5f) snr = 1.5f;
		const bool irak = !(c_tepe <= snr);   /* NaN de yakalanir: her karsilastirma false */
		if (irak) {
			/* Bu karenin ciktisi atilir; yerine KURU sinyal konur (asagidaki
			yazma dongusu dry_ring'i zaten yaziyor, burada islenmis tarafi da
			kuruya esitliyoruz). */
			for (int i = 0; i < fs; i++) {
				inst->out_buffer_l.data[0][i] = inst->in_ring[i * 2 + 0];
				inst->out_buffer_l.data[1][i] = inst->in_ring[i * 2 + 1];
			}
			if (inst->effect_l) iplBinauralEffectReset(inst->effect_l);
			inst->sm_valid = false;
			g_hrtf_iraksama.fetch_add(1, std::memory_order_relaxed);
			g_hrtf_iraksama_tepe.store(c_tepe, std::memory_order_relaxed);
			g_hrtf_iraksama_id.store(shared ? shared->snd_id.load(std::memory_order_relaxed) : -1,
				std::memory_order_relaxed);
			if (++inst->iraksama_strike >= 8) inst->binaural_bozuk = true;
		}
		else if (inst->iraksama_strike > 0) inst->iraksama_strike = 0;

		/* Ciktiyi ve AYNI karelerin kuru halini halka tamponlara yaz. */
		for (int i = 0; i < fs; i++) {
			const int w = ((inst->ring_out_bas + inst->ring_out_adet + i) % kap) * 2;
			inst->out_ring[w + 0] = inst->out_buffer_l.data[0][i];
			inst->out_ring[w + 1] = inst->out_buffer_l.data[1][i];
			inst->dry_ring[w + 0] = inst->in_ring[i * 2 + 0];
			inst->dry_ring[w + 1] = inst->in_ring[i * 2 + 1];
		}
		inst->ring_out_adet += fs;
		if (inst->ring_out_adet > kap) inst->ring_out_adet = kap;

		/* Islenen kareleri in_ring'den dusur. */
		const int kalan = inst->ring_in_adet - fs;
		if (kalan > 0) memmove(inst->in_ring, inst->in_ring + fs * 2, (size_t)kalan * 2 * sizeof(float));
		inst->ring_in_adet = kalan;
	}

	/* 3) CIKTIYI BOSALT ve kuru/islenmis karisimini ornek ornek rampala. */
	const float inv = (length > 0) ? (1.0f / (float)length) : 0.0f;
	const float w0 = inst->bypass_w;
	const float dw = (dry_hedef - w0) * inv;
	float ww = w0;
	for (unsigned int i = 0; i < length; i++) {
		float yl = 0.0f, yr = 0.0f, dl = 0.0f, dr = 0.0f;
		if (inst->ring_out_adet > 0) {
			const int rp = (inst->ring_out_bas % kap) * 2;
			yl = inst->out_ring[rp + 0];
			yr = inst->out_ring[rp + 1];
			dl = inst->dry_ring[rp + 0];
			dr = inst->dry_ring[rp + 1];
			inst->ring_out_bas = (inst->ring_out_bas + 1) % kap;
			inst->ring_out_adet--;
		}
		if (outchannels == 2) {
			outbuffer[i * 2 + 0] = yl + (dl - yl) * ww;
			outbuffer[i * 2 + 1] = yr + (dr - yr) * ww;
		} else {
			for (int c = 0; c < outchannels; c++)
				outbuffer[i * outchannels + c] = yl + (dl - yl) * ww;
		}
		ww += dw;
	}
	inst->bypass_w = dry_hedef;
	inst->bypass_w_valid = true;
	/* Efekt her kare kosuyor, yani uyku diye bir durum kalmadi. */
	inst->effect_idle = false;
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

	/* Teshis sayaclari (king_common.h'deki nota bak): frame_size ile geri
	cagrinin GERCEKTE aldigi length ayni mi? Ayni degilse her cagri bir part
	frame ve efekt gerisiyle uyumsuz kalir. Yalniz yazim, dallanma yok. */
	g_hrtf_dbg_frame.store((unsigned int)inst->frame_size, std::memory_order_relaxed);
	{
		unsigned int mn = g_hrtf_dbg_len_min.load(std::memory_order_relaxed);
		if (mn == 0 || length < mn) g_hrtf_dbg_len_min.store(length, std::memory_order_relaxed);
		if (length > g_hrtf_dbg_len_max.load(std::memory_order_relaxed)) g_hrtf_dbg_len_max.store(length, std::memory_order_relaxed);
	}

	float* inbuffer = inbufferarray->buffers[0];
	/* GIRIS TEPESI (king_common.h'deki nota bak): devasa deger buraya zaten
	boyle mi geliyor, yoksa burada mi doguyor? Son ayrim bu. */
	{
		float en = 0.0f;
		const int ic = inbufferarray->buffernumchannels[0];
		const unsigned int n = length * (unsigned int)(ic > 0 ? ic : 1);
		for (unsigned int i = 0; i < n; i++) {
			const float a2 = inbuffer[i] < 0.0f ? -inbuffer[i] : inbuffer[i];
			if (a2 > en) en = a2;
		}
		if (en > g_hrtf_in_peak.load(std::memory_order_relaxed))
			g_hrtf_in_peak.store(en, std::memory_order_relaxed);
	}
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
		/* Yeni bir ses dogru tarafa ANINDA oturmali. Gecersiz kilinmazsa
		onceki sesin birakti w degerinden capraz gecis baslar, yani sesin ilk
		blogu olmasi gereken yolda degil arada dogar. */
		inst->bypass_w_valid = false;
		/* Valve yolunun tamponlari da bosaltilir: yeni bir ses, onceki sesin
		birikmis giris/cikisini calmamali. Gecikme bir kez daha dolar (10.7 ms)
		ve bu dogru davranis -- alternatifi onceki sesin kuyrugunu duymak. */
		inst->ring_in_adet = 0;
		inst->iraksama_strike = 0;
		/* Yeni ses: kazanc rampasi onceki sesin kazancindan baslamasin. */
		inst->dist_w_valid = false;
		inst->ring_out_bas = 0;
		inst->ring_out_adet = 0;
		if (inst->effect_l) iplBinauralEffectReset(inst->effect_l);
	}

	/* Bozuk efekt de pan yoluna yonlendirilir (binaural_bozuk notuna bak). */
	bool pan_only = (shared && shared->pan_only.load(std::memory_order_relaxed)) || inst->binaural_bozuk;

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

	/*
	KURU/BINAURAL KARISIMI -- ESIK YOK, KARISIM BIZDE VE ORNEK ORNEK RAMPALI.

	ONCE esikli SERT bir dal vardi (spatial_blend < 0.01 -> kuru passthrough) ve
	kuru/binaural arasinda blok sinirinda atliyordu; capraz gecise cevirmek
	izole senaryoda 33 basamagi 5'e indirdi. AMA KALAN 5 de ayni sinifdandi:
	hepsi blok icinde TAM 132. ORNEKTE oturuyordu (k%512 = 132,132,132,396).
	132 ornek ~2.75 ms, yani Steam Audio'nun HRIR grup gecikmesi: kopma yine
	blok SINIRINDA doguyor, biz onu HRTF'in gecikmesi kadar sonra goruyoruz.

	OLCUMLE ELENENLER:
	  * part frame: frame_size=512 ve geri cagri length min=max=512 (teshis
	    sayaclari, king_common.h). Yani blok hep tam bir kare, parca kare YOK.
	  * yon degisimi: king_hrtf_direction_ease 0.35/0.05/0 -> 33/33/28, etkisiz.

	SPATIALBLEND SUCLU DEGIL -- DENENDI VE CURUTULDU: "degeri blok basina sabit
	Steam Audio'ya vermek" diye bir hipotez kurdum, ama legacy de AYNI SEYI
	yapiyor (sound.cpp:242, blend her blokta konumdan yeniden hesaplaniyor) ve
	legacy ayni senaryoda 0 basamak olcuyor. Hipotezi kullanici curuttu
	("legacy ve su oyundaki eklenti vermiyor mu"). Degisiklik yazilmadi.

	GERCEK FARK legacy ile: legacy HAVUZU konum yumusatmasi yapmiyor, yani
	dinleyici kutunun icindeyken kirpma kaynagi dinleyiciye TAM oturtuyor
	(x=y=z=0) ve legacy'nin bypass kosulu tam sifir oldugu icin her blokta ayni
	dalda kaliyor -- hic anahtarlama yok. King havuzu yumusattigi icin kaynak
	asla tam oturmuyor, hayalet bir kayma kaliyor. Ama bunu kapatmak (olculdu,
	ureten senaryoda: 3/2 ile 2/2) artik fark etmiyor; asagidaki capraz gecis
	zaten anahtarlamayi zararsiz kildi.

	HISTEREZIS: kuruya 0.01 ALTINDA girilir, kurudan 0.02 USTUNDE cikilir.
	Tek esik, degeri tam esikte duran bir kaynakta her karede yon degistirir;
	bant gecisi seyreltir. Asil duzeltme asagidaki capraz gecis.

	TAM KURU durumda binaural hic kosmuyor (eski hizli yol korunuyor).
	*/
	float bypass_tgt;
	if (pan_only) bypass_tgt = 0.0f;
	else if (inst->bypass_w >= 0.5f) bypass_tgt = (spatial_blend > 0.02f) ? 0.0f : 1.0f;
	else bypass_tgt = (spatial_blend < 0.01f) ? 1.0f : 0.0f;
	if (!inst->bypass_w_valid) { inst->bypass_w = bypass_tgt; inst->bypass_w_valid = true; }

	if (!pan_only && inst->bypass_w >= 1.0f && bypass_tgt >= 1.0f) {
		for (unsigned int i = 0; i < length; i++) {
			if (outchannels == 2) {
				outbuffer[i * 2 + 0] = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				outbuffer[i * 2 + 1] = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : outbuffer[i * 2 + 0];
			} else {
				for (int c = 0; c < outchannels; c++)
					outbuffer[i * outchannels + c] = (inchannels > 0) ? inbuffer[i * inchannels + (c % inchannels)] : 0.0f;
			}
		}
		/* Efekt BU BLOKTA cagrilmadi -- uyandiginda sifirlanmasi gerekecek.
		Gerekcesi hrtf_dsp_instance::effect_idle notunda: su altinda bu dal
		dakikalarca kosuyor ve efekt binlerce cagri atliyor. */
		inst->effect_idle = true;
		hrtf_cikis_bitir(inst, outbuffer, length, outchannels, shared);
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
		const float ease = g_hrtf_direction_ease; // ayarlanabilir; 0 = legacy gibi yumusatma YOK
		if (ease <= 0.0f) { inst->sm_x = tgt_x; inst->sm_y = tgt_y; inst->sm_z = tgt_z; }
else {
inst->sm_x += (tgt_x - inst->sm_x) * ease;
		inst->sm_y += (tgt_y - inst->sm_y) * ease;
		inst->sm_z += (tgt_z - inst->sm_z) * ease;
}
		float ex = tgt_x - inst->sm_x, ey = tgt_y - inst->sm_y, ez = tgt_z - inst->sm_z;
		if (ex * ex + ey * ey + ez * ez < 1.0e-6f) {
			inst->sm_x = tgt_x; inst->sm_y = tgt_y; inst->sm_z = tgt_z;
		}
	}
	float dir_x = inst->sm_x, dir_y = inst->sm_y, dir_z = inst->sm_z;
	{
		/*
		!!! SIFIRA YAKIN YON VEKTORU STEAM AUDIO'YA VERILEMEZ !!! (2026-10-05)

		Eskiden `if (len > 1e-6) normalize;` idi ve BASKA DAL YOKTU: len kucukse
		dir_* oldugu gibi, yani SIFIRA YAKIN bir vektor olarak
		iplBinauralEffectApply'a gidiyordu. Steam Audio BIRIM vektor bekliyor;
		sifir vektor tanimsiz ve ciktisi cop olabiliyor.

		NE ZAMAN SIFIRDAN GECER: yumusatilmis yon (sm_*) hedefe dogru
		surukleniyor ve hedef ISARET DEGISTIRDIGINDE -- kaynak soldan saga ya da
		onden arkaya gectiginde -- sm_* orijinin ICINDEN gecer. Bu tam olarak
		HAREKETLI bir kaynagin yaptigi sey: sunucu konumu int(x) olarak yolluyor,
		yon her guncellemede sertce donuyor ve taraf degistirmesi siradan.
		Durgun bir kaynak olu banda oturup hic gecmez -- kullanicinin "bunun
		hareketli sesler ile ilgili oldugundan adim gibi eminim" demesinin
		olcumdeki karsiligi bu.

		OLCULEN BELIRTI (kullanicinin oyun ici gozcusu, ses_uyari.txt):
		    HRTF_GIRIS=0.212   TEK_KAYNAK=3.819   -> 18 KAT (+25 dB)
		    HRTF_GIRIS=0.205   TEK_KAYNAK=1.504
		Giris sessiz ve normal, cikis patlamis: yani patlama HRTF yolunun
		ICINDE. Kulak kepcesi rezonansi en fazla +5 dB verir, 18 kat vermez.
		(Sentetik ikizde 21 ziplayan ayiyla kaynak basina yalniz 1.9 kat cikti,
		yani normal yolda boyle bir kazanc YOK.)

		COZUM: dejenere durumda HEDEF yone dusulur (o update_hrtf_direction
		tarafindan normalize edilmis olarak saklaniyor); hedef de dejenere ise
		Steam Audio'nun ileri yonu {0,0,-1}. Boylece parametre her zaman gecerli
		bir birim vektor.
		*/
		float len = sqrtf(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z);
		if (len > 1.0e-6f) { dir_x /= len; dir_y /= len; dir_z /= len; }
		else {
			float tl = sqrtf(tgt_x * tgt_x + tgt_y * tgt_y + tgt_z * tgt_z);
			if (tl > 1.0e-6f) { dir_x = tgt_x / tl; dir_y = tgt_y / tl; dir_z = tgt_z / tl; }
			else { dir_x = 0.0f; dir_y = 0.0f; dir_z = -1.0f; }
		}
	}

	/*
	=========================================================================
	VALVE YOLU -- buradan sonrasi eski yol, anahtarla geri geliyor
	=========================================================================
	Efektleri kesintisiz ve tam kare suren yol (hrtf_valve_isle). Pan yolu
	hala kendi dalinda: HRTF kapaliyken binaural efekt zaten kurulmuyor.

	KURU AGIRLIGI SUREKLI: dry = 1 - spatial_blend. Eski yolda bu bir ESIKLI
	ANAHTARDI (bypass_w 0 ya da 1) ve esik gecisi blok sinirinda iki farkli
	sinyal arasinda atlamak demekti. Burada ara deger de mumkun ve ornek ornek
	rampalaniyor, yani esik diye bir sey kalmiyor -- legacy'nin durumu.
	*/
	if (g_hrtf_valve && !pan_only && inst->effect_l && outchannels == 2) {
		float dry = 1.0f - spatial_blend;
		if (dry < 0.0f) dry = 0.0f;
		if (dry > 1.0f) dry = 1.0f;
		if (!inst->bypass_w_valid) { inst->bypass_w = dry; inst->bypass_w_valid = true; }
		hrtf_valve_isle(inst, shared, inbuffer, outbuffer, length, inchannels, outchannels,
			dir_x, dir_y, dir_z, spatial_blend, dry);
		hrtf_cikis_bitir(inst, outbuffer, length, outchannels, shared);
		return FMOD_OK;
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
			/*
			!!! KAZANC BLOK BOYUNCA RAMPALANIYOR, SABIT DEGIL !!! (2026-10-05)

			Eski hali `outbuffer[i] = l * gl` idi: gl/gr blok basina BIR kez
			hesaplanip butun tampona sabit uygulaniyordu. Kaynak hareket edince
			kazanc her blok sinirinda sicriyor ve dalga biciminde basamak
			olusuyordu.

			OLCULDU (tests/zz_citirti_olcum.nvgt + citirti_analiz.py, saf 440 Hz
			ton, tamsayi adimlar): 4.5 saniyede 103-106 sureksizlik olayi ve
			bunlarin 44-47'si TAM 512 ORNEK arayla. 512 mikserin blok boyu;
			yani sebep sinyalin kendisi degil BLOK SINIRIYDI. Tepe artik 0.231,
			gurultu tabani 0.000017 -- on dort bin kat.

			Desen Steam Audio'nun resmi FMOD entegrasyonundan alindi
			(steamaudio_fmod_src/spatialize_effect.cpp:1215 applyVolumeRamp):
			onceki blogun kazancini sakla, yenisine ornek basina lineer sur.

			last_g_valid: ILK blokta rampalanacak bir "onceki" yok. Sifirdan
			rampalamak sesi her baslangicta fade-in yapardi; o yuzden ilk blok
			hedef kazanci dogrudan kullaniyor.
			*/
			if (!inst->last_g_valid) { inst->last_gl = gl; inst->last_gr = gr; inst->last_g_valid = true; }
			const float inv = (length > 0) ? (1.0f / (float)length) : 0.0f;
			const float dgl = (gl - inst->last_gl) * inv;
			const float dgr = (gr - inst->last_gr) * inv;
			float cgl = inst->last_gl, cgr = inst->last_gr;
			for (unsigned int i = 0; i < length; i++) {
				float l = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				float r = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : l;
				outbuffer[i * 2 + 0] = l * cgl;
				outbuffer[i * 2 + 1] = r * cgr;
				cgl += dgl;
				cgr += dgr;
			}
			inst->last_gl = gl;
			inst->last_gr = gr;
		} else {
			for (unsigned int i = 0; i < length * (unsigned int)outchannels; i++) outbuffer[i] = 0.0f;
		}
		// Nothing convolutional here, so there is no tail to drain afterwards.
		inst->last_state = IPL_AUDIOEFFECTSTATE_TAILCOMPLETE;
		/* Pan yolu da binaural efekti CAGIRMIYOR: HRTF sonradan acilirsa efekt
		uykudan donmus olacak ve sifirlanmasi gerekecek (effect_idle notuna
		bak). Kullanici HRTF'i oyun ici ayardan acip kapatabiliyor. */
		inst->effect_idle = true;
		hrtf_cikis_bitir(inst, outbuffer, length, outchannels, shared);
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
	/*
	UYKUDAN DONUS: efekt bu bloktan once cagrilmadiysa ic durumu bayat; once
	sifirla. Gerekcesi ve olculen belirti effect_idle notunda (su yuzune cikis,
	giris 0.219 -> cikis 15.864). Yon yumusatmasi da gecersiz kilinir ki yon
	bayat bir yerden kayarak gelmesin.
	*/
	if (inst->effect_idle) {
		if (inst->effect_l) iplBinauralEffectReset(inst->effect_l);
		inst->sm_valid = false;
		inst->effect_idle = false;
		g_hrtf_uyanma.fetch_add(1, std::memory_order_relaxed);
	}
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
			/*
			DIRECT EFEKT (devretme yolu) -- BINAURAL'DEN ONCE.

			Sira legacy ile ayni (sound.cpp: iplDirectEffectApply, sonra
			iplBinauralEffectApply): mesafe sonumlemesi, hava emilimi ve
			okluzyon sinyale once uygulanir, sonra kafaya yerlestirilir.
			Tersi olsaydi okluzyon HRTF'in kendi suzgecinden gecerdi.

			Anahtar kapaliyken ya da kaynak yoksa bu blok hic kosmuyor ve eski
			yol aynen devam ediyor -- bu dosyanin gerekcesinde yazildigi gibi
			regresyon riski olmasin diye.
			*/
			if (g_phonon_propagation) {
				IPLSource src = (IPLSource)shared->ipl_source.load(std::memory_order_relaxed);
				if (src) {
					if (!inst->direct_effect || inst->direct_channels != (int)in->numChannels) {
						if (inst->direct_effect) iplDirectEffectRelease(&inst->direct_effect);
						IPLDirectEffectSettings ds{};
						ds.numChannels = in->numChannels;
						if (iplDirectEffectCreate(g_phonon_context, &g_phonon_audio_settings, &ds, &inst->direct_effect) == IPL_STATUS_SUCCESS)
							inst->direct_channels = (int)in->numChannels;
						else
							inst->direct_effect = nullptr;
					}
					if (inst->direct_effect) {
						IPLSimulationOutputs so{};
						iplSourceGetOutputs(src, IPL_SIMULATIONFLAGS_DIRECT, &so);
						IPLDirectEffectParams dp = so.direct;
						dp.flags = (IPLDirectEffectFlags)(IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION
							| IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION
							| IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION
							| IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION);
						IPLAudioBuffer* dout = (in->numChannels >= 2) ? &inst->dir_out_st : &inst->dir_out_l;
						dout->numSamples = frames;
						iplDirectEffectApply(inst->direct_effect, &dp, in, dout);
						in = dout;
					}
				}
			}
			inst->out_buffer_l.numSamples = frames;
			// Donen durum kuyrugun surup surmedigini soyler; idle olunca onu bosaltiyoruz.
			inst->last_state = iplBinauralEffectApply(inst->effect_l, &params_l, in, &inst->out_buffer_l);
			/* HAM BINAURAL TEPESI (king_common.h nota bak): Steam Audio'nun
			ciktisi, kuru capraz gecisten ONCE. */
			{
				float en = 0.0f;
				for (unsigned int i = 0; i < frames; i++) {
					float a1 = inst->out_buffer_l.data[0][i]; if (a1 < 0.0f) a1 = -a1;
					float a2 = inst->out_buffer_l.data[1][i]; if (a2 < 0.0f) a2 = -a2;
					if (a1 > en) en = a1;
					if (a2 > en) en = a2;
				}
				if (en > g_hrtf_raw_peak.load(std::memory_order_relaxed))
					g_hrtf_raw_peak.store(en, std::memory_order_relaxed);
			}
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

	/*
	!!! KURU KARISIMI BLOK BOYUNCA RAMPALANIYOR, SABIT DEGIL !!! (2026-10-05)

	Yukaridaki esik eskiden SERT bir dalti: blok ya tamamen kuru ya tamamen
	binaural cikiyordu ve iki sinyal arasinda atlamak blok sinirinda sureksizlik
	uretiyordu (olcum hrtf_dsp_instance::bypass_w notunda). Artik gecis blogu
	iki cikisi ornek ornek capraz gecisle birlestiriyor, yani w hicbir yerde
	sicramiyor.

	Binaural cikti outbuffer'da hazir, kuru sinyal ise inbuffer'da hala duruyor
	-- bu yuzden ikinci bir tampon gerekmiyor ve gecis olmayan bloklarda
	(w ve hedef ayni ve 0) bu dongu hic kosmuyor.

	Ayni desen pan yolunda zaten var (asagidaki kazanc rampasi) ve orada
	olculmustu: blok basina sabit kazanc 103 olay, ornek ornek rampa 17.
	*/
	/*
	!!! IRAKSAMA YAKALA VE KURTAR !!! (2026-10-05, OLCULDU)

	iplBinauralEffectApply bazen girisinin ON KATLARINI uretiyor. Kullanicinin
	oyun ici olcumu, olcum deligi kapatildiktan sonra tartismasiz:
	    HRTF_GIRIS=0.219  HRTF_HAM=15.864  TEK_KAYNAK=15.864  OLAY_TEPESI=15.875
	    PATLAYAN_SES=bear_voice14.ogg   KANAL=30   ornek=452, sonra 419
	Yani 72 KAT, ~19 ms boyunca, ve KANAL=30 oldugu icin toplam DEGIL: tek
	kaynak miksin tamami (master 15.875 ~= tek kaynak 15.864). Hep HAREKETLI
	sesler (bear_voice*), hic durgun ambiyans degil -- kullanicinin bastan beri
	soyledigi sey.

	Bir konvolusyon girisinin 72 katini uretemez; bu IC DURUM bozulmasidir ve
	bozulan yer bizim kodumuz degil, Steam Audio'nun efektinin ici. Alti sim
	yazildi (tek kaynak, ziplayan, donen, 50 ayi, gercek msound yolu, tek
	atimli tetikleme, duraklat/devam, max_distance kapisi) ve HICBIRI uretmedi;
	blok uzunlugu da hep 512=frame_size cikti, yani kismi kare de degil.

	Kok nedeni bulamadigimiz icin ARIZAYI YAKALIYORUZ: cikis girise gore makul
	bir siniri asiyorsa efekti sifirla ve O BLOK ICIN kuru sinyale don. Artefakt
	boylece 72 katlik bir patlama yerine tek bloklik (10 ms) kuru ses oluyor --
	duyulmayacak kadar kisa, ve efekt kendini onariyor.

	SINIR NEDEN 4x + 1.5: HRTF mesru olarak ~2x kazanc verebilir (kulak kepcesi
	rezonansi, HRTFNORMTYPE_NONE ile ham HRIR; sentetik olcumde 1.47-1.9x
	gorulduk). 4x o tavanin iki kati, yani mesru hicbir blogu yakalamaz.
	Mutlak 1.5 tabani, girisin cok sessiz oldugu durumlar icin: 0.001'lik bir
	girisin 4 kati 0.004 eder ve orada esik anlamsiz kalirdi.
	*/
	if (outchannels == 2) {
		float giris_tepe = 0.0f, cikis_tepe = 0.0f;
		for (unsigned int i = 0; i < length; i++) {
			for (int c = 0; c < inchannels; c++) {
				float a = inbuffer[i * inchannels + c];
				if (a < 0.0f) a = -a;
				if (a > giris_tepe) giris_tepe = a;
			}
			float l = outbuffer[i * 2 + 0]; if (l < 0.0f) l = -l;
			float r = outbuffer[i * 2 + 1]; if (r < 0.0f) r = -r;
			if (l > cikis_tepe) cikis_tepe = l;
			if (r > cikis_tepe) cikis_tepe = r;
		}
		float sinir = giris_tepe * 4.0f;
		if (sinir < 1.5f) sinir = 1.5f;
		if (cikis_tepe > sinir) {
			/* Kuru sinyale don: bu blok HRTF'siz duyulur, yani yonu bir an
			kaybeder. Alternatifi 72 katlik bir patlama; takas acik. */
			for (unsigned int i = 0; i < length; i++) {
				const float dl = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
				const float dr = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : dl;
				outbuffer[i * 2 + 0] = dl;
				outbuffer[i * 2 + 1] = dr;
			}
			/* Efekti sifirla ve yon yumusatmasini da gecersiz kil: bozuk durum
			bir sonraki bloga tasinmasin ve yon dogru yerden yeniden baslasin. */
			if (inst->effect_l) iplBinauralEffectReset(inst->effect_l);
			inst->sm_valid = false;
			inst->bypass_w_valid = false;
			/* Bir daha binaural denenmiyor: sifirlama ise yaramiyor (olculdu).
			Bundan sonra bu ses pan yolundan calar. */
			inst->binaural_bozuk = true;
			g_hrtf_iraksama.fetch_add(1, std::memory_order_relaxed);
			g_hrtf_iraksama_tepe.store(cikis_tepe, std::memory_order_relaxed);
			g_hrtf_iraksama_id.store(shared ? shared->snd_id.load(std::memory_order_relaxed) : -1,
				std::memory_order_relaxed);
			inst->bypass_w = bypass_tgt;
			hrtf_cikis_bitir(inst, outbuffer, length, outchannels, shared);
			return FMOD_OK;
		}
	}

	if (outchannels == 2 && (inst->bypass_w != 0.0f || bypass_tgt != 0.0f)) {
		const float inv = (length > 0) ? (1.0f / (float)length) : 0.0f;
		const float dw = (bypass_tgt - inst->bypass_w) * inv;
		float w = inst->bypass_w;
		for (unsigned int i = 0; i < length; i++) {
			const float dl = (inchannels >= 1) ? inbuffer[i * inchannels + 0] : 0.0f;
			const float dr = (inchannels >= 2) ? inbuffer[i * inchannels + 1] : dl;
			outbuffer[i * 2 + 0] += (dl - outbuffer[i * 2 + 0]) * w;
			outbuffer[i * 2 + 1] += (dr - outbuffer[i * 2 + 1]) * w;
			w += dw;
		}
	}
	inst->bypass_w = bypass_tgt;

	/* Binaural yolun cikis tepesi (yardimciya tasindi). */
	hrtf_cikis_bitir(inst, outbuffer, length, outchannels, shared);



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
