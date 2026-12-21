# Third-party components / Componentes de terceros

The code of this repository is under the MIT licence. The applications also include the libraries below, unmodified, under their own licences. No copy of them is stored in the repository: `scripts/fetch-deps.ps1` downloads the pinned versions from their official sources. The full licence texts travel in the `licences` folder of each application.

El código de este repositorio usa la licencia MIT. Las aplicaciones incluyen además estas bibliotecas, sin modificar y con su propia licencia.

| Library | Version | Licence | Used by | Source code |
|---|---|---|---|---|
| libVLC (VideoLAN) | 3.0.24 | LGPL 2.1 or later | Lummy Visual | https://code.videolan.org/videolan/vlc/-/tree/3.0.24 |
| TagLib | 2.3.2 | MPL 1.1 (also offered under LGPL 2.1) | Sonata Visual | https://github.com/taglib/taglib/tree/v2.3.2 |
| miniaudio | 0.11.26 | MIT-0 or public domain | Sonata Visual | https://github.com/mackron/miniaudio |
| libogg | 1.3.6 | BSD 3-Clause | Sonata Visual | https://github.com/xiph/ogg |
| libvorbis | 1.3.7 | BSD 3-Clause | Sonata Visual | https://github.com/xiph/vorbis |
| libopus | 1.6.1 | BSD 3-Clause | Sonata Visual | https://github.com/xiph/opus |
| opusfile | 0.12 | BSD 3-Clause | Sonata Visual | https://github.com/xiph/opusfile |
| libjxl | 0.13.0 | BSD 3-Clause | Framed Visual | https://github.com/libjxl/libjxl |
| Highway | with libjxl | BSD 3-Clause (also Apache 2.0) | Framed Visual | https://github.com/google/highway |
| Brotli | with libjxl | MIT | Framed Visual | https://github.com/google/brotli |
| skcms | with libjxl | BSD 3-Clause | Framed Visual | https://skia.googlesource.com/skcms |

## libVLC and the LGPL

- Lummy Visual uses the official `VideoLAN.LibVLC.Windows` package, the one published without GPL modules, as separate and unmodified DLL files. Anyone can replace `libvlc.dll`, `libvlccore.dll` and the `plugins` folder with their own compatible build.
- Some modules of that package still declare the GPL in their own text (`dolby_surround_decoder`, `headphone_channel_mixer`, `remoteosd`). They are not needed and `cmake/stage_vlc.cmake` leaves them out, together with encoders, network access and other parts that a player of local files does not use.
- VLC and libVLC are trademarks of VideoLAN. This project is not related to VideoLAN nor endorsed by it.

## Notes

- The codecs themselves (H.264, HEVC, AAC) may be covered by patents in some countries.
- This list is a technical inventory, not legal advice.
