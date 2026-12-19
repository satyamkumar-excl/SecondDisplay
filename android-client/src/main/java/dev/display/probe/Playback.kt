package dev.display.probe

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.os.Build
import android.os.Bundle
import android.view.*
import android.widget.*

class Playback : Activity(), SurfaceHolder.Callback {
    private lateinit var view: SurfaceView
    private var ready = false
    private var foreground = false
    private var launched = false
    private var worker: Thread? = null
    @Volatile private var stopReason: String? = null
    private var result: String? = null

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        result = state?.getString("result")
        if (result != null) { showResult(result!!); return }
        view = SurfaceView(this)
        view.holder.addCallback(this)
        val layout = FrameLayout(this)
        layout.addView(view)
        layout.addView(Button(this).apply {
            text = "Stop"
            setOnClickListener { stop("Stopped by user") }
        }, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END))
        setContentView(layout)
        @Suppress("DEPRECATION")
        if (Build.VERSION.SDK_INT >= 30) window.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        } else window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_FULLSCREEN or
            View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
    }

    override fun onSaveInstanceState(out: Bundle) {
        super.onSaveInstanceState(out)
        out.putString("result", result)
    }
    override fun onResume() { super.onResume(); foreground = true; maybeStart() }
    override fun onPause() { foreground = false; if (launched) stop("Activity paused"); super.onPause() }
    override fun surfaceCreated(holder: SurfaceHolder) { ready = true; maybeStart() }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        ready = false
        if (worker != null) {
            stop("Surface destroyed")
            worker?.join() // The decoder must release the Surface before this callback returns.
        }
    }
    private fun stop(reason: String) {
        if (stopReason == null) stopReason = reason
        if (::view.isInitialized) view.keepScreenOn = false
        if (!launched && result == null && !isFinishing) finish()
    }
    private fun maybeStart() {
        if (!foreground || !ready || launched || result != null) return
        launched = true
        view.keepScreenOn = true
        val surface = view.holder.surface
        worker = Thread({
            val summary = runSample(assets, surface) { stopReason }
            runOnUiThread {
                worker = null
                view.keepScreenOn = false
                if (!isFinishing && !isDestroyed) showResult(summary)
            }
        }, "local-avc").also { it.start() }
    }
    private fun showResult(summary: String) {
        result = summary
        val layout = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        layout.addView(Button(this).apply {
            text = "Copy playback report"
            setOnClickListener {
                getSystemService(ClipboardManager::class.java)!!.setPrimaryClip(ClipData.newPlainText("Playback", summary))
                Toast.makeText(this@Playback, "Copied", Toast.LENGTH_SHORT).show()
            }
        })
        layout.addView(Button(this).apply { text = "Return to probe"; setOnClickListener { finish() } })
        layout.addView(ScrollView(this).apply { addView(TextView(this@Playback).apply { text = summary }) })
        setContentView(layout)
        @Suppress("DEPRECATION")
        if (Build.VERSION.SDK_INT >= 30) window.insetsController?.show(WindowInsets.Type.systemBars())
        else window.decorView.systemUiVisibility = 0
    }
}
