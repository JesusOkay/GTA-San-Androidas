# Auditoría de lifecycle/orden en la capa D3D9 compartida (`host/src/gfx/d3d9.cpp`)

Fecha: 2026-12-05. Rol: subagente de investigación (capa `d3d9`). Repo: `/home/jesus/.src/MacAndreas`
(port MacAndreas → Android ARM64; todo el trabajo del port está SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: macOS/Metal (`host/src/gfx/renderer_metal.mm`).
Backend nuevo: Android (`host/src/gfx/renderer_gles.cpp`).
Capa auditada: `host/src/gfx/d3d9.cpp` completa (Device/Resource/Texture/Surface/Buffer,
`reset_state`, `begin_call`/`prepare_draw`, `dev_present`, `dev_clear`, `dev_set_render_state`,
`SetRenderTarget`/`SetDepthStencilSurface`, `DrawPrimitive`/`DrawIndexedPrimitive`/`Draw*UP`,
`UpdateSurface`/`UpdateTexture`/`GetRenderTargetData`/`GetFrontBufferData`, `ColorFill`,
`StretchRect`, `dev_reset`).

Restricciones respetadas: NO se ha editado ningún archivo existente, no se ha ejecutado `adb`,
no se ha reiniciado la app, no se ha reconstruido el APK, no se ha instalado nada, no se ha
delegado a otros agentes. Solo se crea este archivo. Comandos de solo lectura ejecutados con
timeout: `rg` sobre `host/src/gfx/`, `host/src/native/`, `host/src/platform/`, `manifest/`
(ver `surface_storage`, `read_rgba`, `reset_stream_zero`, referencias a queries y a
`set_mask_widening`); lecturas directas de `d3d9.cpp:1-3026`, `renderer.hpp:1-183`,
`d3d9_defs.hpp:1-373`, `formats.cpp:1-211`, `renderer_gles.cpp:320-1707` (fragmentos),
`renderer_metal.mm:290-939` (fragmentos), `ff.cpp:184-247`.

No duplicación (verificado antes de redactar):
- `docs/shadow-glitch.md` (H1–H5: precisión D24, FBO incompleto silencioso, clear con
  `depth_==NULL`, alpha-test sin mods, objetos rotados): no se repite. Estado actual: el
  cambio D24S8→D32FS8 está REVERTIDO (`renderer_gles.cpp:445` hoy fija `GL_DEPTH24_STENCIL8`);
  mods desactivados por defecto, `GL_DITHER` off (`renderer_gles.cpp:400`), cero-inicialización
  de niveles de textura (`renderer_gles.cpp:454-459`, `GL_EXT_clear_texture`), arreglo de
  `write_mask` tras `draw_light_pools` (`renderer_gles.cpp:796-799`), fallback MIRRORONCE→CLAMP
  ya integrados.
- `docs/d3d9-shared-audit.md` (H-A/H-B/H-C FALSIFICADAS con logs reales: hay 249 draws
  DECR/`cull=2` y 246 INCR/`cull=3`, 0 `shader failed` / `framebuffer incomplete`; `prepare_draw`
  `d3d9.cpp:1126-1148` correcto; `reset_state`, `dev_present`, `dev_clear`, `dev_set_render_target`
  + `full_viewport`, `build_pipeline_key`/`build_uniforms` correctos): no se repite. Esta
  auditoría NO discute balance INCR/DECR, mapeos de enums, gating de clear ni `write_mask`.
- `docs/gles-vs-metal.md` (D-01..D-23): no se repite. En particular D-02 (mips sin inicializar,
  ya mitigado), D-18 (write_mask pools, ya arreglado), D-21 (dither), D-22 (mirroronce),
  D-10 (`stretch` equivalente), D-14 (`stride==0`), D-15 (cara/nivel de depth ignorado en ambos)
  se citan solo como contexto.

Enfoque: la capa `d3d9.cpp` es COMPARTIDA (compila igual para macOS y Android), así que un bug
-interno- afecta a ambos… salvo cuando Metal lo enmascara (memoria unificada `Shared`,
barreras explícitas `end_encoder`/`submit`/`waitUntilCompleted`, validación ruidosa del encoder,
páginas frescas a cero) y el tiler de Adreno + el estado lazy de GLES (`set_targets` sin bind,
caché `State`, FBOs separados por par color/depth) lo convierte en artefacto visible
(parpadeo, formas incorrectas, "cosas sueltas"). Cada hallazgo indica si el fix tocaría macOS.

---

## F1 — `reset_stream_zero` destruye los bindings en cada `Draw*UP` (CONFIANZA: ALTA)

Símbolos: `reset_stream_zero` (`d3d9.cpp:1400-1405`), `dev_draw_primitive_up`
(`d3d9.cpp:1407-1433`, llamada en `:1412`), `dev_draw_indexed_primitive_up`
(`d3d9.cpp:1435-1474`, llamada en `:1442`), `gather_streams` (`d3d9.cpp:1172-1196`),
`resident_streams` (`d3d9.cpp:1265-1296`).

- Qué hace el original (D3D9 real): los draws `DrawPrimitiveUP`/`DrawIndexedPrimitiveUP` usan
  punteros de usuario y NO modifican el estado de `SetStreamSource`/`SetIndices`. El juego puede
  hacer `SetStreamSource(VB) → Draw → DrawUP(volúmenes) → Draw` esperando que el VB siga enlazado.
- Qué hace el host (`d3d9.cpp:1400-1405`):
  ```cpp
  void reset_stream_zero(Device& d) {
      rebind(d.streams[0].buffer, 0);   // suelta el VB del invitado
      d.streams[0].offset = 0;
      d.streams[0].stride = 0;
      rebind(d.indices, 0);             // suelta el IB del invitado
  }
  ```
  y ambos `Draw*UP` lo llaman INCONDICIONALMENTE (`:1412`, `:1442`). `rebind` (`:409-417`) hace
  `release(old)`, luego el slot queda a 0. El binding del invitado se pierde para siempre.
- Qué hace Android con eso: el siguiente draw residente que reutilice `stream0`/índices sin
  re-enlazar cae en `gather_streams` (`:1178-1181`, `log_once("draw skipped: no vertex buffer
  bound to a used stream")` + `return false`) y el draw SE OMITE EN SILENCIO; el indexado
  devuelve `kInvalidCall` (`:1338-1342`, `"DrawIndexedPrimitive without an index buffer"`).
  En GLES el skip es silencioso (el `draw()` de `renderer_gles.cpp:646-751` simplemente no emite;
  solo `trace_draw` `:747-749` lo delataría por AUSENCIA).
- Qué hace Metal/macOS con lo mismo: el código host es idéntico, pero un draw sin VB falla en la
  validación del encoder de forma ruidosa y, sobre todo, el RenderWare de macOS re-enlaza streams
  por atómico en las escenas probadas, de modo que el clobber queda enmascarado (el bug existe en
  ambas plataformas, pero solo se MANIFIESTA donde el juego no re-enlaza: justo el camino de
  sombras, cuyos volúmenes viajan por UP y `vertex_ring_` — `renderer_gles.cpp:675-680` —,
  ver `docs/shadow-glitch.md` §1a).
- Síntoma visual esperado: mallas/quads que aparecen y desaparecen por frames (parpadeo) y
  "cosas sueltas" que faltan intermitentemente; si el draw omitido es el quad de oscurecido
  posterior al volumen, la sombra entera parpadea aunque el stencil esté perfecto (complementa,
  sin contradecir, los 249/246 draws balanceados ya medidos).
- Falsificador barato (sin rebuild, sin hardware nuevo): en el log existente / logcat del dueño,
  `grep -c "no vertex buffer bound to a used stream\|without an index buffer\|clamped: vertex range"`;
  cualquier conteo >0 en frames con glitch confirma exposición. Segunda vía: con
  `MA_TRACE_TRIGGER`, comparar nº de `[DRAW]` por frame entre frames con/sin glitch en la misma
  escena (los draws omitidos no trazan).
- DIFF MÍNIMO exacto (propuesto, NO aplicado):
  - Archivo: `host/src/gfx/d3d9.cpp` (CAPA COMPARTIDA — TOCA macOS: cambia también el
    comportamiento de Metal; no existe fix solo-`renderer_gles.cpp` porque el estado vive en
    `Device`. Se marca explícitamente. El cambio alinea con D3D9 real, riesgo macOS bajo pero
    distinto de cero).
  - Funciones: `dev_draw_primitive_up` (`:1407`) y `dev_draw_indexed_primitive_up` (`:1435`).
  - Antes (`:1412` y `:1442`): `reset_stream_zero(*d);`
  - Después (esqueleto; guarda/restaura con balance de refcounts vía `rebind`/`add_ref_guest`):
  ```cpp
  uint32_t saved_buf = d->streams[0].buffer, saved_off = d->streams[0].offset,
           saved_stride = d->streams[0].stride, saved_ib = d->indices;
  add_ref_guest(saved_buf); add_ref_guest(saved_ib);
  reset_stream_zero(*d);
  ... // cuerpo actual del draw UP, incluido d->renderer->draw(call)
  rebind(d->streams[0].buffer, saved_buf);
  d->streams[0].offset = saved_off; d->streams[0].stride = saved_stride;
  rebind(d->indices, saved_ib);
  release_guest(saved_buf); release_guest(saved_ib);
  ```
  (Alternativa menor, misma ubicación y mismo aviso macOS: eliminar las dos llamadas a
  `reset_stream_zero` — el path UP nunca consulta `d.streams[0]`/`d.indices`, usa `strides[0]`
  local (`:1419-1420`, `:1457-1458`) y punteros del invitado.)

---

## F2 — `Lock`/`Unlock` asimétrico en superficies standalone: el `Unlock` pierde la edición y el `Lock` de depth expone memoria sin inicializar (CONFIANZA: MEDIA-ALTA)

Símbolos: `surf_lock_rect` (`d3d9.cpp:737-764`), `surf_unlock_rect` (`d3d9.cpp:766-775`),
`surface_storage` (`d3d9.cpp:1832-1849`), `lock_rect` (`d3d9.cpp:543-571`),
`read_back` GLES (`renderer_gles.cpp:837-859`, `read_rgba` `:1552-1564`), `read_back` Metal
(`renderer_metal.mm:817-846`), `format_info` (`formats.cpp:24-97`), `upload` GLES
(`renderer_gles.cpp:501-538`).

- Qué hace el original (D3D9 real): `LockRect` sobre una RT del pool `Default` FALLA (no lockeable);
  el juego usa `GetRenderTargetData` hacia sistémicas. Es decir, el camino Lock→editar→Unlock
  sobre RT standalone casi no existe en PC.
- Qué hace el host:
  - `surf_lock_rect` en superficie standalone (`:745-763`): si `storage==0` lo reserva
    (`level_pitch`/`level_rows`, `formats.cpp:101-112`) y, SOLO si
    `format_info(s->format).render_target` (`:752`), hace `read_back`. Los formatos depth
    (`d16/d24s8/d32/...`, `formats.cpp:80-92`) tienen `depth=true` y `render_target=false`:
    el lock de `auto_depth`/shadow-z expone el `storage` recién reservado SIN inicializar
    (`allocator().alloc` no promete cero) y devuelve `kOk`.
  - `surf_unlock_rect` (`:766-775`): si `s->texture` → `upload_level` (`:771-773`); en caso
    contrario (backbuffer, `auto_depth`, `CreateRenderTarget`, `CreateDepthStencilSurface`,
    `CreateOffscreenPlainSurface`) NO HACE NADA: cualquier edición CPU del invitado se pierde
    en silencio.
- Qué hace Metal/macOS: el drop del unlock es el mismo código, pero (a) `read_back` hace
  `end_encoder()` + `ensure_cmd()` + blit + `submit()` + `[done waitUntilCompleted]` (`:823-840`,
  sincronía total) y (b) las texturas no-RT son `MTLStorageModeShared` (`:315-317`, páginas
  frescas a cero en la práctica), así que el juego lee ceros estables y nunca ve tiles a medias.
- Qué hace Android: `read_rgba` (`:1552-1564`) re-enlaza SOLO `GL_READ_FRAMEBUFFER` (`:1557`) y
  lo restaura a `bound_fbo_ == ~0u ? 0 : bound_fbo_` (`:1562`), dejando el `DRAW_FRAMEBUFFER`
  colgando del FBO anterior; fija `GL_PACK_ALIGNMENT=1` (`:1559`) global sin restaurar; y
  `glReadPixels` sobre el tiler Adreno fuerza un resolve del tile en mitad del frame. Si el
  invitado lockea la RT actual (fades de menú, radar, screenshots vía `LockRect` en vez de
  `GetRenderTargetData`), obtiene tiles a medio resolver y su escritura posterior se descarta →
  rects/parches sueltos, tearing de un frame ("cosas sueltas", flicker de HUD/radar, NO del
  volumen en sí).
- Síntoma visual esperado: corrupción rectangular estable o parpadeante sobre HUD/radar/fades
  tras `LockRect` del backbuffer o de rasters; en depth, lectura de basura si algún camino
  lockea `auto_depth`.
- Falsificador barato: test unitario de round-trip a nivel `d3d9` (enlazable sin GL, estilo
  `tests/gfx/test_gfx.cpp`): crear RT standalone, `surf_lock_rect` → escribir patrón →
  `surf_unlock_rect` → `dev_get_render_target_data` y afirmar el patrón (hoy falla: el unlock
  es no-op). Sin rebuild en dispositivo: inspección ya hecha + `grep` de llamadas `LockRect`
  sobre RT en `manifest/*.yaml` (hecho: sin hooks; el camino lo ejercería el propio RW).
- DIFF MÍNIMO exacto (propuesto, NO aplicado):
  - Archivo: `host/src/gfx/d3d9.cpp`, función `surf_unlock_rect` (`:766-775`) — CAPA COMPARTIDA,
    TOCA macOS (se indica). No hay fix solo-`renderer_gles.cpp` que recupere una edición ya
    descartada en la capa compartida.
  - Antes:
  ```cpp
  uint32_t surf_unlock_rect(uint32_t self) {
      auto* s = com_get<Surface>(self);
      if (!s) { return D::kInvalidCall; }
      if (s->texture) {
          upload_level(*s->texture, s->face, s->level);
      }
      return D::kOk;
  }
  ```
  - Después (opción A, simétrica: re-subir standalone de color):
  ```cpp
      if (s->texture) {
          upload_level(*s->texture, s->face, s->level);
      } else if (s->gpu && s->storage != 0 && g_device && g_device->renderer &&
                 format_info(s->format).render_target) {
          g_device->renderer->upload(s->gpu, 0, 0, mem::ptr(s->storage), s->pitch);
      }
      return D::kOk;
  ```
  (Opción B, más fiel a D3D9: denegar el lock de standalone — `return D::kInvalidCall` en
  `surf_lock_rect` cuando `!s->texture` — también compartida. Nota: `upload` GLES rechaza depth
  (`renderer_gles.cpp:502-504`), luego el lock de depth seguiría exponiendo basura: combinar
  con zero-init del `storage` en `surface_storage` o denegación explícita.)

---

## F3 — `UpdateSurface` ignora sub-rectángulos y trunca con `min()`; `UpdateTexture` salta niveles sin storage (CONFIANZA: MEDIA)

Símbolos: `dev_update_surface` (`d3d9.cpp:1851-1873`, aviso en `:1857-1859`),
`dev_update_texture` (`d3d9.cpp:1875-1897`, salto en `:1885-1886`),
`upload_level` (`d3d9.cpp:510-530`).

- Qué hace el original: `UpdateSurface(src, src_rect, dst, dst_point)` copia SOLO el rect en el
  offset dado; `UpdateTexture` mueve todos los niveles dirty del origen.
- Qué hace el host: ignora `src_rect`/`dst_point` (`:1857-1858`,
  `log_once("UpdateSurface with sub-rectangles copies the whole surface")`) y copia
  `rows=min(rows_src,rows_dst)` × `row=min(sp,dp)` (`:1864-1868`); `UpdateTexture` omite cada
  nivel cuyo origen no tenga `storage` (`:1885-1886`, `continue`) dejando el destino rancio y
  subiendo solo lo copiado (`:1893`).
- Qué hace Metal: el mismo `memcpy`, pero el destino es `Private` (`renderer_metal.mm:312-314`)
  con contenido previo indefinido → el truncado/rancio se ve como basura estable o shimmer.
- Qué hace Android: tras la mitigación D-02 los color son cero-estables
  (`renderer_gles.cpp:454-459`), así que el nivel omitido/truncado se ve como AGUJERO NEGRO
  estable (alfa/corte erróneo en quads con alpha-test, `ff.cpp:361-363,664-666`) en atlas,
  minimapas o texturas de streaming actualizadas por partes.
- Síntoma visual esperado: "formas incorrectas" ESTABLES (no parpadeo) en superficies concretas
  + "cosas sueltas" cuando el streaming deja niveles a medio subir; dependiente de distancia
  (mip) y de la escena que dispare el sub-rect.
- Falsificador barato: `logcat | grep "UpdateSurface with sub-rectangles"` (el dueño; el
  `log_once` ya existe) — cualquier aparición en sesión con glitch implica el camino. En
  laboratorio: test que cree dos superficies del mismo formato, llene patrones distintos,
  llame con sub-rect y afirme solo la región destino.
- DIFF MÍNIMO exacto (propuesto, NO aplicado):
  - Archivo: `host/src/gfx/d3d9.cpp`, funciones `dev_update_surface` (`:1851`) y
    `dev_update_texture` (`:1875`) — CAPA COMPARTIDA, TOCA macOS (se indica; el `memcpy` es
    idéntico en ambas, el cambio alinea con D3D9 real).
  - Antes (`:1857-1868`): aviso + copia total con `min()`.
  - Después (esqueleto): resolver `src_rect`/`dst_point` con `read_rect_or`, intersectar con
    ambas superficies, copiar fila a fila con los offsets (`bits += top*pitch + left*bytes`,
    mismo patrón que `lock_rect` `:558-566`), y llamar `upload_level` del destino; en
    `UpdateTexture`, en vez de `continue` ante `a.storage==0`, reservar el nivel destino con
    `lock_rect(...,tmp,0,0)` y subir ceros (o copiar lo que haya y generar mipmaps si
    `autogen_mipmap`, coherente con `:527-529`).

---

## F4 — `GetRenderTargetData`/`GetFrontBufferData` a destino de 16 bits desborda el pitch (CONFIANZA: MEDIA-BAJA)

Símbolos: `dev_get_render_target_data` (`d3d9.cpp:1899-1909`), `dev_get_front_buffer_data`
(`:1911-1914`), `surface_storage` (`:1832-1849`), `read_back` GLES (`renderer_gles.cpp:837-859`),
`read_back` Metal (`renderer_metal.mm:817-846`, copia `:841-844`), `level_pitch`
(`formats.cpp:101-108`), `make_target_surface` (`d3d9.cpp:1543-1561`).

- Qué hace el original: el destino de `GetRenderTargetData` puede ser `r5g6b5`/`x1r5g5b5`
  (pitch 2 B/px); el runtime convierte.
- Qué hace el host: `surface_storage` dimensiona con `level_pitch(dst_format)` (`:1846`, p. ej.
  2 B/px + alineado), pero `read_back` escribe SIEMPRE `w*4` bytes por fila (`:847-856` GLES,
  `:841-844` Metal, tras `read_rgba`/blit RGBA) avanzando `pitch` por fila. Con destino de 16
  bits cada fila escribe el doble de su reserva → desbordamiento del `storage` del guest
  (heap del emulador) y filas descuadradas. `make_target_surface` (`:1555`) siempre crea el
  color como `bgra8`, así que el ORIGEN siempre es 4 B/px y el desajuste es solo del destino.
- Metal vs Android: idéntico `memcpy` (compartido el tamaño erróneo) → TOCA AMBOS; se incluye
  porque es lifecycle `GetRenderTargetData` puro no cubierto por ningún informe previo y su
  corrupción de heap del guest explica "cosas sueltas" ALEATORIAS (incluso crashes) que ningún
  análisis de stencil/enums puede explicar.
- Síntoma visual esperado: basura multicolor aleatoria tras screenshots/capturas, o
  inestabilidad general si el juego pide el front buffer en 16 bits.
- Falsificador barato: test unitario (sin GL): superficie destino `r5g6b5` + stub de `read_back`
  que escriba `w*4`/fila y aserción de que `surface_storage` reserva `>= h*w*4` o de que la
  llamada es rechazada/convierte. Inspección: la desigualdad
  `level_pitch(r5g6b5,w)=((w*2+3)&~3) < w*4` para `w>=2` ya lo demuestra aritméticamente.
- DIFF MÍNIMO exacto (propuesto, NO aplicado):
  - Archivo: `host/src/gfx/d3d9.cpp`, `dev_get_render_target_data` (`:1899`) — COMPARTIDO,
    TOCA macOS (se indica).
  - Antes: `surface_storage(*t, pitch)` + `read_back(...)` directo.
  - Después: si `format_info(t->format).bytes != 4`, leer a un scratch `w*4` y convertir con
    `convert_to_bgra8`-inverso/downsample al formato destino (o devolver `kInvalidCall` para
    destinos no-32 bits hasta implementarlo; el juego vainilla usa `A8R8G8B8` y no lo notaría).

---

## F5 — Stubs de queries y de niveles cooperativos: oclusión siempre-visible, eventos siempre-listos (CONFIANZA: BAJA, descarte barato)

Símbolos: `query_issue` (`d3d9.cpp:953`), `query_get_data` (`d3d9.cpp:955-964`),
`dev_create_query` (`d3d9.cpp:2598-2612`), `dev_test_cooperative_level` (`:1476`),
`dev_evict_managed` (`:1478`).

- Qué hace el original: `D3DQUERYTYPE_OCCLUSION` (tipo 9) devuelve nº de píxeles visibles de
  forma ASÍNCRONA (`S_FALSE` mientras no está listo); `EVENT` (tipo 8) permite esperar a GPU.
- Qué hace el host: `Issue` es no-op (`:953`); `GetData` devuelve INMEDIATAMENTE `kOk` con
  `1` (general) o `1000000` (tipo 9, `:961`) — "todo visible, GPU siempre libre". Además
  `TestCooperativeLevel` siempre `kOk` y `EvictManagedResources` no-op: el juego jamás
  reconstruye recursos `Default` (contrato de `Reset` roto por omisión, mismo en ambas).
- Metal vs Android: mismo stub; en Metal (memoria unificada, encoder explícito) el "siempre
  listo" es inocuo en la práctica; en Adreno (tiler, FBOs lazy) un camino que use OQ para
  decidir sombras/luces dibujaría SIEMPRE la rama "visible" → overdraw y volúmenes de más
  (formas de sombra crecida, estable).
- Por qué confianza baja: `rg -i "query|occlusion"` en `manifest/*.yaml` y
  `host/src/native/*.cpp` (ejecutado, con timeout) NO muestra hooks ni usos; RW/GTA-SA (2004,
  fixed-function) hace culling en CPU. Se incluye SOLO como descarte documentado, no como causa.
- Falsificador barato: `logcat | grep "CreateQuery type"` (solo tipos distintos de 8/9 gritan,
  `:2600`) + `rg` ya hecho. Si no hay llamadas, F5 queda descartada sin tocar código.
- DIFF: ninguno propuesto (intencionado; documentar el descarte era el objetivo).

Descartes explícitos adicionales (vistos, no hallazgos): `widen_black_mask` (`d3d9.cpp:45-82`)
activado por `host/src/native/widescreen_hud.cpp:503-516,553-554,563-564` — afecta a quads negros
de alto completo de forma DETERMINISTA (ensancha bordes para notch), existe en macOS
ultrawide también y no parpadea → no causa; `full_viewport` en `SetRenderTarget`
(`d3d9.cpp:1563-1570,1968-1969`) ya citado como riesgo compartido en `docs/d3d9-shared-audit.md`
§3 → no se re-propone; `fill_caps` (`d3d9.cpp:2740-2809`) anuncia capacidades que el host no
implementa (p. ej. clip planes: `dev_set_clip_plane` `:2162-2168` almacena pero `prepare_draw`
nunca los consume) — compartido, efecto estable, fuera del síntoma de parpadeo.

---

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **F1 — `reset_stream_zero` (`d3d9.cpp:1400-1405`) en cada `Draw*UP` (`:1412`, `:1442`).**
   Es la única causa nueva que golpea DIRECTAMENTE el camino de las sombras (volúmenes por UP,
   `renderer_gles.cpp:675-680`) con mecanismo de parpadeo (draw residente omitido tras un UP
   sin re-enlace) y falsificador de coste ~0 (`grep` del `log_once` + conteo `[DRAW]`).
   Toca `d3d9.cpp` (compartido): el diff propuesto lo marca y alinea con D3D9 real.
2. **F2 — Asimetría Lock/Unlock en RT standalone (`d3d9.cpp:737-775`) + `read_back` solo-bgra8.**
   Explica flicker/parches "sueltos" por resolves a medias del tiler + ediciones CPU perdidas,
   enmascarado en Metal por `submit+wait` (`renderer_metal.mm:838-840`) y memoria Shared.
   Falsificador: test de round-trip lock→unlock→`GetRenderTargetData`. Toca `d3d9.cpp`.
3. **F3 — `UpdateSurface` total ante sub-rects (`d3d9.cpp:1857-1868`) + `UpdateTexture` con niveles
   omitidos (`:1885-1886`).** Explica "formas incorrectas" estables y agujeros negros dependientes
   de escena/distancia sobre la mitigación D-02 ya aplicada. Falsificador: `logcat | grep
   "sub-rectangles"`. Toca `d3d9.cpp`.

Riesgo macOS de los tres diffs: NO son ≈0 (a diferencia de los D-18/D-21/D-22/D-02, que tocaban
solo `renderer_gles.cpp`): viven en la capa compartida y cambian también a Metal. Los tres,
no obstante, mueven el host HACIA la semántica D3D9 real (UP no altera bindings; Unlock publica;
Update respeta rects), por lo que el riesgo es de corrección, no de divergencia nueva; la
alternativa "cambiar solo `renderer_gles.cpp`" NO EXISTE para estos tres porque el estado
(`Device::streams/indices`, `Surface::storage`, niveles `Texture::mips`) vive en `d3d9.cpp`.
Si el coordinador exige riesgo macOS cero, la recomendación es NO aplicar y usar solo los
falsificadores para confirmar antes de decidir.
