# king_audio_engine

NVGT için ses motoru eklentisi. Karıştırma ve efektler için **FMOD Core**,
kulak içi 3B için **Steam Audio**, ses sohbeti için **gömülü Opus** kullanır.
NVGT'nin yerleşik ses sınıflarının yanına eklenmez, onların **yerini alır**.

Bu belgedeki her şey motorun kaynak koduna ve `tests/` klasöründeki test
paketine karşı doğrulandı; o paket on altı betikte 398 kontrol çalıştırıyor.
Motor beklenmedik bir şey yapıyorsa burada olması gerekeni değil, **yaptığı
şey** yazar.

---

## 1. Kurulum

Bu paketin `lib/` klasöründeki **üç DLL'in üçünü de** NVGT'nin `lib/` klasörüne
kopyalayın:

| Dosya | Nedir |
|-------|-------|
| `king_audio_engine.dll` | eklentinin kendisi |
| `fmod.dll` | FMOD Core, eklentinin sürdüğü karıştırıcı |
| `phonon.dll` | Steam Audio. Büyüktür, çünkü HRTF veri kümesini taşır. |

Üçü de zorunludur. Eklenti diğer ikisini adıyla çağırır; biri eksikse NVGT
eklentiyi hiç yükleyemez.

**`sound_pool.nvgt`'yi** betiklerinizin `#include` edebileceği bir yere koyun.

Motoru kullanan **her betiğe iki satırla başlayın**:

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine
```

İkisi de zorunlu. Ad alanı pragma'sı olmadan eklentinin `sound` ve `mixer`
türleri NVGT'nin yerleşik olanlarıyla çakışır ve derleme `asALREADY_REGISTERED`
ile başarısız olur.

Birinci satırın gerçekte yaptığı şey, NVGT'nin **kendi** ses API'sini bir ad
alanına taşıyıp sade adları eklentiye bırakmaktır. Ad size kalmış: `upcoming`
yalnızca bir gelenek, `#pragma namespace sound legacy` de birebir aynı şekilde
çalışır. NVGT'nin yerleşik sınıflarına gerekirse `upcoming::sound` diye
erişirsiniz.

Yalnızca ses baytlarını taşıyan bir program -- diyelim bir aktarma sunucusu --
eklentiyi hiç yüklememeli. `tests/net/voice_server.nvgt`'ye bakın.

### Derlenmiş oyunu dağıtırken

NVGT eklentileri **çalıştırılabilirin yanındaki** `lib/` klasöründen yükler,
kurulu NVGT'nizden değil. Yanında `lib/` olmayan bir klasöre derlenen betik
hiçbir mesaj vermeden anında çıkar. Üç DLL'i `.exe`'nizin yanındaki bir `lib/`
klasöründe dağıtın.

---

## 2. Koordinatlar ve dönüş

| Eksen | Betiğinizde |
|-------|-------------|
| X | sol ve sağ; pozitif yön sağ |
| Y | ileri ve geri; pozitif yön ileri |
| Z | yukarı ve aşağı; pozitif yön yukarı |

FMOD içeride başka bir düzen, Steam Audio ise üçüncü bir düzen kullanır.
Dönüşümü motor yapar. **Her zaman kendi dünya koordinatlarınızı geçin, önceden
dönüştürülmüş olanları değil.**

Dönüş **derece** cinsindendir, radyan değil, ve dinleyicinin nereye baktığını
anlatır: `0` ileri (+Y), `90` sağ (+X), `180` arka, `270` sol.

---

## 3. En basit örnek

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine

void main() {
	sound s;
	if (!s.load("footstep.ogg")) return;
	s.play_wait();
}
```

Aynı sesin dünyaya yerleştirilmiş hâli:

```angelscript
sound s;
s.load("footstep.ogg");
s.set_hrtf(true);
s.play();

// dinleyici merkezde kuzeye bakıyor, kaynak dört birim sağda
s.set_position(0, 0, 0,   4, 0, 0,   0);

king_system_update();   // kare başına bir kez, döngünüzün sonunda
```

---

## 4. Global fonksiyonlar ve özellikler

| Sembol | Anlamı |
|--------|--------|
| `bool SOUND_AVAILABLE` | motor sorunsuz başladı |
| `float sound_master_volume` | ana çıkış, `0`–`100` doğrusal. 100 üstü kırpılır. |
| `void set_listener(float x, float y, float z, float rotation_deg)` | global dinleyiciyi ayarlar; kare başına bir kez çağırın |
| `float listener_x`, `listener_y`, `listener_z`, `listener_rotation` | geri okuma |
| `void king_system_update()` | FMOD durumunu boşaltır; kare başına bir kez |
| `bool king_global_hrtf` | **yeni oluşturulan** her ses HRTF açık başlar. Varsayılan `false`. |
| `bool king_realistic_distance` | mesafe sönümlemesini doğrusaldan `1/r` eğrisine çevirir |
| `float king_hrtf_blend_distance` | yakın alan HRTF rampası; bölüm 9 |
| `float king_hrtf_near_radius` | yakın alan yön çekmesi; bölüm 9 |
| `void sound_master_eq(float low, float mid, float high)` | üç bantlı ana EQ, dB |
| `float sound_master_eq_low`, `_mid`, `_high` | tek bandı oku/yaz |
| `uint sound_output_device`, `uint sound_output_device_count`, `string[]@ sound_output_devices` | çıkış cihazı seçimi |
| `uint sound_input_device`, `uint sound_input_device_count`, `string[]@ sound_input_devices` | mikrofon seçimi |
| `void set_default_pack(king_pack@)` / `(king_virtual_pack@)` | paket belirtilmeyen yüklemeler buraya bakar |
| `bool king_encrypt_file(in, out, key)` / `king_decrypt_file(in, out, key)` | tek dosya şifreleme; bölüm 11 |
| `bool sound_capture_start(const string &in filename, float seconds = 60)` | motorun kendi çıkışını, her şey normal çalarken bir wav'a kaydeder |
| `bool sound_capture_stop()`, `bool sound_capture_recording()`, `float sound_capture_elapsed()` | o kaydı denetler |
| `bool sound_environment_*` | akustik geometri; bölüm 10 |
| `int opus_*` | ses codec'i; bölüm 13 |

`sound_capture_*` burada özellikle anılmayı hak ediyor: her şey normal çalarken
ana veri yolunu dinler. Duyulmadan yakalanamayan bir arızanın nesnel kaydını
almanın yolu budur.

---

## 5. `sound` sınıfı

### Yükleme

```angelscript
bool load(const string &in filename, king_pack@ pack = null);
bool load(const string &in filename, king_virtual_pack@ pack);
bool stream(const string &in filename, king_pack@ pack = null);
bool stream(const string &in filename, king_virtual_pack@ pack);
bool load_url(const string &in url);
bool load_samples(array<int16>@ samples, int sample_rate = 44100, int channels = 1);
bool load_pcm(const string &in data, int sample_rate = 44100, int channels = 1);
bool push_memory(const string &in data, bool end_stream = false, int pcm_rate = 0, int pcm_channels = 0);
bool close();
```

`load` bütün dosyayı belleğe çözer, `stream` ise gerektikçe çözer. Müzik ve uzun
ortam sesleri için `stream`, sık çalınan kısa efektler için `load` kullanın.

`push_memory` türce farklıdır: motorun çaldığı dairesel bir tamponu besler, yani
hiç dosya yüklemezsiniz. Ses sohbetinin yolu budur ve kendi bölümü var (15).

`loaded_filename` istediğiniz adı döndürür. Başarısız bir yükleme sesi etkisiz
bırakır ve `false` döner.

### Çalma

```angelscript
bool play(bool reset_loop_state = true);
bool play_looped();
bool play_wait();          // ses bitene kadar bekler
bool pause();
bool stop();
bool seek(float position_ms);
void set_length(float length_ms = 0);   // ileriye durdurma planlar
```

`stop()` sesi yüklü bırakır, tekrar çalabilirsiniz; `close()` serbest bırakır.

### Durum

```angelscript
bool active;         // yüklü
bool playing;
bool paused;
float length;        // milisaniye
float position;      // milisaniye
```

### Ses düzeyi, perde ve pan

| Özellik | Birim | Aralık | Notlar |
|---------|-------|--------|--------|
| `volume` | desibel | `-100` .. `0` arasına kırpılır | birebir geri okunur; `-100` sessizlik |
| `pitch` | yüzde | `1` ve üstü | **kanal ister**: `play()` öncesi yazmak hiçbir şey yapmaz ve `100` okunur |
| `pan` | `-100` .. `100` | kırpılır | geri okunur, `play()` öncesi verilen değer dahil |

`pitch_lower_limit` değeri `1`.

Pan bir not hak ediyor. FMOD Core'da `setPan` var ama `getPan` yok -- pan bir
karışım matrisi, okunabilir bir skaler değil -- bu yüzden motor verdiğiniz son
değeri hatırlar. Bu yalnızca kolaylık değil: `slide_pan` başlangıcı için
`get_pan()` kullanır, yani saklanan değer olmasa her pan kayması sesin gerçek
konumu ne olursa olsun merkezden başlardı.

### Kaydırma (slide)

```angelscript
bool slide_volume(float target_db, uint duration_ms);
bool slide_pitch(float target_percent, uint duration_ms);
bool slide_pan(float target, uint duration_ms);

bool sliding, volume_sliding, pitch_sliding, pan_sliding;   // salt okunur
```

Kaydırma kanal ister: üçü de `play()` öncesinde `false` döner. Kayma sürerken
ilgili özellik bitiş değerini değil **ara değeri** bildirir. Özelliği doğrudan
yazmak o parametredeki kaymayı iptal eder. Kayma her zaman sesin bulunduğu
yerden başlar; bu yüzden tam soldaki bir seste `slide_pan(100, 500)` bütün yolu
süpürür.

### 3B konumlandırma

```angelscript
bool set_position(float lx, float ly, float lz,
                  float sx, float sy, float sz,
                  float rotation_deg = 0,
                  float pan_step = 1, float volume_step = 1);
void set_hrtf(bool enable = true);
```

İlk üç argüman dinleyici, sonraki üçü kaynaktır.

`volume_step` sesin ne kadar uzağa taşındığını belirler: varsayılan doğrusal
modelde ses `125 / volume_step` birimde sessizliğe iner, yani
`volume_step = 0.5` duyulabilir menzili ikiye katlar.

`pan_step` yalnızca **HRTF kapalı** yolu etkiler. HRTF açıkken yön geometriden
ve kulak transfer fonksiyonundan gelir, `pan_step`'e hiç bakılmaz. Yakın alanı
bölüm 9'daki iki ayarla şekillendirin.

### Yönlendirme ve efektler

```angelscript
bool set_mixer(mixer@ m = null);          // null ana çıkışa döndürür
int  set_fx(const string &in fx, int index = -1);
```

`set_mixer` henüz başlamamış bir seste de çalışır: yönlendirme saklanır ve ses
kanal aldığında uygulanır. `mixer.add_sound` böyle değildir -- bölüm 6.

---

## 6. `mixer` sınıfı

Bir mixer, FMOD kanal grubudur. İçine yönlendirilen sesler onun ses düzeyini,
perdesini, pan'ını, efektlerini ve reverb'ünü paylaşır. Mixer'lar iç içe
geçebilir, yani alışıldık veri yolu ağacını kurabilirsiniz: müzik ve efektler
ana yola.

```angelscript
mixer bus, master;
sound s;
s.load("theme.ogg");
s.set_mixer(bus);          // play() öncesi de çalışır
bus.set_mixer(master);     // bir yolu diğerinin içine yerleştir
bus.volume = -6;           // ses gibi, desibel
```

### Yönlendirme

```angelscript
bool set_mixer(mixer@ m = null);
bool add_mixer(mixer@ child);
bool remove_mixer(mixer@ child);
bool add_sound(sound@ s);
bool remove_sound(sound@ s);
```

`add_sound` ve `remove_sound` **canlı bir kanalı** gruplar arasında taşır, yani
sesin zaten çalıyor olması gerekir; aksi hâlde ikisi de `false` döner. Henüz
başlamamış bir sesi yönlendirmek için `sound.set_mixer` kullanın.

Ses düzeyi, perde, pan ve üç kaydırma çağrısı sesteki ile birebir aynı
birimlerde çalışır.

### Reverb

```angelscript
bool set_reverb_preset(const string &in preset, float wet = 0, float dry = -80);
bool set_reverb(float decay_time_ms, float wet = 0, float dry = -80,
                float diffusion = 80, float density = 60,
                float early_delay = 5, float late_delay = 10,
                float hf_reference = 5000, float hf_decay_ratio = 50,
                float low_shelf_freq = 250, float low_shelf_gain = 0,
                float high_cut = 8000, float early_late_mix = 60);
void remove_reverb();
```

Ön ayarlar: `room`, `hall`, `cave`, `bathroom`, `arena`, `hangar`, `forest`,
`tunnel`, `underwater`. Bilinmeyen bir ad `false` döner ve hiçbir şeyi
değiştirmez.

`wet` ve `dry` dB, `decay_time` milisaniyedir. Zaten algoritmik reverb'ü olan
bir mixer'da bu iki fonksiyondan birini tekrar çağırmak DSP'yi yeniden kurmak
yerine parametrelerini günceller; bu yüzden oyuncu bir reverb bölgesinde
dururken her tikte çağırmak güvenlidir.

### Konvolüsyon reverb

```angelscript
bool set_convolution(const string &in wav_path, float wet = 0, float dry = 0, bool linked = false);
bool set_convolution(const string &in name, king_pack@ pack, float wet = 0, float dry = 0, bool linked = false);
```

Konvolüsyon, sesi dürtü yanıtının kaydedildiği mekânın tam içine yerleştirir.
Yukarıdaki algoritmik reverb'den belirgin biçimde daha pahalıdır. Dürtü yanıtı
PCM wav olmalı (16, 24 veya 32 bit); eksik ya da ayrıştırılamayan dosya `false`
döner.

---

## 7. Efektler

```angelscript
int set_fx(const string &in fx, int index = -1);
```

Dizge iki nokta ile ayrılır: `"ad:parametre1:parametre2:..."`. Verilmeyen
parametreler FMOD varsayılanında kalır. Her çağrı zincire yeni bir DSP ekler ve
indeksini döndürür, yani efektler eklendikleri sırayla üst üste binerler.

### Efekte ad vermek

Dizgenin başına `$birad` ekleyin:

```angelscript
s.set_fx("$room:reverb:1200");   // oluştur
s.set_fx("$room:reverb:3000");   // aynı DSP'yi YERİNDE güncelle
s.set_fx("$room");               // kaldır
s.set_fx("");                    // hepsini kaldır
s.set_fx("", 2);                 // 2. indeksteki efekti kaldır
```

Yerinde güncelleme, oyuncu bir yerde dururken oyunun her karede aynı efekti
yeniden uyguladığı durumda önemlidir. Reverb DSP'sini saniyede elli kez yeniden
kurmak canlı karıştırma grafiğini saniyede elli kez düzenlemek demektir; bu hem
çıtırdar hem de reverb kuyruğunu öldürür.

Bir kimliği **farklı** bir efekt türüyle yeniden kullanmak reddedilir ve `-1`
döner; bilinmeyen efekt adı da öyle.

### Bir efekt hiçbir şey yapmıyor gibi göründüğünde

Yukarıdaki tablodaki her efekt çalışıyor. Biri çalışmıyor gibi göründüğünde
sebep neredeyse her zaman şu üçünden biridir, ve üçü de tahmin edilmedi,
ölçüldü.

**Islak/kuru karışımlı bir efekt %100 ıslakta kendini iptal eder.** `flange` ve
`chorus`, hareketli gecikmiş bir kopyayı kuru sinyalle karıştırarak çalışır;
duyduğunuz tarak süzgeci *o girişimin kendisidir*. `mix` değerini 100 yaparsanız
girişecek kuru sinyal kalmaz, ve sürekli bir sesin gecikmiş kopyası yine aynı
sestir. Saf tonda ölçüldü: `mix = 100`'de flanger 0.19 dB genlik dalgalanması
üretti — efekt yokmuş gibi; `mix = 50`'de 1.01 dB üretti. Karışımı varsayılanı
olan 50 civarında bırakın.

**Dinamik efektler yalnızca eşiği aşan kısma etki eder.** `limiter`, tavanının
zaten altında olan bir kaynağa hiçbir şey yapmaz, ve bu doğrudur. FMOD tavanı
-12 .. 0 dB aralığına kırpar, yani -40 gibi bir değer sessizce -12 sayılır.
Ölçüldü: tepe değeri -6.06 dBFS olan bir ton `limiter:10:-12:0` içinden
-11.83 dBFS çıktı; aynı limiter sessiz bir ortam sesinde son ondalığa kadar
hiçbir şeyi değiştirmedi.

**Kuyruk üreten efektler sürekli bir kaynakta görünmez.** `reverb`, `freeverb`,
`echo`, `itecho` ve `delay` tayfı değil zarfı değiştirir. Onlara kesintisiz
gürültü verirseniz çıkış girişle neredeyse birebir ölçülür, çünkü yankılanmış
gürültü yine gürültüdür. Kısa bir darbe verirseniz fark mutlaktır: 150 ms'lik
bir darbede ölçüldü, kuru sinyal 300 ms sonra sessizken bu beşinin hepsi hâlâ
-24 ile -33 dBFS arasında ses veriyordu.

Genel kural: **bir efekti, onu gösterebilecek bir sinyalle yargılayın.** Kuyruğu
olan her şey için darbe, modüle eden her şey için kararlı ton, seviyeye tepki
veren her şey için yüksek bir kaynak.

### Efekt ne zaman devreye giriyor

Tahmin değil, ölçüm. `play()` **öncesi** kurulan bir efekt ilk örnekten itibaren
oradadır: 300 Hz'lik bir lowpass, kaydın ilk 20 ms'lik penceresinde -12.6 dB
yüksek bant enerjisi ölçtü. Ses **çalarken** eklenen bir efekt ise çağrıdan
sonraki tek bir 20 ms'lik pencerede devreye girer -- FMOD'un bir sonraki
karıştırma bloğu, olabilecek en hızlısı.

Efektler süzülerek girmez. Bir ses kuru başlayıp bir an sonra efekte giriyor
gibi duyuluyorsa, efekt `play()`'den sonra uygulanmıştır.

### Başvuru

Parametreler dizgedeki sıralarıyla verilmiştir.

| Efekt | Parametreler |
|-------|--------------|
| `reverb` | decay_ms, early_delay, late_delay, hf_reference, hf_decay_ratio, diffusion, density, low_shelf_freq, low_shelf_gain, high_cut, early_late_mix, wet_db, dry_db |
| `freeverb` | dry (0-1), wet (0-1), roomsize (0-1), damp (0-1), width (0-1) -- yukarıdaki reverb'e eşlenen eski uyumlu sarmalayıcı |
| `echo` | delay_ms, feedback, dry_db, wet_db |
| `itecho` | wet_dry_mix, feedback, left_delay, right_delay, pan_delay |
| `delay` | ch0_ms, ch1_ms, max_delay_ms |
| `chorus` | mix, rate, depth |
| `flange` | mix, depth, rate |
| `tremolo` | frequency, depth, shape, skew, duty, square, phase, spread |
| `distortion` | level (0-1) |
| `lowpass` | cutoff_hz, resonance |
| `highpass` | cutoff_hz, resonance |
| `lowpass_simple` | cutoff_hz |
| `highpass_simple` | cutoff_hz |
| `itlowpass` | cutoff_hz, resonance |
| `bandpass` | frequency, q, gain |
| `parameq` | merkez_hz, bandwidth, gain_db |
| `three_eq` | low_gain, mid_gain, high_gain, low_crossover, high_crossover, crossover_slope |
| `multiband_eq` | beş bant: filter, frequency, q, gain (yirmi değer) |
| `compressor` | threshold_db, ratio, attack_ms, release_ms, makeup_db |
| `limiter` | release_ms, ceiling_db, maximizer_gain_db |
| `normalize` | fade_ms, threshold, max_amp |
| `pitchshift` | pitch (0.5-2), fft_size, overlap |
| `fader` | gain_db |
| `volume` | doğrusal ses 0-1, içeride dB'ye çevrilir (eski uyumlu) |
| `lvolume` | doğrusal genlik, içeride dB'ye çevrilir (eski uyumlu) |
| `oscillator` | type, rate_hz |

Mixer'lar da aynı `set_fx` çağrısını alır; efekt o zaman içine yönlendirilen her
şeye uygulanır.

---

## 8. Ana EQ ve ana ses düzeyi

```angelscript
sound_master_volume = 80;      // 0..100 doğrusal
sound_master_eq(2, 0, -3);     // +2 dB tiz altı, düz orta, -3 dB tiz
sound_master_eq_mid = 1.5;     // ya da tek bant
```

Ana EQ bütün mixer'lardan sonra çalışır, yani ses kartından önceki son
aşamadır. Birim kazancın üstüne çıkmak için pozitif kazançlı bir `fader` efekti
kullanın; `sound_master_volume` 100'de kırpılır.

---

## 9. HRTF ve 3B

Açmanın iki yolu var:

```angelscript
king_global_hrtf = true;                       // YENİ oluşturulan her ses
sound s; s.load("x.ogg"); s.set_hrtf(true);    // ya da tek tek
```

`king_global_hrtf` oluşturma anında geçerlidir, yani değiştirmek zaten var olan
seslere geriye dönük uygulanmaz. `set_hrtf` her zaman çalışır, ses çalarken de.

HRTF stereo bir çıkış cihazı ister. Stereo bir kaynak, küçük bir açısal
aralıkla iki kulak içi efektten geçirilip toplanır; böylece stereo bir malzeme
tek bir noktaya çökmek yerine geniş kalır.

### Yakın alan ayarı

Kaynak yaklaşırken ne olacağını iki global ayar belirler. İkisi de dünya
birimindedir ve `0` ilgili ayarı kapatır.

| Özellik | Varsayılan | Anlamı |
|---------|-----------|--------|
| `king_hrtf_blend_distance` | `3.0` | HRTF bu mesafede tam güce ulaşır. Daha yakında konumlandırılmış sinyal oranlı biçimde kuru merkeze doğru geri karıştırılır. |
| `king_hrtf_near_radius` | `1.5` | Bu mesafenin içinde yön öne doğru çekilir; böylece dinleyicinin içinden geçen bir kaynak taraf değiştirmek yerine süzülerek geçer. |

Neden var olduklarını bir paragraf anlatmaya değer, çünkü varsayılanlar zevkle
değil ölçümle seçildi.

Kulak transfer fonksiyonunda yön saf geometridir ve geometri yakın mesafede
acımasızdır. Bir kare sağınızdaki kaynak 90 derecededir; bir kare solunuzdaki
de öbür yönde 90 derece. Oyununuz tam sayı karelerde hareket ediyorsa yanınızdan
geçen bir karakter bu 180 dereceyi **tek karede** kat eder. Kararlı tek kanallı
bir kaynakla ve rampa kapalıyken ölçüldü: sol/sağ seviye farkı dört kareden yarım
kareye kadar yaklaşık 12 dB'de sabit kaldı, sonra tek adımda 18.2 dB döndü.
Bu, yanınızdan biri geçiyormuş gibi duyulmuyor. Önünüzde bir duvar varmış ve ses
duvarın kenarından atlıyormuş gibi duyuluyor.

`king_hrtf_blend_distance`, `legacy_sound`'un yaptığını yapar: kaynak
yaklaştıkça konumlandırmanın kendisini zayıflatır. Tek başına o 18.2 dB'lik
adımı yaklaşık 6.8 dB'ye indirir, ama yaklaşırken tınıyı da kaydırır, çünkü
tamamen kuru bir sinyal tamamen konumlandırılmış olandan başka bir sestir.

`king_hrtf_near_radius` aynı adımı tınıya dokunmadan çözer: efekti zayıflatmak
yerine yönü öne doğru büker, böylece geçiş kafanın üstünden bir sıçrama değil
önden geçen bir yay olur. İkisi de varsayılandayken geçiş adımı 5.3 dB ölçülür
ve uzak alan hiç değişmez -- dört karede hâlâ 12 dB.

Oyununuzda hiçbir kaynak dinleyicinin içinden geçemiyorsa ikisini de `0`
yapmakla hiçbir şey kaybetmezsiniz.

---

## 10. Ses ortamı

Dünyanızın katı geometrisini kaydedin; motor, dinleyiciyle arasına bir şey giren
sesleri boğuklaştırsın.

Oklüzyon bir **süzgeçtir, ses düzeyi değişikliği değil**: engellenmiş bir ses
düzeyini korur, tizini kaybeder. Bir duvarın konuşmaya gerçekte yaptığı budur.

```angelscript
sound_environment_add_material("thick_stone", 0.05, 0.04, 0.03, 0.05, 0.02, 0.01, 0.01);
sound_environment_add_wall(-1, 1, -20, 20, -5, 5, "thick_stone", 1);
sound_environment_add_platform(-30, 30, -30, 30, -1, 0, "thick_stone", 3);
sound_environment_commit();
```

```angelscript
bool sound_environment_add_wall(float minx, float maxx, float miny, float maxy,
                                float minz, float maxz,
                                const string &in material = "generic", int id = -1);
bool sound_environment_add_platform(/* aynı argümanlar */);
bool sound_environment_remove_wall(int id);
bool sound_environment_add_material(const string &in name,
                                    float abs_low, float abs_mid, float abs_high,
                                    float scattering,
                                    float trans_low, float trans_mid, float trans_high);
void sound_environment_reset();
void sound_environment_commit();
bool sound_environment_active;
int  sound_environment_check_wall(float lx, float ly, float lz, float sx, float sy, float sz);
string sound_environment_debug();
```

Duvar, eksene hizalı bir kutudur. Soğurma ve geçirgenlik frekans bandı başına
`0`–`1` arasındadır; saçılma yansımanın ne kadar dağınık olduğudur.

**Oklüzyon süzgeci zamana göre değil, `set_position` çağrısı başına ilerler.**
Her çağrı kesme frekansını hedefe kalan mesafenin dörtte biri kadar yaklaştırır;
yani seslerini her karede konumlandıran bir oyun yaklaşık yirmi karede varır.
Konumu bir kez ayarlayıp beklerseniz kesme frekansı yolun yalnızca dörtte birini
gider: 491 Hz'e inmesi gereken bir duvarda tek çağrı onu 17967 Hz'de bıraktı ve
bu oklüzyon olarak hiç duyulmaz. Oklüzyonunuz zayıf duyuluyorsa malzemelere
dokunmadan önce `set_position` çağrılarınızı sayın.

Karşılaştırma için, aynı kaynak on birim uzakta, arada duvar varken ve yokken,
düzgün sürüldüğünde: duvar ardında kesme frekansı 491 Hz'e oturuyor ve tiz/bas
bant oranı −20.1 dB; açık hatta kesme 21999 Hz ve oran +9.9 dB. Otuz desibel
fark, ve tartışmasız duyulur.

Yanlış tahmin edilmesi kolay iki sözleşme daha:

* **`sound_environment_active` alt sistemin çalıştığını söyler**, geometri
  yüklü olduğunu değil. İlk duvarla açılır ve açık kalır.
  `sound_environment_reset()` duvarları siler ama bunu `true` bırakır.
* **`sound_environment_commit()` şu an bir no-op'tur.** Duvarlar eklendikleri
  anda etkilidir. Yine de bir dizi geometri değişikliğinden sonra çağırın;
  ileride kademelendirme geri getirilirse kodunuz çalışmaya devam etsin.

`sound_environment_check_wall` iki nokta arasında bir şey varsa sıfırdan farklı
döner; bu yalnızca hata ayıklama için değil, oyun kararları için de işe yarar.
`sound_environment_debug()` duvar sayısını, dinleyici konumunu ve mevcut süzgeç
durumunu tek satırda özetler.

---

## 11. Paketler ve şifreleme

Şifreli ses dağıtmanın iki yolu var ve ikisi aynı şey değil.

* **`king_pack`** tek bir arşiv dosyasıdır. Çalıştırılabilirin yanındaki bir
  `.dat`, her biri şifrelenmiş bütün varlıkları taşır.
* **`king_virtual_pack`** diskteki bir **klasördür** ve içindeki dosyalar tek tek
  şifrelenmiştir. Hiçbir şey paketlenmez; klasör hâlâ klasör gibi görünür ama
  içeriği anahtarsız okunamaz. Tek dosya yamalamak istediğinizde ya da
  geliştirme sırasında bir arşiv ayak bağı olacaksa bunu kullanın.

İkisi de aynı okuma API'sini sunar, yani kodunuzun geri kalanı hangisiyle
konuştuğunu hiç bilmek zorunda değildir.

### Arşiv kurmak

Önce `open()` gelir -- dosya yoksa oluşturur -- ve `add_file` **önce diskteki
kaynak yolunu, sonra paket içindeki adı** alır:

```angelscript
king_pack p;
p.open("game.dat", "kendi-anahtariniz");                  // oluştur ya da aç
p.add_file("build/music/theme.ogg", "music/theme.ogg");   // disk yolu, sonra iç ad
p.add_from_memory("answer=42", "config.txt");             // veri, sonra iç ad

set_default_pack(p);                 // isteğe bağlı: adsız yüklemeler buraya bakar
sound s;
s.load("music/theme.ogg");           // game.dat içinde bulunur
s.load("music/theme.ogg", p);        // ya da paketi açıkça verin
```

Aynı iki çağrı şifreli bir klasör kurar:

```angelscript
king_virtual_pack vp;
vp.open("sounds", "kendi-anahtariniz");        // klasör yoksa oluşturur
vp.add_file("build/step.ogg", "step.ogg");     // kopyalanır ve yolda şifrelenir
sound s;
s.load("step.ogg", vp);
```

### Okuma

```angelscript
bool   open(const string &in path_or_directory, const string &in key);
void   close();
bool   add_file(const string &in disk_path, const string &in internal_name);
bool   add_from_memory(const string &in data, const string &in internal_name);
uint64 get_file_count();
string get_file_name_at(uint64 i);
string get_file_content(const string &in name);   // çözülmüş
bool   file_exists(const string &in name);
uint64 get_file_size(const string &in name);
bool   extract_file(const string &in name, const string &in out_path);
string[]@ get_file_list();
```

`king_pack` bunun üstüne arşiv bakımı ekler:

```angelscript
bool   remove_file(const string &in name);   // girdiyi çıkarır; baytlar kalır
uint64 get_wasted_bytes();                   // bunun bıraktığı ölü ağırlık
bool   compact();                            // arşivi onsuz yeniden yazar
void   begin_batch();                        // aşağıya bakın
bool   end_batch();
bool   is_batching();
```

### Toplu ekleme

Her ekleme ya da silme, dizinin tamamını arşivin sonuna yazıp önceki kopyayı
olduğu yerde terk ederek biter. Birkaç bin dosyalık bir pakette o dizin yüz
kilobaytın çok üstündedir, yani art arda yirmi ses eklemek onu yirmi kez yazıp
on dokuzunu çöpe atar -- ve bir paketin ölü ağırlığı seslerden değil buradan
gelir.

```angelscript
p.begin_batch();
for (uint i = 0; i < files.length(); i++) p.add_file(files[i], names[i]);
p.end_batch();          // bütün grup için tek dizin yazımı
if (p.get_wasted_bytes() > 20 * 1024 * 1024) p.compact();
```

### Tek dosyalar

`king_encrypt_file` ve `king_decrypt_file` diskteki tek bir dosyayı şifreler.
İkisi aynı işlemdir -- anahtarlı bir XOR akışı -- yani hangisini olursa aynı
anahtarla iki kez çalıştırmak özgün baytları geri verir.

```angelscript
bool king_encrypt_file(const string &in src, const string &in dst, const string &in key);
bool king_decrypt_file(const string &in src, const string &in dst, const string &in key);
```

Şifreli ses çalmak için bunlara **gerek yok**: klasörü `king_virtual_pack` olarak
açın, motor okurken çözer. Bunları başka bir araç için diskte çözülmüş bir kopya
istediğinizde kullanın.

### Yanlış anahtar ne yapar

Hiç dramatik bir şey değil, ve asıl plan yapmanız gereken kısım bu. `open()`
yine başarılı olur ve dosya listesi yine okunur, çünkü adlar şifrelenmez --
yalnızca içerikler şifrelenir. `get_file_content()`'ten gelen gürültüdür ve
`sound.load()` bu gürültüyü tanınabilir bir ses dosyası olarak göremediği için
başarısız olur. **Başarılı bir `open()`'ı "dosya orada" diye okuyun, asla
"anahtar doğruydu" diye değil.**

---

## 12. `king_microphone`

```angelscript
king_microphone m;
m.sample_rate = 48000;    // bunları start() ÖNCESİ ayarlayın
m.channels = 1;
m.buffer_length = 2.0;    // saniye cinsinden kayıt tamponu
m.gain = 1.0;             // yakalanan örneklere uygulanan doğrusal çarpan
m.device = -1;            // -1 sistem varsayılanı demek

m.start();
string pcm = m.get_data();   // yalnızca son çağrıdan beri yeni olan
m.save("take.wav");
m.stop();
```

| Üye | Notlar |
|-----|--------|
| `bool start()` / `bool stop()` | kaydı başlatır ve bitirir |
| `bool active` | kayıtta |
| `bool is_recording()` | bayrağa değil cihaza sorar |
| `string get_data()` | **artımlı**: yalnızca önceki çağrıdan beri yakalanan PCM16 |
| `bool save(const string &in path)` | kayıt tamponunu wav'a yazar |
| `bool play_back()` / `bool play_back(mixer@)` | kendinizi duyun; isterseniz bir mixer üzerinden |
| `void stop_playback()` | dinlemeyi durdurur |
| `int sample_rate`, `int channels`, `float buffer_length`, `float gain`, `int device`, `float volume` | yapılandırma |

`sample_rate`, `channels` ve `buffer_length` kayıt tamponunu boyutlandırır ve
yalnızca kayıt başlarken okunur. Kayıt sürerken değiştirmek bir şey yapmaz:
durdurun, değiştirin, başlatın.

`get_data()`'in yalnızca yeni baytları döndürmesi onu ses kaynağı olarak
kullanılabilir kılan şeydir -- kare başına bir kez çağırır, sonucu kodlayıcıya
verirsiniz. Döngünüz, kayıt imleci okuma imlecini turlayacak kadar takılırsa
biriken kısım size karışık ve sırasız verilmek yerine atılır.

`play_back()` mikrofonu hoparlöre yönlendirir. Kulaklık takın; açık hoparlörde
bu bir geri besleme döngüsüdür. Dinleme `get_data()`'ten bağımsızdır, yani bir
ses sohbeti hem iletip hem yerel oyuncuya kendini duyurabilir.

---

## 13. Opus

Ses sohbetini karşılanabilir kılan şey Opus'tur: 20 ms'lik 48 kHz tek kanal PCM
1920 bayttır, Opus bunu 24 kbit/s'de yaklaşık 60 bayta indirir. Kararlı bir
tonla ölçüldüğünde bütün turun sıkıştırması 23 kat.

```angelscript
int enc = opus_encoder_create(48000, 1, 24000, 20);   // hız, kanal, bit hızı, çerçeve_ms
int dec = opus_decoder_create(48000, 1, 20);

string packets = opus_encode(enc, pcm);   // uzunluk önekli opus paketleri
string back    = opus_decode(dec, packets);

opus_encoder_destroy(enc);
opus_decoder_destroy(dec);
```

**Kimlikler pozitiftir. `0` çağrının başarısız olduğu anlamına gelir** --
negatif kimlik yoktur. Desteklenen örnekleme hızları Opus'un kendi hızlarıdır:
8000, 12000, 16000, 24000, 48000. Başka bir değer ya da ikiden fazla kanal `0`
döndürür.

`opus_encode` verdiğiniz her şeyi tamponlar ve yalnızca **tam** çerçeveleri
yayar; bu yüzden mikrofon yoklamasından gelen düzensiz parçaları doğrudan
verebilir, yine de düzgün paketler alırsınız. Yarım çerçeve hiçbir şey üretmez
ve bir sonraki sefere saklanır. Bu aynı zamanda çözülen uzunluğun, girdinizin
çerçeve sınırına aşağı yuvarlanmış hâli olduğu anlamına gelir.

Kodlayıcı ayarları, bilinmeyen kimlikte hepsi `false` döner:

```angelscript
bool opus_encoder_set_bitrate(int id, int bitrate);
bool opus_encoder_set_complexity(int id, int complexity);      // 0-10
bool opus_encoder_set_fec(int id, bool enable);                // ileri hata düzeltme
bool opus_encoder_set_dtx(int id, bool enable);                // sessizlikte iletimi kes
bool opus_encoder_set_packet_loss(int id, int percentage);
bool opus_encoder_set_signal(int id, int signal_type);         // 3001 konuşma, 3002 müzik
bool opus_encoder_reset(int id);
bool opus_decoder_reset(int id);
```

Varsayılanlar konuşma için ayarlıdır: 24 kbit/s, VBR, karmaşıklık 6, FEC açık,
DTX açık, %5 beklenen paket kaybı, konuşma sinyal türü.

Bozuk veri çökmek yerine boş dizge olarak çözülür; ona tam olarak böyle
davranmalısınız -- bölüm 15.

---

## 14. `sound_pool.nvgt`

`sound_pool`, çoğu oyunun ham `sound` sınıfı yerine konuştuğu yuva
yöneticisidir. Sabit sayıda yuva tutar, her sesin dünya konumunu ve menzil
kutusunu saklar, dinleyiciyi hareket ettirdiğinizde bütün yuvaları yeniden
konumlandırır.

```angelscript
#include "sound_pool.nvgt"
sound_pool pool;

int slot = pool.play_3d("wind.ogg", listener_x, listener_y, listener_z,
                        source_x, source_y, source_z, facing, true);

// kare başına bir kez
pool.update_listener_3d(me_x, me_y, me_z, facing);
```

### Çalma

```angelscript
int play_stationary(string filename, bool looping, bool persistent = false);
int play_1d(string filename, float listener_x, float sound_x, bool looping, ...);
int play_2d(string filename, float lx, float ly, float sx, float sy, bool looping, ...);
int play_3d(string filename, float lx, float ly, float lz,
            float sx, float sy, float sz, double rotation, bool looping, ...);
int play_extended_3d(/* yukarıdakiler artı menziller, ofset, pan, ses, perde, mixer, fx */);
```

Her biri bir yuva indeksi döndürür, boş yuva yoksa `-1`. *Stationary* bir sesin
hiç konumu yoktur: arayüz sesleri için kullanın.

`_extended_` sürümleri kaynağın çevresine bir **menzil kutusu** ekler --
`left, right, backward, forward, lower, upper`. Bir eksende kutunun içindeyken
ses o eksende dinleyiciyi takip eder; bir nehri ya da makine sırasını nokta
yerine çizgi gibi duyurmanın yolu budur.

### Yuva yaşam döngüsü

```angelscript
bool sound_is_active(int slot);
bool sound_is_playing(int slot);
bool pause_sound(int slot);       bool resume_sound(int slot);
void pause_all();                 void resume_all();
bool destroy_sound(int slot);     void destroy_all();
bool update_sound_position(int slot, int x, int y, int z);
bool update_sound_start_values(int slot, float pan, float volume, float pitch);
bool update_sound_range_3d(int slot, int left, int right, int back, int forward, int lower, int upper);
```

### Sahiplik

Yuvaları bir adla etiketleyip grup hâlinde işlem yapabilirsiniz:

```angelscript
pool.set_sound_owner(slot, "ambience", 1);
int s = pool.get_sound_by_owner("ambience", 1);
pool.destroy_sounds("ambience");
```

### Mesafe kapısı

```angelscript
pool.max_distance = 220;   // 0 kapıyı kapatır
```

Kapının dışındaki bir yuva ses tutamacını serbest bırakır ve yaklaştığınızda
geri alır; böylece yüzlerce ortam sesi olan bir harita yalnızca duyabildikleriniz
kadar kanal harcar.

**Kapı Manhattan mesafesini kullanır, motorun sönümlemesi ise Öklid.** 3B
çaprazda ikisi 1.73 kata kadar ayrışır, yani tam duyulabilir menzile kurulmuş
bir kapı, hâlâ duyulması gereken sesleri keser. Cömert ayarlayın: varsayılan
`volume_step` ile motor 125 birimde sessizliğe iner, dolayısıyla 220 civarı bir
kapı duyulabilir hiçbir sesi susturmayacağını garanti eder ve yalnızca asıl
işini yapar -- gerçekten uzaktakiler için kanal serbest bırakmak.

### Yapılandırma

```angelscript
pool.max_distance;              // kapı, birim
pool.volume_step;               // duyulabilir menzil = 125 / volume_step
pool.pan_step;                  // yalnızca HRTF kapalı yol
pool.behind_pitch_decrease;     // dinleyicinin arkasındaki kaynaklarda perde düşüşü
@pool.mixer = @some_mixer;      // bütün havuzu yönlendir
```

`behind_pitch_decrease` arkadaki kaynakların perdesini hafifçe düşürerek ön/arka
ipucu verir. Gerçek bir ipucudur ve gerçek bir bedeli vardır: perde sınırda
adım adım değişir ve o adım dalga formunda ölçülebilir. Sınırda ön/arka ipucu
yerine sessizlik istiyorsanız `0` yapın.

---

## 15. Ses sohbeti kurmak

Bu pakette hazır bir ses sohbeti sınıfı bilerek yok: her oyun oyuncularının
nerede olduğunu ve nasıl gruplandığını zaten bilir, bunu tahmin etmeye çalışan
bir yardımcı ayak bağı olur. Motorun verdiği şey dört parça ve bunlar yaklaşık
elli satırda birleşir.

```
mikrofon -> opus_encode -> ağınız -> opus_decode -> push_memory -> konumlandırılmış ses
```

Çalıştırılabilir, eksiksiz bir sunucu ve istemci `tests/net/` içinde. Buradaki
bir kod parçası yerine onları okuyun; aşağıdakiler, çalışan bir ses kanalını
çıtırdayandan ayıran birkaç karardır.

**Konuşmacı başına bir çözücü.** Opus çözücüsü paketler arasında durum taşır.
İki kişinin sesini tek çözücüden geçirmek ikisini birden bozar ve hasar çözücü
tekrar yakınsayana kadar sürer.

**Susturulmuş oyuncunun paketini çözmeyi asla atlamayın.** Paket atlamak o
çözücünün senkronunu bozar, susturmayı kaldırdığınızda çözücü toparlanana kadar
gürültü duyulur. Çözün, sonra PCM'i çöpe atın.

**Çözülemeyen paket atılır, büyütülmez.** Çözme hatasını "bu akış bozuldu,
yıkalım" diye okumak cezbedicidir. Değildir: güvenilmez bir kanalda tek bir
sırası bozuk ya da bozulmuş datagram normaldir. Akışı yeniden kurmak jitter
tamponunun yeniden dolmasına mal olur ve o boşluk tam olarak dinleyicinin
"kesildi" dediği şeydir. Paketi yok sayın ve devam edin.

**Gerçek zamanda ya da ondan biraz önde besleyin.** Alıcı, gönderici ne yaparsa
yapsın tam örnekleme hızında çalar; yani saniyede 50 yerine ortalama 45 çerçeve
gönderen bir kaynak tamponu düzenli aralıklarla boşaltır ve her yeniden dolduruş
duyulur bir tıktır. Mikrofon kendi saatidir ve bunu yanlış yapamaz; sentetik bir
kaynak yapar -- eğer temposunu her çerçeveden sonra bir zamanlayıcıyı sıfırlayarak
tutuyorsanız yapar. Başlangıçtan bu yana kaç çerçeve gerektiğini sayın.

**Sunucuda filtreleyin, istemcide değil.** Bir konuşmacıyı yalnızca duyabilecek
kadar yakındaki dinleyicilere aktarın. Her paketi her oyuncuya ileten bir
aktarıcı, odada üç kişiyle sorunsuz çalışır; otuz kişiyle kendi yukarı hattını
otuzla çarpar, istemciler gelenin neredeyse tamamını atar ve ardından gelen kayıp
sesin kopması olarak duyulur. `tests/net/` içindeki aktarıcı bu filtreyi
gösteriyor ve bir istemci menzil dışına çıktığında sustuğunu izleyebiliyorsunuz.

**Konuşmacıyı durdurmak.** Biri konuşmayı bıraktığında aç kalan bir akışı
çalışır bırakmak yerine sesini durdurun ya da kapatın. `close()` halka tamponunu
ve ona bağlı bütün DSP'leri serbest bırakır, yani uyguladığınız her şey --
efektler, yönlendirme -- bir sonraki konuşmada yeniden uygulanmalıdır. `stop()`
bunları korur ve motor yeni bir kanal açtığında geri takar, ama halka tampon
son konuşmanın kuyruğunu hâlâ taşır; bir sonraki paket gelmeden okuyucu tamponu
turlarsa o kuyruk tekrar duyulabilir. Bilerek seçin.

---

## 16. Ses düzeyi ve mesafe özeti

- **Ses düzeyi:** -100 dB (sessiz) ile 0 dB (tam) arası. Eski NVGT/BGT ölçeğiyle aynı ve geri okunur.
- **Mixer ses düzeyi:** -100 ile 0 dB.
- **Ana ses düzeyi:** 0 (sessiz) ile 100 (tam), doğrusal yüzde. 100 üstü kırpılır; gerçek yükseltme için pozitif dB'li bir `fader` efekti kullanın.
- **Mesafe:** varsayılan doğrusal modelde ses `125 / volume_step` birimde sessizliğe iner, yani `volume_step = 0.5` menzili ikiye katlar. `king_realistic_distance = true` bunu `1/r` eğrisine çevirir.
- **HRTF yolu:** yön geometriden ve HRTF'ten gelir; `pan_step`'e hiç bakılmaz. Yakın alanı `king_hrtf_blend_distance` ve `king_hrtf_near_radius` ile şekillendirin.
- **HRTF kapalı 3B yolu:** ancak `set_position()` en az bir kez çağrıldıktan sonra devreye girer. Düz bir FMOD rolloff kullanır, yani mesafe sönümlemesi tamamen motorun kendi hesabıdır.
- **2B / arayüz sesleri:** `set_position()` hiç çağrılmaz ve tam merkezde kalırlar.

---

## 17. Sık düşülen tuzaklar

Buradaki her madde `tests/` paketinin fiilen denediği bir şeydir.

1. **Ad alanı pragma'sını unutmak.** `#pragma namespace sound <ad>` olmadan eklentinin `sound` ve `mixer` türleri NVGT'nin yerleşikleriyle çakışır ve derleme `asALREADY_REGISTERED` ile düşer. Adın kendisi keyfîdir.
2. **Derlenmiş betik eklentiyi bulamaz.** NVGT eklentileri **çalıştırılabilirin yanındaki** `lib/` klasöründen yükler, kurulu NVGT'nizden değil. Yanında `lib/` olmayan bir klasöre derlenen betik hiçbir mesaj vermeden anında çıkar.
3. **`ARGS[0]` ilk argümanınız değildir.** O program yuvasıdır: yorumlanırken betiğin adı, derlendikten sonra boş dizge. Gerçek argümanlar `ARGS[1]`'den başlar.
4. **`play()` öncesi `pitch` yazmak hiçbir şey yapmaz.** Perde bir kanal özelliğidir ve ses çalana kadar kanal yoktur; o zamana dek `100` okunur. `slide_pitch`, `slide_pan` ve `slide_volume` da aynı sebeple `false` döner.
5. **`add_sound` / `remove_sound` çalan ses ister.** Canlı bir kanalı gruplar arasında taşırlar. Henüz başlamamış bir sesi yönlendirmek için `sound.set_mixer(mixer)` kullanın; o, yönlendirmeyi saklar ve kanal geldiğinde uygular.
6. **`set_fx`** zaten çalan bir seste sorunsuzdur, ama efektler kanala bağlıdır: `close()` onları yok eder ve "hangi efektler uygulandı" diye tuttuğunuz her önbellek kapattığınız anda geçersizdir.
7. **`king_system_update()`'i unutmak** 3B güncellemeleri ağır ya da donmuş gösterir. Kare başına bir kez çağırın.
8. **`set_listener`'ı ses başına çağırmak.** Son çağrı kazanır. Ana döngünüzden kare başına bir kez kullanın.
9. **Dönüşü radyana çevirmek.** Dönüş zaten derecedir.
10. **HRTF'siz stereo dosyayı 3B konumlandırmak.** FMOD'un klasik 3B'si stereoyu tek kanala indirir. Ya HRTF kullanın ya da tek kanalı kabul edin.
11. **Paket başına Opus kodlayıcı oluşturmak.** Bir kez oluşturun, tekrar kullanın; ve `0` kimliğinin "çağrı başarısız" demek olduğunu unutmayın -- kimlikler daima pozitiftir.
12. **Kayıt sürerken `mic.sample_rate` değiştirmek.** O değer kayıt başlarken okunur. Durdurun, değiştirin, başlatın.

---

## 18. Test paketi

`tests/` klasöründe motorun her alanı için birer tane, on altı bağımsız betik
var. Her biri kontrol başına bir satır ve bir özet yazar, yani bir gerileme
hiçbirini okumadan görünür:

```
nvgt.exe tests\01_playback_unpacked.nvgt      birini çalıştır
tests\run_all.cmd                             hepsini çalıştır
```

| Betik | Kapsamı |
|-------|---------|
| `01_playback_unpacked` | yükleme, çalma, duraklatma, arama, uzunluk, konum, kapatma |
| `02_encryption_unpacked` | `king_encrypt_file` ve şifreli tekil dosyaları sanal paketle çalmak |
| `03_pack_file` | `.dat` kurmak, listelemek, çıkarmak, silmek, ölü alan, sıkıştırma, toplu ekleme |
| `04_pack_playback` | şifreli arşivden doğrudan yükleme ve akış |
| `05_volume_pan_pitch` | birimler, aralıklar, kırpma, neyin geri okunduğu |
| `06_sliding` | ses, pan ve perde kaymaları ve bayrakları |
| `07_hrtf_3d` | dinleyici, HRTF anahtarları, yakın alan ayarı, konumlandırma |
| `08test_sound_pool` | yuvalar, mesafe kapısı, sahiplik, duraklat/sürdür/yok et |
| `09_microphone_record` | yapılandırma, artımlı yakalama, wav'a kaydetme |
| `10_microphone_monitor` | kendini duyma, kazanç, mixer üzerinden dinleme |
| `11_mixer_reverb` | yönlendirme, iç içe geçme, reverb ön ayarları, dürtü yanıtıyla konvolüsyon |
| `12_fx_chain` | yirmi altı efektin hepsi, üst üste binme, `$id` ile yerinde güncelleme, kaldırma |
| `13_system_eq_capture` | cihazlar, ana ses düzeyi, ana EQ, motor çıkışını kaydetme |
| `14_opus_codec` | kodlayıcı ve çözücü ayarları, çerçeveleme, gidiş-dönüş |
| `15_push_stream_voice` | `push_memory` ve yerel mikrofon-hoparlör ses döngüsü |
| `16_environment` | duvarlar, malzemeler, oklüzyon kontrolleri, sıfırlama |

`tests/net/` bunlara, bütün hattı gerçek bir ağ bağlantısı üzerinden taşıyan
küçük bir ses aktarma sunucusu ve istemcisi ekler. Kendi README'sine bakın.

Mikrofon isteyen testler giriş cihazı yoksa `SKIP` yazıp geçer, yani paket
mikrofonsuz bir makinede de anlamlıdır.

---

## 19. Bu pakette ne var

```
lib/king_audio_engine.dll     eklenti
lib/fmod.dll                  FMOD Core
lib/phonon.dll                Steam Audio (HRTF veri kümesini taşır; büyüktür)
sound_pool.nvgt               üst seviye yuva yöneticisi
king_audio_engine_TR.html     bu belgenin tarayıcıda gezilebilir hâli
king_audio_engine_EN.html     İngilizcesi, aynı şekilde
king_audio_engine_TR.md       HTML'in üretildiği markdown -- düzenlenecek olan bu
king_audio_engine_EN.md       ve bu
tools/build_html.py           markdown'ı düzenledikten sonra HTML'i yeniden üretir
tests/                        test paketi, ağ üzerinden ses için tests/net/
demo/playground.nvgt          etkileşimli oyun alanı: dolaşıp her ayarı
                              duyun, ya da "demo" argümanıyla klavyede kimseye
                              ihtiyaç duymayan bir tur çalıştırın
```

Üç DLL de zorunludur. Eklenti diğer ikisini adıyla çağırır ve biri eksikse NVGT
onu yükleyemez.

---

## 20. Durum

| Özellik | Durum |
|---------|-------|
| WAV / OGG / MP3 / FLAC çalma | var |
| Akış ve `push_memory` PCM | var |
| 3B konumlandırma, HRTF'li ve HRTF'siz | var |
| Yakın alan yön ayarı | var |
| Mixer hiyerarşisi ve yönlendirme | var |
| Algoritmik reverb ve dürtü yanıtıyla konvolüsyon | var |
| Kimlikle yerinde güncellenen yirmi altı DSP efekti | var |
| Ana EQ ve ana ses düzeyi | var |
| Şifreli arşivler ve şifreli klasörler | var |
| Mikrofon yakalama ve canlı dinleme | var |
| Gömülü Opus kodlayıcı ve çözücü | var |
| Kayıtlı geometriden oklüzyon | var |
| Motorun kendi çıkışını wav'a kaydetme | var |
