package dev.display.probe

import android.app.Activity
import android.media.*
import android.os.Build
import android.os.Bundle
import android.view.*
import android.widget.*
import android.content.pm.ActivityInfo

class HandshakeScreen : Activity(), SurfaceHolder.Callback {
    private lateinit var preview: SurfaceView
    private lateinit var status: TextView
    private lateinit var controls: LinearLayout
    private lateinit var start: Button
    private var listener: UsbListener? = null
    @Volatile private var cancelled = false
    private val streaming get() = intent.getBooleanExtra("stream", false)
    private var worker: Thread? = null
    private var active = false
    private var autoListen = true
    private val retry = Runnable { if (active && autoListen && streaming) begin() }
    private fun schedule() {
        preview.removeCallbacks(retry)
        if (active && autoListen && streaming) preview.postDelayed(retry, 1500)
    }
    override fun onStart() {
        super.onStart()
        active = true
        if (streaming && worker == null) {
            controls.visibility = View.VISIBLE
            if (Build.VERSION.SDK_INT >= 30) window.insetsController?.show(WindowInsets.Type.systemBars())
        }
        schedule()
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        if (streaming) requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        preview = SurfaceView(this)
        preview.holder.addCallback(this)
        start = Button(this).apply {
            text = if (streaming) "Listen for USB video" else "Listen for v2 hello"; isEnabled = false
            setOnClickListener { autoListen = true; begin() }
        }
        status = TextView(this).apply { text = "Enable USB tethering. Waiting for computer…" }
        val layout = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        layout.addView(start)
        layout.addView(Button(this).apply { text = "Stop"; setOnClickListener { autoListen = false; stop(); controls.visibility = View.VISIBLE; if (Build.VERSION.SDK_INT >= 30) window.insetsController?.show(WindowInsets.Type.systemBars()); status.text = "Stopped" } })
        layout.addView(status)
        controls = layout
        if (streaming) {
            val screen = FrameLayout(this)
            screen.addView(preview)
            screen.addView(controls, FrameLayout.LayoutParams(-1, -2, Gravity.TOP))
            preview.setOnClickListener {
                controls.visibility = if (controls.visibility == View.VISIBLE) View.GONE else View.VISIBLE
            }
            setContentView(screen)
        } else {
            layout.addView(preview, LinearLayout.LayoutParams(-1, 0, 1f))
            setContentView(layout)
        }
    }

    private fun begin() {
        if (!active || worker != null || !preview.holder.surface.isValid) return
        preview.removeCallbacks(retry)
        val surface = preview.holder.surface
        val next = UsbListener()
        listener = next
        start.isEnabled = false
        cancelled = false
        preview.keepScreenOn = streaming
        worker = Thread({
            next.run(47990, { peer, verify -> if (streaming) handshake(peer, verify, { sink: SurfaceDecoder ->
                    runOnUiThread {
                        if (listener === next) {
                            controls.visibility = View.GONE
                            if (Build.VERSION.SDK_INT >= 30) window.insetsController?.hide(WindowInsets.Type.systemBars())
                        }
                    }
                    receiveVideo(peer, verify, sink)
                }) { openDecoder(surface) }
                else handshake(peer, verify) { openDecoder(surface) } }) { message ->
                runOnUiThread { if (listener === next) {
                    status.text = message
                    controls.visibility = View.VISIBLE
                    if (streaming && Build.VERSION.SDK_INT >= 30) window.insetsController?.show(WindowInsets.Type.systemBars())
                } }
            }
            runOnUiThread {
                if (listener === next) { preview.keepScreenOn = false; listener = null; worker = null; start.isEnabled = surface.isValid; schedule() }
            }
        }, "v2-handshake").also { it.start() }
    }

    private fun openDecoder(surface: Surface): Pair<String, SurfaceDecoder> {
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
                return info.name to SurfaceDecoder(active) { cancelled }
            } catch (e: Exception) { last = e; codec?.release() }
        }
        throw IllegalStateException("No hardware AVC decoder started: ${last ?: "none available"}")
    }

    private fun stop() {
        preview.removeCallbacks(retry)
        cancelled = true
        preview.keepScreenOn = false
        listener?.stop()
        listener = null
        worker?.join()
        worker = null
        start.isEnabled = preview.holder.surface.isValid
    }
    override fun surfaceCreated(holder: SurfaceHolder) { start.isEnabled = true; schedule() }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) { stop(); start.isEnabled = false }
    override fun onStop() { active = false; stop(); super.onStop() }
}
