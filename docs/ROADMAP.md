# Pendiente

## Necesita al dueño del proyecto

1. **Copia de la clave de firma** fuera del ordenador, con una contraseña suya: [RELEASES.md](RELEASES.md#clave-de-firma).
2. **Repaso visual** de las aplicaciones y permiso para la primera versión estable.
3. **Certificado de firma de código**, de pago, para reducir los avisos de Windows y de los antivirus.

## Primero

- Instalación real en Windows y las demás comprobaciones de [TESTS.md](TESTS.md).
- Pruebas de sonido y del editor de fotos en GitHub Actions: necesitan archivos de prueba que no están en el repositorio.

## Límites conocidos

- Lummy: mientras se ven los controles, tapan los subtítulos.
- Framed: los SVG no tienen miniatura en la tira. El editor no amplía la foto, no copia los cambios de una foto a otra ni abre imágenes de más de 80 megapíxeles, animadas o vectoriales.
- Sonata: guardar las etiquetas reescribe el archivo aunque no se haya cambiado nada. Hasta 63 carpetas vigiladas.
- Sonata: sin servicios en línea (las letras salen de archivos .lrc o de las etiquetas, no se descargan).
- Cancelar una descarga con la conexión muerta puede tardar unos segundos.
- Una actualización descarga la aplicación completa. En Lummy son unos 18 MB.
- Si el ordenador se apaga justo entre los dos cambios de nombre de una actualización, la aplicación queda con su nombre provisional hasta que se abre Visual Library, que la recupera.
