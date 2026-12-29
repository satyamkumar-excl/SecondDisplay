package dev.display.probe

import android.app.Activity
import android.content.Intent
import android.os.Bundle

class Launcher : Activity() {
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        startActivity(Intent(this, HandshakeScreen::class.java).putExtra("stream", true)
            .putExtra("trace_video", intent.getBooleanExtra("trace_video", false)))
        finish()
    }
}
