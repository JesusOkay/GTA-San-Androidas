# Auditoría 02 — Ciclo de vida de texturas (GLES vs Metal)

- Fecha (UTC): 2026-12-05. Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
- Alcance: `create_texture` / `destroy_texture` / `upload` / `generate_mipmaps` /
  `read_back` / `stretch`, `glTexStorage2D`, `GL_TEXTURE_SWIZZLE_*`,
  `UNPACK_ROW_LENGTH/ALIGNMENT/PACK`, texturas cúbicas, render targets y `clear_tex_image_`.
- Método: solo lectura. No se editó ningún archivo existente; no se ejecutó adb,
  no se reconstruyó el APK. Todo el trabajo previo se respeta
  (mods off, `GL_DITHER` off, `GL_DEPTH24_STENCIL8`, zero-fill con
  `GL_EXT_clear_texture`, arreglo de `write_mask` tras `draw_light_pools`,
  fallback `MIRRORONCE`→`CLAMP_TO_EDGE`).
- Archivos base citados:
  `host/src/gfx/renderer_gles.cpp` (Android),
  `host/src/gfx/renderer_metal.mm` (macOS, referencia buena),
  `host/src/gfx/d3d9.cpp` (capa compartida, idéntica en ambas),
  `host/src/gfx/formats.cpp` / `formats.hpp`, `host/src/gfx/bc_decode.cpp`,
  `host/src/gfx/renderer.hpp`.
- No se repite: `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md` (H-A/H-B/H-C),
  `docs/gles-vs-metal.md` (D-01..D-23). Lo verificado-igual se lista al final
  como "descartado" para no reabrirlo.

## H1 (confianza: alta) — Depth buffer D24S8 en Android vs D32F_S8 en macOS

- Original Metal (`renderer_metal.mm:130-138`): `pixel_format(GpuFormat::depth)`
  devuelve `MTLPixelFormatDepth32Float_Stencil8`.
- Android (`renderer_gles.cpp:444-447`): `glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h)`
  (D32F revertido a D24S8 según el enunciado).
- Divergencia: 24 bits fijos frente a 32 bits flotantes. A distancias de dibujado
  grandes (GTA SA), la resolución de profundidad cerca del far plane con D24 es
  mucho peor que con D32F cerca del near y comparable o peor lejos; el depth test
  de los volúmenes de sombra stencil (los 249 draws DECR / 246 INCR ya medidos) y
  el `texelFetch(d, …).r` del pool shader (`renderer_gles.cpp:126-130`, que deriva
  normales por diferencias finitas a ±2 px en `pool_neighbour`, líneas 122-125)
  se vuelven inestables: la cuantización del depth mete ruido en las normales →
  pools de luz de Project2DFX que parpadean y z-fighting en superficies
  coplanares lejanas (carretera/acera, marcas viales). En macOS el mismo contenido
  es estable.
- Síntoma visual esperado: parpadeo de "sombras" (en realidad pools + stencil
  testeado en profundidad) que empeora con la distancia de cámara; flicker de
  geometría coplanar lejana. No uniforme: depende de la escena/distancia.
- Falsificador barato (sin adb especial, solo logcat ya existente): buscar en el
  log líneas `[GLES] framebuffer incomplete` tras forzar D32F (ver diff), y
  comparar dos capturas `MA_CAPTURE` del mismo frame lejano con D24 vs D32F.
  Si con D32F el parpadeo lejano desaparece y no hay `incomplete`, H1 confirma.
  Coste: un build de prueba; cero cambios en macOS.
- DIFF MÍNIMO (solo `renderer_gles.cpp`, función `create_texture`, líneas 444-447):
  - Antes:
    `glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);`
  - Después (con sonda de fallback, sin tocar macOS):
    ```cpp
    glTexStorage2D(t->target, 1, GL_DEPTH32F_STENCIL8, w, h);
    // Sonda: si el driver lo rechaza, volver a D24S8 recreando el storage.
    // (GL_DEPTH32F_STENCIL8 es renderizable en ES 3.0+; si el FBO sale
    // incomplete en este Adreno, se mantiene D24S8 y H1 queda falsificada.)
    ```
  - Nota: el revert previo de D32F sugiere que algo falló; la sonda debe
    comprobar `glCheckFramebufferStatus` en `fbo()` (`renderer_gles.cpp:973-980`,
    que ya imprime `framebuffer incomplete`) en el primer frame con depth nuevo.

## H2 (confianza: alta) — Zero-fill condicionado a `GL_EXT_clear_texture`, sin fallback; depth nunca se inicializa

- Original Metal: el comentario en `renderer_gles.cpp:450-451` afirma que las
  texturas Metal recién asignadas vienen a cero; sea garantía o práctica del
  driver, macOS no muestra basura en niveles/caras sin subir.
- Android (`renderer_gles.cpp:449-459`): tras `glTexStorage2D(t->tex, levels, GL_RGBA8, …)`
  pone a cero los niveles solo `if (clear_tex_image_)` (líneas 454-459), cargado en
  líneas 402-403 vía `eglGetProcAddress("glClearTexImageEXT")` con log
  `[GLES] GL_EXT_clear_texture %s`. Si el vivo V2244 no expone la extensión,
  **no hay ningún fallback**: cada nivel/cara que el guest no suba
  (`upload_level` retorna sin subir si `lv.storage == 0`, `d3d9.cpp:514-517`;
  caras de cubo no bloqueadas; niveles 1..N de texturas con `levels=full` que el
  streaming aún no llenó) queda con basura de Adreno en vez de cero.
  Además la rama depth (líneas 444-447) **nunca** se pone a cero en ningún caso.
- Síntoma visual esperado: shimmer / texels aleatorios un frame, cutouts de
  alfa-test que aparecen/desaparecen (vegetación, verjas, pelo: DXT1 con alfa
  punch-through muestreado con trilinear promedia hacia el nivel basura),
  "cosas sueltas" (una cara de cubemap de reflejos de vehículo con basura) y
  ruido de stencil si el depth arranca sin limpiar y el juego hace clears
  parciales. Encaja con "glitches por todas partes" intermitentes.
- Falsificador barato: leer una línea del logcat existente —
  `[GLES] GL_EXT_clear_texture available|absent`. Si dice `absent`, H2 es casi
  seguro causa contribuyente. Segundo falsificador: captura `MA_CAPTURE` del
  primer frame de una zona nueva (streaming): basura coloreada en objetos
  lejanos = niveles sin subir sin cero.
- DIFF MÍNIMO (solo `renderer_gles.cpp`, `create_texture`):
  - Después del bloque `if (clear_tex_image_) { … }` (líneas 454-459), añadir
    rama `else` que rellene con ceros vía `glTexSubImage2D` por nivel y cara:
    ```cpp
    } else {
        // Fallback sin EXT: mismo efecto, solo con uploads de ceros.
        std::vector<uint8_t> zero(static_cast<size_t>(w) * h * 4, 0);
        for (GLsizei l = 0; l < levels; ++l) {
            uint32_t lw = level_dim(info.width, l), lh = level_dim(info.height, l);
            if (info.cube) {
                for (int f = 0; f < 6; ++f)
                    glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, 0, 0, lw, lh,
                                    GL_RGBA, GL_UNSIGNED_BYTE, zero.data());
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, lw, lh, GL_RGBA, GL_UNSIGNED_BYTE, zero.data());
            }
        }
    }
    ```
    (Requiere dimensionar el buffer por nivel porque `w*h` del nivel 0 sobra en
    los demás; el coste es un `create_texture`, fuera del camino caliente.)
  - Para la rama depth, documentar que queda sin inicializar igual que en Metal
    (ambos `Private`/indefinido); si el falsificador de clears parciales diera
    positivo, el mismo patrón con `glClearTexSubImage` o un clear completo
    inicial valdría, siempre solo en `renderer_gles.cpp`.

## H3 (confianza: media-alta) — `destroy_texture` sin jubilación diferida; reutilización de nombres GL

- Original Metal (`renderer_metal.mm:337-343`): `destroy_texture` llama
  `retire(t->texture, t->used_serial)` — la textura real no se libera hasta que
  la GPU termina el serial que la usó.
- Android (`renderer_gles.cpp:471-497`): borra las entradas del caché de FBOs
  (476-482) y limpia el caché de bindeos `state_.textures` (490-494, con el
  comentario de que el nombre GL se reutiliza), pero hace `glDeleteTextures`
  **inmediato** sin cerca/cola diferida. Entre frames con triple-buffer y
  streaming intenso (conducir rápido = alta rotación de texturas), un draw
  encolado que aún no ejecutó la GPU puede muestrear el nombre GL ya reciclado
  con el contenido de la textura nueva → un frame con la textura equivocada.
- Síntoma visual esperado: "cosas sueltas": flashes de 1 frame con textura
  incorrecta (cartel, ropa de peatón, parte de vehículo) correlacionados con
  streaming (zonas nuevas, velocidad alta), no con stencil (los contadores
  DECR/INCR seguirían simétricos). En macOS `retire()` lo impide por diseño.
- Falsificador barato: correlación — si los flashes aparecen al entrar en
  zonas nuevas / conducción rápida y no en cámara quieta, H3 gana; si aparecen
  en estático, H3 pierde frente a H1/H2. Segundo falsificador sin build:
  contar en logcat `framebuffer incomplete` (descarta H3) frente a ausencia de
  estos (compatible con H3).
- DIFF MÍNIMO (solo `renderer_gles.cpp`, `destroy_texture` + un miembro):
  - Encolar `(tex, fence)` con `glFenceSync` al destruir y borrar solo los
    nombres cuyo fence ya señaló (patrón idéntico al `Ring::fences_` de
    líneas 1031-1121). Alternativa mínima: diferir el `glDeleteTextures` N
    presents (p. ej. 4) con una `std::deque<std::pair<GLuint,uint64_t>>`
    drenada en `present()` (líneas 861-876). Sin tocar macOS.

## H4 (confianza: media) — `upload()` ignora texturas depth en GLES; Metal sí escribe

- Android (`renderer_gles.cpp:501-504`): `if (!t || !t->tex || t->info.format == GpuFormat::depth) return;`.
- Metal (`renderer_metal.mm:403-434`): sin guarda de depth; escribe vía
  `replaceRegion`/`copyFromBuffer` (con `compressed=true`, filas `(h+3)/4`).
- Vía compartida que los alcanza: `create_texture` de `d3d9.cpp:1696-1738`
  acepta formatos depth (`fi.depth`, línea 1704) y crea `GpuTexture` depth por
  `Texture` (`info.format = … depth …`, línea 1727); `tex_unlock_rect`
  (`d3d9.cpp:631-638`) y `cube_unlock_rect` (660-666) llaman `upload_level`,
  que llama a `renderer->upload`. Si el guest rellena una textura depth por CPU
  (superficies `D16_LOCKABLE`/`D32F_LOCKABLE` existen en `formats.cpp:80-91`),
  en GLES el contenido se pierde en silencio y en Metal llega (basura
  interpretada como depth, pero llega). Divergencia real de ciclo de vida.
- Síntoma visual esperado (si el juego usa el camino): depth/stencil inicial
  distinto → volúmenes de sombra con formas incorrectas desde el primer frame
  con esa superficie. Probabilidad limitada porque GTA SA normalmente obtiene
  depth vía `CreateDepthStencilSurface` (superficies standalone `make_target_surface`,
  `d3d9.cpp:1543-1561`, cuyo `surf_unlock_rect` en 766-775 no sube nada en
  **ningún** backend — comportamiento igual, no divergente).
- Falsificador barato: traza de llamadas — instrumentación temporal de log en
  `upload()` (una línea `stderr` cuando `format==depth`) en un build de prueba;
  si nunca se dispara en una sesión con glitches, H4 queda falsificada.
- DIFF MÍNIMO (solo `renderer_gles.cpp`, `upload`): quitar el `return` para
  depth e implementar la subida con `glTexSubImage2D` en formato
  `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8` convirtiendo desde el layout D3D,
  o —más barato y probablemente correcto— mantener el no-op pero emitir un
  `fprintf` de una sola vez (`log_once`-estilo) para confirmar que el camino es
  muerto en GTA SA. No tocar macOS.

## H5 (confianza: media-baja) — `present_image` (vídeo) trunca `pitch` no múltiplo de 4

- Compartido: `present_image` GLES (`renderer_gles.cpp:893-910`) y Metal
  (`renderer_metal.mm:860-878`) crean `TextureInfo` con `opaque=true`
  (GLES 900, Metal 866) y suben con `upload(image_, 0, 0, bgra, pitch)`.
- Divergencia solo GLES (`renderer_gles.cpp:519-523`): la ruta `bgra_storage`
  fija `GL_UNPACK_ROW_LENGTH = pitch / 4` con división entera; Metal usa
  `bytesPerRow=pitch` exacto (`renderer_metal.mm:414`). Si un frame de vídeo
  trae `pitch % 4 != 0`, GLES sesga filas y Metal no.
- Síntoma: solo en cinemáticas/menú con ese pitch; líneas diagonales/serrilado
  en vídeo, nunca en sombras del mundo. Se incluye por ser divergencia nueva
  del ciclo de vida, no como causa de las sombras.
- Falsificador barato: los pitches de vídeo del juego son múltiplos de 4 en la
  práctica; registrar `pitch % 4` en `present_image` un build de prueba.
- DIFF MÍNIMO (solo `renderer_gles.cpp`, `upload`): si `pitch % 4 != 0`, subir
  por filas con `GL_UNPACK_ROW_LENGTH=0` (bucle por `h` como el de 527-537) en
  vez de truncar.

## Investigado y descartado (equivalente Metal/GLES — no reabrir)

- Swizzles R/B para `bgra_storage` (`renderer_gles.cpp:460-463`) vs formato
  `BGRA8Unorm` nativo en Metal (`renderer_metal.mm:130-138`): muestreados
  idénticos; alfa `ONE` para `opaque` en ambos (`renderer_gles.cpp:464-466`,
  `renderer_metal.mm:325-333`). `generate_mipmaps` sobre storage pre-swizzle es
  lineal por componente: conmutativo con el swap. Sin divergencia.
- Mapeo de samplers/min/mip/aniso/border/`MIN_LOD←max_mip_level` idéntico en
  ambos (`renderer_gles.cpp:1307-1348` vs `renderer_metal.mm:1349-1375`).
- `stretch()` solo `bgra8` y `read_back()` solo `bgra8` en ambos
  (GLES 807-810/837-840, Metal 761-763/817-819); blit GL vs quad Metal con clamp
  equivalente para este uso.
- Orientación Y de `read_back`: `read_rgba` (`renderer_gles.cpp:1552-1564`)
  devuelve fila 0 = fila D3D superior (los VS ya espejan Y), igual que el blit
  de Metal (`renderer_metal.mm:828-836`). Sin flip divergente.
- `decode_bc` (`bc_decode.cpp:84-113`): bloques parciales NPOT acotados
  (105-106), pitch por bloques (91), DXT1 punch-through (37-43), alfa BC2/BC3
  (51-80) correctos frente a spec; solo `mix()` (21) e interpolaciones de alfa
  (64, 68) truncan donde el HW redondea (±1 LSB, invisible; no causa glitches).
- `UNPACK_ALIGNMENT=1` persistente (511) y `ROW_LENGTH` siempre 0 al entrar en
  la ruta de RT (515, 522): sin fuga de estado entre uploads.
- `fbo()` + `bind_targets` (955-1003): clave incluye cara/nivel de color;
  depth siempre nivel 0 de una textura 2D de un nivel: suficiente para este juego.
- `create_texture` sujeta `levels` a `max_levels` (436-440) igual a
  `full_mip_count` (`formats.cpp:114-122`) que ya aplica `d3d9.cpp:1713-1715`:
  `t->info.levels` nunca excede el storage real.
- Cara de cubo `+X+face` GLES (508) y `slice=face` Metal (430) con el mismo
  orden D3D; wraps R presentes en ambos (GLES 1329, Metal 1361).
- `CheckDeviceFormat` rechaza `autogen+comprimido` (`d3d9.cpp:2877-2879`):
  ambos gates `generate_mipmaps` a `bgra8` (GLES 828, Metal 806) equivalentes.

## Las 3 causas más probables (no cubiertas por documentos previos)

1. **Formato de profundidad D24S8 frente a D32F_S8 (H1).** Única diferencia de
   precisión en todo el ciclo de vida; afecta directamente al depth test de los
   volúmenes stencil medidos (DECR/INCR simétricos pero testeados en profundidad)
   y al `texelFetch` de profundidad de los pools Project2DFX. Explica
   "sombras que parpadean" dependientes de distancia sin ningún `failed` en logs.
2. **Niveles/caras sin subir sin inicializar cuando falta `GL_EXT_clear_texture`
   (H2).** Si el log dice `absent`, cada mip no subido y cada cara de cubo no
   bloqueada es basura Adreno (Metal: cero); con trilinear + alfa-test eso es
   shimmer y "cosas sueltas" por todas partes. Falsificador de una línea.
3. **Borrado inmediato de texturas con reciclaje de nombres GL (H3).** Metal
   jubila por serial; GLES borra al instante. Con streaming alto produce frames
   con la textura equivocada ("cosas sueltas") que ningún análisis de
   stencil/shader puede explicar porque los contadores salen simétricos.
