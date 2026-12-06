# Auditoría de formatos y decodificación BC (GLES vs Metal)

Fecha: 2026-12-05. Rol: subagente de investigación (tema 11-formats).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo sin commit).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android).
Capa compartida: `host/src/gfx/d3d9.cpp`, `host/src/gfx/formats.cpp`,
`host/src/gfx/formats.hpp`, `host/src/gfx/bc_decode.cpp`,
`host/src/gfx/bc_decode.hpp`, `host/src/gfx/d3d9_defs.hpp`.

Restricciones respetadas: NO se ha editado ningún archivo existente, NO se ha
ejecutado `adb`, NO se ha reiniciado la app, NO se ha reconstruido el APK, NO se
ha instalado nada, NO se ha tocado hardware, NO se ha delegado. Solo lectura
(`read`/`grep`) + `mkdir -p` del directorio de salida. Todo el resultado va en
este archivo nuevo: `docs/audit/11-formats.md`.

Alcance asignado: `format_info`, `level_pitch`/`level_rows`/`full_mip_count`,
`needs_conversion`/`convert_to_bgra8`, expansión RGB565, modos BC1
3-colores+transparente, BC2/BC3 alpha, DXT2/4 premultiplicado. Buscar errores de
±1 LSB, canal o alpha que en Metal (formatos BC nativos) no aparecen.

Documentos previos NO repetidos: `docs/shadow-glitch.md` (H1–H5),
`docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas con logs: 249 draws
DECR/cull=2 y 246 INCR/cull=3, 0 shader-failed / framebuffer-incomplete),
`docs/gles-vs-metal.md` (D-01..D-23; D-18, D-21/D-22/D-02 ya integrados). En
particular D-06 ya dijo "BC por CPU verificado salvo ±1 LSB estático" y D-02 ya
cubrió "niveles sin inicializar" (hoy con cero-inicialización por
`GL_EXT_clear_texture`). Este informe NO re-arguye eso: concreta DOS
instancias exactas de ese ±1 LSB donde el LSB cruza un umbral de alpha-test y
se vuelve dependiente de cámara/LOD (mecanismo no descrito en D-06), más UNA
divergencia real de guarda de depth en la ruta `needs_conversion`→`upload`
que ningún informe previo cita.

Nota de compilación (relevante para riesgo macOS):
`host/CMakeLists.txt:63` compila `src/gfx/formats.cpp` en AMBAS plataformas
(compartido); `host/CMakeLists.txt:76-82` compila `src/gfx/bc_decode.cpp` SOLO
en ANDROID (`renderer_metal.mm` nunca llama a `decode_bc`). Luego los diffs en
`bc_decode.cpp` tienen riesgo macOS 0 por construcción; los diffs en
`formats.cpp` SÍ tocan macOS y se marcan como tales.

---

## F-01 (confianza media): `interpolated_alpha` trunca `/7` y `/5` — 1 LSB de alpha en DXT5 que cruza el alpha-test

- Qué hace Metal/macOS: `renderer_metal.mm:132-134` declara
  `MTLPixelFormatBC3_RGBA` (`pixel_format`, `formats.hpp:8`
  `GpuFormat::bc3` ← `formats.cpp:73-79` para `fmt::dxt4/dxt5`,
  `d3d9_defs.hpp:49-50`). El decode de los 8 valores de alpha BC3 lo hace el
  HW. El test propio del repo (`tests/gfx/test_bc_decode.cpp:44-48`) espera
  para `a0=255,a1=0,idx2` el valor `218` (= `1530/7` truncado; redondeado
  sería `219`), es decir, el repo congela el truncamiento como "correcto".
  El HW típico redondea al más cercano en la interpolación, de modo que en
  ~la mitad de las combinaciones `(a0,a1,idx)` Metal devuelve `+1` respecto a
  `bc_decode.cpp`.
- Qué hace Android: `bc_decode.cpp:58-80` (`interpolated_alpha`),
  líneas clave `bc_decode.cpp:63-65` (`/7`) y `bc_decode.cpp:67-69` (`/5`):
  ```cpp
  a[i + 1] = static_cast<uint8_t>(((7 - i) * a[0] + i * a[1]) / 7); // trunca
  a[i + 1] = static_cast<uint8_t>(((5 - i) * a[0] + i * a[1]) / 5); // trunca
  ```
  Llamado desde `decode_bc` (`bc_decode.cpp:100-103`, rama `default` = BC3),
  invocado a su vez desde `renderer_gles.cpp:512-517` (path
  `t->info.format != GpuFormat::bgra8` → `decode_bc(...)` → `glTexSubImage2D(
  ..., GL_RGBA, GL_UNSIGNED_BYTE, scratch_)`). El byte de alpha queda 1 LSB
  por debajo del HW en los casos con resto `>= div/2`.
- Síntoma visual esperado: NO es un "ruido ±1" difuso. El alpha de un texel
  DXT5 se compara en el shader contra `alpharef` con
  `round(cur.a*255) <op> u.fog.w` (`ff.cpp:361-363,528,664-666`, compartido).
  Si el juego usa un `ALPHAREF` pegado a un valor interpolado (típico en
  cutouts de sombra/blob con DXT5: bordes suaves empaquetados), los texels con
  resto alto cambian de lado del umbral solo en Android → borde de 1 texel de
  más/menos ("forma incorrecta"). Y como el LOD/mipmap elige otro nivel según
  la distancia, la forma cambia con la cámara entre frames ("parpadea"),
  aunque los estados stencil/depth estén perfectos. Estático por textura,
  dinámico por LOD: por eso D-06 ("estático, sin acción") subestimó el caso
  con alpha-test.
- Falsificador barato (sin hardware nuevo, sin rebuild):
  1. En Linux, test unitario puro sobre `decode_bc` (ya existe el harness
     `tests/gfx/test_bc_decode.cpp`, preset `ctest --preset linux-dev -N`
     lista 24 tests): decodificar el bloque de `test_bc_decode.cpp:46`
     (`a0=255,a1=0,idx2`) y afirmar `== 218` (trunca, comportamiento actual)
     vs `== 219` (redondeo HW). Si el redondeo da 219, la divergencia existe.
  2. En traza `MA_TRACE_TRIGGER`, buscar draws con textura DXT5
     (`fmt::dxt5`) + `alphatestenable=1` + `mipfilter>=1` sobre quads de
     sombra; si los glitches coinciden con esos draws, F-01 es candidato
     fuerte. Si no hay DXT5 con alpha-test en la escena, F-01 queda
     descartado para este caso concreto.
- DIFF MÍNIMO exacto (solo Android, macOS intacto):
  - Archivo: `host/src/gfx/bc_decode.cpp`
  - Función: `interpolated_alpha` (`bc_decode.cpp:58-80`)
  - Antes:
    ```cpp
    a[i + 1] = static_cast<uint8_t>(((7 - i) * a[0] + i * a[1]) / 7);
    ...
    a[i + 1] = static_cast<uint8_t>(((5 - i) * a[0] + i * a[1]) / 5);
    ```
  - Después:
    ```cpp
    a[i + 1] = static_cast<uint8_t>((((7 - i) * a[0] + i * a[1]) + 3) / 7);
    ...
    a[i + 1] = static_cast<uint8_t>((((5 - i) * a[0] + i * a[1]) + 2) / 5);
    ```
  - Riesgo macOS: **0 por construcción** (`bc_decode.cpp` solo se compila en
    Android, `host/CMakeLists.txt:76-82`; Metal nunca lo llama). Nota: el
    test `tests/gfx/test_bc_decode.cpp:48` (`218`) y `:52` habría que
    actualizarlo (pasa a `219` en los casos con resto alto); hoy ese test
    congela el truncamiento.
  - ¿Por qué no se propuso en D-06? D-06 agrupó toda la interpolación como
    "±1 LSB estático"; aquí se da el mecanismo de amplificación
    (umbral de alpha-test + LOD) y el diff con redondeo exacto.

## F-02 (confianza media-baja): `mix()` trunca `/3` y `/2` — 1 LSB de color en BC1, amplificado por MODULATE2X/4X y filtrado

- Qué hace Metal/macOS: BC1 nativo (`renderer_metal.mm:132`,
  `MTLPixelFormatBC1_RGBA`; `formats.cpp:60-65` `fmt::dxt1 → GpuFormat::bc1`).
  Interpolación de color según spec: `p2=(2·p0+p1)/3`, `p3=(p0+2·p1)/3`, y en
  modo punch (`c0<=c1`) `p2=(p0+p1)/2`, `p3=(0,0,0,0)`. El repo congela el
  truncamiento: `tests/gfx/test_bc_decode.cpp:22-25` espera `170/85` para
  rojo/azul (cocientes exactos, no discriminan) pero `:31` espera `127` para
  `(255+0)/2` (truncado; redondeado sería `128`).
- Qué hace Android: `bc_decode.cpp:21`:
  ```cpp
  uint8_t mix(uint8_t a, uint8_t b, int wa, int wb, int div) { return static_cast<uint8_t>((wa * a + wb * b) / div); } // trunca
  ```
  usado en `color_block` (`bc_decode.cpp:25-49`): líneas `32-35` (`/3`,
  modo 4-colores cuando `c0>c1`) y `38-40` (`/2`, modo punch cuando
  `c0<=c1`, con `p[2][3]=255; p[3]={0,0,0,0}`). Endpoints vía `expand565`
  (`bc_decode.cpp:13-19`, replicación de bits, spec-correcta). El `/3` y el
  `/2` truncan; el HW redondea en parte de los casos → hasta 1 LSB por canal
  en `p2/p3`.
- Síntoma visual esperado: en DXT1 con punchthrough (muy usado en TXD de GTA
  para vallas/vegetación/cutouts y quads de sombra estática), el texel `p2`
  queda `127` en vez de `128` en el caso medio. Tras filtrado bilineal
  (mezcla con vecinos opacos/transparentes) y stage `MODULATE2X/4X`
  (`d3d9_defs.hpp:188-215`, `ff.cpp:406-430,599-635`), el error se duplica o
  cuadruplica en el framebuffer → franja de borde sistemáticamente más oscura
  en Android que en macOS. Con mipmaps el color del borde cambia con el LOD →
  "suciedad" que se mueve con la cámara; combinado con alpha-test del punch
  (`p3` transparente exacto en ambos, verificado) la silueta no parpadea por
  alpha, pero el borde de color sí "respira". Encaja con "cosas sueltas" más
  que con el parpadeo fuerte del stencil.
- Falsificador barato:
  1. Unitario en Linux con el bloque de `test_bc_decode.cpp:28-32`
     (`punch` rojo/azul): el `p2` actual da `{127,0,127,255}`; con redondeo
     daría `{128,0,128,255}`. Una línea de `CHECK` decide si la divergencia
     existe, sin dispositivo.
  2. Traza: draws con `fmt::dxt1` + punch (no distinguible por FOURCC; hace
     falta inspeccionar bloques) + `MODULATE2X/4X` en stages; si los
     artefactos de borde correlacionan con esos stages, F-02 gana peso. Si la
     escena solo usa DXT1 opaco (`c0>c1` con cocientes exactos), F-02 es
     irrelevante aquí.
- DIFF MÍNIMO exacto (solo Android, macOS intacto):
  - Archivo: `host/src/gfx/bc_decode.cpp`
  - Función: `mix` (`bc_decode.cpp:21`)
  - Antes:
    ```cpp
    uint8_t mix(uint8_t a, uint8_t b, int wa, int wb, int div) { return static_cast<uint8_t>((wa * a + wb * b) / div); }
    ```
  - Después:
    ```cpp
    uint8_t mix(uint8_t a, uint8_t b, int wa, int wb, int div) { return static_cast<uint8_t>((wa * a + wb * b + div / 2) / div); }
    ```
  - Cubre `/3` (+1) y `/2` (+1) a la vez. Riesgo macOS: **0**
    (mismo motivo que F-01). Requiere actualizar `test_bc_decode.cpp:31`
    (`127→128` en ese caso) y revisar `:24-25` (allí los cocientes son
    exactos, no cambian).
  - Relación con D-06: D-06 citó `bc_decode.cpp:25-80` como "verificado salvo
    ±1 LSB"; este hallazgo es la concreción con líneas, valores del test y
    mecanismo de amplificación (×2/×4 + filtrado), no una repetición.

## F-03 (confianza baja como causa, alta de que el código diverge): `needs_conversion` es verdad para formatos depth — GLES y Metal hacen cosas distintas si un depth se bloquea

- Qué hace Metal/macOS: `formats.cpp:124`
  `needs_conversion(f) = (f != fmt::a8r8g8b8 && !format_info(f).compressed)`.
  Para `fmt::d16/d24s8/d24x8/d32/...` (`formats.cpp:80-92`,
  `FormatInfo{depth=true, bytes=4, gpu=depth}`, `d3d9_defs.hpp:34-43`) devuelve
  `true` (no es `a8r8g8b8` y no es comprimido). Si un depth llegara a
  `upload_level` (`d3d9.cpp:510-530`), la rama `needs_conversion` (`:520-523`)
  llamaría a `convert_to_bgra8` (cuyo `switch` no tiene caso depth →
  `default: break`, deja `{0,0,0,255}` = negro opaco) y luego a
  `renderer->upload(t->gpu, ..., tmp, w*4)`. El `upload` de Metal
  (`renderer_metal.mm:403-434`) NO tiene guarda de depth: calcula
  `w,h,rows,region` y hace `replaceRegion` o copia por blit SOBRE la textura
  depth con bytes BGRA. Basura estructurada en el depth.
- Qué hace Android: el `upload` de GLES (`renderer_gles.cpp:501-504`) SÍ
  tiene guarda:
  ```cpp
  if (!t || !t->tex || t->info.format == GpuFormat::depth) { return; }
  ```
  luego el mismo `upload_level` con formato depth se descarta en silencio
  (depth intacto) mientras en Metal se corrompe. Divergencia real de código,
  en la intersección exacta del alcance (`format_info`/`needs_conversion`).
- Síntoma visual esperado (si se alcanza): depth corrupto en Metal vs depth
  intacto en Android → sombras/z-fighting SOLO en macOS, o al revés según
  quién escriba después. En la práctica el juego casi nunca hace `LockRect`
  sobre depth textures (son render targets GPU-only; `create_texture`
  `d3d9.cpp:1722-1734` las crea con `pool != systemmem/scratch` y el juego
  las usa vía `SetDepthStencilSurface`, no vía locks). Por eso la confianza
  como causa de los glitches actuales es BAJA; se incluye porque es la única
  divergencia Metal↔GLES encontrada dentro de `formats.cpp` que ningún
  informe previo cita, y porque "cosas sueltas" podrían ser un `UpdateSurface`
  con formato depth en algún espejo/shadow-camera.
- Falsificador barato (solo logs, sin rebuild):
  `grep` en traza `MA_TRACE_TRIGGER` + `log_once` de `d3d9.cpp` buscando
  `CreateTexture`/`LockRect`/`UpdateSurface` con formato `70/71/73/75/77/79/
  80/82/83` (los d16..d32f de `d3d9_defs.hpp:34-43`). Si no aparece ninguno
  en frames con glitch, F-03 queda descartado como causa y pasa a deuda
  técnica.
- DIFF MÍNIMO exacto (OJO: toca macOS — evitar si es posible):
  - Archivo: `host/src/gfx/formats.cpp`
  - Función: `needs_conversion` (`formats.cpp:124`)
  - Antes:
    ```cpp
    bool needs_conversion(uint32_t f) { return f != fmt::a8r8g8b8 && !format_info(f).compressed; }
    ```
  - Después:
    ```cpp
    bool needs_conversion(uint32_t f) { return f != fmt::a8r8g8b8 && !format_info(f).compressed && !format_info(f).depth; }
    ```
  - Riesgo macOS: **SÍ TOCA macOS** (`formats.cpp` compartido,
    `host/CMakeLists.txt:63`; `d3d9.cpp:510-530` compartido). Por la
    restricción "preferir cambios solo en `renderer_gles.cpp`" y "evitar
    macOS", la alternativa sin tocar macOS es NO cambiar `formats.cpp` y, si
    el falsificador mostrara locks de depth reales, añadir en Metal la misma
    guarda que ya tiene GLES (`renderer_metal.mm:403`, early-out si
    `t->info.format == GpuFormat::depth`) — pero ESO también toca macOS.
    Conclusión: no aplicar ningún diff de F-03 hasta que el falsificador
    demuestre que se alcanza; hoy es solo divergencia latente documentada.
    El path GLES ya es el "seguro" (descarta), así que por coherencia el
    coordinador debería alinear Metal a GLES, no al revés, cuando toque.

---

## Cobertura del alcance (verificado correcto, sin diff)

Para que conste que se revisó todo lo pedido y no solo lo que diverge:

- `format_info` (`formats.cpp:24-97`): mapeos `dxt1→bc1` (`:60-65`),
  `dxt2/dxt3→bc2` (`:66-72`), `dxt4/dxt5→bc3` (`:73-79`), bytes `8/16/16`
  correctos (un bloque BC 4×4), `depth→bytes=4,gpu=depth` (`:80-92`).
  DXT2/DXT4 (premultiplicados) colapsan a `bc2/bc3` SIN flag premult: es lo
  correcto para el decode (los valores almacenados ya vienen multiplicados y
  tanto Metal nativo como `decode_bc` devuelven los valores tal cual; el
  blending lo decide el juego vía `ff.cpp`). D-06 ya lo dijo; se confirma y
  no se propone nada: un "un-premultiply" en `decode_bc` SERÍA el bug.
- `level_pitch` (`formats.cpp:101-108`): `max(1,(w+3)/4)*bytes` para BC
  (pitch de fila de bloques, como pide D3D9) y `(w*bytes+3)&~3` (alineo
  DWORD) para no comprimidos. `level_rows` (`:110-112`):
  `max(1,(h+3)/4)` vs `h`. `full_mip_count` (`:114-122`): conteo con
  `max(1,w/2)` idéntico a `level_dim` (`:99`). Los tres se usan en
  `d3d9.cpp:549-551,746-747,1713,1826-1827,1844-1845,1864` de forma
  consistente (alloc `pitch*rows`, `min` de rows en `UpdateSurface`). Sin
  divergencia Metal↔GLES (ambos reciben el mismo `pitch` desde la capa
  compartida; Metal lo pasa a `bytesPerRow` en `renderer_metal.mm:414,425` y
  GLES a `decode_bc` como `src_pitch` en `renderer_gles.cpp:514`).
- `convert_to_bgra8` (`formats.cpp:126-209`): canales verificados contra el
  layout LE de D3D (`a8r8g8b8: B,G,R,A` en `:137-142`; `a8b8g8r8: R,G,B,A`
  en `:148-153`; `r8g8b8: B,G,R` en `:159-163` por analogía con el DWORD;
  `r5g6b5` bits `11-15/5-10/0-4` en `:164-169`; `x1/a1` bit15 alpha en
  `:171-179`; `a4r4g4b4` nibbles `A,R,G,B` en `:180-188`; `a8→(0,0,0,A)` en
  `:189-192`; `l8→(L,L,L,255)` en `:193-195`; `a8l8→(L,L,L,A)` con `L=s[0]`
  en `:196-199`). `expand(v,bits)=(v*255+max/2)/max` (`:14-20`, redondeo al
  más cercano) difiere en ≤1 de `expand565` por replicación
  (`bc_decode.cpp:13-19`), pero AMBOS backends usan el MISMO
  `convert_to_bgra8` (la divergencia BC-vs-R5G6B5 existe igual en macOS, no
  es GLES-específica). Sin diff.
- BC1 punch (`bc_decode.cpp:31,37-43`): condición `c0>c1` → 4 colores, si no
  3+transparente con `p[3]={0,0,0,0}`. Correcto y coincidente con
  `MTLPixelFormatBC1_RGBA`. Test `test_bc_decode.cpp:28-32` lo fija.
- BC2 alpha explícita (`bc_decode.cpp:51-56`): `nibble*17` es EXACTO
  (`15*17=255`), sin error posible. Test `:35-43` lo fija. Sin diff.
- `upload` BC en GLES (`renderer_gles.cpp:512-517`) escribe `w*h*4` RGBA
  tight con `UNPACK_ROW_LENGTH=0`; `upload` Metal (`renderer_metal.mm:403-
  434`) escribe el bloque comprimido con `bytesPerRow=pitch`. Ambos
  correctos en su dominio. `generate_mipmaps` salta BC en AMBOS
  (`renderer_gles.cpp:827-835` y `renderer_metal.mm:805-815`: `format !=
  bgra8 → return`), luego no hay divergencia de autogen-BC (D-08 sigue
  válido).
- `needs_conversion` (`formats.cpp:124`) salvo el caso depth de F-03:
  `a8r8g8b8→false`, comprimidos→`false`, resto→`true`, con `upload_level`
  (`d3d9.cpp:520-526`) convirtiendo a `w*4` tight. Correcto.

---

## Las 3 causas más probables de glitches NO cubiertas ya por los documentos previos

Ordenadas por confianza dentro del alcance formatos/BC (todas NUEVAS respecto
a D-01..D-23 y H-A/H-B/H-C/H1–H5):

1. **F-01: alpha BC3 truncado cruza el alpha-test en DXT5 (media).** Es el
   único ±1 LSB del alcance con mecanismo de amplificación concreto
   (umbral + LOD → forma incorrecta dependiente de cámara). Si las sombras
   problemáticas usan DXT5 con cutout, este es el primer sitio donde mirar
   tras lo ya integrado (D-02/D-18/D-21/D-22).
2. **F-02: color BC1 truncado amplificado por MODULATE2X/4X (media-baja).**
   Borde de 1 LSB en DXT1-punch que el filtrado + ×2/×4 vuelve visible como
   halo/"cosa suelta" en bordes. Segundo en la lista porque requiere el stage
   ×2/×4 para notarse.
3. **F-03: guarda de depth asimétrica tras `needs_conversion` (baja como
   causa, alta como divergencia latente).** Ningún informe previo la cita;
   probablemente no se alcanza en el juego, pero es la única divergencia de
   código Metal↔GLES dentro de `formats.cpp`/`upload` y debe cerrarse con el
   falsificador de formatos depth antes de dar por buena la capa de formatos.

Riesgo macOS de los diffs: F-01 y F-02 = 0 (solo `bc_decode.cpp`, solo
Android). F-03 = toca compartido: NO aplicar sin evidencia del falsificador.
