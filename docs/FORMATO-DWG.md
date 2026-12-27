# El formato DWG y sus trampas

Lo que hay que saber antes de tocar la lectura o el dibujo de un plano. Se
escribió antes de empezar la app, pensando en una web con DXF, y sirvió de lista
de comprobación: los problemas son los mismos, pero las soluciones que propone no
siempre son las que se eligieron. Lo que hace la app está en el
[README](../README.md).

## El problema de fondo

DWG es un **formato binario propietario y cerrado de Autodesk**, sin especificación pública
y que cambia cada pocas versiones (`AC1024` = 2010, `AC1027` = 2013, `AC1032` = 2018…).
**No existe ninguna librería JavaScript madura que lea DWG nativo en el navegador.**
Cualquiera que diga lo contrario está hablando de DXF, que es el formato de intercambio
—abierto y documentado— al que hay que convertir el DWG.

## Trampas conocidas

Ordenadas por probabilidad de morder. Cada una es un bug real y clásico de este dominio.

### 1. Los *bulges* de las polilíneas ⚠️ EL FALLO MÁS PROBABLE
En DXF, una `LWPOLYLINE` puede tener tramos curvos codificados como **bulge** (código 42):
`bulge = tan(θ/4)`, donde θ es el ángulo del arco. Si se ignora, cada arco se dibuja y se mide
como una **cuerda recta**.

**Consecuencia:** el plano *parece* correcto de un vistazo, pero **todas las longitudes de
paredes curvas, esquinas redondeadas y áreas quedan mal**. Y no salta ningún error.

**Solución:** teselar cada tramo con bulge en arco real antes de medir.
Radio: `R = L·(1 + b²) / (4b)` con `L` = longitud de la cuerda y `b` = bulge.

### 2. Sistema de coordenadas del objeto (OCS) y el eje arbitrario ⚠️
Muchas entidades DXF guardan sus coordenadas en un sistema **local** (OCS), no en coordenadas
de mundo, junto a una **dirección de extrusión** (código 210). Si esa dirección es `(0,0,-1)`
—cosa habitual en objetos hechos con espejo— y se ignora, **la geometría aparece invertida**.

**Solución:** implementar el *arbitrary axis algorithm* de la especificación DXF y aplicarlo
a toda entidad con código 210 distinto de `(0,0,1)`. Afecta a `CIRCLE`, `ARC`, `LWPOLYLINE`,
`TEXT`, `INSERT`.

### 3. Unidades: el error silencioso
`$INSUNITS` en la cabecera indica las unidades (`1`=pulgadas, `4`=mm, `5`=cm, `6`=m). Pero:
- Muchos DWG españoles de arquitectura vienen con `$INSUNITS = 0` (sin definir) y dibujados
  **en milímetros** o **en metros**, según el estudio.
- Un plano dibujado en mm interpretado como m da mediciones **1000 veces mayores**.

**Solución:** no fiarse nunca del header. Ofrecer **calibración obligatoria** al abrir:
"marca dos puntos de una cota conocida e introduce su valor real". Es lo que hacen todas las
apps serias de medición sobre plano, y por esta razón.

### 4. Espacio modelo vs. espacio papel
El espacio papel contiene *viewports* con **factores de escala** propios (1:50, 1:100…).
Medir sobre espacio papel sin aplicar la escala del viewport da resultados absurdos.

**Solución (fase 1):** trabajar **solo en espacio modelo** e ignorar el espacio papel
explícitamente. Documentar la limitación en la interfaz en lugar de dar números falsos.

### 5. Referencias externas (xrefs)
Si el DWG referencia otros DWG (`XREF`), el DXF exportado **no los incluye**: aparecen como
`INSERT` que apuntan a un bloque vacío. El plano se ve incompleto y falta justo lo que se
quería medir.

**Solución:** detectar xrefs al cargar y **avisar al usuario explícitamente**. En AutoCAD se
resuelve con `_BIND` o `ETRANSMIT` antes de exportar. Un aviso claro evita que alguien mida
sobre un plano al que le falta la mitad.

### 6. Bloques anidados y sus transformadas
Un `INSERT` aplica traslación, **escala en X/Y/Z (que puede ser negativa = espejo)** y rotación.
Y puede contener otros `INSERT` dentro. Componer mal las matrices en el orden equivocado
descoloca puertas, ventanas y mobiliario.

**Solución:** función recursiva que acumula la matriz de transformación, con límite de
profundidad (10) para no colgarse con referencias circulares.

### 7. Rendimiento con planos reales
Un plano de ejecución puede superar las 200.000 entidades. Dibujar cada una con su propia
llamada a Canvas, o crear un `Mesh` de three.js por entidad, congela el navegador — y mucho
antes en un móvil.

**Solución:**
- Canvas 2D: agrupar por color/capa y trazar un único `path` por grupo.
- three.js: **un solo** `BufferGeometry` con `LineSegments` para todo el plano.
- *Culling* por *viewport* usando el R-tree.
- Recordar el `dispose()` que ya está resuelto en VISOR 3DS.

### 8. Sombreados (HATCH)
Los `HATCH` con patrones densos pueden tener decenas de miles de líneas y multiplicar por
diez el peso del plano, aportando cero a la medición.

**Solución:** cargarlos como **capa desactivada por defecto**, o solo su contorno.
Su contorno, eso sí, es utilísimo para medir superficies de un tirón.

### 9. Precisión táctil en móvil
El dedo tapa el punto y tiene ~10 mm de imprecisión. Sin *snapping* y sin lupa, medir en el
móvil es inutilizable, por muy bien que funcione todo lo demás.

**Solución:** *snapping* agresivo (radio de 20–30 px) con indicador visual del tipo de punto
al que engancha, más lupa flotante desplazada del dedo.

### 10. Splines
Las `SPLINE` (NURBS) requieren evaluación de la curva base para teselarse. `dxf-parser` las
devuelve como puntos de control, **no como la curva dibujada**. Unir los puntos de control
con rectas dibuja una forma parecida pero incorrecta.

**Solución:** implementar evaluación de B-spline, o —si son pocas y decorativas— marcarlas
como "no medibles" y dibujarlas en gris. Decisión a tomar tras la Fase 0, cuando se sepa
cuántas hay en tus planos.
