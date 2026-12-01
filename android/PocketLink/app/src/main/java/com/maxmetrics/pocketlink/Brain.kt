package com.maxmetrics.pocketlink

import android.content.Context
import java.net.HttpURLConnection
import java.net.URL

/**
 * The app's own calls to the pod's brain (Phase 2b: the Memory screen and
 * reminders), with the token from TokenStore. Only the memory and to-do
 * endpoints, nothing else. Call from a background thread.
 */
object Brain {
    private val BASE = BuildConfig.BRAIN_URL  // minimux.properties
    private val PATHS = Regex("^/(memory(/export|/profile|/forget|/pending(/\\d+)?)?|todos(/upcoming|/due|/\\d+/(done|snooze|taken))?)$")

    class Reply(val status: Int, val body: String) {
        val ok get() = status in 200..299
    }

    fun hasToken(ctx: Context) = TokenStore.load(ctx) != null

    fun call(ctx: Context, method: String, path: String, body: String? = null, type: String = "application/json"): Reply {
        require(PATHS.matches(path.substringBefore('?'))) { "not a memory path" }
        val tok = TokenStore.load(ctx) ?: return Reply(0, """{"error":"no token yet: connect the pod once"}""")
        return try {
            val conn = URL(BASE + path).openConnection() as HttpURLConnection
            conn.connectTimeout = 10_000
            conn.readTimeout = 20_000
            conn.requestMethod = method
            conn.setRequestProperty("x-pod-token", tok)
            if (body != null) {
                val b = body.toByteArray()
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", type)
                conn.setFixedLengthStreamingMode(b.size)
                conn.outputStream.use { it.write(b) }
            }
            val status = conn.responseCode
            val text = (if (status < 400) conn.inputStream else conn.errorStream)?.use { String(it.readBytes()) } ?: ""
            conn.disconnect()
            Reply(status, text)
        } catch (e: Exception) {
            Reply(0, """{"error":"no internet (${e.javaClass.simpleName})"}""")
        }
    }
}