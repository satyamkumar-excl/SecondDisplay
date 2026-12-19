package dev.display.probe

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.net.*
import android.os.*
import android.view.*
import android.widget.*
import java.time.Instant

class Probe : Activity() {
    private val cm by lazy { requireNotNull(getSystemService(ConnectivityManager::class.java)) }
    private var callback: ConnectivityManager.NetworkCallback? = null
    private val networks = linkedMapOf<Network, String>()
    private val links = mutableMapOf<Network, String>()
    private val events = mutableListOf<String>()
    private var status = "Stopped"
    private var iface = ""
    private val codecText by lazy { codecs() }
    private lateinit var report: TextView
    private lateinit var scenario: Spinner
    private var preview: SurfaceView? = null
    private var started = false

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        events.addAll(state?.getStringArrayList("events").orEmpty())
        dashboard()
        scenario.setSelection(state?.getInt("scenario") ?: 0)
    }

    override fun onSaveInstanceState(out: Bundle) {
        super.onSaveInstanceState(out)
        out.putStringArrayList("events", ArrayList(events))
        out.putInt("scenario", scenario.selectedItemPosition)
    }

    private fun dashboard() {
        preview?.keepScreenOn = false
        preview = null
        val layout = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scenario = Spinner(this).apply {
            adapter = ArrayAdapter(this@Probe, android.R.layout.simple_spinner_dropdown_item,
                listOf("USB unplugged", "USB plugged, tethering off", "USB plugged, tethering on"))
        }
        layout.addView(scenario)
        fun button(label: String, action: () -> Unit) {
            layout.addView(Button(this).apply { text = label; setOnClickListener { action() } })
        }
        button("Copy current snapshot") {
            iface = interfaces()
            render()
            val text = "Owner-selected condition: ${scenario.selectedItem}\n${Instant.now()}\n${report.text}"
            requireNotNull(getSystemService(ClipboardManager::class.java)).setPrimaryClip(ClipData.newPlainText("Probe", text))
            Toast.makeText(this, "Snapshot copied", Toast.LENGTH_SHORT).show()
        }
        button("Open surface test") { surfaceTest() }
        button("Play local H.264 test") { startActivity(android.content.Intent(this, Playback::class.java)) }
        button("USB TCP test") { startActivity(android.content.Intent(this, UsbTest::class.java)) }
        button("USB video receiver") { startActivity(android.content.Intent(this, HandshakeScreen::class.java).putExtra("stream", true)) }
        button("Protocol v2 handshake") { startActivity(android.content.Intent(this, HandshakeScreen::class.java)) }
        report = TextView(this).apply { setTextIsSelectable(true) }
        layout.addView(ScrollView(this).apply { addView(report) })
        setContentView(layout)
        bars(false)
        render()
    }

    private fun render() {
        if (preview != null) return
        report.text = buildString {
            appendLine("${Build.MANUFACTURER} ${Build.MODEL} | Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}), target ${applicationInfo.targetSdkVersion}")
            for (p in listOf("INTERNET", "ACCESS_NETWORK_STATE")) {
                appendLine("$p granted: " + (checkSelfPermission("android.permission.$p") == 0))
            }
            appendLine("Tethering unconfirmed. No LAN connection attempted.")
            appendLine("Network callback: $status")
            if (networks.isEmpty()) appendLine("No visible network reported")
            for ((network, caps) in networks) appendLine("$network: $caps\n${links[network] ?: "Link properties pending"}")
            appendLine("NetworkInterface:\n$iface")
            appendLine("\nSurface events:\n" + events.joinToString("\n").ifEmpty { "None" })
            append("\nAVC decoder declarations (sustained rate untested):\n$codecText")
        }
    }

    override fun onStart() {
        super.onStart()
        started = true
        preview?.let { it.keepScreenOn = it.holder.surface.isValid }
        iface = interfaces()
        val cb = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(n: Network) { networks[n] = "Capabilities pending"; render() }
            override fun onCapabilitiesChanged(n: Network, c: NetworkCapabilities) {
                val names = mapOf(0 to "cellular", 1 to "Wi-Fi", 2 to "Bluetooth", 3 to "Ethernet", 4 to "VPN",
                    5 to "Wi-Fi Aware", 6 to "LoWPAN", 7 to "test", 8 to "USB", 9 to "Thread", 10 to "satellite")
                val transports = names.filterKeys { c.hasTransport(it) }.values.joinToString().ifEmpty { "unknown" }
                val local = if (Build.VERSION.SDK_INT >= 35) c.hasCapability(NetworkCapabilities.NET_CAPABILITY_LOCAL_NETWORK).toString() else "unavailable"
                networks[n] = "Transport=$transports, local-network=$local"
                render()
            }
            override fun onLinkPropertiesChanged(n: Network, lp: LinkProperties) {
                links[n] = "Interface=${lp.interfaceName ?: "unknown"}, addresses=${lp.linkAddresses}"
                render()
            }
            override fun onLost(n: Network) { networks.remove(n); links.remove(n); render() }
        }
        status = observed {
            cm.registerNetworkCallback(NetworkRequest.Builder().clearCapabilities().build(), cb, Handler(mainLooper))
            callback = cb
            "Registered"
        }
        render()
    }

    override fun onStop() {
        started = false
        preview?.keepScreenOn = false
        callback?.let { cm.unregisterNetworkCallback(it) }
        callback = null
        networks.clear()
        links.clear()
        status = "Stopped"
        super.onStop()
    }

    @Suppress("DEPRECATION")
    private fun bars(hide: Boolean) {
        if (Build.VERSION.SDK_INT >= 30) {
            window.insetsController?.apply {
                systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                if (hide) this.hide(WindowInsets.Type.systemBars()) else show(WindowInsets.Type.systemBars())
            }
        } else window.decorView.systemUiVisibility = if (hide)
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY else 0
    }

    private fun surfaceTest() {
        val frame = FrameLayout(this)
        val surface = SurfaceView(this)
        preview = surface
        surface.holder.addCallback(object : SurfaceHolder.Callback {
            fun log(message: String) {
                if (events.size >= 32) events.removeAt(0)
                events.add("${Instant.now()} $message")
                render()
            }
            override fun surfaceCreated(h: SurfaceHolder) {
                surface.keepScreenOn = started
                log("Created")
                if (Build.VERSION.SDK_INT >= 30) log("60 Hz request: " + observed {
                    h.surface.setFrameRate(60f, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
                    "submitted"
                })
            }
            override fun surfaceChanged(h: SurfaceHolder, f: Int, w: Int, height: Int) = log("Changed ${w}×$height format=$f")
            override fun surfaceDestroyed(h: SurfaceHolder) { surface.keepScreenOn = false; log("Destroyed") }
        })
        frame.addView(surface)
        frame.addView(Button(this).apply {
            text = "End surface test"
            setOnClickListener { dashboard() }
        }, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END))
        setContentView(frame)
        bars(true)
    }

    @Deprecated("Platform back callback")
    override fun onBackPressed() { if (preview != null) dashboard() else super.onBackPressed() }
}
