package com.marcusausias.dwgviewer

import android.app.Application
import android.net.Uri
import android.os.Looper
import androidx.lifecycle.ViewModelStore
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.marcusausias.dwgviewer.data.MeasurementStore
import com.marcusausias.dwgviewer.viewer.MeasureTool
import com.marcusausias.dwgviewer.viewer.PlanState
import com.marcusausias.dwgviewer.viewer.ViewerViewModel
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.io.File
import java.io.FileInputStream

/** Lo medido no se puede perder: ni por ir deprisa ni por cerrar la app. */
@RunWith(AndroidJUnit4::class)
@Config(sdk = [34])
class MeasurementSavingTest {

    private val app = ApplicationProvider.getApplicationContext<Application>()
    private val sample = File(System.getProperty("dwg.samples").orEmpty(), "2018/Dynblocks.dwg")
    private val uri = Uri.parse("content://planos.prueba/Dynblocks.dwg")
    private val folder = File(app.filesDir, "measurements")

    @Before
    fun setUp() {
        assumeTrue(File(System.getProperty("dwg.hostlib").orEmpty()).exists() && sample.exists())
        shadowOf(app.contentResolver).registerInputStreamSupplier(uri) { FileInputStream(sample) }
    }

    private fun waitUntil(what: String, condition: () -> Boolean) {
        val limit = System.currentTimeMillis() + 30_000
        while (!condition()) {
            shadowOf(Looper.getMainLooper()).idle()
            assertTrue("se agotó la espera: $what", System.currentTimeMillis() < limit)
            Thread.sleep(2)
        }
    }

    private fun openPlan(): ViewerViewModel {
        val model = ViewerViewModel(app)
        model.onViewportChanged(1080, 1920)
        model.open(uri)
        waitUntil("abrir") { model.state.value is PlanState.Ready }
        return model
    }

    private fun ViewerViewModel.measure(count: Int) {
        selectTool(MeasureTool.DISTANCE)
        repeat(count) {
            onTap(200f + it, 300f)
            onTap(800f, 1500f - it)
        }
    }

    /**
     * Espera a que se escriba todo lo pendiente. Una lectura va a la misma cola
     * que los guardados, así que vuelve cuando han terminado los anteriores: no
     * depende de lo rápido que sea el disco.
     */
    private fun finishWriting() = runBlocking { MeasurementStore(app).restore("ninguno") }

    private fun savedCount(): Int {
        val file = folder.listFiles()?.singleOrNull { it.name.endsWith(".json") } ?: return 0
        return org.json.JSONArray(file.readText()).length()
    }

    @Test
    fun `lo que se mide nada mas abrir no pisa lo guardado`() {
        val first = openPlan()
        first.measure(3)
        waitUntil("guardar") { savedCount() == 3 }

        // El plano ya se ve: se mide antes de que la app haga nada más.
        val second = openPlan()
        second.measure(1)
        finishWriting()
        shadowOf(Looper.getMainLooper()).idle()
        assertEquals("en pantalla", 4, second.measurements.value.size)
        assertEquals("ids distintos", 4, second.measurements.value.map { it.id }.toSet().size)
        waitUntil("guardar las cuatro") { savedCount() == 4 }
    }

    @Test
    fun `muchas mediciones seguidas acaban todas en disco`() {
        val model = openPlan()
        repeat(20) { round ->
            model.clearMeasurements()
            model.measure(40)
            finishWriting()
            assertEquals("ronda $round", 40, savedCount())
        }
    }

    @Test
    fun `cerrar la app justo despues de medir no pierde la medicion`() {
        repeat(20) { round ->
            folder.deleteRecursively()
            val model = openPlan()
            val store = ViewModelStore().apply { put("m", model) }
            model.measure(5)
            store.clear()
            finishWriting()
            assertEquals("ronda $round", 5, savedCount())
        }
    }

    @Test
    fun `tocar los botones mientras se abre no borra lo guardado`() {
        val first = openPlan()
        first.measure(2)
        waitUntil("guardar") { savedCount() == 2 }

        first.open(uri)
        waitUntil("reabrir") {
            first.undo()
            first.state.value is PlanState.Ready
        }
        finishWriting()
        assertTrue("queda al menos una: ${savedCount()}", savedCount() >= 1)
    }

    @Test
    fun `un archivo dañado se aparta en vez de perderse`() {
        val first = openPlan()
        first.measure(1)
        waitUntil("guardar") { savedCount() == 1 }
        val file = folder.listFiles()!!.single { it.name.endsWith(".json") }
        file.writeText("[{\"id\":1,\"tool\":\"DIST")

        val second = openPlan()
        second.measure(1)
        waitUntil("guardar de nuevo") { savedCount() == 1 }
        val copies = folder.listFiles()!!.filter { it.name.contains("averiado") }
        assertEquals(1, copies.size)
        assertTrue(copies.single().readText().endsWith("DIST"))
        assertTrue("avisa: ${second.notice.value}", second.notice.value!!.contains("mediciones"))
        assertTrue(MeasurementStore(app).load("otro plano").isEmpty())
    }
}
