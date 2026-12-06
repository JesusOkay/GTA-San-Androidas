# Anillos de streaming GLES: `Ring`, fences y carrera CPU/GPU en el wrap

Archivo de auditoría solo-lectura. No se modificó ningún archivo existente; todo el trabajo
propuesto abajo son diffs mínimos para que los aplique el coordinador, todos confinados a
`host/src/gfx/renderer_gles.cpp` (macOS queda intacto).

Alcance: `struct Ring` (`init` / `write` / `wait_for` / `pop` / `close_frame` /
`close_ring_frame`), mapping persistente `GL_EXT_buffer_storage`, `glFenceSync` /
`glClientWaitSync`, `uniform()` y su caché `BoundUniform`, `vertex_ring_` /
`index_ring_` / `uniform_ring_`, `glBindVertexBuffer`, `glDrawElementsBaseVertex`,
`bind_vertex_layout` y VAOs.

Referencias cruzadas (no repetir): `docs/gles-vs-metal.md` (D-01…D-23),
`docs/d3d9-shared-audit.md` (H-A…H-D, ya falsificadas: hay 249 draws DECR/cull=2 y
246 INCR/cull=3, 0 shader failed / framebuffer incomplete), `docs/shadow-glitch.md`
(H1…H5). Los hallazgos de aquí son NUEVOS.

## Cómo funciona cada backend (resumen para comparar)

Metal (`host/src/gfx/renderer_metal.mm`): nunca reescribe memoria en vuelo. Los datos
dinámicos por draw van a `stage()` (`renderer_metal.mm:1044-1070`), que reparte chunks
nuevos de `kChunkSize = 8 MB` (`renderer_metal.mm:39`) y buffers grandes dedicados; los
uniformes pequeños van con `setVertexBytes`/`setFragmentBytes` (copia dentro del command
buffer, p. ej. `renderer_metal.mm:542`). La vida de cada chunk queda ligada al command
buffer (`frame_chunks_`, `submit()` en `renderer_metal.mm:975-991`) y solo se recicla
tras confirmarse su compleción (`retire()` en `renderer_metal.mm:1028-1042`,
`free_chunks_` solo si `b.length == kChunkSize` en `renderer_metal.mm:1032`). Además el
semáforo `frame_sem_` (`renderer_metal.mm:268`, `kFramesInFlight = 3` en
`renderer_metal.mm:42`, esperado en `ensure_cmd()` en `renderer_metal.mm:960`) acota a 3
frames en vuelo. Conclusión: en Metal la sincronización es por construcción; no hay
ningún "wrap" que pise datos leídos por la GPU.

GLES (`host/src/gfx/renderer_gles.cpp`): tres anillos fijos creados una vez en el ctor
(`renderer_gles.cpp:386-392`): `vertex_ring_` 32 MB, `index_ring_` 8 MB, `uniform_ring_`
32 MB, con mapping persistente-coherente si existe `GL_EXT_buffer_storage`
(`renderer_gles.cpp:387-388`, log en `renderer_gles.cpp:391-392`). Cada `draw()`
copia vértices (`renderer_gles.cpp:679-680`), índices (`renderer_gles.cpp:740-743`) y
uniformes (`uniform()` en `renderer_gles.cpp:1132-1141`, llamadas en
`renderer_gles.cpp:682-688`) con `Ring::write()` (`renderer_gles.cpp:1087-1110`), que
hace `memcpy` directo al mapping. El pool de luz también escribe al anillo de vértices
(`renderer_gles.cpp:785-786`). Cada `present()` / `present_image()` inserta un fence por
anillo (`close_ring_frame()` en `renderer_gles.cpp:1123-1127`,
`Ring::close_frame()` en `renderer_gles.cpp:1112-1120`, fences vía `glFenceSync`).
La única protección contra pisar datos en vuelo es `Ring::wait_for()`
(`renderer_gles.cpp:1073-1085`). En el vivo V2244 (Adreno 619) la extensión existe, así
que corre el camino persistente (`ptr != nullptr`): es decir, corre exactamente el
código bajo sospecha en R-01.

---

## R-01 (confianza ALTA ~85%): `wait_for()` solo espera UN fence del lap anterior — carrera CPU/GPU en cada wrap

### Qué hace Metal
No aplica: `stage()` (`renderer_metal.mm:1044-1070`) jamás reutiliza un chunk en vuelo;
`retire()` (`renderer_metal.mm:1028-1042`) solo devuelve chunks a `free_chunks_` cuando
el serial ya completó, y `frame_sem_` limita a 3 frames en vuelo. No existe el concepto
de "dar la vuelta y esperar lo mínimo".

### Qué hace Android
`Ring::write()` (`renderer_gles.cpp:1087-1110`): si `at + bytes > size`, pone `at = 0`
y `++lap` (`renderer_gles.cpp:1093-1095`), y luego llama `wait_for(at + bytes)`
(`renderer_gles.cpp:1102`) antes del `memcpy` (`renderer_gles.cpp:1103`). Pero
`wait_for()` (`renderer_gles.cpp:1073-1085`) drena todos los fences antiguos
(`f.lap + 1 < lap`) y todos los del lap anterior totalmente cubiertos
(`f.lap + 1 == lap && f.end <= end`)… y al llegar al PRIMER fence del lap anterior con
`f.end > end`, hace `pop()` (espera ese) y `return` inmediato: **deja en cola todos los
fences posteriores del mismo lap anterior sin esperarlos**. El campo `Fence::end`
(`renderer_gles.cpp:1031-1035`) es solo el high-water `used` al cerrar el frame, no el
rango real que tocó ese frame; tras un wrap a direcciones bajas, TODOS los frames del
lap anterior solapan la zona `[0, end)` y habría que esperarlos a todos.

### Escenario concreto de wrap (demostración de la carrera)
Anillo de vértices, 32 MB (`renderer_gles.cpp:388`). Supóngase ~6 MB de streaming por
frame (cientos de draws pequeños; volúmenes stencil duplican geometría):

1. Frames F0…F4: `used` = 6, 12, 18, 24, 30 MB. Cada `present()` deja un fence vía
   `close_frame()` (`renderer_gles.cpp:1116`): cola =
   `[{6,L0}, {12,L0}, {18,L0}, {24,L0}, {30,L0}]` (`end` en MB, `lap` 0).
2. Frame F5 necesita 6 MB: `at` = 30 MB, `30 + 6 > 32` → wrap: `at = 0`, `lap = 1`
   (`renderer_gles.cpp:1093-1095`).
3. `wait_for(6 MB)`: frente `{6,L0}` → `0+1==1 && 6<=6` → `pop()` (espera F0), sigue.
   Frente `{12,L0}` → `12 > 6` → `pop()` (espera F1) y **`return`**.
4. Quedan en cola `{18,L0}, {24,L0}, {30,L0}` sin esperar. El `memcpy` de
   `renderer_gles.cpp:1103` pisa `[0, 6 MB]` mientras la GPU puede seguir leyendo los
   draws de F2–F4 que referencian ese rango. Triángulos de hace 2–4 frames cambian bajo
   la GPU.

Es una carrera real condicionada al retraso GPU: con `eglSwapInterval(…, 1)`
(`renderer_gles.cpp:1474`) y tope de 8 fences por anillo (`renderer_gles.cpp:1117`),
2–4 frames en vuelo en Adreno es lo normal; si la GPU va al día, los `pop()` vuelven al
instante y no se ve nada (esto explica la intermitencia: **parpadeo**, no corrupción
constante). Nótese que el bug espera al fence MÁS ANTIGUO (el que con más probabilidad
ya completó) y se salta los MÁS NUEVOS (los que con más probabilidad siguen en vuelo):
exactamente al revés de lo seguro. Los writes siguientes del nuevo lap van drenando el
atraso poco a poco (cada `wait_for` saca los cubiertos + 1), así que la ventana de
corrupción es una ráfaga justo tras cada wrap, periódica con el periodo de llenado del
anillo — firma típica de "sombras que parpadean con formas incorrectas y cosas sueltas".

Víctima principal: el anillo de ÍNDICES (8 MB, `renderer_gles.cpp:389`) envuelve ~4×
más a menudo que los de 32 MB, y los volúmenes stencil son draws indexados que lo
atraviesan cada frame (las trazas ya vistas documentan 249 draws DECR/cull=2 y 246
INCR/cull=3). Índices corruptos en esos draws ⇒ volúmenes stencil con formas
incorrectas ⇒ fallos de stencil ⇒ sombras que parpadean. Encaja con el síntoma sin
necesitar shader failed ni FBO incompleto (ambos ya descartados en logs).

### Síntoma visual esperado
Ráfagas periódicas de triángulos erróneos / sombras con formas incorrectas que aparecen
y desaparecen (periodo ligado al llenado del anillo: más geometría ⇒ wraps más
frecuentes ⇒ más parpadeo), "cosas sueltas" aleatorias por la pantalla.

### Falsificador barato (sin reconstruir a ciegas)
1. Coste cero: en logcat, confirmar el camino persistente con la línea existente
   `[GLES] stream rings 32/8/32 MB, persistent mapping (EXT_buffer_storage)`
   (`renderer_gles.cpp:391-392`). Si dijera `glBufferSubData fallback`, R-01 NO aplica
   (ese camino hace orphan con `glBufferData` en el wrap, `renderer_gles.cpp:1096-1099`,
   y es seguro).
2. Confirmación: añadir un `fprintf` temporal en `Ring::write()` solo en la rama de
   wrap (`used`, `lap`, `fences.size()`, `fences.front/back` lap/end) y correlacionar
   wraps del anillo de índices con los instantes de glitch en una traza con `MA…TRACE`.
   Si cada ráfaga de glitch sigue a un wrap de `index_ring_` en el mismo/de anterior
   frame, R-01 queda confirmada en campo.

### DIFF MÍNIMO exacto (solo Android; macOS intacto)
Archivo `host/src/gfx/renderer_gles.cpp`, función `Ring::wait_for`
(`renderer_gles.cpp:1073-1085`). Drenar TODOS los fences del lap anterior en vez de uno:

Antes:
```cpp
        void wait_for(size_t end) {
            while (!fences.empty()) {
                const Fence& f = fences.front();
                if (f.lap + 1 < lap || (f.lap + 1 == lap && f.end <= end)) {
                    pop();
                    continue;
                }
                if (f.lap + 1 == lap) {
                    pop();
                }
                return;
            }
        }
```
Después:
```cpp
        void wait_for(size_t end) {
            while (!fences.empty()) {
                const Fence& f = fences.front();
                if (f.lap + 1 < lap || (f.lap + 1 == lap && f.end <= end)) {
                    pop();
                    continue;
                }
                if (f.lap + 1 == lap) {
                    // `end` es solo el high-water del frame, no su rango real:
                    // cualquier frame del lap anterior puede haber tocado
                    // [0, end). Drenarlos todos, no solo el primero.
                    pop();
                    continue;
                }
                return;
            }
        }
```
Toca macOS: NO (solo `renderer_gles.cpp`). Coste: posible tirón breve tras cada wrap
(la CPU espera a la GPU en vez de corromper); es el mismo precio que Metal ya paga con
`frame_sem_`/`kFramesInFlight`. Alternativa más precisa pero NO mínima: guardar
`[start, end)` por fence en vez de solo `end`.

---

## R-02 (confianza MEDIA ~50%): el anillo de índices es de 8 MB y envuelve primero — amplificador de R-01

### Qué hace Metal
Sin anillos fijos: `stage()` (`renderer_metal.mm:1044-1070`) encadena chunks de 8 MB sin
límite por frame y buffers grandes dedicados si `size > kChunkSize`
(`renderer_metal.mm:1048-1052`). Un frame con mucho índice stencil simplemente consume
otro chunk; no hay "anillo pequeño que da vueltas".

### Qué hace Android
`index_ring_.init(8u << 20, …)` (`renderer_gles.cpp:389`) frente a 32 MB de vértices y
uniformes (`renderer_gles.cpp:388`, `renderer_gles.cpp:390`). Todo índice dinámico
(`c.indices`, `renderer_gles.cpp:739-743`) pasa por ahí, incluidos los ~500 draws
stencil por frame. Es el anillo que más wraps sufre y por tanto el que más veces entra
en la ventana de carrera de R-01.

### Síntoma visual esperado
El mismo que R-01 pero concentrado en geometría indexada dinámica: sombras stencil con
formas incorrectas intermitentes; la frecuencia del parpadeo escala con la cantidad de
geometría stencil en escena.

### Falsificador barato
El mismo fprintf temporal de wrap por anillo de R-01, contando wraps de cada anillo por
minuto: si `index_ring_` envuelve órdenes de magnitud más que los otros dos durante una
escena con glitch, R-02 queda confirmada como amplificador.

### DIFF MÍNIMO exacto (solo Android; macOS intacto)
Archivo `host/src/gfx/renderer_gles.cpp`, ctor (líneas `388-392`):

Antes:
```cpp
        vertex_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        index_ring_.init(8u << 20, persistent ? buffer_storage : nullptr);
        uniform_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        std::fprintf(stderr, "[GLES] stream rings 32/8/32 MB (vertex/index/uniform), %s\n",
```
Después:
```cpp
        vertex_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        index_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        uniform_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        std::fprintf(stderr, "[GLES] stream rings 32/32/32 MB (vertex/index/uniform), %s\n",
```
Toca macOS: NO. Nota: mitiga (menos wraps ⇒ menos exposición a R-01) pero NO cura R-01;
aplicar junto con R-01, nunca en su lugar. Coste: +24 MB de GL (irrelevante en el V2244).

---

## R-03 (confianza MEDIA-BAJA ~35%): si `glClientWaitSync` expira, el código pisa igual

### Qué hace Metal
`dispatch_semaphore_wait(frame_sem_, DISPATCH_TIME_FOREVER)` (`renderer_metal.mm:960`):
ante GPU atascada, la CPU espera SIEMPRE; jamás reutiliza memoria en vuelo por timeout.

### Qué hace Android
`Ring::wait()` (`renderer_gles.cpp:1057-1062`) espera con timeout de 2 s
(`renderer_gles.cpp:1058`); si expira o falla, solo imprime
(`renderer_gles.cpp:1059-1061`) y `pop()` elimina el fence igualmente
(`renderer_gles.cpp:1064-1068`). El `memcpy` posterior
(`renderer_gles.cpp:1103`) pisa el rango aunque la GPU no haya terminado:
corrupción garantizada tras cualquier stall > 2 s (carga de streaming, throttling
térmico del Adreno 619, subida de texturas…).

### Síntoma visual esperado
Glitches que aparecen justo DESPUÉS de un tirón/congelamiento puntual, no durante juego
fluido; una sola ráfaga de geometría corrupta tras cada stall largo.

### Falsificador barato
Coste cero: `grep "stream ring fence wait" logcat`. Si aparece en sesiones con glitch,
R-03 ocurrió en campo. (El tag ya existe en `renderer_gles.cpp:1060`.)

### DIFF MÍNIMO exacto (solo Android; macOS intacto)
Archivo `host/src/gfx/renderer_gles.cpp`, función `Ring::wait`
(`renderer_gles.cpp:1057-1062`). Ante timeout, `glFinish()` antes de seguir (la GPU ya
va 2 s tarde: un tirón más no se nota; pisar memoria en vuelo sí se ve):

Antes:
```cpp
        static void wait(GLsync sync) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
            }
        }
```
Después:
```cpp
        static void wait(GLsync sync) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                std::fprintf(stderr, "[GLES] stream ring fence wait %s; glFinish fallback\n",
                             r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
                glFinish();
            }
        }
```
Toca macOS: NO.

---

## R-04 (confianza BAJA ~20%): sin `glMemoryBarrier` entre el `memcpy` al mapping coherente y los draws

### Qué hace Metal
Escrituras vía `contents` de buffers `MTLResourceStorageModeShared` más orden de
comandos y semáforo de 3 frames: en SoC unificado Apple no se requiere barrera
explícita para este patrón de staging por frame.

### Qué hace Android
`Ring::write()` hace `memcpy(ptr + at, …)` (`renderer_gles.cpp:1103`) y emite draws que
leen ese rango (vértices vía `glBindVertexBuffer` en `renderer_gles.cpp:673,680,786`,
índices vía `GL_ELEMENT_ARRAY_BUFFER` en `renderer_gles.cpp:741`, uniformes vía
`glBindBufferRange` en `renderer_gles.cpp:1138`) sin ningún `glMemoryBarrier` en todo
el backend (verificado: no existe la llamada en `host/src/gfx/`). Estrictamente,
coherente (`GL_MAP_COHERENT_BIT_EXT`, `renderer_gles.cpp:1048`) elimina el flush pero
la ordenación escritura-vía-mapping → lectura-por-comando la sigue gobernando la
barrera (`GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT`). En la práctica, Adreno con un solo
contexto suele respetar el orden del stream y este patrón es estándar, por eso la
confianza es baja; pero si R-01 no explica el 100% del parpadeo, este es el siguiente
sospechoso (su síntoma sería data rancia del frame anterior: ghosting de 1 frame).

### Síntoma visual esperado
De ser real: vértices/uniformes del frame anterior visibles durante 1 frame
(ghosting sistemático de 1 frame, no ráfagas periódicas como R-01).

### Falsificador barato
Añadir UNA línea tras el `memcpy` de `renderer_gles.cpp:1103` y probar 10 min en escena
con glitch:
```cpp
                glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
```
(`<GLES3/gl32.h>` ya incluido en `renderer_gles.cpp:30`; la constante existe en ES
3.1+.) Si el parpadeo no cambia, R-04 queda descartada; quitar la línea (tiene coste
por draw si se deja). Toca macOS: NO.

---

## Verificado correcto en este tema (descartado, no son causa)

- Caché `BoundUniform` (`renderer_gles.cpp:1648-1652`, `uniform()` en
  `renderer_gles.cpp:1132-1141`): invalida por `b.lap != uniform_ring_.lap` en CADA
  wrap, y dentro del mismo lap `used` es monótono (nunca se sobrescribe). Los
  falsos-positivos son imposibles por construcción; como mucho re-sube de más tras un
  wrap (coste perf, no glitch). La omisión de `glBindBufferRange` en hit es correcta
  (el binding persiste por punto de binding, no por programa).
- Rebind de buffers por draw: `draw()` re-enlaza `glBindVertexBuffer` para cada stream
  usado (`renderer_gles.cpp:663-681`) y `GL_ELEMENT_ARRAY_BUFFER` en cada draw
  indexado (`renderer_gles.cpp:741`), así que el hecho de que
  `glBindVertexBuffer`/`ELEMENT_ARRAY_BUFFER` muten el VAO enlazado por
  `bind_vertex_layout()` (`renderer_gles.cpp:1250-1305`) es inocuo.
- Alineaciones: vértices 16 (`renderer_gles.cpp:679`), índices 4
  (`renderer_gles.cpp:740`), uniformes `ubo_align_` ≥ 16 consultado del driver
  (`renderer_gles.cpp:393-395`, usado en `renderer_gles.cpp:1137`); el offset de
  `glDrawElementsBaseVertex` como puntero es el byte-offset con el buffer enlazado
  (`renderer_gles.cpp:742-743`), correcto.
- Camino fallback sin persistencia (`renderer_gles.cpp:1052-1054`, `1096-1099`,
  `1104-1106`, `close_frame()` early-out en `renderer_gles.cpp:1113-1115`): orphan con
  `glBufferData` en cada wrap ⇒ el driver versiona; seguro (pero no es el camino del
  Adreno 619).
- `close_frame()` inserta fences aunque el anillo no se usara ese frame: solo añade
  fences redundantes del mismo lap (retornan al instante en `wait_for`); inocuo.
- `pop()` bloqueante en el hilo de juego (`renderer_gles.cpp:1064-1068`): produce
  tirones, no glitches (salvo el caso R-03).

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **Carrera de wrap en `Ring::wait_for()` (R-01).** El único mecanismo de
   sincronización CPU/GPU del backend GLES espera un solo fence del lap anterior y
   deja el resto en vuelo mientras el `memcpy` ya pisa. Demostrada por inspección con
   escenario concreto (F0…F5, §R-01); su intermitencia (solo pica cuando la GPU va
   retrasada) y su periodicidad (ráfagas tras cada wrap) reproducen "sombras que
   parpadean con formas incorrectas y cosas sueltas". Metal es inmune por diseño
   (chunks + serial + semáforo de 3). Diff de 2 líneas, solo `renderer_gles.cpp`.
2. **Anillo de índices de 8 MB como víctima principal (R-02) / timeout que pisa igual
   (R-03).** El anillo pequeño multiplica la exposición de los draws stencil indexados
   a R-01; y cualquier stall > 2 s convierte la espera en pisado garantizado. Ambos con
   falsificador de coste cero en logcat existente o fprintf temporal.
3. **Ordenación CPU→GPU sin barrera tras el mapping coherente (R-04).** Baja
   probabilidad en Adreno monocontexto, pero es el único otro punto del pipeline de
   datos (struct `Ring`, `uniform()`, `glBindVertexBuffer`,
   `glDrawElementsBaseVertex`) donde Metal y GLES divergen en garantías de
   visibilidad, y su falsificador es una sola línea. Probar solo si R-01+R-03 no
   eliminan el parpadeo.
