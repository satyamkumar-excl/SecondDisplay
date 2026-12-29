package dev.display.probe

import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.net.Inet4Address
import java.net.NetworkInterface
import java.net.Socket
import java.util.Collections
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLSocket

// Hotspot interfaces are not necessarily exposed as ConnectivityManager networks.
internal fun lanAddresses(manager: ConnectivityManager): List<UsbEndpoint> {
    val allowed = mutableSetOf<String>()
    val excluded = mutableSetOf<String>()
    for (network in manager.allNetworks) {
        val name = manager.getLinkProperties(network)?.interfaceName ?: continue
        val caps = manager.getNetworkCapabilities(network) ?: continue
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ||
            caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) excluded.add(name)
        else if (caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) allowed.add(name) else excluded.add(name)
    }
    val local = Regex("(wlan|ap|swlan|softap|wifi|eth)[0-9]+")
    return Collections.list(NetworkInterface.getNetworkInterfaces()).flatMap { iface ->
        val name = iface.name
        if (!iface.isUp || iface.isLoopback || iface.isPointToPoint || name in excluded ||
            name.startsWith("rndis") || name.startsWith("usb") ||
            (name !in allowed && !local.matches(name))) return@flatMap emptyList()
        iface.interfaceAddresses.mapNotNull {
            val ip = it.address as? Inet4Address ?: return@mapNotNull null
            val prefix = it.networkPrefixLength.toInt()
            if (prefix in 1..30 && !ip.isAnyLocalAddress && !ip.isLoopbackAddress)
                UsbEndpoint(name, ip, prefix) else null
        }
    }
}

internal fun serveLan(socket: Socket, store: PairingStore, verify: () -> Unit,
                      session: (SessionTransport, () -> Unit) -> String, authenticated: () -> Unit): String {
    val client = store.clientCertificate()
    val context = pairingContext(store.identity(), client)
    val secure = context.socketFactory.createSocket(socket, socket.inetAddress.hostAddress, socket.port, true) as SSLSocket
    return secure.use {
        secure.useClientMode = false
        secure.enabledProtocols = arrayOf("TLSv1.3")
        secure.needClientAuth = true
        val timer = Executors.newSingleThreadScheduledExecutor()
        try {
            timer.schedule({ socket.close() }, 5, TimeUnit.SECONDS)
            secure.startHandshake()
            check(secure.session.peerCertificates.firstOrNull() == client)
            verify()
        } finally {
            timer.shutdownNow()
        }
        authenticated()
        val transport = TcpSessionTransport(secure)
        transport.writeReply(byteArrayOf('A'.code.toByte()))
        // GNOME may wait for permission before the host starts the bounded video hello.
        secure.soTimeout = 125000
        check(secure.inputStream.read() == 'V'.code)
        verify()
        session(transport, verify)
    }
}
