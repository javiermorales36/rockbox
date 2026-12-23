# Rockbox Podcast Resume

Fork de Rockbox centrado en una experiencia de podcasts más clara para
erosqnative. Conserva la arquitectura y las herramientas originales de
Rockbox; las personalizaciones de este fork se mantienen pequeñas y enfocadas.

## Funciones

- Reanuda episodios desde la ultima posicion guardada.
- Permite marcar episodios como escuchados o pendientes desde el menu
  contextual.
- Muestra `[ ]` para episodios pendientes y `[~]` para episodios empezados.
- Usa velocidad 1.25x durante podcasts cuando el dispositivo ofrece
  timestretch, y restaura la velocidad anterior al salir de un podcast.
- Guarda el estado en `/.rockbox/podcasts.state`.

La detección se limita a las carpetas `/Podcast` y `/Podcasts` en la raíz del
almacenamiento; no incluye carpetas anidadas. Un episodio pasa a escuchado al
llegar al 90 % de su duración o si Rockbox lo omite automáticamente. El estado
parcial se asigna a partir de 15 segundos; la posición se guarda a partir de
3 segundos, incluso si el estado sigue pendiente. Se conservan hasta 500
entradas y la tabla se asigna bajo demanda. Si el archivo está dañado, no se
puede leer por completo o excede el límite, Rockbox conserva el archivo y
desactiva sus escrituras para evitar perder progreso previo.

## Compilar en WSL

Si WSL no tiene montada la unidad `F:`, móntala una vez desde la distribución:

```sh
sudo mkdir -p /mnt/f
sudo mount -t drvfs F: /mnt/f
```

Desde la raíz de este checkout:

```sh
bash tools/build_erosqnative_wsl.sh
```

El script busca `mipsel-elf-gcc` en
`$HOME/.local/rockboxdev/bin`. Para usar otra instalacion:

```sh
ROCKBOX_TOOLCHAIN_DIR=/ruta/al/toolchain bash tools/build_erosqnative_wsl.sh
```

Para ajustar la paralelización:

```sh
JOBS=4 bash tools/build_erosqnative_wsl.sh
```

El build se ejecuta en una copia temporal dentro del filesystem Linux de WSL,
evitando compilar sobre el montaje lento de `F:`. Al terminar, el firmware,
`rockbox-full.zip` y `rockbox-info.txt` se copian a
`build-erosqnative-podcast-pr/`. La copia temporal se elimina solo si el build
termina correctamente; si falla, se conserva para poder diagnosticarlo.

## Pruebas

```sh
make -C test/podcasts clean check
```

Las pruebas cubren detección de rutas, reanudación, umbrales de estado,
asignación bajo demanda, fallos de memoria y escritura, límite de entradas y
recuperación tras reiniciar, fallos de reemplazo/restauración y uso del archivo
de respaldo.

## Instalar en el simulador

`rockbox-full.zip` contiene un directorio `.rockbox` completo. Extrae el ZIP en
la raíz de `simdisk/`; antes de reemplazar una instalación existente, conserva
sus archivos de estado y configuración. En esta copia se respaldaron esos
archivos y el árbol anterior antes de actualizar el simulador.
