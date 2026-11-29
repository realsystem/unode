package com.unode.monitor.network

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import com.unode.monitor.model.Endpoint
import java.net.Inet4Address
import java.net.InetAddress
import java.util.concurrent.Executor
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.coroutines.resume

/**
 * mDNS / DNS-SD discovery with the platform [NsdManager]: browse `_http._tcp.`, resolve each service one at a time,
 * and emit its IPv4 address and port as an [Endpoint] candidate.
 *
 * Candidates are NOT trusted: the caller probes `/status` on each one, because a phone network can hold printers, TVs
 * and other `_http._tcp.` services. Only one discovery listener can exist at a time: a second collector waits until
 * the first one has fully stopped (the [gate] mutex), so listeners never pile up.
 */
class DeviceDiscovery(context: Context) {
    private val appContext = context.applicationContext
    private val nsd: NsdManager? = appContext.getSystemService(NsdManager::class.java)
    private val wifi: WifiManager? = appContext.getSystemService(WifiManager::class.java)
    private val gate = Mutex()

    /**
     * Cold flow. Collecting starts discovery; cancelling the collector stops it. Fails with [DiscoveryException] when
     * Android refuses to start the browse (the caller retries with a delay).
     */
    fun candidates(): Flow<Endpoint> = callbackFlow {
        val manager = nsd
        if (manager == null) {
            close(DiscoveryException("NSD not available"))
            return@callbackFlow
        }
        gate.lock()
        var multicastLock: WifiManager.MulticastLock? = null
        var listener: NsdManager.DiscoveryListener? = null
        try {
            multicastLock = wifi?.createMulticastLock("unode-mdns")?.apply {
                setReferenceCounted(false)
                runCatching { acquire() }
            }
            val queue = Channel<NsdServiceInfo>(Channel.UNLIMITED)
            val l = object : NsdManager.DiscoveryListener {
                override fun onDiscoveryStarted(serviceType: String) {}
                override fun onServiceFound(info: NsdServiceInfo) {
                    if (info.serviceType.trim('.').startsWith(SERVICE_TYPE_BARE)) queue.trySend(info)
                }
                override fun onServiceLost(info: NsdServiceInfo) {}
                override fun onDiscoveryStopped(serviceType: String) {}
                override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) {
                    close(DiscoveryException("Discovery failed to start (code $errorCode)"))
                }
                override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
            }
            listener = l
            // One service is resolved at a time: older Android versions reject parallel resolves.
            val resolver = launch {
                for (info in queue) {
                    val endpoint = resolve(manager, info)
                    if (endpoint != null) trySend(endpoint)
                }
            }
            manager.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, l)
            awaitClose {
                resolver.cancel()
                queue.close()
            }
        } finally {
            // Runs when the collector is cancelled or the flow fails: always stop the listener and release the lock.
            listener?.let { runCatching { manager.stopServiceDiscovery(it) } }
            runCatching { multicastLock?.takeIf { it.isHeld }?.release() }
            gate.unlock()
        }
    }

    @Suppress("DEPRECATION")
    private suspend fun resolve(manager: NsdManager, info: NsdServiceInfo): Endpoint? =
        withTimeoutOrNull(RESOLVE_TIMEOUT_MS) {
            if (Build.VERSION.SDK_INT >= 34) resolveWithCallback(manager, info) else resolveLegacy(manager, info)
        }

    /** Android 14+: a service-info callback; also gives every address of the host. */
    @androidx.annotation.RequiresApi(34)
    private suspend fun resolveWithCallback(manager: NsdManager, info: NsdServiceInfo): Endpoint? {
        var registered: NsdManager.ServiceInfoCallback? = null
        try {
            return suspendCancellableCoroutine { cont ->
                val callback = object : NsdManager.ServiceInfoCallback {
                    override fun onServiceInfoCallbackRegistrationFailed(errorCode: Int) {
                        if (cont.isActive) cont.resume(null)
                    }
                    override fun onServiceUpdated(serviceInfo: NsdServiceInfo) {
                        val ip = serviceInfo.hostAddresses.firstIpv4()
                        if (ip != null && cont.isActive) cont.resume(Endpoint(ip, serviceInfo.port))
                    }
                    override fun onServiceLost() {
                        if (cont.isActive) cont.resume(null)
                    }
                    override fun onServiceInfoCallbackUnregistered() {}
                }
                registered = callback
                manager.registerServiceInfoCallback(info, Executor { it.run() }, callback)
            }
        } finally {
            // Always unregister (after a result, a timeout or a cancel): leaked callbacks keep mDNS queries running.
            registered?.let { runCatching { manager.unregisterServiceInfoCallback(it) } }
        }
    }

    /** Android 10-13: classic resolve. Retries a few times when another resolve is still running. */
    @Suppress("DEPRECATION")
    private suspend fun resolveLegacy(manager: NsdManager, info: NsdServiceInfo): Endpoint? {
        repeat(3) { attempt ->
            val result = suspendCancellableCoroutine<Any?> { cont ->
                manager.resolveService(info, object : NsdManager.ResolveListener {
                    override fun onResolveFailed(serviceInfo: NsdServiceInfo, errorCode: Int) {
                        if (cont.isActive) cont.resume(errorCode)
                    }
                    override fun onServiceResolved(serviceInfo: NsdServiceInfo) {
                        val ip = serviceInfo.host?.let { listOf(it).firstIpv4() }
                        if (cont.isActive) cont.resume(if (ip != null) Endpoint(ip, serviceInfo.port) else null)
                    }
                })
            }
            when (result) {
                is Endpoint -> return result
                is Int -> if (result == NsdManager.FAILURE_ALREADY_ACTIVE) delay(500L * (attempt + 1)) else return null
                else -> return null
            }
        }
        return null
    }

    private fun List<InetAddress>.firstIpv4(): String? =
        firstOrNull { it is Inet4Address && !it.isLoopbackAddress }?.hostAddress

    companion object {
        const val SERVICE_TYPE = "_http._tcp."
        private const val SERVICE_TYPE_BARE = "_http._tcp"
        private const val RESOLVE_TIMEOUT_MS = 5_000L
    }
}

class DiscoveryException(message: String) : Exception(message)
