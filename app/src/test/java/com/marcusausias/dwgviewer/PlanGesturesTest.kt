package com.marcusausias.dwgviewer

import androidx.activity.ComponentActivity
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.TouchInjectionScope
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performTouchInput
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.marcusausias.dwgviewer.viewer.planGestures
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config

/** Qué cuenta como toque y qué como mover el plano, con la densidad de un móvil. */
@RunWith(AndroidJUnit4::class)
@Config(sdk = [34], qualifiers = "xxhdpi")
class PlanGesturesTest {

    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    private val taps = mutableListOf<Offset>()
    private val previews = mutableListOf<Offset>()
    private var pan = Offset.Zero
    private var zoom = 1f
    private var previewing = false

    @Before
    fun showSurface() {
        compose.setContent {
            Box(
                Modifier.fillMaxSize().testTag("plano").planGestures(
                    onPan = { dx, dy -> pan += Offset(dx, dy) },
                    onZoom = { _, _, factor -> zoom *= factor },
                    onTap = { x, y -> taps += Offset(x, y) },
                    onPreview = { x, y -> previews += Offset(x, y); previewing = true },
                    onPreviewCancel = { previewing = false },
                ),
            )
        }
    }

    private fun touch(block: TouchInjectionScope.() -> Unit) {
        compose.onNodeWithTag("plano").performTouchInput(block)
        compose.waitForIdle()
    }

    @Test
    fun `el temblor del dedo no anula el toque ni mueve el plano`() {
        touch {
            down(Offset(300f, 300f))
            // Va y viene sin alejarse nunca más de 5 px, un tercio de milímetro.
            repeat(6) { moveTo(Offset(305f, 300f)); moveTo(Offset(300f, 303f)) }
            up()
        }
        assertEquals(1, taps.size)
        assertEquals(Offset.Zero, pan)
        assertTrue(!previewing)
    }

    @Test
    fun `el punto cae donde se enseñaba el enganche`() {
        touch {
            down(Offset(300f, 300f))
            moveTo(Offset(304f, 301f))
            up()
        }
        assertEquals(listOf(previews.last()), taps)
        assertEquals(Offset(304f, 301f), taps.single())
    }

    @Test
    fun `arrastrar mueve el plano y no marca`() {
        touch {
            down(Offset(300f, 300f))
            repeat(10) { moveBy(Offset(20f, 0f)) }
            up()
        }
        assertTrue(taps.isEmpty())
        assertTrue("se mueve: $pan", pan.x in 150f..200f)
        assertEquals(0f, pan.y)
    }

    @Test
    fun `volver al punto de partida tras arrastrar tampoco marca`() {
        touch {
            down(Offset(300f, 300f))
            moveBy(Offset(120f, 0f))
            moveBy(Offset(-120f, 0f))
            up()
        }
        assertTrue(taps.isEmpty())
    }

    @Test
    fun `ampliar con dos dedos no deja ningun punto`() {
        touch {
            down(0, Offset(300f, 300f))
            down(1, Offset(400f, 300f))
            // Los dedos se separan por igual, así que el centro no se mueve.
            repeat(5) {
                updatePointerBy(0, Offset(-10f, 0f))
                updatePointerBy(1, Offset(10f, 0f))
                move()
            }
            up(0)
            up(1)
        }
        assertTrue("amplía: $zoom", zoom > 1.8f)
        assertTrue("sin puntos: $taps", taps.isEmpty())
    }

    @Test
    fun `un gesto que el sistema interrumpe no marca`() {
        touch {
            down(Offset(300f, 300f))
            cancel()
        }
        assertTrue(taps.isEmpty())
        assertTrue(!previewing)
    }
}
