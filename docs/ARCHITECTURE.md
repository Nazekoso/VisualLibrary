# Arquitectura

C++20, Win32, Direct2D, DirectWrite, DirectComposition y DWM. Sin marcos de interfaz ni navegador integrado.

```
Shared/            biblioteca estática que se enlaza dentro de cada ejecutable
  DesignSystem/          ventana, dibujo, tema, controles, menús, diálogos, accesibilidad
  CommonInfrastructure/  preferencias, registro, cola de reproducción, utilidades
  Localization/          textos comunes en español e inglés
  WindowsIntegration/    diálogos, carpetas vigiladas, miniaturas, controles multimedia
  Updates/               aviso, descarga y ajustes de las actualizaciones
LummyVisual/       vídeo, sobre libVLC
SonataVisual/      música: decodificadores, mezclador, salida WASAPI, biblioteca SQLite
FramedVisual/      imágenes: WIC, libjxl y SVG de Direct2D
VisualLibrary/     Downloader (red), Installer (catálogo, instalación, desinstalador, interfaz) y Updater (Update.exe)
Tests/             pruebas y servidor local de descargas
```

Ninguna aplicación carga archivos de otra ni comparte datos con ella. Lo común se copia dentro de cada ejecutable al compilar.

## Interfaz

- Cada aplicación define `kApp` (nombre, versión, color) y una clase derivada de `AppBase`. `Shell` lleva la ventana.
- La interfaz es inmediata: `Draw` describe cada fotograma. Solo se dibuja cuando algo cambia o se anima.
- Las bibliotecas se recorren como están en el disco. La lógica (`ListFolder`) y el aspecto (`FolderPath`, `FolderGrid`) son comunes; cada aplicación pone sus archivos y su cuadrícula. Lo que se añade a una de las tres se añade a las otras dos.
- El menú lateral (`SideBar`) y las colecciones (`Collections`, `CollectionTools`) también son comunes. Una colección es una lista de direcciones en `collections.txt`: nunca copia, mueve ni borra archivos. Sonata usa sus listas de reproducción para lo mismo.
- En Lummy el vídeo está en su propia ventana y los controles se componen encima con transparencia y desenfoque.

## Editor de fotos de Framed

- `Edit.cpp` son las cuentas, sin interfaz: `Develop` (color, luz, filtros), `Reshape` (recorte, giro, perspectiva) y `SavePicture`. `Editor.h` es la pantalla.
- En pantalla se trabaja con una copia de 1600 px como máximo. Al guardar se repiten los mismos cambios sobre la foto completa.
- «Guardar en esta foto» copia antes la original a `originals`, en los datos de Framed. Si no puede, no guarda. Se conserva la fecha, la cámara y el resto de los datos de la foto.
- Al guardar, los colores pasan a sRGB.

## Datos de cada aplicación

En `%LOCALAPPDATA%\<nombre>`: `settings.ini`, `app.log` y la biblioteca. El registro no guarda nombres de archivos multimedia.
Con `--data-dir=<carpeta>` todo eso va a otra carpeta. Visual Library, además, instala dentro de ella y no toca el registro de Windows ni el menú Inicio, y así se prueba.

## Visual Library

1. Lee `catalog.json` y `catalog.sig`. Sin una firma válida (ECDSA P-256) de la clave incluida en el programa, no sigue.
2. Descarga solo lo elegido, por HTTPS, con reanudación y reintentos. HTTP solo se acepta en `localhost`.
3. Comprueba tamaño y SHA-256 del paquete antes de abrirlo.
4. Extrae a una carpeta provisional junto al destino y la cambia de nombre al final. Si algo falla, vuelve la anterior.
5. Escribe `install.txt` con los archivos instalados. Desinstalar borra solo esos: lo que el usuario haya dejado en la carpeta se queda.

Origen de las descargas: el elegido en Preferencias o, si no hay, las publicaciones del repositorio escrito en `repository.txt`. Si no se puede llegar a él, la carpeta `packages` junto al programa.

Se instala por usuario en `%LOCALAPPDATA%\Programs\Visual Library`, sin permisos de administrador, servicios ni asociaciones de archivos.

## Actualizaciones

`Shared/Updates` consulta, avisa y descarga dentro de cada aplicación. `Update.exe` va en la carpeta de cada una y hace el cambio cuando la aplicación está cerrada, con el mismo motor que Visual Library (`vl_core`). El funcionamiento completo está en [RELEASES.md](RELEASES.md).
