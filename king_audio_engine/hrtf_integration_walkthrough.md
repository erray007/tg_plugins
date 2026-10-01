# King Audio Engine - Steam Audio (HRTF) Entegrasyonu Çözüm Raporu

Bu belge, NVGT içerisinde çalışan `king_audio_engine` eklentisine ait Steam Audio (Binaural HRTF) yapılandırması üzerinde karşılaşılan arızaların ve onarım adımlarının teknik özetini yansıtmaktadır.

## Tamamlanan Kritik Onarımlar (Fixes)

### 1. DSP Buffer Çöp Veri (Sessizlik) Kayması Patlaması
- **Sorun**: Steam Audio (HRTF) açıldığı an FMOD sesi aniden tamamen kısmakta ve sadece normal sesi vermekteydi.
- **Neden**: FMOD'un her arabelleğe gönderdiği veri uzunluğu (Örnek: `frames`) bazen sabit 512 olan boyutundan küçük olduğunda artan kısmı Steam Audio'nun çöple (NaN: Not a Number) doldurması, FMOD'u çökerterek kanalı otomatiğe alıp sessize sokuyordu.
- **Çözüm**: `hrtf_dsp_process` fonksiyonunda `numSamples` sadece gelen çerçeve (frames) sayısına dinamik olarak eşitlenerek FMOD'un güvenliği sağlandı.

### 2. IPLHRTFSettings Başlangıç Sessizlik Engeli
- **Sorun**: Buffer hatası geçilmesine rağmen oyun ortamında HRTF yönlerinden ses hiç duyulamıyordu.
- **Neden**: Steam Audio C-API'sinde (Sürüm 4) `IPLHRTFSettings` C++ boşluk argümanıyla (`{}`) çağrıldı. Bu da eklentinin **ses düzeyini (volume = 0.0f)** algılamasına yol açtı.
- **Çözüm**: Ayarlamalar bölümüne mekanik olarak `hrtf_settings.volume = 1.0f;` komuti işlenerek Steam Audio çıkışı manuel yetkilendirildi.

### 3. Başlangıçta 0 Merkez Hissi (FMOD Ön-Bellek Senkronizasyonu)
- **Sorun**: Kodlama üzerinden ses uzağa konmuş (5, 5, 5 vb) olsa da oyun başlangıcında tam yanımızdaymış gibi konumlandırılıyordu; ta ki okçu yürüme tuşlarına ilk defa basılana dek.
- **Neden**: C++ ortamında betikten gelen `set_position()` komutu eğer kanal (play) öncesi gelirse NVGT onu henüz kanalın içine bağlamayı reddediyor (çünkü FMOD henüz açılmamış oluyordu). Ses oynatılırken ise eski önbelleği tetikleyen bir kod mevcut değildi.
- **Çözüm**: `play()` ve `play_looped()` içerisine, HRTF DSP C++ bağlanmasının hemen sonrasına `set_position(lst_x ...)` (önbellekten hafıza geri çekme ve flush işlemi) kalıcı olarak bağlandı.

### 4. Steam Audio Koordinat Ekseni Terslenmesi
- **Sorun**: İleri basıldığında ses sanki bize yakınlaşıyor (Geri geliyor), Geri basıldığında da uzaklaşıyordu.
- **Neden**: NVGT kütüphanesinde ileri hareket +Y iken, Steam Audio matematik kütüphanesinde İleri -Z'yi temsil eden `Sağ El Kuralı` baz alınıyordu.
- **Çözüm**: İki evrenin ekseni `hrtf_direction.dir_z.store(-local_y);` kullanılarak manuel olarak bağlandı (tersleme kapatıldı). Ayrıca mesafe hissiyatı logaritmik düşüş ve agresif kısma ayarlarıyla HRTF için doğal evren standartlarına getirildi.

### 5. Windows DLL Görev Yöneticisi Asılı Kalması (Loader Lock Deadlock)
- **Sorun**: Ana pencereden ESC diyip çıkılsa bile NVGT "background process" olarak asla kapanmıyor, ölüm döngüsüne giriyordu.
- **Neden**: Eklenti (`king_audio_engine.dll`) kendi motoruna `std::atexit` vererek işletim sistemine asılıyordu. İşletim sistemi bu komutu (Thread'leri) "Windows DLL Loader Lock" denilen bir sistem güvenliği nedeniyle kapattırmıyordu. İşletim sistemi ve FMOD birbirini bekleyerek kilitleniyordu (Deadlock Crash).
- **Çözüm**: `atexit` görev kilitçileri kaldırıldı. Statik bellek tipleri C++ Pointer bellek sızıntı korumalarıyla değiştirilerek işletim sisteminin kapatırken anında C++'i de askıya alıp kopyalaması sağlandı.

## Test Yöntemi
`interactive_hrtf_test.nvgt` adı altında NVGT içerisinde objeye (5, 5, 5 koordinatına) dinamik yaklaşma imkânı veren bir test hazırladık ve eklentinin DLL modülünü her hata yakasında konsolda (`scons no_stubs=1`) saniyeler içinde derleyerek bütün aşamaları FMOD'un içinde başarıyla sentezledik.
