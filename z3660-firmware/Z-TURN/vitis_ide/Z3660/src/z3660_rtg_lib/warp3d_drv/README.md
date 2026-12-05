# warp3d_drv — motor 3D del Z3660 (hito 1 del plan)

`w3d_engine.c` es el motor que va entre nuestra `Warp3D.library` y RasterIX. Es un módulo
independiente — sin FIFO, sin core y sin placa —, y ya está enchufado al camino actual de Wazp3D
por `w3d_bridge.c` (interruptor `RIX3D_ENGINE`) para el hito 1 del plan. Se puede probar en el host:

```sh
cd Z3660/src/z3660_rtg_lib/warp3d_drv
cc -Wall -Wextra -O1 -o /tmp/test_w3d_engine test_w3d_engine.c w3d_engine.c -lm
/tmp/test_w3d_engine
```

Verifica las cuatro cosas que el camino actual no puede hacer bien:

1. **Contrato del vértice**: entra en espacio de clip (`w` = distancia delante del ojo, sin
   ambigüedad) y sale proyectado, con `s = u/w`, `t = v/w`, `q = 1/w` — la pareja que el core
   necesita (`AttributeInterpolator.v` interpola `s` y multiplica por `1/interp(q)`).
2. **Recorte del plano cercano**: Sutherland-Hodgman contra `w > eps`, interpolando en homogéneo.
   Un triángulo que cruza sale como dos, con todos sus vértices delante del ojo y el corte
   exactamente en el plano. Esto es lo que deja huecos al girar cuando falta.
3. **Solo detrás es detrás**: el test es `w <= 0`. Con un épsilon pequeño, un vértice lejano tiene
   una `w` diminuta y se confunde con estar detrás del ojo — pasó, y mandó el modelo entero al
   renderizador software.
4. **Bandas**: los triángulos se acumulan por primitivo y salen ordenados por su fila superior,
   que es lo que hace BigMig con sus bandas: el core rasteriza por *tiles* y el orden de la
   aplicación reabre los mismos tiles una y otra vez.

## Cómo se conecta con lo que ya hay

Se puede alimentar desde Wazp3D **sin driver propio**, porque el clip se puede reconstruir. Lo que
Wazp3D entrega ya está proyectado (x, y en píxeles) y **`p->w` es la `w` de clip**, así que el
vértice homogéneo es la coordenada de pantalla escalada por ella:

```c
w_clip = p->w;                 /* NO su recíproca */
x_clip = p->x * w_clip;
y_clip = p->y * w_clip;
z_clip = p->z * w_clip;
u_clip = p->u;                 /* sin dividir: ya lo divide el motor */
```

Que `p->w` es la `w` de clip y no `1/w` lo fija lo que el core come, no la intuición:
`rasterix/rix_setup.h` dice que `vertex[3]` es `1/w` y `tex[][3]` es `q`, y este backend le manda
`1/p->w` a los dos (`RIX3D_Q_RECIP`), igual que divide la coordenada de textura y el color por
`p->w` (`RIX3D_TEX_PREMUL_W = 2`). Todo eso es exactamente `1/w_clip` cuando `w_clip = p->w`.
Tomar `1/p->w` como `w_clip` multiplicaría `s`, `t` y `q` por `w²` y el cuadro dejaría de coincidir
con el build etiquetado `hardware-3d-ok`, que es lo único que el hito 1 no puede hacer.

Está en `w3d_bridge.c` y lo prueba `test_w3d_bridge.c`:

```sh
cc -Wall -Wextra -O1 -o /tmp/tb test_w3d_bridge.c w3d_bridge.c w3d_engine.c -lm && /tmp/tb
```

Compara, vértice a vértice y componente a componente (x, y, z, q, s, t, r, g, b, a), lo que sale
del motor con lo que `rix3d_build` calcula hoy: si coinciden, lo único que cambia en placa es el
recorte y el orden de bandas. Además comprueba que un vértice lejano no se confunde con uno detrás
del ojo, que el triángulo que cruza sale como dos con todos sus vértices finitos y delante, que
los cortes caen en el plano, y que las bandas salen en orden.

El interruptor es `RIX3D_ENGINE` en `wazp3d/soft3d_rasterix.h`: a 0 vuelve el camino viejo
(orden por fila superior, triángulo que cruza el plano entregado tal cual) para comparar en placa
sin que se mueva nada más. El plano de corte es `RIX3D_ENGINE_NEAR_EPS`, en `w` de clip.

## Lo que falta para el motor completo

- Cola de comandos 68k↔ARM (un lote por llamada, no un comando por triángulo).
- Texturas: formatos con alfa, mipmaps, filtrado y reciclado LRU de los 12-24 MB.
- Las dos esperas: **Auto** (por defecto, terminar sólo cuando algo toca la imagen) y **Exact**.
