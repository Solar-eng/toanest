# Toanest (TONX v0.6) — Şarkıdan gitar tonu çıkarımı → Line 6 Helix (`.hlx`)

Saf C (C99), harici bağımlılığı olmayan komut satırı aracı.
Bir şarkıyı (veya gitar kaydını) dinler, gitarın bulunduğu saniyeleri ayırır,
spektral zarftan ton karakterini çıkarır ve doğrudan **HX Edit**'in açtığı
`.hlx` preset dosyasını üretir. Müşteriye verilecek ton raporu ve gitar izi de
yanında çıkar.

## Arayüz (Toanest)

Klasördeki **`BASLAT.bat`** dosyasına çift tıkla → tarayıcıda `http://127.0.0.1:8765` açılır
(açılışta Toanest yazısı gelir, tıklayınca veya ~3 sn sonra stüdyo görünür):

1. Şarkıyı kutuya sürükle veya tıkla-seç — **WAV, MP3, M4A, OGG, FLAC** — ya da
   **YouTube bağlantısı** sekmesine link yapıştır (ses `tools/yt-dlp.exe` ile indirilir,
   `tools/ffmpeg.exe` ile WAV'a çevrilir).
2. Preset adı ve hedef cihazı seç (IR kabin ve gitar izi seçenekleri).
3. **Tonu çıkar** → ton profili, amfi/kabin zinciri, gain/EQ düğmeleri, **güven** göstergesi,
   spektral zarf grafiği görünür. Kayıtta belirgin gitar yoksa sayfa bunu kırmızı uyarıyla söyler.
4. İndir: **.hlx preset**, **müşteri raporu (TXT)**, **gitar izi (WAV — sayfada dinlenebilir)**.

### Kayıt klasörü (çıktı yeri)

Preset ve yanındaki dosyalar proje klasörüne değil, seçtiğiniz **kayıt klasörüne** yazılır.
Arayüzde "Kayıt klasörü" alanına yolu yazıp **Kaydet**'e basın; **Aç** klasörü Explorer'da açar.
Her analiz kendi alt klasörüne yazılır:

```
<kayıt klasörü>\<preset adı>\
    <şarkı>.hlx              Helix preseti
    <şarkı>_rapor.txt        müşteri raporu
    <şarkı>_gitar_izi.wav    çıkarılan gitar izi
    <şarkı>.json             ham analiz
```

Varsayılan kayıt klasörü `C:\Users\<kullanıcı>\Documents\Toanest`, ayar `ayarlar.txt`
(`cikti=...`) dosyasında tutulur. Klasör yoksa otomatik oluşturulur.

Arayüzü `tonx_server.exe` sunar (C, WinSock, ek kütüphane yok). Yalnızca 127.0.0.1'e bağlanır,
dosyalar bilgisayardan dışarı çıkmaz. Analiz `tonx.exe`'yi çalıştırır; ikisi de aynı klasörde olmalı.

## Derleme

```
gcc -O2 -o tonx.exe tonx.c -lm
gcc -O2 -o tonx_server.exe tonx_server.c -lws2_32
```

(Windows'ta MinGW/UCRT gcc ile test edildi: `gcc 16.2.0`.)

## Kullanım

```
tonx <sarki.wav> [-o cikti.hlx] [-outdir klasor] [-n "Preset Adi"]
                 [-dev hxstomp|hxstomp_xl|helix|helix_lt|native]
                 [-ir] [-wav gitar_izi.wav] [-sheet rapor.txt] [-csv] [-json rapor.json] [-v]
```

| Seçenek | Ne yapar |
|---|---|
| `-o` | çıktı preset dosyası (varsayılan: `<outdir>/<giris>.hlx`) |
| `-outdir` | bütün çıktıların yazılacağı klasör — yoksa (alt klasörleriyle) oluşturulur |
| `-n` | preset adı |
| `-dev` | hedef cihaz (varsayılan `hxstomp`) — doğru `device` id, DSP yolu ve snapshot sayısı |
| `-ir` | mikrofon/IR kabin blokları (daha gerçekçi kabin) |
| `-wav` | çıkarılan gitar izini WAV olarak yaz (müşteriye dinletmek/kanıt için) |
| `-sheet` | müşteri raporu (metin): profil, amfi, ayarlar, analiz özeti, kullanım adımları |
| `-csv` | analiz değerlerini CSV olarak ekrana yazar |
| `-json` | arayüzün okuduğu JSON rapor |
| `-v` | ayrıntılı çıktı |

Örnek:

```
tonx sarki.wav -n "Solo Tonu" -dev helix_lt -outdir "D:\Musteri\Solo" -sheet rapor.txt -wav gitar.wav
```

`-outdir` verildiğinde `-o`, `-sheet`, `-json`, `-wav` ile verilen yolların yalnızca **dosya adı**
kısmı kullanılır; hepsi o klasöre yazılır.

Girdi: WAV (16/24/32-bit PCM veya 32-bit float, mono/stereo). Arayüz MP3/M4A/OGG/FLAC dosyalarını
`tools/ffmpeg.exe` ile WAV'a çevirir; CLI yalnızca WAV alır.

## Yardımcı araçlar (`tools/`)

| dosya | ne için | yoksa |
|---|---|---|
| `ffmpeg.exe` | MP3/M4A/OGG/FLAC → WAV, dinleme örneği | yalnızca WAV yüklenebilir |
| `yt-dlp.exe` | YouTube (ve desteklediği siteler) bağlantısından ses | YouTube sekmesi hata verir |

YouTube tarafı değişince `tools\yt-dlp.exe -U` ile güncelle.

## Çalışma akışı

1. **Gitar izolasyonu**
   - Stereo ise **yan (L−R) sinyal** kullanılır; ortada duran vokal ve kick büyük ölçüde elenir.
   - Tüm şarkı 4096 örnekli, %50 örtüşmeli çerçevelere bölünür. Her çerçeve şu skorla puanlanır:
     150–1200 Hz (gitar bandı) enerji payı, harmonik oran (tonluluk), spektral merkezin
     gitar aralığında olması, yerel ortalamaya göre **atak** (gitar vuruşu) ve **periyodiklik**
     (spektrumdaki tepe enerjisi payı — gürültü, vuruş ve konuşmayı eler).
   - En iyi %25'lik dilim analiz edilir; şarkının tamamının ortalaması değil, gerçekten
     "gitar gibi" olan saniyeler kullanılır.
2. **Özellik çıkarımı** — 6 bant enerjisi (80…5000 Hz), eğim, spektral merkez, düzlük,
   sıfır geçiş oranı, crest, RMS, temel frekans, harmonik oran, gitar bandı payı.
3. **Sınıflandırma** — sertlik skoru (0…1'e yakın ölçekte) hesaplanır; eşikler arasında
   **yumuşak geçiş** vardır. Böylece "Rock %29 + Hi-Gain %71" gibi ara tonlar gerçek ara
   değer üretir (amfi modeli tek olmak zorunda olduğu için baskın model seçilir, gain/EQ karışımdan gelir).
4. **EQ geri çıkarımı** — ölçülen bant eğrisinden profilin varsayılan eğrisi çıkarılır,
   kalan sapma `bass / mid / treble / presence` düğmelerine dağıtılır.
5. **Güven** — `gitara benzerlik` (periyodiklik, harmonik oran, bant payı, düzlük, spektral merkez)
   ve bunlardan `güven` (0…1) hesaplanır. Benzerlik 0.46'nın altındaysa preset "referans" olarak
   yazılır, arayüz ve rapor bunu açıkça bildirir.
6. **`.hlx` üretimi` — `schema: L6Preset`, `version: 6`; `dsp0`: giriş → [drive] → amfi → kabin → çıkış,
   snapshot 1 "TAM TON", 2 "RITIM", 3 "SOLO" (cihazın sınırına kadar).

## Doğrulama

- Çıktı `python -c "import json; json.load(open('x.hlx'))"` ile geçerli JSON olarak doğrulandı.
- HX Stomp seçildiğinde `device: 2162694`, tek DSP yolu, 3 snapshot; Helix seçildiğinde
  `device: 2162689`, iki DSP yolu, 8 snapshot üretildiği kontrol edildi.
- Üretilen dosyanın gerçek cihazda/HX Edit'te açılması test edilmedi — Line 6 formatı
  resmî olarak yayınlanmıyor, alan adları gerçek presetlerden çıkarıldı.

## Bilinen sınırlar

- Gitar izolasyonu **kaynak ayrıştırma (stem separation) değil**: yan kanal + çerçeve seçimi.
  Gitar tamamen ortada ve vokal yanlardaysa karışabilir. Gerçek ayrıştırma için
  demucs/Spleeter gibi bir model gerekir (harici bağımlılık).
- Gitar yoksa bile bir preset üretilir (referans); güven skoru ve uyarı bunu belirtir.
- Eşikler sentetik ve demo kayıtlarla kalibre edildi (gürültü 0.34, tek nota 0.74, gitar karışımı 0.95).
- Sınıflandırma sentetik/kalibre edilmiş kayıtlara göre ayarlandı; gerçek şarkılarla
  A/B geri bildirimi geldikçe eşikler iyileştirilmeli.
- Amfi/kabin model adları (`HD2_…`) HX Edit 3.x'in model kimlikleri; eski firmware'de
  bazıları farklı adla görünebilir.

## Dosyalar

- `tonx.c` — v0.5 kaynak (bu sürüm, `-outdir` destekli)
- `tonx_server.c` — arayüzü sunan yerel web sunucusu
- `ui/index.html` — arayüz (tek dosya)
- `tools/` — `ffmpeg.exe`, `yt-dlp.exe`
- `tonx_v01.c`, `tonx_v02.c` — eski sürüm kaynakları (yedek)
- `tonx_backup_v04.c`, `tonx_server_backup_v04.c`, `ui/index_backup_v04.html` — v0.4 yedeği
- `tonx.exe` — derlenmiş çalıştırılabilir
- `t_metal.hlx` — örnek referans preset

## .hlx neden acilmiyordu (v0.5 duzeltmesi)

HX Edit / Helix Native "unable to import this preset because it contains
unrecognized models" hatasi iki sebepten geliyordu:

1. **Yanlis model adlari.** Presetlerde `HD2_DistFuzzBender`,
   `HD2_AmpRevvGenRed`, `HD2_CabMicIr_8x10SVBeastWithPan` gibi Line 6'in
   tanimadigi isimler yaziliyordu. Artik `tonx.c` icinde line6.com model
   listesinin tamami (`HX_MODELS`, 681 model) var ve yazilan her model adi
   bu listede aranip dogrulaniyor; listede olmayan model yazilirsa program
   uyari veriyor.
2. **Fazla parametreler.** Her amfiye ayni 10 parametre yaziliyordu
   (Essex A30'da `Mid` yok, Badonk'ta `Hum` yok vb.). Artik parametreler
   modelin gercekten kabul ettikleriyle sinirli.

Ek olarak: profil tablosundaki kabinler amfinin kendi kabini oldu; IR
karsiligi olmayan profillerde (fuzz, bass, clean) `-ir` verilse bile kabin
modeli kullaniliyor. `build_sha` alani gercek HX Edit gibi bos birakildi.

## Ton dogrulugu: internet arastirmasi (v0.6)

Ses analizi tek basina tahmin oldugu icin artik ikinci bir kaynak var:
**YouTube/forum notlari**. Sunucu `research` alani gonderildiginde
`tools\yt-dlp.exe` ile videoyu arar (indirmez), baslik + aciklamayi alir,
icinden `gain 6/10`, `gain: 0.7`, "5150", "Recto", "Marshall" gibi ifadeleri
cikarir ve `research_ref.txt` yazar. `tonx.exe -ref` bu dosyayi okur:

* gain: analiz %60 + referans %40 (referans analizle uyumluysa guven artar)
* amfi ipucu: analizden en fazla 2 profil uzaktaysa profil degistirilir
  (celisen uzak tahminler yok sayilir)
* guven skoru: referans uyumu %30 agirlikla yukseltilir

Kullanim:
```
tonx.exe sarki.wav -ref notlar.txt
```
`notlar.txt` bicimi: `gain=0.62;amfi=5150` satirlari, `#` ile yorum.

Arayuzde bunu otomatik yapmak icin: `GET /api/research?q=<sorgu>`
ve analizde multipart `research=<sorgu>` alani.


## Sanatçı stilleri (`-style`)

Arayüzde "Sanatçı stili" veya komut satırında `-style gojira|petrucci|henson`.
Neural DSP Archetype eklentileri Helix'te çalışmaz; bunun yerine en yakın Helix amfi/kabin/efekt zinciri kurulur. Gain ve EQ şarkı analizinden gelir, stilin aralığına sıkıştırılır.

| Stil | Amfi | Zincir |
|---|---|---|
| gojira | Bogner Überschall (German Ubersonic) + 4x12 Uber V30 | Gate, Scream 808, EQ, oda reverb |
| petrucci | Mesa Mark IV Lead (Cali IV Lead) + 4x12 Cali V30 | Gate, comp, Minotaur, EQ, tape delay, plate |
| henson | Archetype Lead (düşük gainde Essex A30) + Cali V30 | Gate, comp, Kinky Boost, EQ, Adriatic delay, hall |


## Neural DSP eklenti presetleri (`-plugin`)

`tonx song.wav -dev gojira|petrucci|henson` hedef cihaz olarak Archetype eklentisini seçer ve yalnızca eklentinin preset dosyasını (`.xml`) yazar. Arayüzde "Hedef cihaz" listesinden seç.

- Şablon, eklentinin `C:\ProgramData\Neural DSP\<eklenti>\Default.xml` dosyasıdır; eklenti kurulu değilse uyarı verir.
- Dosya JUCE ikili biçimindedir. Yalnızca amfi kanalı, gain, bass/mid/treble/presence, gate, delay ve reverb değerleri değişir; geri kalanı şablonla aynıdır.
- Çıktıyı eklentinin `User` preset klasörüne kopyalayıp eklentiden yükle.

## Şarkı adından ton (`-song`)

Ses analizi artık varsayılan akış değil. `tonx -song "Metallica - Master of Puppets" -dev hxstomp` şarkıyı `songs.txt` veritabanında arar:

1. Sanatçı + şarkı eşleşirse o satırın profil, gain ve EQ değerleri kullanılır.
2. Sadece sanatçı eşleşirse (`sanatçı | *`) sanatçının genel tonu kullanılır.
3. Hiçbiri yoksa rock varsayılanı kullanılır ve raporda belirtilir.

`songs.txt` satır biçimi: `sanatçı | şarkı | profil | gain | bass | mid | treble | presence | not`. Kendi şarkılarını bu dosyaya ekleyebilirsin. Veritabanındaki ekipman bilgisi (amfi/gitar) genel bilgidir; knob değerleri tahmindir, kendi gitarına göre ince ayar gerekir.
