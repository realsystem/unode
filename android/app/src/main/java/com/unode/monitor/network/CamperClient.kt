package com.unode.monitor.network

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import com.unode.monitor.model.CamperData
import com.unode.monitor.model.CamperLive
import com.unode.monitor.model.CamperResult
import com.unode.monitor.model.CamperStats
import com.unode.monitor.model.Endpoint
import com.unode.monitor.model.Login
import java.io.IOException
import java.net.SocketTimeoutException
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import okhttp3.Call
import okhttp3.Callback
import okhttp3.ConnectionPool
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import org.json.JSONException
import org.json.JSONObject
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

/**
 * The password-protected camper endpoints of the node: `GET /camper.json`, `POST /camper/photo`, `GET /sd/latest.jpg`.
 * Digest login with the node web user and password. Answers are small, except the photo (capped at 3 MB).
 */
class CamperClient(
    private val base: OkHttpClient = UnodeClient.defaultClient(),
) {
    private fun clientFor(login: Login): OkHttpClient = base.newBuilder()
        .readTimeout(10, TimeUnit.SECONDS)
        .callTimeout(20, TimeUnit.SECONDS)
        .authenticator(DigestAuthenticator(login.user, login.password))
        .connectionPool(ConnectionPool(0, 1, TimeUnit.SECONDS))
        .build()

    suspend fun data(endpoint: Endpoint, login: Login): CamperResult<CamperData> =
        call(endpoint, login, "/camper.json") { response ->
            val body = response.peekBody(MAX_JSON_BYTES).string()
            CamperParser.parse(body)?.let { CamperResult.Ok(it) } ?: CamperResult.Failed("Unexpected reply from the node")
        }

    /** Asks the node to take a photo. Ok = accepted (the picture appears a few seconds later). */
    suspend fun takePhoto(endpoint: Endpoint, login: Login): CamperResult<Unit> =
        call(endpoint, login, "/camper/photo", post = true) { CamperResult.Ok(Unit) }

    suspend fun photo(endpoint: Endpoint, login: Login): CamperResult<Bitmap> =
        call(endpoint, login, "/sd/latest.jpg") { response ->
            val bytes = response.body.source().use { src ->
                src.request(MAX_PHOTO_BYTES + 1)
                if (src.buffer.size > MAX_PHOTO_BYTES) return@call CamperResult.Failed("Photo is too large")
                src.readByteArray()
            }
            val bitmap = BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
            if (bitmap != null) CamperResult.Ok(bitmap) else CamperResult.Failed("The photo could not be read")
        }

    private suspend fun <T> call(
        endpoint: Endpoint,
        login: Login,
        path: String,
        post: Boolean = false,
        read: (Response) -> CamperResult<T>,
    ): CamperResult<T> {
        if (!login.isSet) return CamperResult.Failed("Enter the node login first", needsLogin = true)
        val request = try {
            val b = Request.Builder().url(endpoint.baseUrl + path).header("Connection", "close")
            if (post) b.post("x".toRequestBody("text/plain".toMediaType())) else b.get()
            b.build()
        } catch (e: IllegalArgumentException) {
            return CamperResult.Failed("Bad address")
        }
        // Everything runs on the IO dispatcher: reading the body (the photo is ~40 KB) is blocking network I/O, which
        // Android forbids on the main thread.
        return withContext(Dispatchers.IO) {
            try {
                clientFor(login).newCall(request).await().use { response ->
                    when {
                        response.code == 401 -> CamperResult.Failed("Wrong node user or password", needsLogin = true)
                        response.code == 404 -> CamperResult.Failed("Nothing there yet (HTTP 404)")
                        response.code == 409 -> CamperResult.Failed("The node is busy; try again")
                        !response.isSuccessful -> CamperResult.Failed("HTTP ${response.code}")
                        else -> read(response)
                    }
                }
            } catch (e: SocketTimeoutException) {
                CamperResult.Failed("Timeout")
            } catch (e: IOException) {
                CamperResult.Failed(e.message?.take(80) ?: "No connection")
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Never crash the app because of a bad reply or an odd device: show a short message instead.
                CamperResult.Failed("Error: ${e.javaClass.simpleName}")
            }
        }
    }

    private companion object {
        const val MAX_JSON_BYTES = 8192L
        const val MAX_PHOTO_BYTES = 3L * 1024 * 1024
    }
}

/** Reads `/camper.json`. Pure, so it is unit-tested. Returns null for anything that is not that JSON. */
object CamperParser {
    fun parse(body: String): CamperData? {
        val j = try {
            JSONObject(body)
        } catch (e: JSONException) {
            return null
        }
        if (!j.has("photo_busy") && !j.has("temp_c") && !j.has("stats")) return null
        val stats = j.optJSONObject("stats")?.let { s ->
            CamperStats(
                date = s.optString("date", ""),
                time = s.optString("time", ""),
                batteryV = s.num("battery_v"),
                socPct = s.num("soc_pct"),
                generationWh = s.num("generation_wh"),
                consumptionWh = s.num("consumption_wh"),
                chargeAh = s.num("charge_ah"),
                cabinC = s.num("cabin_c"),
                cabinHumidityPct = s.num("cabin_humidity_pct"),
                wifiDbm = s.num("wifi_dbm"),
            )
        }
        val live = j.optJSONObject("live")?.let { l ->
            CamperLive(
                roverLink = l.optBoolean("rover_link", false),
                batteryV = l.num("battery_v"), batteryA = l.num("battery_a"), socPct = l.num("soc_pct"),
                batteryTempC = l.num("battery_temp_c"), controllerTempC = l.num("controller_temp_c"),
                pvV = l.num("pv_v"), pvA = l.num("pv_a"), pvW = l.num("pv_w"),
                loadV = l.num("load_v"), loadA = l.num("load_a"), loadW = l.num("load_w"),
                generationTodayWh = l.num("generation_today_wh"), consumptionTodayWh = l.num("consumption_today_wh"),
                chargeTodayAh = l.num("charge_today_ah"), generationTotalKwh = l.num("generation_total_kwh"),
                chargeState = l.optString("charge_state", "").ifBlank { null },
                loadOutput = l.optString("load_output", "").ifBlank { null },
            )
        }
        return CamperData(
            live = live,
            tempC = j.num("temp_c"),
            humidityPct = j.num("humidity_pct"),
            photo = if (j.isNull("photo")) null else j.optString("photo", "").ifBlank { null },
            photoBusy = j.optBoolean("photo_busy", false),
            stats = stats,
        )
    }

    private fun JSONObject.num(key: String): Double? =
        if (!has(key) || isNull(key)) null else optDouble(key, Double.NaN).takeIf { !it.isNaN() }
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
