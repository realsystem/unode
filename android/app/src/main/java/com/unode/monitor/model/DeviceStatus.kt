package com.unode.monitor.model

/** What the big indicator shows. */
enum class ConnectionState { SEARCHING, CONNECTED, DISCONNECTED }

/** Body of `GET /status`, only built when the device reports `"status": "online"`. */
data class DeviceStatus(
    val device: String?,
    /** Seconds since the UNODE node booted, when the firmware reports it. */
    val uptimeSeconds: Long?,
)

/** Result of one health check. */
sealed interface CheckResult {
    data class Online(val status: DeviceStatus, val responseMs: Long) : CheckResult
    data class Failed(val reason: String) : CheckResult
}

/** Manual address settings, kept on the phone. */
data class ManualSettings(
    val enabled: Boolean = false,
    val address: String = "",
)

/** Result of the "Test" button in the manual address card. */
sealed interface ManualTest {
    data object Running : ManualTest
    data class Done(val ok: Boolean, val text: String) : ManualTest
}

/** Everything the screen needs. Kept small and immutable; the ViewModel replaces it as things change. */
data class MonitorUiState(
    val state: ConnectionState = ConnectionState.SEARCHING,
    val endpoint: Endpoint? = null,
    val deviceName: String? = null,
    val responseMs: Long? = null,
    val lastSuccessMillis: Long? = null,
    val uptimeSeconds: Long? = null,
    /** How the current endpoint was found: "mDNS", "subnet scan", "unode-camper-01.local" or "manual address". */
    val foundBy: String? = null,
    /** Short hint for the user (last error, what is being done). */
    val message: String? = null,
    val manual: ManualSettings = ManualSettings(),
    val manualTest: ManualTest? = null,
    /** False only on Android 17+ while the local-network permission is missing. */
    val localNetworkAllowed: Boolean = true,
    /** Temperature, photo and daily stats from the node (needs the node login). */
    val camper: CamperUiState = CamperUiState(),
)
