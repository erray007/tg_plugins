#pragma once
/*
king_sanitize.h -- MASTER ZINCIRININ BASINDA NaN/Inf TEMIZLEYICI.

NEDEN VAR (2026-10-05, kullanici raporu): bir citirti olayindan sonra OYUNUN
BUTUN SESLERI sustu, oyun kapanirken bir "pit" sesi geldi, VE Windows'un butun
sesi -- NVDA'nin konusmasi dahil -- bir anlik kisilip acildi. Yani olay oyunun
miksinin DISINA tasti.

Dort belirti birlikte tek bir seye isaret ediyor: mikse NaN ya da Inf girmesi.
  * Gecersiz bir deger master limiter'i gorur, her seyi sifira kisar -> butun
    sesler susar.
  * Limiter ve THREE_EQ IIR: durumuna bir NaN girerse SONSUZA KADAR NaN uretir.
    Bu yuzden susma kalici oldu; normalde 1000 ms'lik bırakma suresiyle bir
    saniyede toparlanirdi.
  * Cihaz birakilirken "pit".
  * WASAPI'ye NaN beslemek Windows ses motorunu bozar; surec kapaninca mikser
    toparlanir, o anlik kisilma da bu.

VE ASIL DELIK: FMOD_INIT_CLIP_OUTPUT (king_init.h:101) NaN'i KIRPMAZ. NaN ile
yapilan her karsilastirma false dondugu icin `if (v > 1) v = 1;` tipi bir
sinirlama NaN'a hic dokunmaz. Yani "ciktiyi [-1,1] icinde tutuyoruz" korumasi
tam bu durumda ise yaramaz.

Bu DSP master zincirinin BASINA takiliyor: EQ ve limiter'dan ONCE, yani ikisinin
durumu hicbir zaman zehirlenmiyor. Olabilecek en kotu sey artik bir kare
sessizlik, kalici sessizlik degil.

AYRICA OLCUM ARACI: sayilan ornek sayisi ve son olayin zamani script'ten
okunabiliyor (king_nonfinite_count / king_nonfinite_last). NaN'in gercekten
olup olmadigini TAHMIN etmek yerine olcmeyi saglar -- bu projede defalarca
yanlis hipoteze gidildi, sayac o yolu kapatiyor.

MALIYET: ornek basina bir std::isfinite. Master zincirinde kare basina
512 x 2 ornek, yani olculebilir bir yuk degil; ve karsiliginda kalici
sessizlik riskini tamamen kaldiriyor.
*/

#include <atomic>
#include <cmath>
#include <cstring>

static FMOD_DSP* g_sanitize_dsp = nullptr;
static FMOD_DSP_DESCRIPTION g_sanitize_dsp_desc;
/* Temizlenen ornek SAYISI (toplam) ve en son hangi blokta oldugu. Ses
ipliginden yazilip oyun ipliginden okunuyor, o yuzden atomik. */
static std::atomic<unsigned long long> g_nonfinite_count(0);
static std::atomic<unsigned long long> g_nonfinite_last_block(0);
static std::atomic<unsigned long long> g_sanitize_blocks(0);

static FMOD_RESULT F_CALL sanitize_dsp_process(FMOD_DSP_STATE* state, unsigned int length,
	const FMOD_DSP_BUFFER_ARRAY* inbufferarray, FMOD_DSP_BUFFER_ARRAY* outbufferarray,
	FMOD_BOOL inputsidle, FMOD_DSP_PROCESS_OPERATION op) {
	if (op == FMOD_DSP_PROCESS_QUERY) {
		if (outbufferarray && inbufferarray) {
			outbufferarray->speakermode = inbufferarray->speakermode;
			outbufferarray->buffernumchannels[0] = inbufferarray->buffernumchannels[0];
		}
		/* Girisler bossa da calismaya devam: bir NaN tam da seslerin bittigi
		anda (kanal kapanirken, suzgec kuyrugu bosalirken) dogabilir ve o blogu
		atlamak korumayi tam gerekli oldugu yerde devre disi birakir. */
		return FMOD_OK;
	}
	if (!inbufferarray || !outbufferarray || !inbufferarray->buffers || !outbufferarray->buffers)
		return FMOD_OK;

	float* in = inbufferarray->buffers[0];
	float* out = outbufferarray->buffers[0];
	int channels = inbufferarray->buffernumchannels[0];
	unsigned int samples = length * (unsigned int)channels;

	unsigned long long blok = g_sanitize_blocks.fetch_add(1, std::memory_order_relaxed) + 1;

	if (inputsidle) {
		memset(out, 0, samples * sizeof(float));
		return FMOD_OK;
	}

	unsigned int bozuk = 0;
	for (unsigned int i = 0; i < samples; i++) {
		float v = in[i];
		if (!std::isfinite(v)) { v = 0.0f; bozuk++; }
		out[i] = v;
	}
	if (bozuk) {
		g_nonfinite_count.fetch_add(bozuk, std::memory_order_relaxed);
		g_nonfinite_last_block.store(blok, std::memory_order_relaxed);
	}
	return FMOD_OK;
}

static void init_sanitize_dsp_desc() {
	memset(&g_sanitize_dsp_desc, 0, sizeof(g_sanitize_dsp_desc));
	strncpy(g_sanitize_dsp_desc.name, "King Sanitize", sizeof(g_sanitize_dsp_desc.name) - 1);
	g_sanitize_dsp_desc.version = 0x00010000;
	g_sanitize_dsp_desc.numinputbuffers = 1;
	g_sanitize_dsp_desc.numoutputbuffers = 1;
	g_sanitize_dsp_desc.read = nullptr;
	g_sanitize_dsp_desc.process = sanitize_dsp_process;
}

/* Master zincirinin BASINA takar. Cagiran yer king_init: EQ ve limiter
eklendikten SONRA cagrilmali, cunku DSP_HEAD her seferinde en basa ekliyor --
yani en son eklenen en onde kosar ve bizim once kosmamiz gerekiyor. */
static void king_sanitize_attach() {
	if (!g_system || g_sanitize_dsp) return;
	init_sanitize_dsp_desc();
	if (FMOD_System_CreateDSP(g_system, &g_sanitize_dsp_desc, &g_sanitize_dsp) != FMOD_OK) {
		g_sanitize_dsp = nullptr;
		return;
	}
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (!master) {
		FMOD_DSP_Release(g_sanitize_dsp);
		g_sanitize_dsp = nullptr;
		return;
	}
	FMOD_ChannelGroup_AddDSP(master, FMOD_CHANNELCONTROL_DSP_HEAD, g_sanitize_dsp);
}
