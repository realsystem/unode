package com.unode.monitor.model

import android.graphics.Bitmap

/** The node web login (the ESPHome web_server user and password), needed for the photo and the stats. */
data class Login(val user: String = "", val password: String = "") {
    val isSet: Boolean get() = user.isNotBlank() && password.isNotEmpty()
}

/** Last row of `stats.csv` on the node's SD card (`/camper.json` -> `stats`). A missing number is null. */
data class CamperStats(
    val date: String,
    val time: String,
    val batteryV: Double?,
    val socPct: Double?,
    val generationWh: Double?,
    val consumptionWh: Double?,
    val chargeAh: Double?,
    val cabinC: Double?,
    val cabinHumidityPct: Double?,
    val wifiDbm: Double?,
)

/** Live values of the solar controller (`/camper.json` -> `live`). A value the node does not know is null. */
data class CamperLive(
    val roverLink: Boolean,
    val batteryV: Double?, val batteryA: Double?, val socPct: Double?,
    val batteryTempC: Double?, val controllerTempC: Double?,
    val pvV: Double?, val pvA: Double?, val pvW: Double?,
    val loadV: Double?, val loadA: Double?, val loadW: Double?,
    val generationTodayWh: Double?, val consumptionTodayWh: Double?, val chargeTodayAh: Double?,
    val generationTotalKwh: Double?,
    val chargeState: String?, val loadOutput: String?,
)

/** Body of `GET /camper.json`. */
data class CamperData(
    val tempC: Double?,
    val humidityPct: Double?,
    /** File name of the newest photo on the SD card, null if none. */
    val photo: String?,
    val photoBusy: Boolean,
    val stats: CamperStats?,
    val live: CamperLive? = null,
)

/** One call to the camper endpoints: either data or a short reason for the user. */
sealed interface CamperResult<out T> {
    data class Ok<T>(val value: T) : CamperResult<T>
    data class Failed(val reason: String, val needsLogin: Boolean = false) : CamperResult<Nothing>
}

/** What the camper card shows. */
data class CamperUiState(
    val hasLogin: Boolean = false,
    val data: CamperData? = null,
    val photo: Bitmap? = null,
    val photoName: String? = null,
    /** True from the tap on "Take photo" until the new picture is shown. */
    val takingPhoto: Boolean = false,
    /** Last problem ("Wrong user or password", ...), null when all is well. */
    val message: String? = null,
)
