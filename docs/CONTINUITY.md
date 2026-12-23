# Continuidad

Para retomar el proyecto en otro momento, otro ordenador u otra sesión. Actualizado el 23 de diciembre de 2026 (0.5.0).

## Hecho

- Las cuatro aplicaciones compilan y funcionan, en beta.
- Sistema de actualizaciones en las cuatro, con vuelta a la versión anterior.
- Repositorio público, acciones de GitHub, paquetes firmados y publicaciones beta.
- Licencia MIT, componentes de terceros revisados y créditos.
- Desde la 0.4.0 cada aplicación se registra en «Abrir con» al instalarse (Shared/WindowsIntegration/Assoc.cpp) y lo quita al desinstalarse; nunca cambia la aplicación predeterminada.

## Pendiente

La lista está en [ROADMAP.md](ROADMAP.md) y lo que falta por comprobar, en [TESTS.md](TESTS.md).

## Problemas conocidos

- Sin certificado de firma de código, Windows y los antivirus pueden avisar o retirar los programas.
- La clave de firma está en un solo ordenador hasta que el dueño guarde una copia.

## Dónde está cada cosa

| Qué | Dónde | En GitHub |
|---|---|---|
| Código y documentación | el repositorio | sí |
| Dependencias | `third_party\`, con `scripts\fetch-deps.ps1` | no |
| Compilación y pruebas | `out\` | no |
| Lo que se reparte | `builds\` | en Releases |
| Copias de versiones anteriores | `backups\` | no |
| Clave de firma | `keys\release.key` | **nunca** |

## Retomar

```powershell
git status
git pull
scripts\fetch-deps.ps1
scripts\build.ps1
gh run list --limit 5
gh release list
```

Después, [RELEASES.md](RELEASES.md) explica cómo sacar una versión.

## Reglas

- Ninguna versión estable sin permiso expreso del dueño.
- No se mezclan las aplicaciones entre sí ni con otros proyectos.
- Lo que se añade a una de las tres aplicaciones, si tiene sentido, se añade a las tres.
- No se da por terminado nada que no se haya probado.
