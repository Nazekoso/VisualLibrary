# Versiones, publicaciones y actualizaciones

## En resumen

- Cada producto tiene su propia versión, su etiqueta y su publicación en GitHub. Publicar uno no obliga a publicar los demás.
- Etiqueta: `<producto>-v<versión>-<canal>`, por ejemplo `lummyvisual-v0.3.0-beta`. Sin canal es una versión estable.
- GitHub guarda el código y los archivos. La firma se hace en el ordenador de quien publica.

## Sacar una versión nueva

1. Sube la versión del producto en `CMakeLists.txt` (`V_LummyVisual`, `V_SonataVisual`, `V_FramedVisual` o `V_VisualLibrary`). Solo la del que cambia.
2. Escribe sus novedades en `release.json`, en español y en inglés. Dos frases: es lo que se lee en el aviso.
3. Compila, prueba y empaqueta:

   ```powershell
   scripts\build.ps1
   scripts\build.ps1 -Debug -Target PackageTests
   out\Debug\Tests\PackageTests.exe out\pt
   scripts\package.ps1
   ```

4. Guarda el cambio y súbelo: `git commit`, `git push`. Espera a que la acción **build** termine bien.
5. Publica:

   ```powershell
   scripts\publish.ps1                        # lo que aún no esté publicado
   scripts\publish.ps1 -Product LummyVisual   # solo una aplicación
   ```

`publish.ps1` no sigue si hay cambios sin guardar o sin subir, y comprueba la firma antes de enviar nada. Después, la acción **check release** descarga lo publicado y lo vuelve a comprobar.

GitHub tarda alrededor de un minuto en enseñar la publicación a las aplicaciones.

Un paquete ya publicado no se cambia. Si tiene un fallo, se publica otro con una versión mayor.

## Beta y estable

`set(CHANNEL beta)` en `CMakeLists.txt` marca las cuatro como beta. En GitHub salen como *pre-release*.

Para una versión estable se deja `set(CHANNEL)` vacío y se publica con `scripts\publish.ps1 -Stable`. **Solo con permiso del dueño del proyecto.** Sin `-Stable`, el guion se niega.

En Preferencias, «Versiones de prueba» decide si se ofrecen betas. Está activado mientras la aplicación instalada sea una beta. Con él desactivado solo se ofrecen estables.

## Qué contiene una publicación

| Archivo | Qué es |
|---|---|
| `LummyVisual-0.3.0-x64.cab` | La aplicación completa. En Visual Library es `VisualLibrary.exe` |
| `catalog.json` | Producto, versión, tamaño, SHA-256 y novedades |
| `catalog.sig` | Firma ECDSA P-256 de `catalog.json` |

`package.ps1` deja además en `builds\Visual Library` el instalador con todos los paquetes al lado, para instalar sin Internet.

## Cómo se actualiza una aplicación

1. **Consulta.** A los 15 segundos de abrirse y luego una vez al día pide a la API pública de GitHub la lista de publicaciones. No envía ningún dato del usuario. Elige la versión más alta de su producto y comprueba la firma.
2. **Aviso.** Enseña la versión instalada, la nueva y las novedades, con «Actualizar ahora» y «Recordar más tarde» (vuelve a avisar al día siguiente).
3. **Descarga** en segundo plano, solo por HTTPS. Si se corta, continúa donde iba. Comprueba tamaño y SHA-256.
4. **Instalación.** La aplicación se cierra y `Update.exe`, un programa aparte, vuelve a comprobar todo, extrae al lado la versión nueva y cambia una carpeta por otra. Nunca escribe sobre archivos en uso. Si hay un vídeo o una canción en marcha, espera a que se cierre la aplicación.
5. **Vuelta.** Abre la versión nueva y la vigila diez segundos. Si termina con error, recupera la anterior y lo explica.

Los ajustes y las bibliotecas están en otra carpeta (`%LOCALAPPDATA%\<nombre>`) y no se tocan. Dos instalaciones de la misma aplicación no pueden ir a la vez. Solo pide permisos de administrador si la carpeta donde está instalada los necesita, y solo para ese momento.

Visual Library se actualiza igual. Como es un solo archivo, el ejecutable nuevo sustituye al antiguo.

Una copia que se usa sin instalar no se actualiza sola: avisa y lleva a la página de descargas.

### Por qué un sistema propio

Se miraron las soluciones existentes en diciembre de 2026:

| Opción | Por qué no |
|---|---|
| [WinSparkle](https://github.com/vslavik/winsparkle) (MIT) | Avisa, descarga y comprueba, pero la instalación la hace un instalador externo: no aporta el cambio seguro ni la vuelta atrás. Trae su propia ventana |
| [Velopack](https://github.com/velopack/velopack) (MIT) | Completo, pero sustituye al instalador, a la estructura de carpetas y a los paquetes. Habría dos sistemas o habría que retirar Visual Library |
| WinGet | Depende de publicar en su catálogo y no permite avisos dentro de la aplicación |

Visual Library ya tenía un motor probado con firma, descarga reanudable, cambio de carpeta y reparación. Se ha reutilizado ese motor. La red, el cifrado y la descompresión son de Windows (WinHTTP, CNG y Cabinet).

## Volver a una versión anterior

- **Para un usuario:** descarga el `.cab` de la versión que quiera junto con su `catalog.json` y su `catalog.sig` en una carpeta. En Visual Library, Preferencias, «Origen de las aplicaciones», elige esa carpeta. Desinstala la aplicación, conservando los datos, y vuelve a instalarla. Para que no se actualice otra vez, desactiva «Buscar automáticamente».
- **Para retirar una versión mala:** publica cuanto antes una mayor con el código anterior. Borrar la publicación (`gh release delete <etiqueta>`) evita que se ofrezca, pero no cambia los equipos que ya la tienen.
- **El código** de cada versión está en su etiqueta: `git checkout lummyvisual-v0.3.0-beta`.

## Clave de firma

`keys\release.key` firma los catálogos. Está cifrada para el usuario de Windows que la creó y Git la ignora. No se sube a GitHub, tampoco como secreto de Actions: así, quien entre en la cuenta no puede enviar actualizaciones falsas. Por eso las publicaciones se hacen desde un ordenador y no desde Actions.

**Si se pierde, las aplicaciones instaladas rechazarán cualquier versión futura** y habrá que repartirlas de nuevo. Guarda una copia protegida con contraseña fuera de este ordenador:

```powershell
scripts\move-signing-key.ps1 -Export D:\visual-library.vlkey
```

## Trabajar desde otro ordenador

1. Instala Git, [GitHub CLI](https://cli.github.com), CMake, Ninja, Python y Visual Studio Build Tools 2022 con C++ x64.
2. Entra en GitHub y descarga el proyecto:

   ```powershell
   gh auth login
   gh repo clone Nazekoso/VisualLibrary
   ```

3. Dentro de la carpeta, `scripts\fetch-deps.ps1` y `scripts\build.ps1`.
4. Para publicar, trae la clave: `scripts\move-signing-key.ps1 -Import D:\visual-library.vlkey`. Sin ella se puede compilar y probar, y empaquetar con `scripts\package.ps1 -Unsigned`.

Para usar otro repositorio, cambia `repository.txt` y crea una clave propia con `scripts\new-signing-key.ps1`.

## Probar una actualización sin publicarla

```powershell
python Tests\release_server.py builds\releases --kbps 3000
```

Hace de GitHub en el propio ordenador. En el `settings.ini` de la aplicación pon `source=http://127.0.0.1:8765/releases`. Con `--data-dir=<carpeta>` todo queda dentro de esa carpeta.

## GitHub Actions

| Acción | Cuándo | Qué hace |
|---|---|---|
| build | Cada cambio en `main` y cada propuesta | Compila las cuatro, pasa las pruebas, abre y cierra cada programa y guarda 14 días los paquetes sin firmar |
| check release | Al publicar | Descarga la publicación y comprueba firma, tamaño y SHA-256 |

Usan los equipos estándar de GitHub, gratuitos en repositorios públicos.

- La publicación del instalador (Visual Library) no se marca como «pre-release» para que GitHub la muestre en la portada. Sigue siendo beta: las aplicaciones lo saben por el final `-beta` de la etiqueta.

- Cada aplicación lleva su propio número de versión, como en las suites de Adobe: solo sube de versión la que cambia. Un arreglo en el código compartido se publica solo en las aplicaciones en las que se nota.

- Desde la 0.5.2 las aplicaciones se instalan para todo el equipo en Archivos de programa\Visual Library (registro en HKLM). Visual Library pide permiso de administrador al instalar, actualizar o desinstalar. Una instalación antigua solo del usuario aparece con «Actualizar» y se mueve, conservando biblioteca y ajustes. Visual Library sigue en la carpeta del usuario.
