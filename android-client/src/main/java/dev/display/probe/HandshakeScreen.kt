package dev.display.probe

import android.app.Activity
import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.pm.ActivityInfo
import android.content.res.ColorStateList
import android.graphics.*
import android.graphics.drawable.*
import android.media.*
import android.os.Build
import android.os.Bundle
import android.view.*
import android.widget.*

class HandshakeScreen : Activity(), SurfaceHolder.Callback {
    private val streaming get() = intent.getBooleanExtra("stream", false)
    private val networks by lazy { getSystemService(android.net.ConnectivityManager::class.java) }
    private val store by lazy { PairingStore(this) }
    private val model by lazy {
        val name = runCatching { android.provider.Settings.Global.getString(contentResolver, "device_name") }
            .getOrNull() ?: Build.MODEL
        name.filter { it.isLetterOrDigit() || it in " ._-()'" }.trim().take(40).ifBlank { "Tablet" }
    }
    private lateinit var preview: SurfaceView
    private lateinit var controls: View
    private lateinit var overlay: View
    private lateinit var hero: ImageView
    private lateinit var status: TextView
    private lateinit var detail: TextView
    private lateinit var main: Button
    private lateinit var secondary: Button
    private lateinit var more: Button
    private var receiver: Receiver? = null
    @Volatile private var diagnostic: UsbListener? = null
    private var pairing: PairingAttempt? = null
    private var pairDialog: AlertDialog? = null
    private var extra: AlertDialog? = null
    private var popup: PopupMenu? = null
    private var active = false
    private var paused = false
    private var showing = false
    private var state = Receiver.State.READY

    private val teal = Color.rgb(0, 118, 108)
    private val ink = Color.rgb(24, 37, 41)
    private val pale = Color.rgb(246, 250, 248)
    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()
    private val images = mutableMapOf<String, Bitmap>()
    private fun image(name: String) = images.getOrPut(name) {
        assets.open("display/$name.png").use { requireNotNull(BitmapFactory.decodeStream(it)) }
    }
    private fun shape(color: Int, radius: Int) = GradientDrawable().apply {
        setColor(color)
        cornerRadius = dp(radius).toFloat()
    }
    private fun label(size: Int, color: Int = ink) = TextView(this).apply {
        textSize = size.toFloat()
        setTextColor(color)
        gravity = Gravity.CENTER
        setPadding(dp(12), dp(2), dp(12), dp(2))
    }
    private fun action(title: String, color: Int = Color.TRANSPARENT, fg: Int = teal, click: () -> Unit) =
        Button(this).apply {
            isAllCaps = false
            text = title
            setTextColor(fg)
            textSize = 16f
            stateListAnimator = null
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(20), 0, dp(20), 0)
            background = RippleDrawable(ColorStateList.valueOf(0x24006655), shape(color, 32), shape(ink, 32))
            setOnClickListener { click() }
        }
    private fun Button.symbol(icon: String?) {
        val drawable = icon?.let { BitmapDrawable(resources, image(it)).apply { setBounds(0, 0, dp(21), dp(21)) } }
        compoundDrawablePadding = dp(8)
        setCompoundDrawablesRelative(drawable, null, null, null)
    }
    private fun toast(message: String) = Toast.makeText(this, message, Toast.LENGTH_SHORT).show()

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        preview = SurfaceView(this)
        preview.holder.addCallback(this)
        if (!streaming) {
            diagnosticScreen()
            return
        }
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        paused = state?.getBoolean("paused") ?: false
        window.statusBarColor = pale
        window.navigationBarColor = pale
        val screen = FrameLayout(this)
        screen.addView(preview)
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setBackgroundColor(pale)
        }
        val header = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(24), 0, dp(10), 0)
            addView(ImageView(context).apply { setImageBitmap(image("logo")) }, dp(32), dp(32))
            addView(label(21).apply {
                text = "Second Display"
                gravity = Gravity.START or Gravity.CENTER_VERTICAL
                typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            }, LinearLayout.LayoutParams(0, -1, 1f))
            more = action("⋮", fg = ink) { showMenu() }.apply {
                contentDescription = "More options"
                textSize = 28f
                setPadding(0, 0, 0, 0)
            }
            addView(more, dp(48), dp(48))
        }
        layout.addView(header, -1, dp(60))
        hero = ImageView(this).apply {
            scaleType = ImageView.ScaleType.FIT_CENTER
            setPadding(0, dp(10), 0, dp(12))
        }
        layout.addView(hero, LinearLayout.LayoutParams(-1, 0, 1f))
        status = label(31).apply { typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL) }
        detail = label(16, Color.rgb(79, 96, 99))
        layout.addView(status)
        layout.addView(detail)
        main = action("Pause", teal, Color.WHITE) {
            val cancelling = this.state == Receiver.State.CONNECTING
            paused = !paused && !cancelling
            if (cancelling) toast("Connection cancelled")
            stopReceiver()
            begin()
        }
        layout.addView(main, LinearLayout.LayoutParams(-2, dp(50)).apply {
            topMargin = dp(18)
            main.minimumWidth = dp(156)
        })
        secondary = action("") { if (store.paired()) help() else startPairing() }
        layout.addView(secondary, -2, dp(52))
        controls = layout
        screen.addView(controls)
        overlay = LinearLayout(this).apply {
            background = shape(Color.argb(240, 20, 35, 34), 40)
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(16), dp(10), dp(10), dp(10))
            addView(label(17, Color.WHITE).apply { text = "Second Display" })
            addView(action("Stop", Color.rgb(193, 239, 227)) {
                paused = true
                stopReceiver()
                begin()
            }.apply { symbol("stop") }, -2, dp(48))
            visibility = View.GONE
        }
        screen.addView(overlay, FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL)
            .apply { bottomMargin = dp(24) })
        preview.setOnClickListener {
            if (showing) overlay.visibility = if (overlay.visibility == View.GONE) View.VISIBLE else View.GONE
        }
        setContentView(screen)
        if (Build.VERSION.SDK_INT >= 30) {
            window.insetsController?.setSystemBarsAppearance(
                WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS or WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS,
                WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS or WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS)
            controls.setOnApplyWindowInsetsListener { view, insets ->
                val bars = insets.getInsets(WindowInsets.Type.systemBars())
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
                insets
            }
        }
        render()
    }

    private fun render() {
        val connecting = state == Receiver.State.CONNECTING
        hero.setImageBitmap(image(if (paused) "paused" else "pair"))
        status.text = when {
            paused -> "Paused"
            connecting -> "Connecting…"
            state == Receiver.State.CABLE_ONLY -> "Ready for a cable"
            else -> "Ready to connect"
        }
        detail.text = when {
            paused -> "Resume to let your computer use this screen."
            connecting -> "Allow screen sharing on your computer."
            !store.paired() -> "Pair your computer over Wi-Fi or use a cable."
            state == Receiver.State.CABLE_ONLY -> "Join Wi-Fi or turn on your hotspot to connect wirelessly."
            else -> "On your computer, select $model and click Extend."
        }
        main.text = if (paused) "Resume" else if (connecting) "Cancel" else "Pause"
        main.symbol(if (paused) "play" else if (connecting) null else "pause")
        secondary.text = if (store.paired()) "Connection help" else "Pair new device"
        secondary.visibility = if (connecting || paused || Build.VERSION.SDK_INT < 29) View.INVISIBLE else View.VISIBLE
    }

    private fun showMenu() {
        popup = PopupMenu(this, more).apply {
            if (!store.paired() && Build.VERSION.SDK_INT >= 29)
                menu.add("Pair new device").setOnMenuItemClickListener { startPairing(); true }
            menu.add("Connection help").setOnMenuItemClickListener { help(); true }
            if (store.paired()) menu.add("Forget computer…").setOnMenuItemClickListener { forget(); true }
            show()
        }
    }

    private fun AlertDialog.style(): AlertDialog {
        window?.setBackgroundDrawable(InsetDrawable(shape(pale, 26), dp(12)))
        for (which in listOf(AlertDialog.BUTTON_NEGATIVE, AlertDialog.BUTTON_POSITIVE)) {
            getButton(which)?.apply {
                isAllCaps = false
                setTextColor(teal)
            }
        }
        return this
    }

    private fun help() {
        val local = runCatching { lanAddresses(networks) }.getOrDefault(emptyList())
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(24), dp(12), dp(24), dp(12))
            addView(label(16).apply {
                text = if (local.isEmpty()) "Join Wi-Fi or turn on your hotspot for wireless sharing."
                    else "On your computer, choose Enter address from the tablet menu. Tap an address to copy it."
            })
            for (endpoint in local) {
                val ip = endpoint.ip.hostAddress!!
                val network = when {
                    local.size == 1 -> "Tablet address"
                    endpoint.name.startsWith("eth") -> "Wired network"
                    networks.allNetworks.any { networks.getLinkProperties(it)?.interfaceName == endpoint.name } -> "Wi-Fi"
                    else -> "Tablet hotspot"
                }
                addView(action("$network   $ip", Color.rgb(226, 239, 235)) {
                    getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText("Tablet address", ip))
                    toast("Address copied")
                }, LinearLayout.LayoutParams(-1, dp(52)).apply { topMargin = dp(10) })
            }
            addView(label(16).apply {
                text = "\nUsing a cable? Turn on USB tethering, then choose USB cable on your computer."
            })
        }
        extra = AlertDialog.Builder(this).setTitle("Connection help")
            .setView(ScrollView(this).apply { addView(box) }).setPositiveButton("Close", null).show().style()
    }

    private fun forget() {
        extra = AlertDialog.Builder(this).setTitle("Forget computer?")
            .setMessage("This ends sharing. To connect wirelessly again, pair again.")
            .setNegativeButton("Cancel", null).setPositiveButton("Forget") { _, _ ->
                stopReceiver()
                paused = true
                runCatching { store.forget() }.onFailure { toast("Could not forget the computer. Try again.") }
                begin()
            }.show().style().apply { getButton(AlertDialog.BUTTON_POSITIVE).setTextColor(Color.rgb(182,49,49)) }
    }

    private fun startPairing() {
        if (pairing != null || store.paired() || showing) return
        paused = false
        stopReceiver()
        val attempt = PairingAttempt(store, networks, model)
        pairing = attempt
        val deadline = android.os.SystemClock.elapsedRealtime() + PAIRING_SECONDS * 1000
        fun dialog(title: String, body: String, codes: Boolean = false) {
            pairDialog?.dismiss()
            val builder = AlertDialog.Builder(this).setTitle(title)
                .setMessage(body)
                .setNegativeButton("Cancel") { _, _ -> cancelPairing(); begin(); toast("Pairing cancelled") }
                .setOnCancelListener { cancelPairing(); begin(); toast("Pairing cancelled") }
            if (codes) builder.setNeutralButton("They don't match") { _, _ ->
                cancelPairing()
                begin()
                toast("Pairing cancelled. No device added.")
            }
            if (codes) builder.setPositiveButton("Both match") { _, _ ->
                attempt.approve()
                dialog("Waiting for approval", "Confirm both codes on your computer.")
            }
            val current = builder.show().style()
            pairDialog = current
            val message = current.findViewById<TextView>(android.R.id.message)
            if (codes) {
                message.typeface = Typeface.MONOSPACE
                message.textSize = 15f
            }
            fun tick() {
                if (pairDialog !== current) return
                val seconds = ((deadline - android.os.SystemClock.elapsedRealtime() + 999) / 1000).coerceAtLeast(0)
                current.setMessage("$body\n\nPairing ends in $seconds seconds")
                if (seconds > 0) message.postDelayed({ tick() }, 1000)
            }
            tick()
        }
        val addresses = runCatching { lanAddresses(networks) }.getOrDefault(emptyList())
            .joinToString("   ") { it.ip.hostAddress.orEmpty() }
        dialog("Pair new device", "Choose $model on your computer, enter the address below, " +
            "or use a cable with USB tethering on.\n\n$addresses\n\nWaiting for computer…")
        Thread({
            attempt.run({ linux, tablet ->
                runOnUiThread {
                    if (pairing === attempt) {
                        fun lines(code: String) = code.replace(":", "").chunked(32)
                            .joinToString("\n") { it.chunked(4).joinToString(" ") }
                        dialog("Do both codes match?", "Compare every group. Cancel if any differ.\n\n" +
                            "Computer\n${lines(linux)}\n\nTablet\n${lines(tablet)}", true)
                    }
                }
            }) { result ->
                runOnUiThread {
                    if (pairing === attempt) {
                        cancelPairing()
                        begin()
                        if (store.paired()) {
                            toast("Computer paired")
                        } else {
                            extra = AlertDialog.Builder(this)
                                .setTitle(if (result.contains("timed out")) "Pairing timed out" else "Pairing ended")
                                .setMessage(result.replace("Linux ended", "The computer ended")
                                    .replace("the Linux app", "Second Display").replace("Linux", "the computer"))
                                .setNegativeButton("Close", null)
                                .show().style()
                        }
                    }
                }
            }
        }, "usb-pairing").start()
    }

    private fun cancelPairing() {
        pairing?.stop()
        pairing = null
        pairDialog?.dismiss()
        pairDialog = null
    }

    private fun begin() {
        if (!streaming || !active || receiver != null || pairing != null) return
        state = Receiver.State.READY
        render()
        if (paused || !preview.holder.surface.isValid) return
        preview.keepScreenOn = true
        val next = Receiver(networks, store, model, preview.holder.surface, ::openDecoder) { source, nextState ->
            runOnUiThread {
                if (receiver === source) {
                    when (nextState) {
                        Receiver.State.ENDED, Receiver.State.LOST -> {
                            stopReceiver()
                            begin()
                            if (nextState == Receiver.State.LOST) toast("Connection ended. Check the connection and try again.")
                        }
                        Receiver.State.REJECTED -> toast("Computer not recognized. Check your pairing.")
                        Receiver.State.SHOWING -> {
                            showing = true
                            extra?.dismiss()
                            popup?.dismiss()
                            controls.visibility = View.GONE
                            if (Build.VERSION.SDK_INT >= 30) window.insetsController?.hide(WindowInsets.Type.systemBars())
                        }
                        else -> {
                            if (nextState == Receiver.State.CONNECTING || state != Receiver.State.CONNECTING) {
                                state = nextState
                                render()
                            }
                        }
                    }
                }
            }
        }
        receiver = next
        next.start()
    }

    private fun stopReceiver() {
        receiver?.stop()
        receiver = null
        preview.keepScreenOn = false
        if (showing) {
            showing = false
            controls.visibility = View.VISIBLE
            overlay.visibility = View.GONE
            if (Build.VERSION.SDK_INT >= 30) window.insetsController?.show(WindowInsets.Type.systemBars())
        }
    }

    private fun diagnosticScreen() {
        status = label(16)
        main = action("Listen for v2 hello") {
            val listener = UsbListener()
            diagnostic = listener
            main.isEnabled = false
            val surface = preview.holder.surface
            Thread {
                listener.run(47991, { transport, verify ->
                    handshake(transport, verify) { openDecoder(surface) { diagnostic !== listener } }
                }) { message -> runOnUiThread { if (diagnostic === listener) status.text = message } }
                runOnUiThread { if (diagnostic === listener) main.isEnabled = surface.isValid }
            }.start()
        }
        setContentView(LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(main)
            addView(action("Stop") { diagnostic?.stop(); diagnostic = null; main.isEnabled = true })
            addView(status)
            addView(preview, LinearLayout.LayoutParams(-1, 0, 1f))
        })
    }

    override fun onStart() { super.onStart(); active = true; begin() }
    override fun onSaveInstanceState(outState: Bundle) {
        outState.putBoolean("paused", paused)
        super.onSaveInstanceState(outState)
    }
    override fun surfaceCreated(holder: SurfaceHolder) { main.isEnabled = true; begin() }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        stopReceiver()
        diagnostic?.stop()
        main.isEnabled = false
    }
    override fun onStop() {
        active = false
        popup?.dismiss()
        extra?.dismiss()
        cancelPairing()
        stopReceiver()
        diagnostic?.stop()
        super.onStop()
    }

    private fun openDecoder(surface: Surface, stopped: () -> Boolean): Pair<String, SurfaceDecoder> {
        require(surface.isValid) { "Surface unavailable" }
        check(Build.VERSION.SDK_INT >= 29) { "Hardware classification unavailable" }
        val format = MediaFormat.createVideoFormat("video/avc", 2000, 1200).apply {
            setInteger(MediaFormat.KEY_FRAME_RATE, 60)
            if (streaming) setInteger("allow-frame-drop", 0)
        }
        val candidates = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter {
            !it.isEncoder && it.isHardwareAccelerated && it.supportedTypes.any { mime -> mime.equals("video/avc", true) }
        }.sortedBy { !it.name.equals("OMX.Exynos.avc.dec", true) }
        var last: Exception? = null
        for (info in candidates) {
            var codec: MediaCodec? = null
            try {
                val active = MediaCodec.createByCodecName(info.name)
                codec = active
                active.configure(format, surface, null, 0)
                active.start()
                return info.name to SurfaceDecoder(active, stopped,
                    traceEnabled = intent.getBooleanExtra("trace_video", false))
            } catch (e: Exception) { last = e; codec?.release() }
        }
        throw IllegalStateException("No hardware AVC decoder started: ${last ?: "none available"}")
    }
}
