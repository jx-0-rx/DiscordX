**Español** · [English](MEDICIONES.en.md)

# Mediciones

Se abre Discord, se hace scroll durante 60 segundos, se deja quieto 40, se vuelve a usar 5, se deja quieto otros 40 y se cierra. "Sin DXA" es el mismo programa con la parte que libera memoria apagada.

## En este PC

Windows 11, Ryzen AI 7 350 (16 hilos), gráfica integrada Radeon 860M y 12 GB de RAM. Una ronda por caso.

| | Sin DXA | Con DXA |
| --- | ---: | ---: |
| **RAM real en reposo** | 833 MB | **371 MB** |
| RAM según el Administrador de tareas, en reposo | 594 MB | 35 MB |
| Memoria comprimida por Windows (de Discord) | 239 MB | 336 MB |
| RAM según el Administrador de tareas, con scroll | 862 MB | 282 MB |
| PageFile que se libera al cerrar | 4 MB | 16 MB |
| Escrito en PageFile, con scroll | 0.08 MB/s | 0.15 MB/s |
| Disco de todo el PC, con scroll (lee / escribe) | 0.4 / 0.7 MB/s | 5.3 / 0.7 MB/s |
| CPU en reposo | **0.4%** | 2.6% |
| CPU con scroll | **7.4%** | 9.1% |
| Energía del procesador en reposo | **4.4 W** | 5.1 W |
| Energía del procesador con scroll | **9.2 W** | 10.2 W |
| GPU en reposo | casi 0% | casi 0% |
| GPU con scroll | 3.0% | 3.0% |
| VRAM en reposo | 262 MB | 261 MB |
| VRAM con scroll | 198 MB | 193 MB |
| FPS con scroll | 54 | 54 |
| Primera respuesta al volver tras 40 s quieto | 24 ms | 44 ms |

- **RAM real** es la memoria que recupera el PC al cerrar Discord. Incluye la que Windows guarda comprimida, que el Administrador de tareas no muestra en Discord.
- **CPU** es el porcentaje de todo el procesador. Suma Discord, DiscordX y la compresión de memoria de Windows. Con menos hilos, el porcentaje será mayor.
- **Disco y energía** son de todo el PC, así que incluyen otros programas abiertos. La prueba con DXA leyó más disco; no sabemos cuánto se debe a DXA, porque fue la primera en hacerse.
- En una ronda anterior, la RAM real fue de 903 MB sin DXA y de 368 MB con DXA (`scripts/bench-v21-memoria-real-2026-12-11.json`).
- La memoria comprimida por Windows atribuible a Discord (RAM real menos RAM del Administrador de tareas) fue de 239 MB sin DXA y 336 MB con DXA en reposo. No es el proceso `Memory Compression` de todo el PC.

## En un PC con 8 GB

Simulado en el mismo PC: 8 hilos de los núcleos lentos para Discord y 4 GB de RAM bloqueados, con la memoria casi llena.

| | Sin DXA | Con DXA |
| --- | ---: | ---: |
| RAM que se libera al cerrar | 93 MB | sin cambio medible |
| PageFile que se libera al cerrar | 362 MB | 384 MB |
| CPU en reposo (de 8 hilos) | **11%** | 16% |
| CPU con scroll (de 8 hilos) | **31%** | 33% |
| Lectura de disco con scroll | **28 MB/s** | 80 MB/s |
| Escrito en PageFile, con scroll | 29 MB/s | 32 MB/s |
| FPS con scroll | 54 | 53 |
| Primera respuesta al volver tras 40 s quieto | **38 ms** | 124 ms |

**Aquí DXA no compensó** (medido con la 21.0.1). Con la memoria llena, Windows ya saca Discord de la RAM por su cuenta. Buena parte de la CPU y del disco es de Windows moviendo la memoria de todo el PC. Ese movimiento ya era mayor antes de abrir Discord en la prueba con DXA, así que la diferencia exacta no es fiable.

La 21.0.2 cambia cómo decide DXA con la memoria llena: mide lo que tarda Discord en recuperar sus propias páginas, en vez de suponer que es casi gratis. Falta repetir esta prueba con ella.

Datos: [`bench-v21-equipos-2026-12-11.json`](../scripts/bench-v21-equipos-2026-12-11.json)

## Qué no sabemos

- **Cómo va en otros PC de verdad.** Todo se midió en uno.
- **Cómo va en un PC muy básico.** La prueba con 2 hilos no llegó a hacerse.
- **Cómo va con una gráfica más floja.** No la simulamos. Aquí Discord usó un 3% de la GPU al hacer scroll, y DXA no cambió esa cifra.
- **Cuánto varía.** Hay una o dos rondas por caso; las diferencias pequeñas pueden ser casualidad.
- **Cómo va en llamadas, con juegos o tras horas de uso.** No se ha medido en esta prueba.

## El informe completo

[BENCHMARK_COMPARATIVO.md](../BENCHMARK_COMPARATIVO.md) reúne otras tres pruebas. Al leerlo, ten en cuenta:

- **Su RAM es la del Administrador de tareas**, que no cuenta lo comprimido. Por eso salen cifras como 18.7 MB.
- **Su CPU no incluye la compresión de Windows**, salvo donde se indica. El gasto real es mayor.
- **Su "RAM libre del PC" es orientativa.** Durante la prueba cambió también por otros programas.
