# king_audio_engine

NVGT için FMOD Core API tabanlı ses motoru eklentisi. MiniAudio'nun yerini almak üzere tasarlandı; 3B ses konumlandırması için Steam Audio (Phonon) HRTF binaural spatializasyon, yüksek kaliteli FMOD efektleri ve gömülü Opus codec içerir.

## Kurulum ve Kullanım

Script başında:

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine
```

Derleme:

```
scons release/lib/king_audio_engine.dll
```

## Koordinat Sistemi

- NVGT: X = sağ, Y = ileri, Z = yukarı
- FMOD (dahili): X = sağ, Y = yukarı, Z = ileri
- Dönüşüm motor içinde otomatik yapılır. Script'te NVGT koordinatlarını olduğu gibi kullanın.
- Rotasyon **derece** cinsindendir (radyan değil).

## Hızlı Başlangıç

```angelscript
sound s;
s.load("footstep.ogg");
s.play();

// 3B konumlandırma
set_listener(player_x, player_y, player_z, player_rotation);
s.set_position(player_x, player_y, player_z, sound_x, sound_y, sound_z, player_rotation);

// Her frame sonunda bir kez çağır
king_system_update();
```

## API Özeti

### Global Fonksiyonlar

| Fonksiyon | Açıklama |
|-----------|----------|
| `bool SOUND_AVAILABLE` | Motor başlatıldı mı |
| `float sound_master_volume` | Master ses (0–100) |
| `void set_listener(x, y, z, rotation)` | Global dinleyici konumu ayarla |
| `void king_system_update()` | Frame başına bir kez çağır (FMOD_System_Update) |
| `float listener_x/y/z/rotation` | Dinleyici konumunu oku |
| `bool king_global_hrtf` | Tüm seslerde HRTF aç/kapa |
| `bool king_realistic_distance` | Gerçekçi mesafe azalması |
| `float hrtf_near_field_radius` | HRTF yakın alan yarıçapı |
| `float hrtf_dead_zone` | HRTF ölü bölge yarıçapı |
| `void sound_master_eq(low, mid, high)` | 3-band EQ (dB) |
| `float sound_master_eq_low/mid/high` | EQ bantlarını tekil oku/yaz |
| `uint sound_output_device` | Çıkış cihazı seçimi |
| `string[]@ sound_output_devices` | Çıkış cihazı listesi |
| `uint sound_input_device` | Mikrofon cihazı seçimi |
| `string[]@ sound_input_devices` | Giriş cihazı listesi |

### `sound` sınıfı

Yükleme:

```angelscript
bool load(const string &in filename, king_pack@ pack = null);
bool load(const string &in filename, king_virtual_pack@ pack);
bool load_url(const string &in url);
bool stream(const string &in filename, king_pack@ pack = null);
bool load_samples(array<int16>@ samples, int sample_rate = 44100, int channels = 1);
bool load_pcm(const string &in data, int sample_rate = 44100, int channels = 1);
bool push_memory(const string &in data, bool end_stream = false, int pcm_rate = 0, int pcm_channels = 0);
bool close();
```

Çalma:

```angelscript
bool play(bool reset_loop_state = true);
bool play_wait();
bool play_looped();
bool pause();
bool stop();
bool seek(float position);
```

Durum (property):

```angelscript
bool active, playing, paused;
bool sliding, pan_sliding, pitch_sliding, volume_sliding;
float length, position;            // milisaniye
float pitch, pan, volume;          // volume: -100..0 dB
const string loaded_filename;
```

Slide (kayan değişim):

```angelscript
bool slide_pitch(float hedef, uint ms);
bool slide_pan(float hedef, uint ms);
bool slide_volume(float hedef, uint ms);
```

Konumlandırma ve efektler:

```angelscript
bool set_position(float lx, float ly, float lz,
                  float sx, float sy, float sz,
                  float rotation = 0, float pan_step = 1, float volume_step = 1);
void set_hrtf(bool enable = true);
bool set_mixer(mixer@ m = null);
int  set_fx(const string &in fx, int index = -1);
void set_length(float length = 0);
```

### `mixer` sınıfı

Ses kanal gruplama, reverb, HRTF ve efekt yönlendirme için kullanılır.

```angelscript
mixer m;
m.set_reverb_preset("cave", 0.0, -80.0);
m.set_fx("compressor:threshold=-12,ratio=4");

sound s; s.load("a.ogg"); s.set_mixer(m); s.play();
```

Başlıca metotlar:

- `add_sound(sound@)`, `remove_sound(sound@)`
- `add_mixer(mixer@)`, `remove_mixer(mixer@)`, `set_mixer(mixer@)`
- `set_reverb(decay_time, wet, dry, diffusion, density, early_delay, late_delay, hf_reference, hf_decay_ratio, low_shelf_freq, low_shelf_gain, high_cut, early_late_mix)`
- `set_reverb_preset(preset, wet, dry)` — FMOD preset adları
- `remove_reverb()`
- `set_convolution(filename, wet, dry, linked)` — IR (WAV) dosyasıyla konvolüsyon reverb
- `set_hrtf(bool)`, `set_position(...)`, `set_fx(...)`
- pitch/pan/volume property + slide varyantları

### FX (Efekt) Sistemi

`set_fx("name:param=value,param=value")` formatı. `index = -1` yeni efekt ekler, `>= 0` belirli slotu günceller.

Kullanılabilir efektler: `reverb`, `freeverb`, `echo`, `echo4`, `itecho`, `chorus`, `flange`, `distortion`, `lowpass`, `lowpass_simple`, `itlowpass`, `highpass`, `highpass_simple`, `bandpass`, `compressor`, `limiter`, `normalize`, `pitchshift`, `tremolo`, `delay`, `parameq`, `three_eq`, `multiband_eq`, `fader`, `volume`, `lvolume`, `oscillator`.

> **Önemli:** `set_fx` mutlaka `load()` sonrası, `play()` öncesi çağrılmalıdır — `load()` önceden kurulmuş efektleri yok eder.

### Paket Sistemi (`king_pack`, `king_virtual_pack`)

Şifrelenmiş ses paketleri. `king_pack` disk dosyası, `king_virtual_pack` bellekte.

```angelscript
king_pack p;
p.open("sounds.pack", "gizli_anahtar");
sound s; s.load("music/theme.ogg", p);
```

Ortak metotlar: `open(file, key)`, `close()`, `add_file(name, path)`, `add_from_memory(name, data)`, `file_exists(name)`, `get_file_size(name)`, `get_file_content(name)`, `extract_file(name, out_path)`, `get_file_count()`, `get_file_name_at(i)`, `get_file_list()`.

Yardımcılar: `set_default_pack(pack)`, `king_encrypt_file(in, out, key)`, `king_decrypt_file(in, out, key)`.

### `king_microphone`

Gerçek zamanlı mikrofon yakalama ve oynatma.

```angelscript
king_microphone mic;
mic.sample_rate = 48000;
mic.channels = 1;
mic.start();
mic.play_back();               // canlı dinleme
// string data = mic.get_data();
// mic.save("kayit.wav");
mic.stop();
```

Property'ler: `active`, `device`, `volume`, `sample_rate`, `channels`, `buffer_length`, `gain`.
Metotlar: `start`, `stop`, `play_back`, `play_back(mixer@)`, `stop_playback`, `save`, `get_data`, `is_recording`.

### Sound Environment (Phonon akustik)

Duvar/zemin bazlı oklüzyon ve yansıma kurgusu.

```angelscript
sound_environment_add_wall(minx, maxx, miny, maxy, minz, maxz, "concrete", 1);
sound_environment_add_platform(minx, maxx, miny, maxy, minz, maxz, "wood", 2);
sound_environment_add_material("metal", 0.1, 0.05, 0.02, 0.5, 0.0, 0.0, 0.0);
sound_environment_commit();
```

Ek fonksiyonlar: `sound_environment_remove_wall(id)`, `sound_environment_reset()`, `sound_environment_check_wall(lx,ly,lz,sx,sy,sz)`, `sound_environment_debug()`, `SOUND_ENVIRONMENT_ACTIVE` property.

### Opus Codec (VoIP)

ID bazlı, thread-safe Opus 1.3.1 codec. Varsayılanlar VoIP'e ayarlı: VBR, FEC, DTX, complexity 6, 24 kbps, %5 packet loss.

```angelscript
int enc = opus_encoder_create(48000, 1, 24000, 20);
int dec = opus_decoder_create(48000, 1, 20);

string packet = opus_encode(enc, pcm_16bit_data);
string pcm    = opus_decode(dec, packet);

// float varyantı
float[] samples = ...;
string p = opus_encode_float(enc, samples);
float[] out;
int n = opus_decode_float(dec, p, out);

opus_encoder_destroy(enc);
opus_decoder_destroy(dec);
```

Encoder kontrol: `opus_encoder_set_bitrate/complexity/fec/dtx/packet_loss/signal(id, ...)`, `opus_encoder_reset(id)`. Decoder: `opus_decoder_reset(id)`.

## Ses ve Mesafe Modeli

- **Sound volume:** -100 dB (sessiz) … 0 dB (tam). Legacy dB uyumlu.
- **Mixer volume:** -100 … 0 dB.
- **Master volume:** 0 (sessiz) … 100 (tam), lineer.
- `set_volume` FMOD'a doğrudan yazmaz — `set_position` çağrısında `base_volume_db` ile mesafe azalması birleştirilerek uygulanır. Bu sayede kullanıcı sesi ile mesafe azalması çakışmaz.

## Mimari Notlar

- Tüm `CreateSound` çağrıları `FMOD_2D` bayrağıyla yapılır; stereo kaynaklar yükleme sırasında mono'ya düşürülmez. `play()` kanalı 2D'ye sabitler.
- `set_position` kendi başına FMOD dinleyicisini değiştirmez ve `System_Update` çağırmaz — `set_listener` + `king_system_update` kombinasyonu tek çağrı garantisi sağlar. Birden çok sound_pool aynı frame'de güncellenirken dinleyici çakışması önlenir.
- HRTF DSP oluşturulurken sessiz bir buffer ile "prime" edilir; ilk frame'deki artefaktlar bu şekilde engellenir. Mesafe 0'da ve `spatialBlend=0` durumunda Steam Audio atlanır, stereo pass-through yapılır.
- HRTF olmayan 3B yol sadece `positioned=true` olduğunda etkinleşir; UI sesleri yanlışlıkla 3B olmaz.
- Master EQ BASS varsayılanlarıyla uyumlu: low=250 Hz, high=4000 Hz, tüm gain'ler 0 dB.

## Dosya Yapısı

| Dosya | İçerik |
|-------|--------|
| `king_audio_engine.cpp` | Plugin giriş noktası ve AngelScript kaydı |
| `king_common.h` | Ortak header'lar, paket sistemi, globaller |
| `king_init.h` | FMOD/Phonon init/shutdown |
| `king_sound.h` | `king_sound` sınıfı |
| `king_mixer.h` | `king_mixer` sınıfı |
| `king_fx.h` | 27+ DSP efekti |
| `king_hrtf.h` | Steam Audio HRTF DSP |
| `king_environment.h` | Phonon akustik simülasyon |
| `king_microphone.h` | Mikrofon yakalama |
| `king_opus.h` | Gömülü Opus codec |
| `king_slide.h` | Slide interpolasyonu |
| `fmod/` | FMOD Core API header'ları |
| `opus/` | Opus 1.3.1 kaynak kodu (statik derlenir) |

## Bilinen Durum

- ✅ Ses yükleme, streaming, 3B konumlandırma, HRTF
- ✅ Mixer, reverb (preset + özel), FX zinciri
- ✅ Mikrofon giriş, Opus codec
- ✅ Sound environment (duvar/materyal)
- ⚠️ Convolution reverb — IR veri üzerinde crash; inceleme gerekli
- ⚠️ Phonon akustik simülasyonda yükseklik algısında sorun — revize edilecek

## Sık Karşılaşılan Tuzaklar

1. `set_fx` mutlaka `load()` sonrası, `play()` öncesi.
2. Rotasyon **derece** — `calculate_theta()` gibi radyan sarmalayıcı KULLANMA.
3. `set_position` sadece sesin konumunu günceller; dinleyiciyi `set_listener` ile ayarla, frame sonunda `king_system_update()` çağır.
4. Stereo dosya 3B konumlandırılıyorsa HRTF kullan; FMOD'un kendi 3B panning'i stereo'yu mono'ya indirger.
