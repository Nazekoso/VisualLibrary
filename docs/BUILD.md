# Compilar

Hace falta Windows 10 u 11 x64, Visual Studio Build Tools 2022 (C++ x64), CMake, Ninja y Git. Python, para algunas pruebas.

```powershell
scripts\fetch-deps.ps1     # una vez: descarga las dependencias en versiones fijadas y las comprueba
scripts\build.ps1          # out\Release\bin\<aplicación>\
scripts\build.ps1 -Debug   # out\Debug, separado del anterior
```

## Una sola aplicación

| Aplicación | Orden |
|---|---|
| Visual Library | `scripts\build.ps1 -Target VisualLibrary` |
| Lummy Visual | `scripts\build.ps1 -Target LummyVisual` |
| Sonata Visual | `scripts\build.ps1 -Target SonataVisual` |
| Framed Visual | `scripts\build.ps1 -Target FramedVisual` |
| Actualizador y desinstalador | `scripts\build.ps1 -Target Update,Uninstall` |

Antes de empaquetar, compila todo.

## Paquetes

```powershell
scripts\package.ps1             # builds\ : aplicaciones, instalador y paquetes firmados
scripts\package.ps1 -Unsigned   # sin la clave de firma, para probar
```

Guarda la carpeta `builds` anterior en `backups\`. Tarda alrededor de minuto y medio, casi todo en comprimir Lummy.

Cómo publicar: [RELEASES.md](RELEASES.md).
