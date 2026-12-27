package com.marcusausias.dwgviewer.data

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import android.util.Log
import androidx.annotation.RequiresApi
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Guarda las capturas en PDF.
 *
 * Van a Descargas/Planos DWG sin preguntar nada, como una captura de pantalla:
 * un selector de carpeta en cada una costaría más que hacerla. Android 10 o
 * posterior lo permite sin pedir permisos; en versiones anteriores la interfaz
 * pide dónde guardar y se usa [write].
 */
class CaptureStore(private val context: Context) {

    /** Guarda en Descargas y devuelve la dirección del archivo, o null si falla. */
    @RequiresApi(Build.VERSION_CODES.Q)
    fun saveToDownloads(name: String, pdf: ByteArray): Uri? {
        val resolver = context.contentResolver
        val collection = MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
        var target: Uri? = null
        return try {
            val values = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, name)
                put(MediaStore.MediaColumns.MIME_TYPE, MIME_TYPE)
                put(
                    MediaStore.MediaColumns.RELATIVE_PATH,
                    "${Environment.DIRECTORY_DOWNLOADS}/$FOLDER",
                )
                // Hasta que no está completo, las demás apps no lo ven.
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
            target = resolver.insert(collection, values) ?: return null
            check(write(target, pdf)) { "no se pudo escribir" }
            val done = ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }
            resolver.update(target, done, null, null)
            target
        } catch (error: Exception) {
            Log.w(TAG, "No se pudo guardar la captura", error)
            // Sin esto quedaría un archivo vacío a medio crear.
            target?.let { runCatching { resolver.delete(it, null, null) } }
            null
        }
    }

    /** Escribe en un documento que ya existe, sustituyendo lo que tuviera. */
    fun write(target: Uri, pdf: ByteArray): Boolean = try {
        context.contentResolver.openOutputStream(target, "wt")?.use { it.write(pdf) } != null
    } catch (error: Exception) {
        Log.w(TAG, "No se pudo escribir la captura", error)
        false
    }

    companion object {
        const val MIME_TYPE = "application/pdf"
        const val FOLDER = "Planos DWG"
        private const val TAG = "CaptureStore"

        /** Desde esta versión se guarda en Descargas sin preguntar. */
        val savesDirectly: Boolean get() = Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q

        /** Nombre del plano y momento de la captura: así quedan en orden. */
        fun fileNameFor(planName: String, moment: Date = Date()): String {
            val base = planName.substringBeforeLast('.').ifBlank { "plano" }
                .replace(Regex("[^\\p{L}\\p{N} ._-]"), "_")
                .take(80)
            val stamp = SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.ROOT).format(moment)
            return "$base $stamp.pdf"
        }
    }
}
