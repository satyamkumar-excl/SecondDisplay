package dev.display.probe

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress

/** A public label and lookup key. Only the pinned TLS handshake authorizes sharing. */
internal fun announcementBytes(certificate: ByteArray, name: String): ByteArray {
    val key = pairingFingerprint(certificate).replace(":", "").lowercase()
    return "SDD1 $key $name".toByteArray()
}

internal fun broadcastAddress(endpoint: UsbEndpoint): InetAddress {
    require(endpoint.prefix in 1..30)
    val bytes = endpoint.ip.address
    for (bit in endpoint.prefix until 32) {
        val i = bit / 8
        bytes[i] = (bytes[i].toInt() or (128 shr (bit % 8))).toByte()
    }
    return InetAddress.getByAddress(bytes)
}

internal fun announce(endpoint: UsbEndpoint, data: ByteArray) {
    DatagramSocket(null).use { socket ->
        socket.broadcast = true
        socket.bind(InetSocketAddress(endpoint.ip, 0))
        socket.send(DatagramPacket(data, data.size, broadcastAddress(endpoint), 47995))
    }
}
