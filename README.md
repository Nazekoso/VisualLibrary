# Visual Library

Cuatro aplicaciones nativas de Windows (x64), gratuitas y de código abierto. Cada una funciona por su cuenta. ([English below](#in-english))

| Aplicación | Qué hace |
|---|---|
| **Visual Library** | Instala, actualiza, repara, abre y desinstala las otras tres. Nada más |
| **Lummy Visual** | Reproduce vídeo y reúne vídeos en colecciones |
| **Sonata Visual** | Reproduce música y edita etiquetas |
| **Framed Visual** | Muestra, reúne en álbumes y edita imágenes |

**Estado: beta.** Se pueden usar, pero todavía pueden tener fallos. No hay ninguna versión estable.

## Instalar

1. Entra en [Releases](https://github.com/Nazekoso/VisualLibrary/releases) y abre la publicación más reciente de **Visual Library**.
2. Descarga `VisualLibrary.exe`, ábrelo y elige las aplicaciones.

Se instalan solo para tu usuario y no piden permisos de administrador. Después cada aplicación avisa cuando tiene una versión nueva y se actualiza ella misma, sin tocar tu biblioteca ni tus preferencias.

Los programas no llevan certificado de firma de código, que es de pago. Por eso Windows SmartScreen o el antivirus pueden avisar. Cada publicación incluye el SHA-256 del archivo para comprobarlo.

## Privacidad

Sin cuentas, publicidad ni telemetría. La única conexión es la consulta de versiones a GitHub, una vez al día, y se puede desactivar en Preferencias. Tus archivos nunca salen del equipo.

## Compilar

Con Windows 10 u 11 x64, Visual Studio Build Tools 2022 (C++ x64), CMake, Ninja y Git:

```powershell
scripts\fetch-deps.ps1
scripts\build.ps1
```

Más detalles en [docs/BUILD.md](docs/BUILD.md).

## Documentos

- [Compilar](docs/BUILD.md)
- [Versiones, publicaciones y actualizaciones](docs/RELEASES.md)
- [Arquitectura](docs/ARCHITECTURE.md)
- [Pruebas: qué está comprobado y qué no](docs/TESTS.md)
- [Pendiente](docs/ROADMAP.md) y [continuidad](docs/CONTINUITY.md)
- [Dependencias](docs/DEPENDENCIES.md) y [componentes de terceros](THIRD_PARTY.md)
- [Cómo colaborar](CONTRIBUTING.md) y [seguridad](SECURITY.md)

## Créditos

- **Idea, dirección y decisiones de producto:** [Nazekoso](https://github.com/Nazekoso).
- **Desarrollo con inteligencia artificial.** Este proyecto se ha desarrollado con asistencia de IA: Claude, de Anthropic, mediante Claude Code. La IA ha escrito la mayor parte del código, las pruebas y la documentación, siguiendo las indicaciones del autor. Los commits hechos con ella lo indican.
- **Bibliotecas:** libVLC (VideoLAN), TagLib, miniaudio, libogg, libvorbis, libopus, opusfile (Xiph.Org), libjxl, Highway, Brotli y skcms. Versiones, licencias y código fuente en [THIRD_PARTY.md](THIRD_PARTY.md).
- **Tecnologías de Windows:** Win32, Direct2D, DirectWrite, DirectComposition, DWM, Media Foundation, WIC, WASAPI, WinHTTP, CNG y SQLite.
- **Herramientas:** MSVC, CMake, Ninja, Git, PowerShell, Python, GitHub Actions y GitHub CLI.

## Licencia

[MIT](LICENSE). Puedes usar, estudiar, modificar y distribuir el código. Las bibliotecas de terceros conservan la suya.

---

## In English

Visual Library is a set of four free, open source native Windows (x64) apps: an installer, a video player (Lummy Visual), a music player (Sonata Visual) and an image viewer and editor (Framed Visual). They are in **beta**, in Spanish and English. Get `VisualLibrary.exe` from [Releases](https://github.com/Nazekoso/VisualLibrary/releases). Each app updates itself from GitHub; there are no accounts, ads or telemetry.

**Made with AI assistance.** The project is directed by [Nazekoso](https://github.com/Nazekoso) and developed with Claude (Anthropic) through Claude Code, which wrote most of the code, tests and documentation.

MIT licence. Issues and pull requests are welcome in either language: see [CONTRIBUTING.md](CONTRIBUTING.md).
