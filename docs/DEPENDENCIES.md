# Dependencias

Las descarga `scripts/fetch-deps.ps1`, que comprueba el commit o el SHA-256 de cada una.

| Biblioteca | Versión | Origen | Usada por | Enlace |
|---|---|---|---|---|
| libVLC | 3.0.24 | NuGet `VideoLAN.LibVLC.Windows` (sin sufijo GPL) | Lummy | DLL separadas |
| miniaudio | 0.11.26 | github.com/mackron/miniaudio | Sonata | estático |
| TagLib | 2.3.2 | github.com/taglib/taglib | Sonata | estático |
| libogg | 1.3.6 | github.com/xiph/ogg | Sonata | estático |
| libvorbis | 1.3.7 | github.com/xiph/vorbis | Sonata | estático |
| libopus | 1.6.1 | github.com/xiph/opus | Sonata | estático |
| opusfile | 0.12 | github.com/xiph/opusfile | Sonata | estático |
| libjxl, con brotli, highway y skcms | 0.13.0 | github.com/libjxl/libjxl | Framed | estático |

De Windows se usan Media Foundation, WIC, SQLite (`winsqlite3`), WinHTTP, Cabinet y CNG.

- AAC, ALAC y WMA necesitan Media Foundation, que falta en las ediciones N de Windows.
- HEIC y algunos RAW necesitan las extensiones de la Microsoft Store.
