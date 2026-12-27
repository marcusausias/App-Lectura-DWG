package com.marcusausias.dwgviewer.data

import android.content.Context
import android.util.Log
import com.marcusausias.dwgviewer.viewer.MeasureTool
import com.marcusausias.dwgviewer.viewer.Measurement
import org.json.JSONArray
import org.json.JSONObject
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.util.concurrent.Executors

/**
 * Guarda las mediciones de cada plano.
 *
 * Van a `filesDir` y no a `cacheDir` a propósito. La caché de escenas procesadas
 * sí puede vivir en `cacheDir` porque se regenera sola, pero una medición es
 * trabajo del usuario: Android vacía `cacheDir` sin avisar cuando queda poco
 * espacio, que es justo la situación de un móvil lleno de fotos a media obra.
 *
 * El formato es JSON con `org.json`, que viene en Android. Para una lista de
 * unas decenas de entradas por plano no compensa arrastrar una base de datos.
 *
 * Todo pasa por un único hilo, en el orden en que se pide: con varios, un
 * guardado antiguo podía terminar después que uno nuevo y dejar en disco la
 * lista vieja. Ese hilo es de la app y no de la pantalla, así que cerrarla no
 * cancela lo que quede por escribir.
 */
class MeasurementStore(context: Context) {

    private val directory = File(context.filesDir, "measurements")

    /** Mediciones de un plano. [damagedCopy] indica que el archivo no se pudo leer. */
    data class Loaded(val measurements: List<Measurement>, val damagedCopy: File? = null)

    /** Lee las mediciones cuando ya se ha escrito todo lo pendiente. */
    suspend fun restore(planKey: String): Loaded =
        withContext(queue.coroutineContext) { read(planKey) }

    /** Guarda en segundo plano y en orden. Llama a [onFailure] si no se puede. */
    fun saveInOrder(planKey: String, measurements: List<Measurement>, onFailure: () -> Unit) {
        queue.launch { if (!save(planKey, measurements)) onFailure() }
    }

    fun load(planKey: String): List<Measurement> = read(planKey).measurements

    private fun read(planKey: String): Loaded {
        val file = fileFor(planKey)
        if (!file.exists()) return Loaded(emptyList())

        return try {
            val array = JSONArray(file.readText())
            Loaded(
                (0 until array.length()).mapNotNull { index ->
                    parse(array.optJSONObject(index))
                },
            )
        } catch (error: Exception) {
            // Un JSON corrupto no puede impedir abrir el plano, pero tampoco se
            // tira: se aparta, porque el siguiente guardado lo machacaría.
            Log.w(TAG, "No se pudieron leer las mediciones de $planKey", error)
            val copy = File(directory, "${safeName(planKey)}.averiado-${System.currentTimeMillis()}")
            Loaded(emptyList(), copy.takeIf { file.renameTo(it) } ?: file)
        }
    }

    /** Devuelve si las mediciones han quedado guardadas. */
    fun save(planKey: String, measurements: List<Measurement>): Boolean {
        return try {
            if (measurements.isEmpty()) {
                val file = fileFor(planKey)
                return file.delete() || !file.exists()
            }
            directory.mkdirs()

            val array = JSONArray()
            measurements.forEach { array.put(serialize(it)) }

            // Se escribe a un temporal y se renombra: si la app muere a mitad,
            // el archivo anterior sigue intacto en vez de quedar a medias.
            val temporary = File(directory, "${safeName(planKey)}.json.tmp")
            temporary.outputStream().use { output ->
                output.write(array.toString().toByteArray())
                // Sin esto, un apagón tras el cambio de nombre puede dejar el
                // archivo nuevo vacío.
                output.fd.sync()
            }
            if (!temporary.renameTo(fileFor(planKey))) throw IOException("no se pudo renombrar")
            true
        } catch (error: Exception) {
            Log.w(TAG, "No se pudieron guardar las mediciones de $planKey", error)
            false
        }
    }

    fun clear(planKey: String) {
        fileFor(planKey).delete()
    }

    private fun serialize(measurement: Measurement): JSONObject {
        val points = JSONArray()
        measurement.points.forEach { (x, y) ->
            points.put(x)
            points.put(y)
        }

        return JSONObject().apply {
            put("id", measurement.id)
            // El nombre del enum, no su posición: reordenar las herramientas no
            // puede convertir una superficie guardada en un recuento.
            put("tool", measurement.tool.name)
            put("points", points)
            put("value", measurement.value)
            put("approximate", measurement.approximate)
            put("count", measurement.count)
            put("symbol", measurement.symbol)
            put("label", measurement.label)
            put("area", measurement.area)
        }
    }

    private fun parse(json: JSONObject?): Measurement? {
        if (json == null) return null

        val tool = MeasureTool.entries.firstOrNull { it.name == json.optString("tool") }
            ?: return null

        val flat = json.optJSONArray("points") ?: JSONArray()
        val points = ArrayList<Pair<Double, Double>>(flat.length() / 2)
        var index = 0
        while (index + 1 < flat.length()) {
            points.add(flat.optDouble(index) to flat.optDouble(index + 1))
            index += 2
        }

        return Measurement(
            id = json.optLong("id"),
            tool = tool,
            points = points,
            value = json.optDouble("value", 0.0),
            approximate = json.optBoolean("approximate", false),
            count = json.optInt("count", 0),
            symbol = json.optString("symbol"),
            label = json.optString("label"),
            area = json.optDouble("area", 0.0),
        )
    }

    private fun fileFor(planKey: String) = File(directory, "${safeName(planKey)}.json")

    private fun safeName(planKey: String) =
        planKey.replace(Regex("[^A-Za-z0-9._-]"), "_").take(120)

    private companion object {
        const val TAG = "MeasurementStore"

        val queue = CoroutineScope(
            SupervisorJob() + Executors.newSingleThreadExecutor().asCoroutineDispatcher(),
        )
    }
}
