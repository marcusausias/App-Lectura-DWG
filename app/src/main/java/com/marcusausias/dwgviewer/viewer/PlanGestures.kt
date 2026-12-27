package com.marcusausias.dwgviewer.viewer

import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import kotlin.math.abs

/**
 * Paneo, zoom y toque sobre el plano.
 *
 * La navegación está siempre activa: un dedo desplaza y dos hacen zoom, sin
 * cambiar de modo. Con una herramienta de medir elegida, cada toque coloca un
 * punto sin perder el arrastre para moverse.
 *
 * Un gesto empieza siendo un toque y deja de serlo para siempre en cuanto el
 * dedo se aleja de donde se apoyó o aparece un segundo dedo. Mientras es un
 * toque el plano no se mueve: si lo hiciera, el punto caería en otro sitio.
 */
fun Modifier.planGestures(
    onPan: (Float, Float) -> Unit,
    onZoom: (focusX: Float, focusY: Float, factor: Float) -> Unit,
    onTap: (Float, Float) -> Unit,
    onPreview: (Float, Float) -> Unit = { _, _ -> },
    onPreviewCancel: () -> Unit = {},
): Modifier = pointerInput(Unit) {
    awaitEachGesture {
        val first = awaitFirstDown(requireUnconsumed = false)

        // El margen lo da el sistema y depende de la densidad de la pantalla.
        // Se compara con la distancia al punto de apoyo y no con el recorrido:
        // el temblor del dedo suma recorrido sin ir a ninguna parte.
        val slop = viewConfiguration.touchSlop
        var isTap = true
        var tapPosition = first.position

        // Mientras el dedo está apoyado y quieto se enseña dónde engancharía.
        // Es la única forma de saberlo antes de levantarlo, porque el propio
        // dedo tapa el punto.
        onPreview(tapPosition.x, tapPosition.y)

        var previousCentroid = first.position
        var previousSpread = 0f
        var pointerCount = 1

        while (true) {
            val event = awaitPointerEvent()
            val active = event.changes.filter { it.pressed }
            if (active.isEmpty()) {
                // Un dedo levantado de verdad llega sin consumir. Si llega
                // consumido, el sistema ha interrumpido el gesto.
                if (isTap && event.changes.any { it.isConsumed }) {
                    isTap = false
                    onPreviewCancel()
                }
                break
            }

            val centroid = active.fold(Offset.Zero) { acc, change -> acc + change.position } /
                active.size.toFloat()

            // Separación media al centroide: sirve igual con dos dedos que con
            // tres, y no se descuadra si uno se levanta a mitad del gesto.
            val spread = if (active.size > 1) {
                active.fold(0f) { acc, change -> acc + (change.position - centroid).getDistance() } /
                    active.size
            } else {
                0f
            }

            if (isTap) {
                if (active.size == 1 && (centroid - first.position).getDistance() <= slop) {
                    tapPosition = centroid
                    onPreview(centroid.x, centroid.y)
                    active.forEach { if (it.positionChanged()) it.consume() }
                    continue
                }
                // Ya no es un toque sino un gesto de mover o hacer zoom.
                isTap = false
                onPreviewCancel()
                if (active.size == 1) {
                    // El plano arranca desde el borde del margen: ni da un salto
                    // ni se queda atrás respecto al dedo en un gesto rápido.
                    val moved = centroid - first.position
                    previousCentroid = first.position + moved * (slop / moved.getDistance())
                }
            }

            // Al cambiar el número de dedos, las referencias anteriores dejan
            // de valer. Sin este reinicio el plano pega un salto cada vez que
            // se levanta o se apoya un dedo.
            if (active.size != pointerCount) {
                pointerCount = active.size
                previousCentroid = centroid
                previousSpread = spread
                active.forEach { if (it.positionChanged()) it.consume() }
                continue
            }

            if (spread > 0f && previousSpread > 0f) {
                val factor = spread / previousSpread
                if (factor.isFinite() && factor > 0f && abs(factor - 1f) > 1e-4f) {
                    onZoom(centroid.x, centroid.y, factor)
                }
            }

            val dx = centroid.x - previousCentroid.x
            val dy = centroid.y - previousCentroid.y
            if (dx != 0f || dy != 0f) onPan(dx, dy)

            previousCentroid = centroid
            previousSpread = spread

            active.forEach { if (it.positionChanged()) it.consume() }
        }

        // El punto va donde se estaba enseñando el enganche, no donde el dedo
        // se apoyó: lo que se ve antes de soltar es lo que se marca.
        if (isTap) {
            onPreviewCancel()
            onTap(tapPosition.x, tapPosition.y)
        }
    }
}
