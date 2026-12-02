# RIFFTONE — kurulum

Depoda yalnızca kaynak kod var; derlenmiş `.exe` ve `tools/` içindeki
üçüncü parti araçlar (ffmpeg, yt-dlp) bilerek eklenmedi.

## Gerekenler

1. **MinGW-w64 / gcc** (Windows): `gcc` komutu PATH'te olmalı.
2. **ffmpeg.exe** ve **yt-dlp.exe**: `tools\` klasörüne kopyalayın.
   - ffmpeg: https://www.gyan.dev/ffmpeg/builds/ (essentials)
   - yt-dlp: https://github.com/yt-dlp/yt-dlp/releases

## Derleme

```
gcc -O2 -o tonx.exe tonx.c -lm
gcc -O2 -o tonx_server.exe tonx_server.c -lws2_32
```

veya `BASLAT.bat` dosyasına çift tıklayın (derler + sunucuyu açar).

## Çalıştırma

```
tonx.exe                          komut satırı yardımı
BASLAT.bat                        tarayıcı arayüzü (http://127.0.0.1:8765)
```
