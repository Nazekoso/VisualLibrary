# Pruebas

Comprobado el 23 de diciembre de 2026 en Windows 11 x64, un solo equipo.

```powershell
out\Release\Tests\AudioTests.exe out\media   # motor de sonido y etiquetas
out\Release\Tests\FolderTests.exe           # carpetas, subcarpetas y colecciones
out\Release\Tests\EditTests.exe <carpeta vacía> <JPEG con giro EXIF>   # editor de fotos
out\Release\Tests\AssocTests.exe          # «Abrir con»: registra tipos inventados en HKCU, mira lo que ofrece Windows y lo borra todo
python Tests\check_texts.py           # todos los textos existen en los dos idiomas
python Tests\release_server.py "builds\Visual Library\packages" --kbps 4000 --cut 6000000 --cuts 2
```

Los archivos de `out\media` y `out\music` se generaron para estas pruebas y no están en Git.
El último es un servidor local lento y con cortes. `scripts\ui_drive.py` maneja una aplicación y guarda capturas.

## Motor del instalador: PackageTests

```powershell
scripts\build.ps1 -Debug -Target PackageTests
out\Debug\Tests\PackageTests.exe out\pt      # medio minuto; trabaja solo dentro de esa carpeta
```

Pasan sus 52 comprobaciones: firma, cortes, pausa, cancelar, paquetes dañados, archivos en uso, corte a mitad del cambio de versión, reparación, desinstalación, lista de publicaciones, betas, vuelta a la versión anterior, dos instalaciones a la vez y sustitución de Visual Library.

Algunos antivirus lo retiran con un nombre genérico, porque es un programa sin firmar que descarga, copia y abre ejecutables. Por eso no entra en la compilación normal.

## Comprobado

**Visual Library**, siempre dentro de una carpeta de pruebas:
- Reconoce las tres aplicaciones. Instala solo las elegidas y solo descarga esas.
- Dos cortes de conexión seguidos, pausa, continuar, cancelar y aprovechar lo ya descargado.
- Actualizar. Un paquete dañado se rechaza, su versión anterior se queda y las demás se instalan.
- Lista de aplicaciones manipulada: rechazada.
- Aplicación con archivos dañados: detectada y reparada. Aplicación abierta: avisa y ofrece cerrarla.
- Desinstalar desde Visual Library y con el desinstalador. Un archivo ajeno en la carpeta se conserva.
- Tema claro y oscuro, español e inglés, ventana pequeña.

**Actualizaciones**, de la 0.3.0 a una versión de prueba, con un servidor local que hace de GitHub:
- Lummy: aviso, descarga con progreso, cierre, instalación, reapertura y mensaje final. Ajustes intactos.
- Sonata, con música sonando: espera a que se cierre la aplicación y la sesión continúa donde estaba.
- Framed, con una versión rota a propósito: recupera la anterior, la abre y explica lo ocurrido.
- Visual Library: se sustituye a sí misma y se vuelve a abrir.

**Desde GitHub**, dentro de una carpeta de pruebas: descargar `VisualLibrary.exe` 0.3.0, instalar las tres aplicaciones y actualizar las cuatro a la 0.3.1 desde su propio aviso. Los ajustes se conservan.

**Lummy Visual**: 14 vídeos (H.264, HEVC, AV1, VP9, MPEG-1, 2 y 4, WMV, FLV, MOV), controles, pantalla completa, videoteca, subtítulos SRT, archivo dañado.

**Sonata Visual**: FLAC, MP3, Ogg, Opus, AAC, ALAC, WMA, WAV y AIFF, unión sin pausas, biblioteca, búsqueda, cola, ecualizador, sesión recuperada, modo exclusivo, canción dañada. Editar etiquetas de la canción que está sonando.

**Framed Visual**: 18 imágenes (JPEG, PNG, APNG, GIF, BMP, TIFF de varias páginas, WebP, AVIF, JPEG XL, SVG, ICO), una de 96 megapíxeles, una dañada, presentación, información.

**Carpetas en las tres**: subcarpetas anidadas, varias carpetas añadidas, volver, buscar en todo, reproducir o presentar una carpeta entera, ventana estrecha, tema claro e inglés.

**Colecciones, álbumes y listas**: crear, cambiar nombre, eliminar, añadir archivos y carpetas, favoritos con el corazón, elementos que ya no existen, reproducir desde una colección, ventana estrecha, tema oscuro y español.

**Editor de fotos**: automático, ajustes, filtros, enderezar, perspectiva, girar, reflejar, recortar, comparar, deshacer, salir sin guardar, guardar una copia, guardar encima y volver a la original (idéntica byte a byte), avisos con animaciones, SVG e imágenes enormes, ventana mínima.

## Sin comprobar

- Editor: fotos hechas con un móvil o una cámara de verdad, y Ctrl+Z, Ctrl+Y y Ctrl+S con el teclado.

- Instalación real en Windows: menú Inicio, lista de aplicaciones instaladas y desinstalación desde Configuración.
- Actualizar una aplicación instalada en una carpeta que pide permisos de administrador.
- Disco lleno y corte de luz durante una instalación.
- Sonido escuchado: las pruebas se hicieron en silencio. Fundido, cambio de dispositivo y teclas multimedia.
- HEIC y RAW, copiar al portapapeles, arrastrar y soltar.
- Reordenar, importar y exportar listas. Bandeja del sistema.
- Varios monitores con distinta escala, Narrador, Snap Layouts, suspensión, Windows 10 y otros equipos.

## 0.4.0

- «Abrir con»: una copia instalada en `out\assoc-real` se registró con `--register`; Windows ofreció Lummy Visual para .mp4 y .mkv, y «Reproducir con Lummy Visual» en las carpetas. Después `AssocTests unregister` lo quitó todo sin tocar las otras entradas de .mp4.
- Sonata: letras en ventana ancha y estrecha siguiendo la canción, cola que sigue con música parecida, temporizador «al final de la canción» que pausa, página de inicio y marca de la canción que suena.
- Lummy: vista previa en la barra de tiempo, miniaturas que se mueven al pasar el puntero y captura de fotograma en Imágenes.
- Framed: flechas a los lados, botón Editar, tres archivos abiertos por separado que llegan juntos («1 de 3»).
- Las tres: hoja de atajos con F1 y con ?, cuadrículas que entran escalonadas.
- Desde GitHub, en la carpeta de pruebas de la 0.3.1: «Actualizar todo» dejó las tres en 0.4.0 y Visual Library se actualizó a sí misma y se volvió a abrir.

## 0.5.0

- «Abrir con» con copias instaladas de Sonata y Framed: Windows las ofreció para .mp3, .flac, .m3u, .jpg, .png y .heic, con «Añadir a la cola» y las carpetas. Después se quitó todo.
- Recientes: una foto abierta con la copia registrada apareció en la carpeta Recientes de Windows.
- Lummy: repetición A-B dibujada en la barra, capítulos de un MKV de prueba con su nombre en la vista previa, ventana pequeña encima con sus controles.
- Sonata: mini reproductor con portada, controles y tiempo; la canción recuperada al abrir muestra su letra o el aviso de que no tiene.
- Framed: arrastrar la foto pasa a la siguiente; Supr pide confirmación y la mueve a la papelera (probado con copias).
- Las tres: menú lateral que se desliza, onda al pulsar, tema claro en ventana pequeña.
- Desde GitHub, en la carpeta de pruebas de la 0.4.0: «Actualizar todo» dejó las tres en 0.5.0 y Visual Library se actualizó a sí misma a la 0.5.0. La 0.4.0 anuncia la 0.5.0 sin la palabra beta, como se esperaba (lee la marca de GitHub, no la etiqueta).

## 0.5.1

- Sonata con el ecualizador abierto: antes un clic en la barra de tiempo de detrás saltaba de 0:04 a 0:22; ahora no pasa nada. Los controles del ecualizador y su lista de ajustes siguen funcionando.

## 0.5.2

- Instalación real en el ordenador de pruebas: Sonata y Framed nuevas y Lummy (instalada antes solo para el usuario) quedaron en Archivos de programa\Visual Library. Lummy dejó la carpeta antigua, sus entradas del usuario y su acceso; conservó biblioteca y ajustes. Entradas en HKLM, acceso directo en el menú Inicio común.
- Menú real «Abrir con» del Explorador (leído con AssocTests menu): Lummy Visual en .mp4, Sonata Visual en .flac y Framed Visual en .jpg.
- No comprobado: el aviso de permiso de Windows. Ese ordenador tiene el control de cuentas desactivado, así que no salió.
- PackageTests: la primera ejecución en una carpeta nueva falló 4 casos con acceso denegado (ya pasaba en la 0.5.0, parece el antivirus); las siguientes pasaron.
