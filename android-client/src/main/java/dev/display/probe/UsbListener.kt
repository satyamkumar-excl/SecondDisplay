package dev.display.probe

import java.net.*
import java.util.Collections

internal data class UsbEndpoint(val name: String, val ip: Inet4Address, val prefix: Int) {
    fun contains(other: InetAddress): Boolean {
        if (other !is Inet4Address) return false
        val a = ip.address
        val b = other.address
        for (bit in 0 until prefix) {
            val mask = 128 shr (bit % 8)
            if ((a[bit / 8].toInt() xor b[bit / 8].toInt()) and mask != 0) return false
        }
        return true
    }
}

internal fun usbEndpoint(): UsbEndpoint {
    val interfaces = Collections.list(NetworkInterface.getNetworkInterfaces()).filter { it.isUp }
    val all = interfaces.flatMap { iface -> iface.interfaceAddresses.mapNotNull {
        val ip = it.address as? Inet4Address ?: return@mapNotNull null
        UsbEndpoint(iface.name, ip, it.networkPrefixLength.toInt())
    } }
    // rndis0 was observed on this SM-P615. Other names need separate tablet evidence.
    val usb = all.singleOrNull { it.name == "rndis0" && it.prefix in 1..30 &&
        !it.ip.isLoopbackAddress && !it.ip.isAnyLocalAddress }
        ?: error("No unique IPv4 address on rndis0. Enable USB tethering.")
    check(all.none { it.name != usb.name && (it.contains(usb.ip) || usb.contains(it.ip)) }) {
        "Overlapping interface subnets. Cannot isolate the USB address."
    }
    return usb
}

internal class UsbListener(private val detect: () -> UsbEndpoint = ::usbEndpoint) {
    private val server = ServerSocket()
    @Volatile private var closed = false
    private var client: Socket? = null

    @Synchronized fun stop() {
        closed = true
        try { client?.close() } finally { server.close() }
    }

    fun run(port: Int = 47991, session: ((Socket, () -> Unit) -> String)? = null, report: (String) -> Unit) {
        try {
            val endpoint = detect()
            val label = "${endpoint.name}  ${endpoint.ip.hostAddress}"
            server.reuseAddress = true
            server.bind(InetSocketAddress(endpoint.ip, port), 1)
            server.soTimeout = 500
            report("Listening on $label:$port")
            while (!closed) {
                check(detect() == endpoint) { "USB interface changed" }
                val peer = try { server.accept() } catch (_: SocketTimeoutException) { continue }
                peer.use {
                    synchronized(this) { if (closed) return; client = peer }
                    check(peer.localAddress == endpoint.ip && endpoint.contains(peer.inetAddress)) {
                        "Peer outside tether subnet"
                    }
                    check(detect() == endpoint) { "USB interface changed" }
                    if (session != null) {
                        val outcome = session(peer) {
                            check(!closed && detect() == endpoint) { "USB session stopped or interface changed" }
                        }
                        report("$label:$port\n$outcome")
                        return
                    }
                    peer.soTimeout = 3000
                    val stream = peer.getInputStream()
                    for (byte in "PING\n".toByteArray(Charsets.US_ASCII)) {
                        check(stream.read() == byte.toInt()) { "Expected PING followed by newline" }
                    }
                    check(detect() == endpoint) { "USB interface changed" }
                    peer.getOutputStream().write("PONG\n".toByteArray(Charsets.US_ASCII))
                    report("Success on $label:$port\nReceived PING from ${peer.inetAddress.hostAddress}; sent PONG. Listener closed.")
                }
                return
            }
        } catch (e: Exception) {
            if (!closed) report("Listener closed: ${e.message ?: e.javaClass.simpleName}")
        } finally { stop() }
    }
}
