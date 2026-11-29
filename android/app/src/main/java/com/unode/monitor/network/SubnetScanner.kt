package com.unode.monitor.network

import com.unode.monitor.model.CheckResult
import com.unode.monitor.model.Endpoint
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.Socket
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.cancelChildren
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.joinAll
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import kotlin.coroutines.coroutineContext

/**
 * Fallback when mDNS does not work (many phones do not browse mDNS on their own hotspot interface): look for the
 * UNODE node on the same /24 networks as the phone itself. For every address it first checks that port 80 accepts a
 * connection (fast), and only then asks `/status`. Only the phone's own private networks are scanned, never anything
 * else, and the caller runs it rarely (while searching, every 30 s).
 */
class SubnetScanner(private val client: UnodeClient) {

    data class LocalSubnet(val prefix: String, val ownLast: Int)

    /** Private IPv4 /24 networks of Wi-Fi, hotspot and USB-tethering interfaces (not mobile data, VPN or loopback). */
    fun localSubnets(): List<LocalSubnet> {
        val interfaces = runCatching { NetworkInterface.getNetworkInterfaces()?.toList() }.getOrNull().orEmpty()
        val result = LinkedHashMap<String, LocalSubnet>()
        for (nic in interfaces) {
            val up = runCatching { nic.isUp && !nic.isLoopback && !nic.isPointToPoint }.getOrDefault(false)
            if (!up || SKIPPED_PREFIXES.any { nic.name.startsWith(it) }) continue
            for (address in nic.interfaceAddresses) {
                val ip = address.address
                if (ip is Inet4Address && ip.isSiteLocalAddress) {
                    val parts = ip.hostAddress?.split('.') ?: continue
                    if (parts.size != 4) continue
                    val prefix = "${parts[0]}.${parts[1]}.${parts[2]}."
                    result.putIfAbsent(prefix, LocalSubnet(prefix, parts[3].toInt()))
                }
            }
        }
        return result.values.toList()
    }

    /** Returns the first host that answers `/status` as online, or null when the scan finds nothing. */
    suspend fun scan(): Endpoint? = coroutineScope {
        val subnets = localSubnets()
        if (subnets.isEmpty()) return@coroutineScope null
        val found = CompletableDeferred<Endpoint?>()
        val limiter = Semaphore(PARALLEL)
        val jobs = subnets.flatMap { subnet ->
            (1..254).filter { it != subnet.ownLast }.map { n ->
                launch {
                    limiter.withPermit {
                        val host = subnet.prefix + n
                        if (portOpen(host)) {
                            val endpoint = Endpoint(host)
                            if (client.check(endpoint) is CheckResult.Online) found.complete(endpoint)
                        }
                    }
                }
            }
        }
        launch {
            jobs.joinAll()
            found.complete(null)
        }
        val result = found.await()
        coroutineContext.cancelChildren()
        result
    }

    private suspend fun portOpen(host: String): Boolean = withContext(Dispatchers.IO) {
        runCatching {
            Socket().use { it.connect(InetSocketAddress(host, Endpoint.DEFAULT_PORT), CONNECT_MS); true }
        }.getOrDefault(false)
    }

    private companion object {
        const val PARALLEL = 24
        const val CONNECT_MS = 350
        val SKIPPED_PREFIXES = listOf("rmnet", "ccmni", "tun", "v4-", "dummy", "lo", "wigig", "p2p")
    }
}
