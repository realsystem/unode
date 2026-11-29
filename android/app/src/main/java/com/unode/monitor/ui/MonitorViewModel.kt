package com.unode.monitor.ui

import android.app.Application
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.unode.monitor.data.SettingsRepository
import com.unode.monitor.model.CamperData
import com.unode.monitor.model.CamperResult
import com.unode.monitor.model.CheckResult
import com.unode.monitor.model.Login
import com.unode.monitor.network.CamperClient
import com.unode.monitor.model.ConnectionState
import com.unode.monitor.model.Endpoint
import com.unode.monitor.model.ManualTest
import com.unode.monitor.model.MonitorUiState
import com.unode.monitor.network.DeviceDiscovery
import com.unode.monitor.network.UnodeClient
import com.unode.monitor.network.SubnetScanner
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Deferred
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.retryWhen
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withTimeoutOrNull

/**
 * Owns the monitoring loop. There is exactly one loop at a time (started when the screen is visible, stopped when it
 * is not), so there is never more than one health request in flight and nothing runs in the background.
 *
 * Flow: find the UNODE node (previous address, mDNS, `unode-camper-01.local`, subnet scan) -> check `/status` every 5 s ->
 * after 2 failed checks show DISCONNECTED and look for it again (it may have a new IP) while still checking the old
 * address, so it reconnects by itself when the UNODE node comes back, on the same or on a new address.
 */
class MonitorViewModel(app: Application) : AndroidViewModel(app) {

    private val repo = SettingsRepository(app)
    private val client = UnodeClient()
    private val discovery = DeviceDiscovery(app)
    private val scanner = SubnetScanner(client)
    private val camperClient = CamperClient()
    private val connectivity = app.getSystemService(ConnectivityManager::class.java)

    private val _ui = MutableStateFlow(MonitorUiState())
    val ui: StateFlow<MonitorUiState> = _ui.asStateFlow()

    private var login = Login()
    private var camperJob: Job? = null

    init {
        viewModelScope.launch {
            repo.login.distinctUntilChanged().collect { l ->
                login = l
                _ui.update { it.copy(camper = it.camper.copy(hasLogin = l.isSet, message = null)) }
                _ui.value.endpoint?.let { e -> if (_ui.value.state == ConnectionState.CONNECTED) refreshCamper(e) }
            }
        }
    }

    private var running = false
    private var monitorJob: Job? = null
    private var networkCallback: ConnectivityManager.NetworkCallback? = null

    /** Wakes the loop early (Wi-Fi changed) instead of waiting for the next 5 s tick. */
    private val wake = Channel<Unit>(Channel.CONFLATED)

    /** Last address that answered, re-checked first when the screen comes back. */
    private var lastEndpoint: Endpoint? = null
    private var lastSource: String = "previous address"

    private data class Found(val endpoint: Endpoint, val source: String)

    // --- lifecycle ---------------------------------------------------------------------------------------------

    /** Screen visible: start monitoring. Safe to call twice. */
    fun start() {
        if (running) return
        running = true
        registerNetworkCallback()
        val previous = monitorJob
        monitorJob = viewModelScope.launch {
            previous?.cancelAndJoin()
            _ui.update { it.copy(state = ConnectionState.SEARCHING, message = null) }
            repo.manual.distinctUntilChanged().collectLatest { manual ->
                _ui.update { it.copy(manual = manual) }
                if (manual.enabled) runManual(manual.address) else runAuto()
            }
        }
    }

    /** Screen hidden: stop discovery and health checks. */
    fun stop() {
        running = false
        monitorJob?.cancel()
        camperJob?.cancel()
        unregisterNetworkCallback()
    }

    /** "Refresh / Rediscover": forget the address and search again. */
    fun rediscover() {
        stop()
        lastEndpoint = null
        _ui.update { it.copy(state = ConnectionState.SEARCHING, endpoint = null, responseMs = null, uptimeSeconds = null, message = null) }
        start()
    }

    override fun onCleared() {
        stop()
    }

    /** Android 17+: tells the model whether the local-network permission is granted. */
    fun setLocalNetworkAllowed(allowed: Boolean) {
        val was = _ui.value.localNetworkAllowed
        _ui.update { it.copy(localNetworkAllowed = allowed) }
        if (allowed && !was && running) rediscover()
    }

    // --- manual address ----------------------------------------------------------------------------------------

    fun saveManual(enabled: Boolean, address: String) {
        viewModelScope.launch { repo.saveManual(enabled, address) }
    }

    fun testManual(address: String) {
        if (_ui.value.manualTest == ManualTest.Running) return
        val endpoint = Endpoint.parse(address)
        if (endpoint == null) {
            _ui.update { it.copy(manualTest = ManualTest.Done(false, "Not a valid IP address or host name")) }
            return
        }
        _ui.update { it.copy(manualTest = ManualTest.Running) }
        viewModelScope.launch {
            val text = when (val r = client.check(endpoint)) {
                is CheckResult.Online -> ManualTest.Done(true, "Online (${r.responseMs} ms)")
                is CheckResult.Failed -> ManualTest.Done(false, r.reason)
            }
            _ui.update { it.copy(manualTest = text) }
        }
    }

    fun clearManualTest() {
        _ui.update { it.copy(manualTest = null) }
    }

    // --- camper: temperature, photo, daily stats (need the node login) ----------------------------------------

    fun saveLogin(user: String, password: String) {
        viewModelScope.launch {
            runCatching { repo.saveLogin(user, password) }.onFailure {
                _ui.update { s -> s.copy(camper = s.camper.copy(message = "Could not save the login")) }
            }
        }
    }

    /** Reads `/camper.json` (and the photo when a new one exists) unless a read or a photo request is already running. */
    private fun refreshCamper(endpoint: Endpoint) {
        if (!login.isSet || camperJob?.isActive == true) return
        camperJob = viewModelScope.launch { loadCamper(endpoint) }
    }

    private suspend fun loadCamper(endpoint: Endpoint): CamperResult<CamperData> {
        val result = camperClient.data(endpoint, login)
        when (result) {
            is CamperResult.Ok -> {
                val d = result.value
                _ui.update { it.copy(camper = it.camper.copy(data = d, message = null)) }
                if (d.photo != null && d.photo != _ui.value.camper.photoName && !d.photoBusy) loadPhoto(endpoint, d.photo)
            }
            is CamperResult.Failed -> _ui.update { it.copy(camper = it.camper.copy(message = result.reason)) }
        }
        return result
    }

    private suspend fun loadPhoto(endpoint: Endpoint, name: String) {
        when (val p = camperClient.photo(endpoint, login)) {
            is CamperResult.Ok -> _ui.update { it.copy(camper = it.camper.copy(photo = p.value, photoName = name, message = null)) }
            is CamperResult.Failed -> _ui.update { it.copy(camper = it.camper.copy(message = "Photo: ${p.reason}")) }
        }
    }

    /** "Take photo": the node saves a picture on its SD card; the new one is fetched and shown when it is ready. */
    fun takePhoto() {
        val endpoint = _ui.value.endpoint ?: return
        if (!login.isSet || _ui.value.camper.takingPhoto) return
        camperJob?.cancel()
        _ui.update { it.copy(camper = it.camper.copy(takingPhoto = true, message = null)) }
        camperJob = viewModelScope.launch {
            try {
                val before = _ui.value.camper.photoName
                when (val r = camperClient.takePhoto(endpoint, login)) {
                    is CamperResult.Failed -> {
                        _ui.update { it.copy(camper = it.camper.copy(message = r.reason)) }
                        return@launch
                    }
                    is CamperResult.Ok -> {}
                }
                repeat(PHOTO_POLLS) {
                    delay(PHOTO_POLL_MS)
                    val d = (camperClient.data(endpoint, login) as? CamperResult.Ok)?.value ?: return@repeat
                    _ui.update { it.copy(camper = it.camper.copy(data = d)) }
                    if (!d.photoBusy && d.photo != null && d.photo != before) {
                        loadPhoto(endpoint, d.photo)
                        return@launch
                    }
                }
                _ui.update { it.copy(camper = it.camper.copy(message = "The photo is taking too long")) }
            } finally {
                _ui.update { it.copy(camper = it.camper.copy(takingPhoto = false)) }
            }
        }
    }

    // --- loops -------------------------------------------------------------------------------------------------

    private suspend fun runManual(address: String) {
        val endpoint = Endpoint.parse(address)
        if (endpoint == null) {
            _ui.update {
                it.copy(state = ConnectionState.DISCONNECTED, endpoint = null, responseMs = null,
                    message = "The manual address is not valid")
            }
            awaitCancellation()
        }
        _ui.update {
            it.copy(state = ConnectionState.SEARCHING, endpoint = endpoint, foundBy = SOURCE_MANUAL,
                message = "Connecting to the manual address")
        }
        healthLoop(endpoint, SOURCE_MANUAL, rediscover = false)
    }

    private suspend fun runAuto() {
        _ui.update { it.copy(state = ConnectionState.SEARCHING, message = "Searching for the UNODE node") }
        val first = lastEndpoint?.let { probe(it, lastSource) } ?: findEndpoint()
        healthLoop(first.endpoint, first.source, rediscover = true)
    }

    /** Checks `/status` every 5 s; see the class comment for the loss and recovery rules. */
    private suspend fun healthLoop(initial: Endpoint, source: String, rediscover: Boolean) = coroutineScope {
        var endpoint = initial
        var foundBy = source
        var failures = 0
        var finder: Deferred<Found>? = null
        var finderCooldownUntil = 0L
        remember(endpoint, foundBy)

        while (isActive) {
            val tickStart = SystemClock.elapsedRealtime()

            when (val result = client.check(endpoint)) {
                is CheckResult.Online -> {
                    failures = 0
                    finder?.cancel()
                    finder = null
                    val now = System.currentTimeMillis()
                    _ui.update {
                        it.copy(
                            state = ConnectionState.CONNECTED,
                            endpoint = endpoint,
                            deviceName = result.status.device ?: it.deviceName,
                            responseMs = result.responseMs,
                            lastSuccessMillis = now,
                            uptimeSeconds = result.status.uptimeSeconds,
                            foundBy = foundBy,
                            message = null,
                        )
                    }
                    refreshCamper(endpoint)
                }
                is CheckResult.Failed -> {
                    failures++
                    val lost = failures >= LOSS_AFTER_FAILURES
                    _ui.update {
                        it.copy(
                            state = if (lost) ConnectionState.DISCONNECTED else it.state,
                            responseMs = null,
                            uptimeSeconds = if (lost) null else it.uptimeSeconds,
                            message = if (lost && rediscover) "${result.reason} - looking for the device again" else result.reason,
                        )
                    }
                }
            }

            // Lost: search again in parallel (new IP?) but keep checking the old address too.
            if (rediscover && failures >= LOSS_AFTER_FAILURES && finder == null &&
                SystemClock.elapsedRealtime() >= finderCooldownUntil
            ) {
                finder = async { findEndpoint() }
            }
            val done = finder
            if (done != null && done.isCompleted && !done.isCancelled) {
                val found = done.await()
                finder = null
                finderCooldownUntil = SystemClock.elapsedRealtime() + REDISCOVER_COOLDOWN_MS
                if (found.endpoint != endpoint) {
                    endpoint = found.endpoint
                    foundBy = found.source
                    failures = 0
                    remember(endpoint, foundBy)
                    _ui.update { it.copy(endpoint = endpoint, foundBy = foundBy, state = ConnectionState.SEARCHING, message = "Found at a new address") }
                    continue // check the new address right away
                }
            }

            val wait = CHECK_INTERVAL_MS - (SystemClock.elapsedRealtime() - tickStart)
            if (wait > 0) withTimeoutOrNull(wait) { wake.receive() }
        }
    }

    private fun remember(endpoint: Endpoint, source: String) {
        lastEndpoint = endpoint
        lastSource = source
        _ui.update { it.copy(endpoint = endpoint, foundBy = source) }
    }

    // --- discovery ---------------------------------------------------------------------------------------------

    private suspend fun probe(endpoint: Endpoint, source: String): Found? =
        if (client.check(endpoint) is CheckResult.Online) Found(endpoint, source) else null

    /**
     * Runs the discovery methods side by side and returns the first address that answers `/status` as online:
     *  1. mDNS (`_http._tcp.`) through NsdManager, restarted with a growing delay if Android reports a failure;
     *  2. the well-known name `unode-camper-01.local` (only works where the system resolver supports mDNS names);
     *  3. a scan of the phone's own private /24 networks (starts after 5 s, repeats every 30 s) for hotspots where
     *     mDNS does not work.
     * Cancelling it stops every listener.
     */
    private suspend fun findEndpoint(): Found = coroutineScope {
        val result = CompletableDeferred<Found>()
        val recentlyProbed = ConcurrentHashMap<String, Long>()
        val probeLimit = Semaphore(4)

        val nsdJob = launch {
            discovery.candidates()
                .retryWhen { cause, attempt ->
                    _ui.update { it.copy(message = "mDNS unavailable (${cause.message}); scanning the network instead") }
                    delay(minOf(30_000L, 2_000L * (attempt + 1)))
                    true
                }
                .collect { candidate ->
                    val key = "${candidate.host}:${candidate.port}"
                    val now = SystemClock.elapsedRealtime()
                    val last = recentlyProbed[key]
                    if (last == null || now - last > 20_000L) {
                        recentlyProbed[key] = now
                        launch { probeLimit.withPermit { probe(candidate, SOURCE_MDNS)?.let { result.complete(it) } } }
                    }
                }
        }
        val nameJob = launch {
            while (isActive) {
                probe(Endpoint(WELL_KNOWN_HOST), WELL_KNOWN_HOST)?.let { result.complete(it) }
                delay(15_000L)
            }
        }
        val scanJob = launch {
            delay(5_000L)
            while (isActive) {
                scanner.scan()?.let { result.complete(Found(it, SOURCE_SCAN)) }
                delay(30_000L)
            }
        }
        try {
            result.await()
        } finally {
            nsdJob.cancel()
            nameJob.cancel()
            scanJob.cancel()
        }
    }

    // --- Wi-Fi changes -----------------------------------------------------------------------------------------

    private fun registerNetworkCallback() {
        if (networkCallback != null || connectivity == null) return
        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) { wake.trySend(Unit) }
            override fun onLost(network: Network) { wake.trySend(Unit) }
        }
        networkCallback = callback
        runCatching {
            connectivity.registerNetworkCallback(
                NetworkRequest.Builder().addTransportType(NetworkCapabilities.TRANSPORT_WIFI).build(),
                callback,
            )
        }
    }

    private fun unregisterNetworkCallback() {
        val callback = networkCallback ?: return
        networkCallback = null
        runCatching { connectivity?.unregisterNetworkCallback(callback) }
    }

    private companion object {
        const val PHOTO_POLLS = 20
        const val PHOTO_POLL_MS = 1_500L
        const val CHECK_INTERVAL_MS = 5_000L
        const val LOSS_AFTER_FAILURES = 2
        const val REDISCOVER_COOLDOWN_MS = 15_000L
        const val WELL_KNOWN_HOST = "unode-camper-01.local"
        const val SOURCE_MDNS = "mDNS"
        const val SOURCE_SCAN = "network scan"
        const val SOURCE_MANUAL = "manual address"
    }
}
