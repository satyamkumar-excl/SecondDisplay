package dev.display.probe

import android.net.ConnectivityManager
import android.util.Log
import android.view.Surface
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicReference

/** One foreground availability period. Only the winning listener can open a decoder. */
internal class Receiver(
    private val networks: ConnectivityManager,
    private val store: PairingStore,
    private val model: String,
    private val surface: Surface,
    private val decoder: (Surface, () -> Boolean) -> Pair<String, SurfaceDecoder>,
    private val state: (Receiver, State) -> Unit
) {
    enum class State { READY, CABLE_ONLY, CONNECTING, SHOWING, ENDED, LOST, REJECTED }

    private val listeners = ConcurrentHashMap<UsbEndpoint, UsbListener>()
    private val owner = AtomicReference<UsbListener?>()
    private val ready = ConcurrentHashMap.newKeySet<UsbEndpoint>()
    @Volatile private var closed = false
    private val manager = Thread(::monitor, "display-availability")

    fun start() = manager.start()

    fun stop() {
        closed = true
        manager.interrupt()
        listeners.values.forEach { it.stop() }
    }

    private fun monitor() {
        val paired = store.paired()
        var announcement: ByteArray? = null
        var previous: State? = null
        while (!closed && owner.get() == null) {
            val local = if (paired) runCatching { lanAddresses(networks) }.getOrDefault(emptyList()) else emptyList()
            val cable = runCatching { usbEndpoint() }.getOrNull()
            for (endpoint in local + listOfNotNull(cable)) {
                if (closed || owner.get() != null) return
                if (!listeners.containsKey(endpoint)) listen(endpoint, endpoint == cable)
            }
            val available = local.filter { it in ready }
            val next = if (paired && local.isEmpty()) State.CABLE_ONLY else State.READY
            if (next != previous && owner.get() == null) state(this, next)
            previous = next
            for (endpoint in available) {
                if (closed || owner.get() != null) return
                try {
                    if (announcement == null) {
                        announcement = announcementBytes(store.identity().certificate.encoded, model)
                    }
                    announce(endpoint, announcement)
                } catch (e: Exception) {
                    Log.d("SecondDisplay", "Discovery unavailable on ${endpoint.name}", e)
                }
            }
            try { Thread.sleep(1800) } catch (_: InterruptedException) { return }
        }
    }

    private fun listen(endpoint: UsbEndpoint, cable: Boolean) {
        val listener = UsbListener {
            if (cable) usbEndpoint()
            else lanAddresses(networks).firstOrNull { it == endpoint } ?: throw UsbPathException("Network lost")
        }
        listeners[endpoint] = listener
        if (closed || owner.get() != null) {
            listener.stop()
            return
        }
        fun claim() {
            check(!closed && owner.compareAndSet(null, listener))
            listeners.values.filter { it !== listener }.forEach { it.stop() }
            state(this, State.CONNECTING)
        }
        Thread({
            try {
                val session: (SessionTransport, () -> Unit) -> String = { transport, verify ->
                    handshake(transport, verify, { sink: SurfaceDecoder ->
                        state(this, State.SHOWING)
                        receiveVideo(transport, verify, sink)
                    }) { decoder(surface) { closed } }
                }
                listener.runSocket(if (cable) 47990 else 47994, { socket, verify ->
                    if (cable) {
                        claim()
                        session(TcpSessionTransport(socket), verify)
                    } else serveLan(socket, store, verify, session, ::claim)
                }, onFailure = { error ->
                    if (!closed) {
                        Log.w("SecondDisplay", "Connection ended", error)
                        if (owner.get() === listener) state(this, State.LOST)
                        else if (owner.get() == null && error is javax.net.ssl.SSLException)
                            state(this, State.REJECTED)
                    }
                }, report = { message ->
                    if (message.startsWith("Listening")) ready.add(endpoint)
                    else if (owner.get() === listener) state(this, State.ENDED)
                })
            } finally {
                ready.remove(endpoint)
                listeners.remove(endpoint, listener)
            }
        }, "display-${endpoint.name}").start()
    }
}
