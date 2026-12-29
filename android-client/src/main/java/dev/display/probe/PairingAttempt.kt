package dev.display.probe

import android.net.ConnectivityManager
import android.util.Log
import java.net.*
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import javax.net.ssl.SSLException

/** Only one connection across all local addresses can reach the certificate exchange. */
internal class PairingAttempt(private val store: PairingStore,
                              private val networks: ConnectivityManager, private val name: String) {
    private val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(PAIRING_SECONDS)
    private val approved = AtomicBoolean(false)
    private val servers = mutableMapOf<ServerSocket, UsbEndpoint>()
    @Volatile private var stopped = false
    private var client: Socket? = null
    private var saved = false

    fun approve() { approved.set(true) }

    @Synchronized fun stop() {
        stopped = true
        servers.keys.forEach { runCatching { it.close() } }
        runCatching { client?.close() }
    }

    @Synchronized private fun save(der: ByteArray) {
        check(!stopped && System.nanoTime() < deadline)
        store.save(der)
        saved = true
    }

    private fun endpoints() = runCatching { lanAddresses(networks) }.getOrDefault(emptyList()) +
        listOfNotNull(runCatching { usbEndpoint() }.getOrNull())

    @Synchronized private fun bind(endpoint: UsbEndpoint) {
        if (stopped) return
        val server = ServerSocket()
        try {
            server.reuseAddress = true
            server.bind(InetSocketAddress(endpoint.ip, PAIRING_PORT), 1)
            server.soTimeout = 120
            servers[server] = endpoint
        } catch (e: Exception) {
            server.close()
            Log.w("SecondDisplayPairing", "Cannot listen on ${endpoint.name}", e)
        }
    }

    @Synchronized private fun claim(peer: Socket) {
        check(!stopped && client == null)
        client = peer
        servers.keys.forEach { it.close() }
    }

    fun run(show: (String, String) -> Unit, report: (String) -> Unit) {
        val timer = Executors.newSingleThreadScheduledExecutor()
        val timeout = timer.schedule({ stop() }, maxOf(0, deadline - System.nanoTime()), TimeUnit.NANOSECONDS)
        try {
            val identity = store.identity()
            endpoints().forEach(::bind)
            if (servers.isEmpty()) throw BindException()
            val packet = "SDPAIR1 $name".toByteArray()
            var next = 0L
            while (!stopped && System.nanoTime() < deadline) {
                val current = endpoints()
                val advertise = System.nanoTime() >= next
                if (advertise) next = System.nanoTime() + 1_000_000_000L
                for ((server, endpoint) in servers) {
                    if (endpoint !in current) throw SocketException("Network changed")
                    if (advertise && endpoint.name != "rndis0") {
                        runCatching { announce(endpoint, packet) }
                    }
                    val peer = try { server.accept() } catch (_: SocketTimeoutException) { continue }
                    peer.use {
                        claim(peer)
                        val verify = {
                            if (stopped || peer.localAddress != endpoint.ip ||
                                !endpoint.contains(peer.inetAddress) || endpoint !in endpoints())
                                throw SocketException("Network changed")
                        }
                        verify()
                        pairUsb(peer, identity, deadline, verify, approved::get, show, ::save)
                    }
                    return
                }
            }
        } catch (error: Exception) {
            if (!stopped) Log.w("SecondDisplayPairing", "Pairing ended", error)
            if (!saved && System.nanoTime() < deadline) {
                report(when (error) {
                    is BindException -> "Join Wi-Fi or turn on USB tethering, then try again."
                    is SSLException -> "Could not verify the computer. Check both codes and try again."
                    else -> "The connection ended. Check the other device and try again."
                })
                return
            }
        } finally {
            timeout.cancel(false)
            timer.shutdownNow()
            stop()
            if (saved) report("Computer paired.")
            else if (System.nanoTime() >= deadline) report("Pairing timed out. Start again on both devices.")
        }
    }
}
