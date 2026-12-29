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

internal class UsbPathException(message: String) : IllegalStateException(message)

internal fun usbEndpoint(): UsbEndpoint {
    val interfaces = Collections.list(NetworkInterface.getNetworkInterfaces()).filter { it.isUp }
    val all = interfaces.flatMap { iface -> iface.interfaceAddresses.mapNotNull {
        val ip = it.address as? Inet4Address ?: return@mapNotNull null
        UsbEndpoint(iface.name, ip, it.networkPrefixLength.toInt())
    } }
    // rndis0 was observed on this SM-P615. Other names need separate tablet evidence.
    val usb = all.singleOrNull { it.name == "rndis0" && it.prefix in 1..30 &&
        !it.ip.isLoopbackAddress && !it.ip.isAnyLocalAddress }
        ?: throw UsbPathException("No unique IPv4 address on rndis0. Enable USB tethering.")
    if (all.any { it.name != usb.name && (it.contains(usb.ip) || usb.contains(it.ip)) }) {
        throw UsbPathException("Overlapping interface subnets. Cannot isolate the USB address.")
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

    fun run(port: Int = 47991, session: ((SessionTransport, () -> Unit) -> String)? = null, report: (String) -> Unit) =
        runSocket(port, { peer, verify ->
            if (session != null) session(TcpSessionTransport(peer), verify)
            else {
                peer.soTimeout = 3000
                val stream = peer.getInputStream()
                for (byte in "PING\n".toByteArray(Charsets.US_ASCII)) {
                    check(stream.read() == byte.toInt()) { "Expected PING followed by newline" }
                }
                verify()
                peer.getOutputStream().write("PONG\n".toByteArray(Charsets.US_ASCII))
                "Received PING from ${peer.inetAddress.hostAddress}; sent PONG. Listener closed."
            }
        }, ping = session == null, report = report)

    fun runSocket(
        port: Int,
        session: (Socket, () -> Unit) -> String,
        ping: Boolean = false,
        onFailure: ((Exception) -> Unit)? = null,
        report: (String) -> Unit
    ) {
        try {
            val endpoint = detect()
            val label = "${endpoint.name}  ${endpoint.ip.hostAddress}"
            server.reuseAddress = true
            server.bind(InetSocketAddress(endpoint.ip, port), 1)
            server.soTimeout = 500
            report("Listening on $label:$port")
            while (!closed) {
                if (detect() != endpoint) throw UsbPathException("USB interface changed")
                val peer = try { server.accept() } catch (_: SocketTimeoutException) { continue }
                peer.use {
                    synchronized(this) { if (closed) return; client = peer }
                    check(peer.localAddress == endpoint.ip && endpoint.contains(peer.inetAddress)) {
                        "Peer outside tether subnet"
                    }
                    if (detect() != endpoint) throw UsbPathException("USB interface changed")
                    val outcome = session(peer) {
                        if (closed || detect() != endpoint) throw UsbPathException("USB session stopped or interface changed")
                    }
                    report(if (ping) "Success on $label:$port\n$outcome" else "$label:$port\n$outcome")
                }
                return
            }
        } catch (e: Exception) {
            if (!closed) {
                if (onFailure != null) onFailure(e)
                else report("Listener closed: ${e.message ?: e.javaClass.simpleName}")
            }
        } finally { stop() }
    }
}
