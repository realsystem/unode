package com.unode.monitor.network

import com.unode.monitor.model.CheckResult
import com.unode.monitor.model.DeviceStatus
import com.unode.monitor.model.Endpoint
import java.io.IOException
import java.net.SocketTimeoutException
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.Call
import okhttp3.Callback
import okhttp3.ConnectionPool
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import org.json.JSONException
import org.json.JSONObject
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

/**
 * `GET http://<host>:<port>/status` and decide whether the UNODE node is alive.
 *
 * Connected means: HTTP 2xx and a JSON body whose `"status"` is `"online"`. Anything else (timeout, refused, other
 * status code, HTML, malformed JSON, `"status": "error"`) is a failed check, never a crash.
 */
class UnodeClient(
    private val http: OkHttpClient = defaultClient(),
) {
    suspend fun check(endpoint: Endpoint): CheckResult {
        val request = try {
            Request.Builder().url(endpoint.statusUrl).header("Connection", "close").get().build()
        } catch (e: IllegalArgumentException) {
            return CheckResult.Failed("Bad address")
        }
        val started = System.nanoTime()
        return try {
            http.newCall(request).await().use { response ->
                val elapsed = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - started)
                if (!response.isSuccessful) return CheckResult.Failed("HTTP ${response.code}")
                // The body of a health endpoint is tiny; cap what we read so a wrong server cannot flood memory.
                val body = response.peekBody(MAX_BODY_BYTES).string()
                val status = StatusParser.parse(body)
                    ?: return CheckResult.Failed("Unexpected reply (not an online /status)")
                CheckResult.Online(status, elapsed)
            }
        } catch (e: SocketTimeoutException) {
            CheckResult.Failed("Timeout")
        } catch (e: IOException) {
            CheckResult.Failed(e.message?.take(80) ?: "No connection")
        }
    }

    companion object {
        private const val MAX_BODY_BYTES = 4096L

        fun defaultClient(): OkHttpClient = OkHttpClient.Builder()
            .connectTimeout(2, TimeUnit.SECONDS)
            .readTimeout(2, TimeUnit.SECONDS)
            .writeTimeout(2, TimeUnit.SECONDS)
            .callTimeout(5, TimeUnit.SECONDS)
            .retryOnConnectionFailure(false)
            // No kept-alive sockets: after a UNODE node reboot a reused socket would fail once for nothing.
            .connectionPool(ConnectionPool(0, 1, TimeUnit.SECONDS))
            .build()
    }
}

/** Reads the `/status` JSON. Pure, so it is unit-tested. */
object StatusParser {
    /** Returns the status only when `status` is `online` (any letter case); otherwise null. */
    fun parse(body: String): DeviceStatus? {
        val json = try {
            JSONObject(body)
        } catch (e: JSONException) {
            return null
        }
        val status = json.optString("status", "")
        if (!status.equals("online", ignoreCase = true)) return null
        val device = json.optString("device", "").ifBlank { null }
        val uptime = if (json.has("uptime") && !json.isNull("uptime")) {
            json.optLong("uptime", -1L).takeIf { it >= 0 }
        } else {
            null
        }
        return DeviceStatus(device, uptime)
    }
}

private suspend fun Call.await(): Response = suspendCancellableCoroutine { cont ->
    cont.invokeOnCancellation { cancel() }
    enqueue(object : Callback {
        override fun onFailure(call: Call, e: IOException) {
            if (cont.isActive) cont.resumeWithException(e)
        }

        override fun onResponse(call: Call, response: Response) {
            if (cont.isActive) cont.resume(response) else response.close()
        }
    })
}
