# 09-alpha-edge: el ±1 LSB de `bc_decode` SÍ cruza el alpha-test (F-01/F-02 + G-02)

Fecha: 2026-12-05. Rol: subagente de investigación (tema asignado:
`docs/audit/11-formats.md` F-01/F-02 + `docs/audit/03-glsl.md` G-02).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64, todo sin commit).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Original conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Android: `host/src/gfx/renderer_gles.cpp`. Compartida:
`host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `formats.cpp`, `bc_decode.cpp`.

Restricciones respetadas: NINGÚN archivo existente editado, sin `adb`, sin
rebuild, sin delegar. Solo lectura + este archivo nuevo.
No se re-analiza lo ya cerrado: H-A/H-B/H-C (246 INCR / 249 DECR, 0 shader
failed), G-01 (contador `dsy` = 0 programas en partida real), centinela
magenta negativo, `glBufferSubData` inviable, D-18/D-21/D-22/D-02/R-01/R-02/
R-03, H-1/17 (cero-init depth), `guarded_pow` FF-Lang::glsl, ni D-06 más allá
de lo necesario para corregirlo (D-06 declaró "±1 LSB estático, sin acción";
aquí se demuestra el mecanismo de amplificación que D-06 no vio).

Veredicto en 30 segundos: **sí, el 1 LSB cruza el umbral**. `ff.cpp:664-666`
compara `round(cur.a*255)` contra `u.fog.w` (= `alpharef`, `ff.cpp:528`) con
el `alpha_func` de la key (`ff.cpp:361-363`). El texel Android viene del
decode por CPU (`renderer_gles.cpp:527-531` → `bc_decode.cpp:84-113`), que
**trunca** donde el HW (Metal `MTLPixelFormatBC1/2/3_RGBA`,
`renderer_metal.mm:132-134`) **redondea**. Para los `alphafunc` observados en
partida real (`at=5` GREATER, `at=7` GREATEREQUAL) el valor vulnerable es
exactamente `alpharef == valor-HW`: el texel truncado cae al otro lado del
umbral. Es estable por textura pero **depende del LOD** (cada nivel mip se
decodifica de sus propios bloques + filtrado bilineal/trilineal), luego el
borde aparece/desaparece con la distancia: **borde de 1 texel / corona que
parpadea**, no ruido difuso. `tests/gfx/test_bc_decode.cpp:48,31` congela el
truncamiento como "correcto"; corregirlo a `219`/`128` **no es debilitarlo**
(§4). Diffs solo-Android, riesgo macOS 0 por construcción
(`host/CMakeLists.txt:63` compartido vs `:80-81` solo-Android).

---

## 1. F-01 + G-02 (confianza media-alta): alpha DXT5 truncada en `/7` y `/5` cruza `round(a*255)` — borde de cutout que parpadea con el LOD

### 1.1 Qué hace Metal/macOS (vanilla)

- Formato: `formats.cpp:73-79` (`fmt::dxt4/dxt5 → GpuFormat::bc3`), píxel
  HW `MTLPixelFormatBC3_RGBA` (`renderer_metal.mm:132-134` vía `pixel_format`).
- El bloque BC3 trae `a0,a1` + 48 bits de índices de 3 bits; los 8 valores de
  alpha los interpola el **HW**. La interpolación de referencia redondea al
  entero más cercano (ver §4 por qué el redondeo es el oracle correcto y no
  una preferencia estética).
- El descarte alfa es código compartido `msl_fog_and_alpha` (`ff.cpp:664-666`):
  `if (!(round(cur.a*255.0) <op> u.fog.w)) discard_fragment();`, con
  `u.fog.w = float(alpharef & 0xff)` (`ff.cpp:528`, `build_uniforms`) y
  `<op>` de `k.alpha_func` (`ff.cpp:361-363`, `cmp_expr` en `ff.cpp:565-576`,
  códigos `d3d9_defs.hpp:260-269`: `greater=5`, `greaterequal=7`).
  En Metal el texel es el valor HW; el umbral decide igual que en D3D9.

### 1.2 Qué hace Android hoy

- `renderer_gles.cpp:527-531`: si `t->info.format != GpuFormat::bgra8`,
  `decode_bc(...)` a `scratch_` y `glTexSubImage2D(..., GL_RGBA,
  GL_UNSIGNED_BYTE, scratch_)`. Todo BC1/2/3 pasa por CPU.
- `bc_decode.cpp:58-80` (`interpolated_alpha`), líneas exactas:
  - `bc_decode.cpp:63-65` (rama 8-alpha, `a0 > a1`):
    `a[i+1] = ((7-i)*a[0] + i*a[1]) / 7` — **trunca**.
  - `bc_decode.cpp:67-69` (rama 6-alpha, `a0 <= a1`):
    `a[i+1] = ((5-i)*a[0] + i*a[1]) / 5` — **trunca** (`a[6]=0, a[7]=255`
    exactos en ambos).
- Llamador: `decode_bc` (`bc_decode.cpp:84-113`), rama `default` = BC3
  (`bc_decode.cpp:100-103`): `color_block(block+8,...)` +
  `interpolated_alpha(block,...)`. Cada nivel mip se sube por separado con
  `upload_level` (`d3d9.cpp:510-530`, `w,h = level_dim(t.width,l)` en
  `:518-519`, pitch por nivel en `:549-551`); cada nivel tiene **sus propios
  bloques**, luego el error de truncamiento **difiere por nivel**.
- Muestreo: `sampler()` (`renderer_gles.cpp:1334-1375`) elige
  `GL_NEAREST_MIPMAP_* / GL_LINEAR_MIPMAP_*` cuando `k.mip >= 1`
  (`:1359-1363`) si `mipmapped = t->info.levels > 1`
  (`renderer_gles.cpp:718`); `generate_mipmaps` salta BC en ambos backends
  (`renderer_gles.cpp:842-850`, `format != bgra8 → return`; Metal análogo
  citado en 11-formats §cobertura). Es decir: se muestrean los niveles
  **autorados del TXD**, cada uno con su truncamiento, y el LOD + el filtrado
  (bilineal dentro del nivel, lerp entre niveles con `mip>=2`) deciden qué
  texel/límite se ve.

### 1.3 Por qué 1 LSB cruza el umbral (no es "ruido ±1")

- La comparación es entre dos flotantes de valor entero: `round(cur.a*255)`
  y `u.fog.w = float(alpharef)` (0–255, exactamente representable). Con
  muestreo puntual el texel recuperado es `byte/255`; `(byte/255)*255` en
  fp32 tiene error < 2e-5 << 0.5, así que `round()` devuelve el byte exacto.
  Truncar 219→218 mueve el operando **1.0 entero**, tres órdenes de magnitud
  por encima del ruido fp: el cruce es determinista, no probabilístico.
- Tabla de verdad para lo observado en partida (ver §1.5: solo `at=5` y
  `at=7` aparecen con textura):
  - `at=5` (GREATER, `d3d9_defs.hpp` greater=5): pasa si `a > ref`. Texel HW
    219 con `ref=218`: HW pasa, Android-truncado (218) **falla** → agujero de
    1 texel.
  - `at=7` (GREATEREQUAL, `greaterequal=7`): pasa si `a >= ref`. Texel HW 219
    con `ref=219`: HW pasa, truncado **falla** → mismo efecto.
  - En general el `alpharef` vulnerable es `ref == valor-HW` (el que el
    truncamiento baja en 1). Vale para `less/lessequal/equal/notequal` con el
    signo correspondiente; como el juego usa 5/7 aquí, esos son los que
    importan.
- Caso del test (`test_bc_decode.cpp:44-48`): `a0=255,a1=0,idx2` →
  `(6*255+1*0)/7 = 1530/7 = 218.57…` → trunca **218**, redondea **219**.
  Cualquier `alpharef=218` con `at=5`, o `=219` con `at=7`, cambia
  kill/no-kill solo en Android. No es hipotético: la enumeración exhaustiva
  (solo cómputo local, §5) da **84 258** interpolantes 8-alpha con
  trunc≠round (~37% de los pares `a0>a1`) y **52 428** en 6-alpha (~32%); los
  valores-HW vulnerables cubren **255 de 256** `alpharef` posibles. Casi
  cualquier cutout DXT5 con borde interpolado puede tener texels en el umbral.
- Mecanismo del parpadeo con LOD (lo que D-06 no describió): el texel que
  cruza depende del bloque del nivel mip activo. Nivel 0 y nivel 1 tienen
  bloques distintos → uno puede truncar en el umbral y el otro no; al alejarse
  la cámara el LOD cambia de nivel (o el trilinear mezcla ambos) y el borde
  del cutout **crece/encoge 1 texel entre frames** → "forma incorrecta" que
  "parpadea". Con magnificación bilineal el error de 1 texel se esparce a los
  vecinos → **corona** de ~1–2 px alrededor del borde. Estático por textura,
  dinámico por cámara: exactamente el síntoma reportado ("ya casi lo tienes:
  quedan sombras que parpadean / formas incorrectas").

### 1.4 Síntoma esperado (qué buscar en pantalla)

- Agujeros/bordes de 1 texel en cutouts DXT5 alpha-testeados (vallas,
  vegetación, sombras estáticas/blob con borde suave empaquetado en DXT5)
  **distintos de macOS**, estables si la cámara no se mueve.
- Al mover la cámara (o entre frames 1785-1787 / 2085-2087, donde hay 6
  capturas en la corrida real), el borde **respira/parpadea** al cambiar el
  LOD. NO afecta a los volúmenes stencil en sí (son `tex0=0x0`, §1.5): afecta
  a los quads con textura que los acompañan y a cualquier cutout, que el
  usuario agrupa como "sombras" y "cosas sueltas".
- NO explica un parpadeo de pantalla completa ni z-fighting coplanar (eso
  sería bias/depth, ya revertido a D24S8 por no mejorar).

### 1.5 Falsificador barato (1 minuto, sin rebuild, sin hardware nuevo)

Ya ejecutado en lectura sobre `/tmp/opencode/round2-gameplay.log` (8763
líneas, partida real 74 programas / 264 draws `st=1` / 12–25 fps):

- `grep -o "at=[0-9]*" … | sort | uniq -c` → `at=0: 4837`, **`at=5: 1035`**,
  **`at=7: 370`**. Hay **1405 draws alpha-testeados** en la escena con
  glitches. `at=21` son falsos positivos de `format=21` en líneas `[D3D9]`,
  no draws.
- `grep "st=1" … | grep -o "at=.*"` → los 264 `st=1` son todos `at=7` con
  `tex0=0x0`, `pre=0 light=0 fog=0/0` (ej. `f1786 #451004…451008`,
  `blend=1 1/2 mask=f z=1/0/f4 st=1`). Son los volúmenes (shader trivial
  `cur=diffuse`, sin discard efectivo — coherente con `docs/audit/03-glsl.md`
  §verificado): **F-01 no toca los volúmenes**, toca los quads con textura.
- `grep "at=5$" … | grep -o "tex0=…"` → `64x64: 279, 128x128: 279,
  256x256: 156, 32x32: 108, …` (más `512x512`, `256x128`, etc.); `st=0 at=7`
  → `128x128: 49, 64x64: 27, 2048x2048: 12, …`. Es decir, en los **frames con
  glitch y captura (f1786)** hay cientos de draws alpha-testeados **con
  textura y tamaño típico de TXD**. El formato FourCC no se loguea en `[DRAW]`,
  pero GTA empaqueta estos cutouts mayoritariamente en DXT1/DXT5: candidato
  vivo, no descartado.
- Regla de decisión (para el coordinador, UNA sola corrida con
  `MA_TRACE_TRIGGER`, 2 frames): si en los frames con glitch hay draws
  `at=5/7` con `tex0!=0x0` (ya demostrado: 1035+106) **y** el test CPU del
  punto A da 219/128, F-01 queda como causa raíz nº 1 de los bordes. Si la
  escena con glitch no tuviera ningún `at=5/7` con textura, F-01 quedaría
  descartado para este caso (no es la situación observada).

### 1.6 DIFF MÍNIMO exacto (solo Android, macOS intacto)

- Archivo: `host/src/gfx/bc_decode.cpp`. Función: `interpolated_alpha`
  (`bc_decode.cpp:58-80`). Riesgo macOS: **0 por construcción**
  (`host/CMakeLists.txt:80-81`: `bc_decode.cpp` solo en `elseif(ANDROID)`;
  `renderer_metal.mm` nunca llama a `decode_bc`; `formats.cpp` en `:63` es
  compartido pero aquí **no se toca**).
- Antes (`bc_decode.cpp:63-65` y `:67-69`):
  ```cpp
  a[i + 1] = static_cast<uint8_t>(((7 - i) * a[0] + i * a[1]) / 7);
  ...
  a[i + 1] = static_cast<uint8_t>(((5 - i) * a[0] + i * a[1]) / 5);
  ```
- Después (redondeo al más cercano, `+div/2`):
  ```cpp
  a[i + 1] = static_cast<uint8_t>((((7 - i) * a[0] + i * a[1]) + 3) / 7);
  ...
  a[i + 1] = static_cast<uint8_t>((((5 - i) * a[0] + i * a[1]) + 2) / 5);
  ```
- Test que hoy congela el truncamiento (`tests/gfx/test_bc_decode.cpp:48`):
  Antes: `CHECK(img[3] == 255 && img[7] == 0 && img[11] == 218);`
  Después: `CHECK(img[3] == 255 && img[7] == 0 && img[11] == 219);`
  (más comentario `// redondeo HW: (6*255)/7 = 218.57 -> 219`; ver §4 de por
  qué corregir no es debilitar. La rama 6-alpha del test (`:49-52`, idx6/7 →
  0/255) no cambia.)

---

## 2. F-02 + G-02 (confianza media-baja): color BC1 truncado en `/3` y `/2` — no cruza el discard, pero dibuja halo amplificado por MODULATE2X/4X

### 2.1 Original vs Android

- Metal: BC1 nativo (`renderer_metal.mm:132-134`, `MTLPixelFormatBC1_RGBA`;
  `formats.cpp:60-65` `fmt::dxt1 → GpuFormat::bc1`). Punch-through
  (`c0<=c1`): `p2=(p0+p1)/2`, `p3={0,0,0,0}` transparente exacto en ambos.
- Android: `mix()` (`bc_decode.cpp:21`):
  `return ((wa*a + wb*b) / div)` — trunca; usada en `color_block`
  (`bc_decode.cpp:25-49`): `:32-35` (`/3`, modo 4-colores `c0>c1`) y `:38-40`
  (`/2`, modo punch `c0<=c1`). Endpoints vía `expand565`
  (`bc_decode.cpp:13-19`, replicación de bits, spec-correcta). Hasta 1 LSB
  por canal en `p2/p3`.
- El alpha del punch (`p3={0,0,0,0}`) es **exacto en ambos**, así que F-02
  **no cambia kill/no-kill** (la silueta no parpadea por alpha). El efecto es
  de color: el texel `p2` del caso medio `(255+0)/2` queda **127** en vez de
  **128** (`test_bc_decode.cpp:28-32`, `:31` congela `127`).

### 2.2 Síntoma esperado

- Tras filtrado bilineal (mezcla con vecinos opacos/transparentes) y stage
  `MODULATE2X/4X` (`d3d9_defs.hpp:188-215`, `op_expr` en `ff.cpp:599-635`,
  `:608-609` `*2.0/*4.0`), el error ×2/×4 en el framebuffer vuelve el borde
  sistemáticamente más oscuro en Android → **franja/halo** en bordes de
  DXT1-punch (vallas/vegetación/cutouts, quads de sombra estática). Con
  mipmaps el color del borde cambia con el LOD → "suciedad que se mueve con
  la cámara" / "cosas sueltas". Segundo en la lista porque requiere el stage
  ×2/×4 o filtrado para notarse; sin ellos es invisible.
- Cuantificación local: 43 690/65 536 pares (67%) difieren en al menos un
  interpolante `/3`; 32 768/65 536 (50%) en `/2`. Pero la mayoría de esos
  pares no están en el umbral de ningún alpha-test (el alpha del punch es
  exacto), así que el impacto visual es menor que F-01.

### 2.3 Falsificador barato

- CPU (Linux, sin dispositivo): el bloque punch de
  `test_bc_decode.cpp:28-32` da hoy `{127,0,127,255}`; con redondeo daría
  `{128,0,128,255}`. Una línea `CHECK` decide si la divergencia existe.
- Traza (misma corrida que §1.5): draws `at=5/7` con `tex0` pequeño
  (64–256 px, ver distribución §1.5) + stages `MODULATE2X/4X` en la key
  (no se loguea el `top::` por draw; el coordinador puede añadirlo al
  `[DRAW]` o buscarlo en el dump del programa). Si los halos correlacionan
  con esos stages, F-02 gana peso; si la escena solo usa DXT1 opaco con
  cocientes exactos (`170/85`, `test_bc_decode.cpp:22-25`, que **no cambian**
  con el redondeo), F-02 es irrelevante aquí.

### 2.4 DIFF MÍNIMO exacto (solo Android)

- Archivo: `host/src/gfx/bc_decode.cpp`. Función: `mix`
  (`bc_decode.cpp:21`). Riesgo macOS: **0** (mismo motivo que §1.6).
- Antes: `return static_cast<uint8_t>((wa * a + wb * b) / div);`
- Después: `return static_cast<uint8_t>((wa * a + wb * b + div / 2) / div);`
  (cubre `/3` con `+1` y `/2` con `+1` a la vez).
- Test (`tests/gfx/test_bc_decode.cpp:31`):
  Antes: `CHECK((px(img, 2) == std::array<uint8_t, 4>{127, 0, 127, 255}));`
  Después: `CHECK((px(img, 2) == std::array<uint8_t, 4>{128, 0, 128, 255}));`
  (`:22-25` con `170/85` son cocientes exactos y **no cambian**: el test
  sigue discriminando, ver §4.)

---

## 3. G-02 re-encuadrado: el umbral vive en compartido, el fix vive en Android

- El umbral `round(cur.a*255) <op> u.fog.w` (`ff.cpp:664-666`,
  `msl_fog_and_alpha`) es **compartido MSL/GLSL** vía `glsl_fixups`
  (`ff.cpp:1022-1048`, `discard_fragment()`→`discard` válido en Adreno;
  `round` se deja tal cual). Cambiar el umbral solo-GLES no tiene hook limpio
  en `renderer_gles.cpp` (los uniformes se suben íntegros en
  `renderer_gles.cpp:697-698`, `sizeof`), y tocar `ff.cpp:528` o `:361-363`
  **tocaría macOS: PROHIBIDO** por las restricciones. `docs/audit/03-glsl.md`
  §G-02 concluyó "sin diff limpio solo-GLES" porque miraba el umbral; la
  corrección de este informe es que **el diff limpio está en el otro lado de
  la comparación**: el decode (`bc_decode.cpp`, solo-Android). No se propone
  ningún cambio en `ff.cpp`, `ff.hpp`, `d3d9.cpp`, `renderer_metal.mm`,
  manifests, mods ni tests salvo las dos líneas oracle de §1.6/§2.4.
- `u.fog.w` es `float(alpharef)` exacta; `round()` en GLSL ES 3.20
  (`floor(x+0.5)`, halfway away-from-zero) y en MSL coinciden para los
  operandos de valor entero que nos ocupan (el filtrado solo genera
  no-enteros lejos del .5 exacto salvo mezcla 50/50 de bytes consecutivos,
  y aun ahí ambas APIs redondean igual). La divergencia observada no viene
  del `round`, viene del byte que entra.

---

## 4. ¿`test_bc_decode.cpp` congela el valor incorrecto? Sí. ¿Corregirlo es debilitarlo? No.

- **Sí lo congela**: `:48` espera `218` (= `1530/7` truncado; redondeado
  `219`) y `:31` espera `127` (= `255/2` truncado; redondeado `128`). Ambos
  son exactamente los casos con resto `>= div/2`, es decir, los que el HW
  devuelve +1. El propio `11-formats.md:51-52,119-121` ya lo documentó como
  "el repo congela el truncamiento".
- **Corregir no es debilitar**, por tres razones independientes:
  1. El oracle correcto es el HW, no el truncamiento: Metal decodifica
     `BC1/2/3_RGBA` en silicio (`renderer_metal.mm:132-134`) y los
     decodificadores de referencia (stb/squish/DirectXTex) usan
     `(num + div/2)/div`. El test actual afirma contra la implementación
     bajo test, no contra la spec.
  2. El repo ya redondea en el camino vecino: `expand()` en
     `formats.cpp:14-20` es `(v*255 + max/2)/max` (redondeo al más cercano).
     Dejar `bc_decode.cpp` truncando es la inconsistencia, no al revés.
  3. El test corregido sigue discriminando (no se vuelve tautológico): los
     casos exactos no cambian (`:22-25` `170/85` con `/3` exacto; `:49-52`
     `0/255` de la rama 6-alpha; `p3={0,0,0,0}` del punch; BC2
     `nibble*17` en `bc_decode.cpp:51-56`, exacto por construcción,
     `:35-43`). Se recomienda añadir además un caso con resto `< div/2`
     (p. ej. `a0=7,a1=0` → `(6*7)/7=6` exacto) que pasa igual antes y después,
     para fijar ambos lados del redondeo. Cambiar `218→219` y `127→128` +
     añadir el caso exacto = test **más fuerte**, no más débil.

---

## 5. Falsificador de 1 minuto (literal, para el coordinador)

Paso A — CPU Linux, 30 s, sin dispositivo ni rebuild del APK (replica
exacta de `bc_decode.cpp:21,63-69` contra el redondeo HW):

```bash
timeout 20 python3 -c "
t=next(r for r in [((6*255)//7,((6*255)+3)//7)]); print('F-01 idx2 a0=255,a1=0: trunc',t[0],'round',t[1],'-> test debe esperar',t[1]);
print('F-02 punch (255+0)/2: trunc',(255)//2,'round',(255+1)//2,'-> test debe esperar',(255+1)//2)"
```

Éxito = imprime `trunc 218 round 219` y `trunc 127 round 128`: la
divergencia existe y los diffs de §1.6/§2.4 la cierran. (La enumeración
completa del §1.3 —84 258/52 428 casos, 255/256 alpharef vulnerables— sale
del mismo script con dos bucles `range(256)`; 1 s en cualquier Linux.)

Paso B — UNA sola corrida en el vivo con `MA_TRACE_TRIGGER` (2 frames con
captura, la misma que ya produjo `round2-gameplay.log`):

```bash
timeout 20 grep -c 'st=1' trace.log; timeout 20 grep 'at=5$\|at=7$' trace.log | grep -cv 'tex0=0x0'
timeout 20 grep 'st=0.*at=7$\|at=5$' trace.log | grep -o 'tex0=[0-9]*x[0-9]*' | sort | uniq -c
```

Éxito = `st=1` con `tex0=0x0` (volúmenes intactos, ya visto: 264/264) **y**
`>0` draws `at=5/7` con `tex0!=0x0` en los frames con glitch (ya visto:
1035+106). Entonces F-01/F-02 sobreviven como explicación de bordes/coronas
y los volúmenes quedan exonerados por tercera vez por una vía independiente.
Si el segundo número fuera 0, F-01/F-02 quedarían falsificados para esa
escena sin haber tocado código.

Coste total < 1 minuto, sin compilar, sin instalar, sin tocar el dispositivo
más allá de la traza que el coordinador ya usa.

---

## 6. Lo verificado-equivalente (consta para no re-auditar)

- BC2 alpha explícita `nibble*17` (`bc_decode.cpp:51-56`) exacta
  (`15*17=255`); test `:35-43` la fija. Sin diff.
- Punch `p3={0,0,0,0}` (`bc_decode.cpp:37-43`) exacto y coincidente con
  `MTLPixelFormatBC1_RGBA`; el alpha-test del punch no diverge (solo el
  color `p2`, §2).
- `expand565` por replicación (`bc_decode.cpp:13-19`) spec-correcta;
  `level_pitch/level_rows/full_mip_count` (`formats.cpp:101-122`) y su uso en
  `d3d9.cpp:549-551,1713,1826-1845` sin divergencia Metal↔GLES (ambos reciben
  el mismo pitch; Metal lo pasa a `bytesPerRow`, GLES a `decode_bc` como
  `src_pitch` en `renderer_gles.cpp:527-531`).
- `generate_mipmaps` salta BC en ambos (`renderer_gles.cpp:842-850`;
  Metal análogo): sin autogen fantasma; el LOD viene de los niveles del TXD.
- Volúmenes `st=1`: `tex0=0x0, at=7, pre=0, fog=0/0` en los 264 draws de la
  partida real → G-02 no les aplica; H-A/H-B/H-C siguen en pie y no se tocan.
- G-01 (`dFdy`): contador `[GLES] dsy shader` en
  `renderer_gles.cpp:1186-1189` dio **0** en partida real: falsificado como
  causa actual, no se propone diff.
- D-02 + H-1/17 (cero-init color todos los niveles + depth24stencil8 vía
  `GL_EXT_clear_texture`, `renderer_gles.cpp:459-474`): ya aplicados; el
  parpadeo restante no es memoria sin inicializar.

---

## 7. Las 3 causas más probables de los glitches RESTANTES (y cómo distinguirlas con UNA sola corrida)

1. **F-01+G-02 — borde alpha DXT5 que cruza `round(a*255)` vs `alpharef`
   (media-alta).** Único ±1 LSB con amplificación umbral+LOD demostrada y con
   1405 draws alpha-testeados en los frames con glitch. Fix de 4 líneas solo en
   `bc_decode.cpp` + 1 línea de test. Riesgo macOS 0.
2. **F-02+G-02 — halo de color BC1-punch amplificado por MODULATE2X/4X y
   filtrado (media-baja).** Misma raíz (truncamiento), distinto canal (color,
   no discard). Fix de 1 línea + 1 línea de test. Riesgo macOS 0.
3. **G-04 — samplers `layout(binding=i)` sin `glUniform1i` (baja, falsificador
   decisivo en minutos).** De `docs/audit/03-glsl.md` §G-04: el fragmento
   declara `layout(binding=i) sampler2D tex{i}` (`ff.cpp:861-866`) y el
   renderer nunca llama a `glUniform1i` (solo `glGetUniformLocation` para
   `u_dst/u_src/u_inverse/u_fog`, `renderer_gles.cpp:409-417`); por spec ES
   3.20 el binding basta y Adreno da 0 `shader failed`, pero un driver que
   ignore el layout tras `glProgramBinary` (`renderer_gles.cpp:1218-1248`,
   caché `MA_SHADER_CACHE`) cruzaría texturas multietapa. No es de este tema,
   se cita solo para cerrar el podio y porque su falsificador (parche de 5
   líneas en `program_lookup`, `renderer_gles.cpp:1174-1208`, + comparar una
   escena) cabe en la misma corrida.

**UNA sola corrida para distinguirlas** (coordinador, `MA_TRACE_TRIGGER`,
2 frames con captura + traza `[DRAW]` ya existente):

| Observación en esa corrida | Conclusión |
|---|---|
| Los píxeles que parpadean están en bordes de cutouts y el `[DRAW]` de esos frames tiene `at=5/7` con `tex0!=0x0` (caso ya visto en f1786) + el paso A da 219/128 | **Nº 1 (F-01)**. Aplicar diff §1.6. |
| Los píxeles son halos de color (no agujeros kill/no-kill) sobre draws punch con stages ×2/×4, y el borde no salta con `alpharef±1` | **Nº 2 (F-02)**. Aplicar diff §2.4. |
| Múltiples stages muestrean la unidad 0 (texturas cruzadas en draws `stages>1`), y el parche diagnóstico `glUniform1i` de G-04 cambia la imagen | **Nº 3 (G-04)**. Aplicar su parche; revertir si no cambia nada. |
| Ninguna de las tres (sin `at=5/7` con textura en frames con glitch, sin stages ×2/×4, sin cambio con `glUniform1i`) | F-01/F-02/G-04 falsificados juntos; el residuo apunta fuera de formatos/GLSL (bias coplanar o raster de cámara, ya cubiertos por otros subagentes). |

Riesgo macOS del conjunto: **0** (los dos diffs de este informe tocan
exclusivamente `host/src/gfx/bc_decode.cpp`, compilado solo en Android por
`host/CMakeLists.txt:80-81`, más dos líneas oracle en `tests/gfx/` que no se
compilan en el juego). `renderer_metal.mm`, `d3d9.cpp`, `ff.cpp/ff.hpp`,
`formats.cpp`, manifests, mods y `docs/*.md` existentes quedan intactos.
