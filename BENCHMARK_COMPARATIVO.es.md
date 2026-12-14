**Español** · [English](BENCHMARK_COMPARATIVO.md)

# Informe Comparativo Actual: DiscordX (`DXA v21` Nativo C++17 — Aislado por Job Object) vs. Discord Oficial vs. Discord Phoenix (Demo)

**Fecha:** 11 de diciembre de 2026 (los **3 benchmarks** re-ejecutados hoy, una ronda por prueba, sobre el binario único nativo C++17 **`DiscordX.exe`**, **`DXA v21`**)<br>
**Equipo de pruebas:** Windows 11 x64 — AMD Ryzen AI 7 350 w/ Radeon 860M (16 hilos, 11.8 GB RAM, 75 Hz)

> [!IMPORTANT]
> **Criterio estricto de este informe:** solo incluye resultados **medidos hoy** sobre este mismo PC y con la **misma cuenta logueada** usando el binario único nativo C++17 (`DiscordX.exe`, 0 ms CLR, aislado por **Win32 Job Object** para no interferir con un Discord Oficial instalado aparte). **Discord Phoenix (Demo)** ya se puede usar desde el **10 de diciembre** en **acceso anticipado** (cuentas Nitro, sin Nitro Basic, y un pequeño porcentaje de cuentas sin Nitro; llega poco a poco), pero **no se ha medido en este PC**: solo hay cifras sueltas de Discord en Windows (~290 MB con 2 cuentas en una build de noviembre; ~200 MB en una llamada con 6 personas transmitiendo). La única prueba independiente con método publicado que encontramos es en Android (Notebookcheck, Xiaomi 17: 479 frente a 663 MB de media, -28%). El resto aparece como `No publicado`.

> [!NOTE]
> **Cómo leer la RAM.** "RAM Adm. Tareas" es `WorkingSetPrivate`, lo que muestra la pestaña *Procesos*; no incluye lo que Windows guarda comprimido en `Memory Compression`. La CPU es % de un núcleo. **DXA v21** vacía cada proceso de Discord cuando tener esa memoria ocupada cuesta más que liberarla, con ambos costes medidos en este PC: no hay umbral fijo de MB ni cadencia fija de pasadas: las pasadas se deciden por pérdida medida frente a coste medido de pasada/refallo, y el siguiente despertar es adaptativo. Protege páginas calientes con aprendizaje por proceso (UCB1) a partir de refallos reales, sigue las páginas recortadas por región y usa pre-lectura paralela NVMe de 4 hilos en `t = 0 ms`. La red neuronal nativa **MLP `10 → 16 → 4` (`ZpcCtrl`)** se eliminó en la 21.0.2; DXA v21 decide con los costes medidos. El scroll de la sección 1 es suave (un giro de rueda cada 2 s). En una prueba separada de 90 s de scroll, v21 promedió hoy **283 MB**. En una ronda anterior, contando lo comprimido, Discord en reposo ocupaba **368 MB con DXA y 903 MB sin él** (ver `docs/MEDICIONES.es.md`).

---

## 1. Benchmark Real 3 Vías — Uso Diario (5 Fases)

Fuente: `scripts/bench-official-vs-discordx.ps1` → `scripts/bench-v21-md-2026-12-11.json`

| Fase | Métrica | **Discord Oficial** | **DiscordX Actual (`DXA v21` C++)** | **Discord Phoenix (Demo)** *(acceso anticipado, Nitro)* | Diferencia `DXA v21` vs. Oficial |
| --- | --- | ---: | ---: | ---: | --- |
| **Arranque (20 s)** | RAM Adm. Tareas (`WorkingSetPrivate`) | 766.0 MB | **116.0 MB** | No publicado | **-650.0 MB (-84.9%)** |
| | Commit (`PrivateUsage`) | 986.3 MB | 1,005.1 MB | No publicado | +18.8 MB |
| | RAM Libre del PC | 1,139 MB | **1,840 MB** | No publicado | **+701 MB libres** *(aprox.)* |
| | CPU / Fallos de página/s | 47.0% / 11,077 f/s | 50.0% / 21,720 f/s | No publicado | +3 pts CPU · 2.0× fallos · `0.5 MB` a disco |
| **Visible, quieto (20 s)** | RAM Adm. Tareas (`WorkingSetPrivate`) | 578.5 MB | **18.7 MB** | ~290 MB *(publicado, reposo, 2 cuentas)* | **-559.8 MB (-96.8%)** |
| | Commit (`PrivateUsage`) | 779.1 MB | **768.7 MB** | No publicado | -10.4 MB |
| | RAM Libre del PC | 1,489 MB | **2,091 MB** | No publicado | **+602 MB libres** *(aprox.)* |
| | CPU / Fallos de página/s | 4.0% / 888 f/s | 9.0% / 11,033 f/s | No publicado | +5 pts CPU · 12.4× fallos · `0.5 MB` a disco |
| **Uso / Scroll (20 s)** | RAM Adm. Tareas (`WorkingSetPrivate`) | 552.1 MB | **12.6 MB** | No publicado | **-539.5 MB (-97.7%)** |
| | Commit (`PrivateUsage`) | 744.6 MB | **742.8 MB** | No publicado | -1.8 MB |
| | RAM Libre del PC | 1,551 MB | **2,109 MB** | No publicado | **+558 MB libres** *(aprox.)* |
| | CPU / Fallos de página/s | 4.0% / 744 f/s | 6.0% / 12,382 f/s | No publicado | +2 pts CPU · 16.6× fallos · `2.2 MB` a disco |
| **Minimizado (34 s)** | RAM Adm. Tareas (`WorkingSetPrivate`) | 490.0 MB | **10.9 MB** | No publicado | **-479.1 MB (-97.8%)** |
| | Commit (`PrivateUsage`) | 743.3 MB | **741.7 MB** | No publicado | -1.6 MB |
| | RAM Libre del PC | 1,647 MB | **2,115 MB** | No publicado | **+468 MB libres** *(aprox.)* |
| | CPU / Fallos de página/s | 2.0% / 700 f/s | 4.0% / 8,645 f/s | No publicado | +2 pts CPU · 12.4× fallos · `1.5 MB` a disco |
| **Al restaurar (10 s)** | RAM Adm. Tareas (`WorkingSetPrivate`) | 441.9 MB | **13.9 MB** | No publicado | **-428.0 MB (-96.9%)** |
| | Commit (`PrivateUsage`) | 759.6 MB | 762.0 MB | No publicado | +2.4 MB |
| | RAM Libre del PC | 1,726 MB | **2,122 MB** | No publicado | **+396 MB libres** *(aprox.)* |
| | CPU / Fallos de página/s | 2.0% / 678 f/s | 3.0% / 8,458 f/s | No publicado | +1 pts CPU · 12.5× fallos · `0.1 MB` a disco |
| **Overhead `DiscordX.exe`** | RAM propia (`WorkingSetPrivate`) | — | **0.4 – 0.5 MB** *(CPU propia: 2–3%)* | — | Binario único nativo C++17 (0 ms CLR) |
| **Aislamiento y compatibilidad** | Estado | Disponible hoy | **Disponible hoy (Job Object)** | Acceso anticipado desde el 10-dic (Nitro) | No toca un Discord Oficial abierto aparte; Krisp/Overlay/Go Live sin modificar |

> La sección 1 es una prueba distinta de la tabla en reposo de [docs/MEDICIONES.es.md](docs/MEDICIONES.es.md); usa cada tabla dentro de su propia prueba.

### Memoria comprimida de Discord (no de todo el PC)

| Medición | Sin DiscordX | Con DiscordX |
| --- | ---: | ---: |
| RAM real en reposo | 833 MB | 371 MB |
| RAM del Administrador de tareas | 594 MB | 35 MB |
| Memoria comprimida por Windows (RAM real - RAM Adm. Tareas) | 239 MB | 336 MB |

Datos de `docs/MEDICIONES.es.md`, una ronda en reposo. Es la memoria comprimida que Windows guarda de Discord, no el proceso `Memory Compression` de todo el PC.

---

## 2. Benchmark de Estrés Extremo A/B (Oficial vs. `DXA v21` C++)

Fuente: `scripts/bench-stress-ab.ps1` → `scripts/bench-v21-stress-ab-2026-12-11.json`  
**Carga aplicada simultáneamente en ambos clientes:** **8 hilos de CPU al 100%** + **500 MB de lastre RAM real** + **ráfagas continuas de scroll** + **jitter del planificador (objetivo `5.0 ms`)**.

| Fase bajo estrés extremo | Métrica | **Discord Oficial** | **DiscordX Actual (`DXA v21` C++)** | Diferencia `DXA v21` vs. Oficial |
| --- | --- | ---: | ---: | --- |
| **Activo bajo estrés** | RAM Adm. Tareas (Media / Pico) | 582.0 / 635.6 MB | **14.9 / 22.3 MB** | **-567.1 MB (-97.4%) · pico < 23 MB** |
| | Commit | 776.0 MB | 789.6 MB | +13.6 MB |
| | **RAM Libre mínima del PC** | 914 MB | **1,336 MB** | **+422 MB libres bajo carga** *(aprox.)* |
| | CPU de Discord / Fallos de página/s | 9.5% / 992 f/s | 14.3% / 18,630 f/s | +4.8 pts CPU · 18.8× fallos · CPU de la compresión de Windows: 31.7% vs. 1.5% |
| | Jitter del planificador (Media / Máx) | 10.62 / 11.56 ms | 10.60 / 11.09 ms | Igual bajo 8 hilos saturados |
| **Minimizado bajo estrés** | RAM Adm. Tareas | 563.9 MB | **16.6 MB** | **-547.3 MB (-97.1%)** |
| | Commit | 754.9 MB | 773.3 MB | +18.4 MB |
| | **RAM Libre del PC** | 954 MB | **1,508 MB** | **+554 MB libres** *(aprox.)* |
| | CPU de Discord | 2.5% | 4.0% | +1.5 pts CPU · CPU de la compresión de Windows: 11.3% vs. 0.2% |
| **Restaurar bajo 8 hilos** | RAM Adm. Tareas | 556.5 MB | **38.0 MB** | **-518.5 MB (-93.2%)** |
| | CPU / Fallos de página/s | 6.1% / 1,195 f/s | 17.0% / 21,562 f/s | +10.9 pts CPU · 18.0× fallos · CPU de la compresión de Windows: 39.9% vs. 0.0% |
| **Sistema (toda la prueba)** | Escrito a disco | `0.1 MB` | `8.6 MB` | Cifras de todo el PC |

---

## 3. Benchmark de Arranque (Cierre Total de PIDs), Respuesta de Cola UI y Red (Oficial vs. `DXA v21` C++)

Fuente: `scripts/bench-latency-boot-net.ps1` → `scripts/bench-v21-latency-boot-net-2026-12-11.json`  
**Metodología:** cierre forzoso completo de todos los PIDs (`Discord`, `DiscordX`, `Update`, `DiscordPTB`, `DiscordCanary`) antes de cada ronda; 2 rondas de arranque + 15 clics + 12 aperturas de botones/modales (`Ctrl+G` GIFs, `Ctrl+P` Fijados, `Ctrl+,` Ajustes, `Ctrl+I` Bandeja) + 8 cambios de canal/carga de mensajes (`Alt+Abajo` + `PageUp`) + 20 pings ICMP a `discord.com` + prueba de bajada/subida cargada (`speed.cloudflare.com`). *(Nota: ejecutado sin privilegios de Administrador, por lo que el arranque refleja cierre completo de procesos con caché de Windows templada en igualdad de condiciones.)*

**Qué miden las filas de UI:** las cifras de clic, modales y mensajes salen de `SendMessageTimeoutW(hwnd, WM_NULL, ...)`. Miden cuánto tarda en responder la cola de mensajes Win32 de Discord, no el tiempo de pintado/render de Chromium. Sirven para comparar respuesta de la cola, pero la medición de interacción extremo a extremo de `docs/MEDICIONES.es.md` (primera respuesta tras 40 s quieto: 24 ms vs 44 ms) es la cifra de latencia percibida más fiable.

**Matiz del arranque:** DiscordX lanza `app-*/Discord.exe` directamente, con sus flags de Chromium y pre-lectura de archivos de 4 hilos; el Oficial se lanza con `Update.exe --processStart`. Parte de la ventaja de ~390 ms en la ventana viene de saltarse Update.exe/Squirrel al abrir. El intercambio es que el lanzamiento directo de DiscordX no dispara el actualizador de Squirrel al abrir.

| Categoría | Métrica | **Discord Oficial** | **DiscordX (`DXA v21` C++)** | Diferencia `DXA v21` vs. Oficial |
| --- | --- | ---: | ---: | --- |
| **Arranque (PIDs cerrados)** | Primer proceso creado (media 2 rondas) | 399 ms *(445 / 353)* | **120 ms** *(137 / 103)* | **-69.9% más rápido** |
| | **Ventana visible (media 2 rondas)** | 1,280 ms *(1,352 / 1,207)* | **891 ms** *(893 / 889)* | **-30.4% más rápido (-389 ms)** |
| **Respuesta de cola UI (WM_NULL)** | **Respuesta de un clic** (Media / P95) | 1.15 / 1.36 ms | **0.19 / 1.30 ms** | Mismo P95 · ~1 ms de diferencia, inapreciable |
| | **Latencia de botones / modales** (Media / P95) | 0.15 / 0.28 ms | **0.15 / 0.26 ms** | Igual |
| | **Carga de mensajes / cambio canal** (Media / P95) | 2.99 / 21.04 ms | **0.39 / 0.48 ms** | Un pico aislado de 21 ms en el Oficial · medianas iguales (0.43 / 0.37 ms) |
| | **Respuesta de cola durante interacción** (Media / P95) | 1.50 / 20.90 ms | **0.19 / 0.35 ms** | El mismo pico · medianas iguales (0.21 / 0.20 ms) |
| **Consumo tras prueba** | RAM Adm. Tareas (`WorkingSetPrivate`) | 811.5 MB | **29.0 MB** | **-782.5 MB (-96.4%)** |
| **Red y Conectividad** | **Uso de red navegando Discord** (Bajada / Subida) | 0.607 / 0.195 Mbps | **0.138 / 0.129 Mbps** | Depende del contenido cargado (< 1 Mbps) |
| | **Ping medio a `discord.com`** (20 muestras) | 10.05 ms *(10–11)* | **10.50 ms** *(9–11)* | Sin degradación de red |
| | **Jitter medio (`discord.com`)** | 0.05 ms | **0.79 ms** | Variación de la conexión (< 0.8 ms) |
| | **Ping cargado de bajada** *(mientras descarga)* | 8.86 ms *(92.57 Mbps)* | **9.00 ms** *(159.91 Mbps)* | Variación de la conexión |
| | **Ping cargado de subida** *(mientras sube)* | 8.80 ms *(63.11 Mbps)* | **9.50 ms** *(45.97 Mbps)* | Variación de la conexión |

*\*La variación de velocidad bruta de subida en una ventana de 2 MB depende del tráfico puntual del ISP/Cloudflare, no de Discord; DXA no toca la red, así que el ping y el jitter tampoco dependen de él.*
