# Cómo colaborar / Contributing

Se aceptan avisos de fallos y cambios en español o en inglés. / Issues and pull requests are welcome in Spanish or English.

## Avisar de un fallo

Di qué aplicación es, su versión (Preferencias, al final), qué hiciste y qué pasó. El registro `app.log` está en la carpeta de datos, que se abre desde Preferencias. No guarda nombres de archivos multimedia, pero revísalo antes de adjuntarlo.

## Proponer un cambio

1. Para algo grande, abre antes un aviso y lo hablamos.
2. Compila sin avisos nuevos y pasa las pruebas de [docs/TESTS.md](docs/TESTS.md).
3. Añade los textos en los dos idiomas: `python Tests\check_texts.py`.
4. Un cambio por propuesta, lo más pequeño posible.

## Reglas del proyecto

- Las aplicaciones son independientes. Ninguna carga archivos de otra ni hace el trabajo de otra.
- Lo que sirve a las tres va en `Shared` y se aplica en las tres.
- Nada de telemetría, cuentas ni servicios de pago.
- Una dependencia nueva necesita un motivo y una licencia compatible con MIT. No se acepta código GPL.
- No copies código, iconos ni marcas sin licencia que lo permita.
- Puedes usar IA. Dilo en la propuesta y comprueba tú el resultado.

Al enviar un cambio aceptas publicarlo con la [licencia MIT](LICENSE). / By contributing you agree to license your work under MIT.
