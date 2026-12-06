# 16 — Fuentes restantes de NaN/Inf en el GLSL generado (H-2 + nuevas) y falsificador con `--trap-nan`

Fecha: 2026-12-05. Rol: subagente de investigación (tema asignado: `docs/audit/18-lighting-ff.md` H-2 y NUEVAS fuentes de NaN/Inf).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; todo el trabajo SIN COMMIT).
Idioma del informe: español.

Leído (solo lectura, sin editar nada, sin `adb`, sin rebuild):
`host/src/gfx/ff.cpp` (completo, 1159 líneas; focos `ff_vertex:709-854`, `msl_fog_and_alpha:651-668`,
`glsl_fixups:1022-1048`, `generate_glsl:1074-1157`), `host/src/gfx/ff.hpp:29-52` (defaults `Light`/`Material`),
`host/src/gfx/sm_msl.cpp` (`Translator::body:472-692`, casos `rcp:496`, `rsq:497`, `pow:543`, `nrm:549`,
`logp:518-526`, `lit:527-532`, `srcmod dz/dw:332-333`, `sample:404-431`),
`host/src/gfx/sm.hpp:207-209` (`Lang { msl, glsl }`),
`host/src/main.cpp:46-73,191-198,288,344-350` (flags `--trap-nan`, `--interpret`, `--dump-shaders`, `--exit-after-frames`),
`host/src/dispatch.cpp:226-228,281-295,352,381` (qué corre por intérprete y qué no),
`interp/src/interpreter.cpp:47,482-502,1343` (`g_nan_trap`, `set_st`, `report_nan`),
`host/src/gfx/renderer_gles.cpp:1184-1189` (contador `dsy shader`), `:1595-1614` (`trace_draw`),
`host/src/native/silentpatch.cpp:3066-3098` (`shadow_camera_update`),
`tests/gfx/test_shadergen.cpp:333-366` (`--check-pow-guard`), `tests/CMakeLists.txt:113` (`gfx.pow_guard`),
`/tmp/opencode/round2-gameplay.log` (8763 líneas, partida real: 74 programas, draws `light=1` y `st=1`),
`/tmp/opencode/msl-dump/*.metal` (corpus `--dump-msl`).
Documentos previos asumidos y NO repetidos: `docs/audit/18-lighting-ff.md` (H-0..H-4),
`docs/shadow-glitch.md`, `docs/gles-vs-metal.md` (D-18/D-21/D-22 aplicadas, G-01 falsificado con 0 programas `dsy`),
`docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificados), `docs/audit2/07-*.md`, `docs/audit2/13-*.md`.

Estado actual relevante (punto de partida, no re-analizado):
`guarded_pow` SOLO-rama-GLSL ya aplicado en `ff.cpp:768-772` y usado en `ff.cpp:796` (spot) y `ff.cpp:805`
(especular); MSL byte-idéntico verificado por el test existente `gfx.pow_guard`
(`tests/gfx/test_shadergen.cpp:333-366`, registrado en `tests/CMakeLists.txt:113`).
Lo que sigue son las fuentes que ese parche NO cubre.

Tesis en una frase: el `pow(0,0)` del camino FF está cerrado; quedan su gemelo del camino
**programable** (`sm_msl.cpp:543`, sin guarda), los tres `normalize()` sin guarda de `ff_vertex`
(`ff.cpp:778,803,828`, H-2 de 18, aquí re-encuadrado con evidencia nueva) y varias
**divisiones por cero** (UV proyectadas, `dz`/`dw`, `rcp`/`nrm`) que en Adreno 619 dan
`Inf`/`NaN` donde Metal devuelve otro valor o el juego nunca pisa el caso. Todas producen
**destellos de 1 píxel que se mueven con la cámara** ("cosas sueltas"), NO regiones de sombra
estables; las sombras regionales con forma incorrecta viven en draws `light=0`/`st=1` y se
separan con la traza `[DRAW]` existente.

---

## N-1 [confianza ALTA como método, BAJA como causa] — `--trap-nan` solo ve el intérprete, no el código recompilado ni la GPU

### Original (Linux/macOS/vanilla)

`--trap-nan` existe (`host/src/main.cpp:72-73` → `ma::interp::set_nan_trap(true)`,
uso documentado en `README.md:209`) y su implementación está en
`interp/src/interpreter.cpp:482-487`: `set_st()` llama a `report_nan()` cuando el valor a
escribir en la pila x87 `isnan`. `report_nan()` (`interpreter.cpp:489-502`) vuelca
`[NAN] 0x<pc> <disasm> st0=.. st1=.. st2=.. esp=..` una vez por PC. Sirve para cazar el
momento en que **el propio juego** produce un NaN en x87 (matriz degenerada, normalización
por cero en C, `pow`/`log` de la lógica de sombras, etc.).

### Android hoy

El flag es del host Linux, no del APK: en Android el juego corre recompilado y la GPU
Adreno ejecuta el GLSL generado por `generate_glsl()` (`ff.cpp:1074-1157`). Un NaN
producido **dentro del shader** (`normalize(0)`, `pow(0,0)`, `0/0`) jamás pasa por
`set_st()` y jamás sale en `[NAN]`. `--trap-nan` solo falsifica la hipótesis
"el juego alimenta NaN a los uniforms", nunca "el shader genera NaN".

Limitación crítica (falso negativo fácil): `g_nan_trap` solo se consulta en el
intérprete (`interpreter.cpp:483`). El grueso del juego corre como código recompilado
vía `dispatch.cpp`; el intérprete solo entra por `interpret()` (`dispatch.cpp:281-295`)
cuando no hay nativo (`dispatch.cpp:352,381`) o cuando se fuerza con `--interpret ADDR`
/ `--interpret-range LO-HI` (`main.cpp:344-350` → `dispatch.cpp:226-228`). **Una corrida
plana con `--trap-nan` sin `--interpret-range` puede dar cero `[NAN]` aunque el juego
produzca NaN en código recompilado.** El silencio del trap sin rango forzado NO descarta
NaN de CPU; el silencio del trap CON el rango crítico forzado sí lo descarta para ese rango.

### Síntoma esperado si esta fuera la causa

NaN alimentado por CPU (matriz `wvp`/`wv` con NaN, `Light.direction` NaN, `mat_power`
NaN, `fogstart/fogend` NaN en `build_uniforms()` `ff.cpp:470-532`) corrompe draws
enteros o rachas de draws (vértices a infinito, `att` NaN → `ld/ls` NaN → `saturate(NaN)`
indefinido), no un píxel suelto. Sería estable por cámara (misma matriz → mismo NaN)
y visible también en macOS salvo divergencia de redondeo — no encaja con "parpadea con
la cámara", encajaría mejor con "región corrupta estable".

### Falsificador barato (test Linux ya existente + log, sin rebuild de APK, sin tocar hardware)

Una sola invocación del host Linux sobre el mismo segmento de partida que la
`round2-gameplay.log` (mismo save/posición; si hace falta fijeza, `--pin-camera`, mismo
`--manifest` con CLASSIC_DEFAULTS/mods off):

```
sa-host --trap-nan --dump-shaders /tmp/opencode/nan-shaders \
  --exit-after-frames <N-que-cubra-frames-tipo-1785-1787> <juego> 2>&1 | tee /tmp/opencode/nan-run.log
grep -c '^\[NAN\]' /tmp/opencode/nan-run.log        # 0 esperado si la CPU está limpia
grep -rn 'pow(' /tmp/opencode/nan-shaders/ | head  # qué keys usan pow (cruce con N-2)
```

Lectura del resultado:

- `[NAN] 0x<pc>` presente → causa CPU confirmada para ese PC: desensamblar con el
  propio log (`describe()`, `interpreter.cpp:1322-1341`) y sanear el uniform en
  `build_uniforms()` (`ff.cpp:470-532`), no el shader.
- Cero `[NAN]` SIN `--interpret-range` → **no concluyente** (ver limitación); repetir
  añadiendo `--interpret-range LO-HI` sobre el rango de la lógica de sombras/luces
  (los PCs salen de `--trace-interp` o de la tabla de funciones). Cero `[NAN]` CON el
  rango forzado → hipótesis CPU muerta para ese rango; el NaN restante solo puede ser
  GPU-interno (N-2..N-5).
- Este falsificador cuesta una corrida Linux y reutiliza binarios/tests existentes;
  no toca `renderer_gles.cpp`, no toca macOS, no toca el APK.

### Diff mínimo exacto

Ninguno (instrumentación, no fix). Si el trap confirma NaN de CPU, el diff irá en
`build_uniforms()` (`host/src/gfx/ff.cpp:470-532`, sanea el campo NaN concreto:
p. ej. `if (len > 0)` ya existe en `:509-513` para `direction`; análogo para el campo
culpable) con gating innecesario (es código compartido de subida, idéntico en ambas
plataformas). ¿Toca macOS?: el saneo de un NaN que hoy es UB en ambas es no-op
práctico; si se exige riesgo cero, gating por backend en el `uniform()` de GLES.
No se propone código porque el trap aún no ha hablado.

---

## N-2 [confianza MEDIA-ALTA] — `op::pow` programable sin guarda (`sm_msl.cpp:543`): el gemelo no cubierto de H-1

### Original (Metal/macOS/vanilla)

`Translator::body()` emite (`host/src/gfx/sm_msl.cpp:543`):

```cpp
case op::pow: write(s, in, std::format("pow(abs({}), {})", src(a), src(in.src[1]))); break;
```

El `abs()` protege la base negativa pero **no el par (0,0)**: `pow(abs(0), 0)`.
En MSL `pow(0,0) == 1.0`; en GLSL ES 3.2 `pow(0,0)` es indefinido y el lowering
habitual de Adreno (`exp2(y*log2(x))`) da `NaN`. Exactamente la misma divergencia que
H-1 de 18, pero en el camino **programable** (`vs_*/ps_*`), al que `guarded_pow`
(`ff.cpp:768-772`, solo invocado desde `ff_vertex:796,805`) no llega. Nótese que el
`lit` programable SÍ está guardado (`sm_msl.cpp:528-531` exige `(x)>0 && (y)>0`,
si no devuelve 0): solo el `pow` crudo está expuesto. El corpus `--dump-msl` lo
confirma por inspección: keys FF con especular/spot emiten `pow(...)` en
`/tmp/opencode/msl-dump/057.metal:51,65,77` y `058.metal:51,65,77`, y el camino
programable `065.metal:51` emite el `pow` del `lit` (ese, guardado).

### Android hoy

`generate_glsl()` reutiliza el mismo `Translator` con `lang == sm::Lang::glsl`
(`sm.hpp:207-209`, `ff.cpp:1086,1091`), así que el `pow(abs,exp)` sin guarda llega
tal cual al driver Adreno 619. Si algún shader del juego ejecuta `pow` con base 0 y
exponente 0 (brillo/pintura con potencia 0, curva con exponente 0 — mismos defaults
`power = 0` en `ff.hpp:51`, `falloff = 0` en `ff.hpp:37` que motivaron H-1), ese
componente da `NaN` solo en Android.

### Síntoma esperado

**Destello de 1 píxel que parpadea con la cámara** ("cosas sueltas"), sobre draws
programables (`vs != 0 || ps != 0` en la traza `[DRAW]`, `renderer_gles.cpp:1605-1606`),
NO sobre draws FF. `saturate(NaN)` (`kGlslPrelude`, `ff.cpp:987-990`) es indefinido,
así que el píxel sale con color arbitrario un frame y normal al siguiente, sin mover
estado stencil/depth. Se separa de las sombras regionales: estas últimas son draws
`light=0` a RT pequeña (`round2-gameplay.log:1882-1884`, `rt=128x128`, `light=0`) o
draws `st=1` (`:2863-2865`, INCR/DECR), mientras que N-2 solo puede picar en draws con
programa no nulo.

### Falsificador barato (test Linux ya existente, cero logcat)

El test `gfx.pow_guard` (`tests/CMakeLists.txt:113` → `test_shadergen --check-pow-guard`,
`tests/gfx/test_shadergen.cpp:333-366`) hoy solo inspecciona las DOS expresiones FF.
Extender su idea sin tocar el APK: volcar y grepear el corpus en Linux:

```
test_shadergen --dump-msl /tmp/opencode/msl-dump   # ya existe; regenera 000..NNN.metal
grep -rn 'pow(' /tmp/opencode/msl-dump/             # 057/058 FF vs programables
test_shadergen --check-glsl                         # glslangValidator: sintaxis, NO semántica
```

`--check-glsl` valida sintaxis, jamás el `pow(0,0)` semántico (glslang acepta el
`pow` sin guarda). El falsificador real es textual: todo `pow(` emitido para
`lang == glsl` debe aparecer con guarda (patrón `== 0.0 ? 1.0 :`), igual que exige
`--check-pow-guard` para el FF. Si el grep sobre los shaders GLSL generados
(`generate_glsl`, mismo `Translator` con `glsl_ == true`) muestra un `pow(` sin
guarda en una key programable usada en partida (cruce `vs=`/`ps=` del `[DRAW]` con el
hash de la key), N-2 sigue abierto; si ningún programa de la partida contiene `pow`
(el caso `dsy` ya demostró que este estilo de descarte funciona: 0 programas con
`dfdy(`, `renderer_gles.cpp:1187-1188`, G-01 falsificado), N-2 queda descartado para
esta escena sin haber tocado ni una línea.

### Diff mínimo exacto (NO aplicado; este rol no edita)

- Archivo: `host/src/gfx/sm_msl.cpp`, función `Translator::body()`, caso `op::pow`
  (`:543`). Solo-rama-GLSL, mismo patrón que `guarded_pow` (`ff.cpp:768-772`).
- Antes (ambas plataformas):
  ```cpp
  case op::pow: write(s, in, std::format("pow(abs({}), {})", src(a), src(in.src[1]))); break;
  ```
- Después (solo cuando `glsl_ == true`; `glsl_ == false` emite el texto viejo byte-idéntico):
  ```cpp
  case op::pow: {
      std::string b = "abs(" + src(a) + ")";
      std::string e = src(in.src[1]);
      // pow(0,0): 1.0 en MSL, indefinido/NaN en GLSL ES (Adreno). Guarda por
      // carril: pow() es por componentes sobre float4 y `==` escalar
      // elegiría el vector entero; `mix` con máscara de `equal()` guarda
      // cada carril sin tocar el caso sano.
      write(s, in, glsl_ ? std::format("mix(pow({0}, {1}), float4(1.0), equal({1}, float4(0.0)))", b, e)
                         : std::format("pow({0}, {1})", b, e));
      break;
  }
  ```
  (Alternativa equivalente por componentes si `mix(vec,vec,bvec)` preocupara en
  algún driver: cuatro ternarios escalares; la forma con `equal`+`mix` es la mínima
  y `mix` ya se usa en este mismo archivo para `lrp/cmp/cnd`, `:536-560`.)
- ¿Toca macOS?: **no** (rama `glsl_` exclusiva; con `glsl_ == false` el `format`
  es el literal antiguo). Riesgo Android: nulo funcional salvo eliminar el `NaN`;
  coste: un `equal`+`mix` por instrucción `pow` programable (rara).

---

## N-3 [confianza MEDIA] — H-2 re-encuadrado: `normalize()` sin guarda en V / H / reflect (`ff.cpp:778,803,828`)

### Original

Tres normalizaciones sin guarda de longitud cero en `ff_vertex()`, mientras que `N`
SÍ está guardada (`ff.cpp:759-761`, `length(N) > 0.0 ? normalize(N) : N`):

- `ff.cpp:778`: `float3 V = normalize(-vpos.xyz)` con `k.local_viewer`
  (el default D3D9 `LOCALVIEWER = 1` está fijado en `reset_state`, `ff.cpp:209`, y el
  corpus `--dump-msl` muestra el `V = normalize(-vpos.xyz)` en prácticamente todas las
  keys iluminadas, p. ej. `/tmp/opencode/msl-dump/025.metal:40`, `026.metal:40`…).
  `vpos == 0` = vértice exactamente en la posición de la cámara.
- `ff.cpp:803`: `float3 H = normalize(dir + V)` dentro del `if (ndl > 0.0)` del
  especular. `dir == -V` (luz direccional justo detrás del observador) → `H = NaN`
  aunque `ndl > 0` no lo excluya (mismo análisis que 18/H-1 §2).
- `ff.cpp:828-829`: `reflect(normalize(vpos.xyz), N)` para
  `coord_mode == 3` (`cameraspacereflectionvector`). Mismo `vpos == 0` degenerado;
  `reflect()` en sí no divide, pero su entrada ya es `NaN`.

En ambas APIs `normalize(0)` (`0 * rsqrt(0)`, con `rsqrt → inversesqrt`,
`ff.cpp:982`) da `NaN`, así que el caso degenerado puro sería idéntico en macOS.
Por eso 18/H-2 lo dejó en MEDIA-BAJA… pero hay un matiz nuevo que lo sube a MEDIA:
el caso que importa no es "vértice en la cámara del jugador" (casi imposible) sino la
**shadow-camera pegada al oclusor**: `sp_shadow_camera_update`
(`silentpatch.cpp:3066-3098`) abre la cámara de sombra sobre la entidad
(`RwCameraBeginUpdate`/`shadow_render_object`, `:3078-3093`) y el raster se invierte
(`kShadowInvertRaster`, `:3095`). Un vértice a distancia ~0 de ESA cámara, combinado
con `local_viewer` y redondeo fp32 distinto entre Metal y Adreno 619, puede dar `NaN`
esporádico (un frame sí, otro no) solo en Android → **blob corrupto intermitente**,
mientras en Metal el mismo frame redondea a distinto y sobrevive. La traza real es
compatible con la existencia de ese paso a RT pequeña (`round2-gameplay.log:1882`,
`[CLEAR] … rt=128x128`, seguido de draws `light=0` a `128x128`, `:1883-1884`).

### Android hoy

Texto generado idéntico en ambas ramas (las tres líneas no consultan `lang`), luego
Adreno compila el `normalize()` desnudo. `inversesqrt(0.0)` en GLSL ES es indefinido
(la mayoría de drivers devuelven `+Inf`, y `0 * +Inf = NaN`); el `NaN` contamina
`V` → `H` → `ls` → `o.specular`, o la UV `t0` del `reflect` → texel arbitrario.

### Síntoma esperado

**Mancha especular o quad de sombra con forma incorrecta UN frame de cada N**
(parpadeo lento/intermitente, no sparkle de 1 píxel fijo ni región oscura estable).
Si el `NaN` cae en `V`/`H`: píxeles especulares corruptos sobre vehículos/peds
(`light=1`, `specular_enable`). Si cae en el `reflect` con `coord_mode == 3`: UV
corrupta → texel suelto. Se separa de las sombras regionales (draws `st=1` estables,
`round2-gameplay.log:2863-2865`, INCR/DECR con `ref=0`, que no dependen de `V`/`H`).

### Falsificador barato (logcat existente, sin rebuild)

Correlación `[DRAW]` (`renderer_gles.cpp:1599-1613`) con frames de glitch del blob:

1. Los draws al shadow-RT son los de `rt=128x128 … light=0` (`round2-gameplay.log:1883-1884`);
   los draws especulares son `light=1 … fog=1/3` (`:1906-1915` y ss.).
2. Si el glitch del blob aparece en frames cuyos draws especulares son `light=0`
   (o con `specular_enable` apagado — ciego hoy por H-3 de 18, `trace_draw` no vuelca
   `specular_enable`/`local_viewer`/`mat_power`), N-3 pierde fuerza para ese glitch.
3. Confirmación fuerte sin tocar el juego: pinzar en diagnóstico (build local con el
   diff de abajo, solo rama GLSL) y observar si el blob intermitente desaparece
   mientras las regiones `st=1` persisten → N-3 era "cosas sueltas", no sombras.

### Diff mínimo exacto (NO aplicado)

- Archivo: `host/src/gfx/ff.cpp`, función `ff_vertex()` (`:778`, `:803`, `:828-829`).
  Patrón ya usado para `N` en `:760`.
- Antes:
  ```cpp
  s += std::format("  float3 V = {};\n", k.local_viewer ? "normalize(-vpos.xyz)" : "float3(0.0, 0.0, -1.0)"); // :778
  // :803 dentro del especular:
  "    if (ndl > 0.0) { float3 H = normalize(dir + V); ..."
  // :828:
  c = k.local_viewer ? "float4(reflect(normalize(vpos.xyz), N), 1.0)"
  ```
- Después (solo cuando `lang == sm::Lang::glsl`; con `lang == msl` texto viejo):
  ```cpp
  s += std::format("  float3 V = {};\n", k.local_viewer ? "(length(-vpos.xyz) > 0.0 ? normalize(-vpos.xyz) : float3(0.0, 0.0, -1.0))" : "float3(0.0, 0.0, -1.0)");
  "    if (ndl > 0.0) { float3 H = (length(dir + V) > 0.0 ? normalize(dir + V) : N); ..."
  c = k.local_viewer ? "float4(reflect(length(vpos.xyz) > 0.0 ? normalize(vpos.xyz) : float3(0.0, 0.0, 1.0), N), 1.0)"
  ```
  (El fallback de `H` a `N` es seguro dentro del `if (ndl > 0.0)`: `dot(N,H)` con
  `H == N` es `1.0` como mucho, nunca `NaN`; el fallback del `reflect` a
  `float3(0,0,1)` replica la rama no-`local_viewer` de `:829`.)
- ¿Toca macOS?: **no si se gatea por `lang`** (recomendado: el MSL queda
  byte-idéntico y `gfx.pow_guard` sigue verde). Sin gate sería no-op práctico
  (solo cambia el caso degenerado, hoy `NaN` en ambas), pero el gate es gratis.

---

## N-4 [confianza MEDIA-BAJA] — Divisiones por cero fuera del `pow`: UV proyectadas, `dz`/`dw`, `rcp`, `nrm`

### Original

Cuatro divisiones sin guarda de denominador cero en texto compartido MSL/GLSL:

1. `ff.cpp:886-889` (`ff_fragment`, camino FF): con `st.projected`
   (`StageKey::projected` de `ttff::projected`, `ff.cpp:367`):
   `(in.t0.xy / in.t0.{w,z,y})` según `transform_count`/`coord_count`. Si el
   denominador interpolado es 0 (vértice sobre el plano del proyector, sombra
   proyectada degenerada), el cociente es `±Inf` (`x/0`) o `NaN` (`0/0`).
2. `sm_msl.cpp:332-333` (`srcmod::dz/dw`, camino programable): `(r)/(r).z`,
   `(r)/(r).w`. Mismo caso: `w == 0` en coordenadas proyectadas legacy
   (`tex` con `a.mod == dz/dw`, `:581-582`) o `sample()` con `project == true`
   (`:411-420`, `c = ((c).xy / (c).w)` / `((c).xyz / (c).w)`).
3. `sm_msl.cpp:496` (`op::rcp`): `1.0 / x` sin guarda. `rcp(0) = ±Inf` en la
   práctica; el `Inf` solo se vuelve `NaN` aguas abajo (`0 * Inf`, `Inf - Inf`).
4. `sm_msl.cpp:549` (`op::nrm`): `({v}) * rsqrt(dot({v}.xyz, {v}.xyz))`.
   Con vector cero: `dot == 0`, `rsqrt(0) == +Inf`, `0 * Inf == NaN`. Nótese que
   `rsq` aislado (`:497`, `rsqrt(abs(x))`) solo da `Inf`, pero `nrm` lo multiplica
   por el vector nulo y cierra el `NaN`.

En MSL estas divisiones tienen semántica IEEE más predecible y el juego vanilla las
pisa sin visible; en Adreno el `Inf`/`NaN` resultante alimenta `texture(tex, Inf)`
(color indefinido por spec) o `saturate(NaN)` (indefinido), es decir, texel suelto.

### Android hoy

Todo el bloque llega al driver sin guarda en ambas ramas (`glsl_` no se consulta en
ninguno de estos cuatro puntos). El preámbulo GLSL (`ff.cpp:973-991`) no define
ningún `safe_divide`; `saturate` es `clamp` crudo, que NO sanea `NaN`.

### Síntoma esperado

**Texel suelto / destello de 1 píxel en superficies con textura proyectada o con
shader que normalice vectores que pueden anularse** (sombras proyectadas sobre el
suelo, coronas, reflejos `coord_mode == 3`). Puntual y móvil con la cámara
(el denominador cruza cero al moverse el vértice), nunca región estable con borde
nítido. Se separa de N-2/N-3 porque estos draws llevan `projected`/`texcoordindex`
con proyectado o programa con `nrm/rcp` (visible en `--dump-shaders`), no
necesariamente `light=1`.

### Falsificador barato (Linux + logcat, sin rebuild del APK)

```
test_shadergen --dump-msl /tmp/opencode/msl-dump   # corpus estático
grep -rn '/ (.*)\.[wxyz]' /tmp/opencode/msl-dump/ | head   # divisiones proyectadas
grep -rn 'rsqrt\|1\.0 /' /tmp/opencode/msl-dump/ | head    # rcp/rsq/nrm
```

y en la partida real: buscar en `round2-gameplay.log` draws con `vs=`/`ps=` no nulos
(programables, candidatos a `nrm`/`rcp`) frente a glitches de 1 píxel, y draws
`light=1` con stages proyectados frente a texels sueltos. Si ningún glitch puntual
correlaciona con programa proyectado/`nrm`, N-4 decae; si todos los glitches
puntuales caen en draws FF no proyectados sin `nrm`, quedan N-2/N-3.

### Diff mínimo exacto (NO aplicado)

- Archivos: `host/src/gfx/ff.cpp` (`ff_fragment`, `:885-889`) y
  `host/src/gfx/sm_msl.cpp` (`sample()`, `:404-431`; `src()`, `:332-333`;
  casos `rcp`/`nrm`, `:496-549`). Solo-rama-GLSL en todos.
- Antes (ejemplo FF, `:889`): `(in.t0.xy / in.t0.w)`. Después (GLSL):
  `((in.t0.w) != 0.0 ? (in.t0.xy / in.t0.w) : (in.t0.xy))`.
  Análogo para `sample()` (`c = (w) != 0 ? (c.xy/w) : (c).xy`), `dz`/`dw`
  (`(r).z != 0 ? (r)/(r).z : (r)`), `rcp` (`(x) != 0 ? 1.0/(x) : sign-preserving Inf`
  o `0` según convenga — requiere decidir semántica; por eso este diff va el
  último) y `nrm` (`dot > 0 ? v*rsqrt(dot) : float4(0)`).
- ¿Toca macOS?: **no** con gating `glsl`/`glsl_` (recomendado). Sin gate, el cambio
  de `nrm(0)` de `NaN` a `0` alteraría un píxel degenerado también en Metal: por
  eso el gate es obligatorio aquí, a diferencia de N-3.

---

## N-5 [confianza BAJA] — `logp(0)` da `0/0` en `vs_1_x`, `fog` exp desbordado no da `NaN`

Se documenta para cerrar el espacio de búsqueda, no como causa probable:

- `sm_msl.cpp:520-521` (`op::logp`, `major < 2`):
  `abs(w)/exp2(floor(log2(abs(w))))` con `w == 0` es `0/exp2(-Inf) == 0/0 == NaN`
  en ambas plataformas. Requiere shader `vs_1_x` con `logp(0)` en la partida;
  el corpus solo lo ejercita en `math_vs` (`test_shadergen.cpp:147-165`), y GTA SA
  usa mayoritariamente FF + `vs_2_x`/`ps_2_0`. Falsificador: el mismo grep del N-4
  sobre `--dump-shaders` de la partida real; si ninguna key con `logp` aparece en
  los `[DRAW]` de los frames con glitch, muerto.
- Niebla (`msl_fog_and_alpha`, `ff.cpp:655-663`): `exp(-d*z)` / `exp(-(d*z)²)` con
  entradas finitas jamás da `NaN` (como mucho `+Inf`→`saturate`→1); la rama lineal
  está guardada (`u.fog.y != u.fog.x`, `:660`). El `round(cur.a*255.0)` del
  alpha-test (`:665`) tampoco genera `NaN`. **La niebla queda descartada como fuente
  de `NaN`**; si hay glitch de niebla, es uniform (`fogstart/end/density` en
  `build_uniforms:525-527`), cazable con N-1, no con shader.
- `float_lit()` (`sm_msl.cpp:17-25`) ya traduce constantes `NaN`/`Inf` de los
  shaders a macros `NAN`/`INFINITY` (`ff.cpp:985-986`); una constante `NaN`
  horneada en un shader del juego compilaría igual en ambas y fallaría igual en
  ambas: no es divergencia Android. Falsificador: `grep -rn NAN` sobre el dump.

Diff: ninguno propuesto (coste/beneficio negativo; solo actuar si el grep de la
partida real muestra `logp` en keys calientes).

---

## Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

Ordenadas por confianza combinada (probabilidad × separabilidad):

1. **N-2 — `pow` programable sin guarda** (`sm_msl.cpp:543`). Es la única divergencia
   semántica probada-por-construcción que queda (mismo lowering `exp2(y·log2(x))`,
   mismo par `(0,0)` que H-1, pero en el camino que `guarded_pow` no toca). Produce
   **destellos de 1 píxel, móviles con la cámara, en draws con `vs/ps != 0`**,
   invisibles en la traza actual salvo por `vs=`/`ps=`.
2. **N-3 — `normalize()` sin guarda (V/H/reflect)** (`ff.cpp:778,803,828`, H-2).
   Produce **blob/specular corrupto un frame de cada N** (shadow-camera pegada al
   oclusor, `silentpatch.cpp:3066-3098`, + `local_viewer == 1` por `ff.cpp:209`),
   en draws `light=1`/speculares o `coord_mode == 3`.
3. **Sombras regionales estables `st=1`/`light=0`** (NO NaN; se mantiene como
   hipótesis rival a batir: INCR/DECR a `rt=128x128` en `round2-gameplay.log:1882-1884`
   y draws `st=1` `:2863-2865`). Produce **regiones oscuras estables con borde
   nítido**, independientes de cámara fina y de `light`.

**UNA sola corrida para separar las tres** (Linux host + logcat existente, sin
editar nada, sin tocar el APK):

```
# 1) Corrida Linux instrumentada (misma escena que round2: mismo save/posición/mods off):
sa-host --trap-nan --dump-shaders /tmp/opencode/nan-shaders \
  --exit-after-frames <N> <juego> 2>&1 | tee /tmp/opencode/nan-run.log
# 2) Tres greps, una tabla:
grep -c '^\[NAN\]' /tmp/opencode/nan-run.log                 # N-1: CPU-fed (esperado: 0)
grep -rln 'pow(' /tmp/opencode/nan-shaders/                  # N-2: keys con pow programable
grep -rln 'normalize(' /tmp/opencode/nan-shaders/ | wc -l   # N-3: keys con normalize FF
# 3) Cruce con la partida Android ya capturada (sin nueva corrida en el móvil):
#    - glitch de 1px móvil + draw con vs/ps!=0 + key con pow  → N-2.
#    - blob intermitente 1-de-N + draw light=1/specular o coord_mode 3 → N-3.
#    - región estable + draw st=1/light=0 a rt pequeña, sin pow/normalize en la key → N-3ª rival (stencil/depth), fuera de este informe.
```

Regla de decisión: si `[NAN] == 0` (con el rango crítico bajo `--interpret-range`;
ver N-1) y la key del draw con glitch contiene `pow(` programable sin guarda → **N-2**;
si contiene `normalize(-vpos)`/`normalize(dir+V)`/`reflect(normalize…)` y el glitch
es intermitente 1-de-N → **N-3**; si el glitch es regional estable en draws `st=1`
(`round2-gameplay.log:2863-2865`) con keys sin `pow`/`normalize` degenerado → **ni
N-2 ni N-3**: el NaN queda falsificado y el resto es stencil/depth (otros informes
de `docs/audit2/`).

## Ideas de test de regresión (sin tocar `tests/CMakeLists.txt`)

En `tests/gfx/test_shadergen.cpp` (casos nuevos sobre el corpus existente,
patrón `--check-pow-guard`, `test_shadergen.cpp:333-366`):

- `ff_pow_vector_guard()`: registra un programa con `op::pow` (`tok`, como
  `skin_vs`/`math_vs` en `:78-165`), genera GLSL y afirma que contiene
  `equal(`/`mix(` (guarda por carril, N-2) y que el MSL no contiene la guarda
  (macOS byte-idéntico).
- `ff_normalize_guards()`: key iluminada con `localviewer=1` + `coord_mode == 3`;
  afirma que el GLSL contiene `length(-vpos.xyz) > 0.0` y
  `length(dir + V) > 0.0` (N-3) y que el MSL no los contiene.
- `trap_nan_scope()`: test de documentación que afirma `g_nan_trap` solo vive en
  `set_st` del intérprete (`interp/src/interpreter.cpp:482-487`) — es decir, que
  `--trap-nan` sin `--interpret-range` es no-concluyente para código recompilado
  (fija la limitación de N-1 para que nadie la re-descubra).
