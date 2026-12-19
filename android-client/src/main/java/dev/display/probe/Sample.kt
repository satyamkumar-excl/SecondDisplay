package dev.display.probe

import android.content.res.AssetManager
import android.media.*
import android.os.Build
import android.view.Surface

private const val preferred = "OMX.Exynos.avc.dec"
private const val expected = 600

internal fun runSample(assets: AssetManager, surface: Surface, stopped: () -> String?): String {
    val start = System.nanoTime()
    var decoder = "none"
    var hardware = "unknown"
    var input = 0
    var output = 0
    var firstOutput = 0L
    var lastOutput = 0L
    var firstPts = 0L
    var lastPts = 0L
    val errors = mutableListOf<String>()
    var status = "Incomplete"
    var codec: MediaCodec? = null
    var extractor: MediaExtractor? = null
    try {
        val ex = MediaExtractor()
        extractor = ex
        assets.openFd("target.mp4").use { ex.setDataSource(it.fileDescriptor, it.startOffset, it.length) }
        val format = ex.getTrackFormat(0)
        ex.selectTrack(0)
        val candidates = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter {
            !it.isEncoder && it.supportedTypes.any { type -> type.equals("video/avc", true) }
        }.sortedBy {
            when {
                it.name.equals(preferred, true) -> 0
                Build.VERSION.SDK_INT >= 29 && it.isHardwareAccelerated -> 1
                else -> 2
            }
        }
        for (info in candidates) {
            if (stopped() != null) break
            var attempt: MediaCodec? = null
            try {
                attempt = MediaCodec.createByCodecName(info.name)
                attempt.configure(format, surface, null, 0)
                attempt.start()
                codec = attempt
                decoder = attempt.name
                hardware = if (Build.VERSION.SDK_INT >= 29) info.isHardwareAccelerated.toString() else "unavailable"
                break
            } catch (e: Exception) {
                errors.add("${info.name}: $e")
                attempt?.release()
            }
        }
        val active = codec
        if (active == null) status = stopped() ?: "Failed: no decoder started"
        else {
            var endedInput = false
            var progress = System.nanoTime()
            val info = MediaCodec.BufferInfo()
            while (stopped() == null) {
                check(System.nanoTime() - progress < 5_000_000_000L) { "No codec progress for 5 s" }
                if (!endedInput) {
                    val idx = active.dequeueInputBuffer(0)
                    if (idx >= 0) {
                        val buffer = requireNotNull(active.getInputBuffer(idx))
                        val bytes = ex.readSampleData(buffer, 0)
                        if (bytes < 0) {
                            active.queueInputBuffer(idx, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            endedInput = true
                        } else {
                            active.queueInputBuffer(idx, 0, bytes, ex.sampleTime, 0)
                            input++
                            ex.advance()
                        }
                        progress = System.nanoTime()
                    }
                }
                val idx = active.dequeueOutputBuffer(info, 2000)
                if (idx < 0) continue
                val frame = info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0
                if (frame) {
                    if (output == 0) {
                        firstOutput = System.nanoTime()
                        firstPts = info.presentationTimeUs
                    }
                    val due = firstOutput + (info.presentationTimeUs - firstPts) * 1000
                    while (stopped() == null) {
                        val remaining = due - System.nanoTime()
                        if (remaining <= 0) break
                        Thread.sleep(minOf(remaining, 4_000_000L) / 1_000_000L, (remaining % 1_000_000L).toInt())
                    }
                }
                val render = frame && stopped() == null
                active.releaseOutputBuffer(idx, render)
                progress = System.nanoTime()
                if (render) { output++; lastOutput = progress; lastPts = info.presentationTimeUs }
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    status = if (input == expected && output == expected) "Completed" else "Frame count mismatch"
                    break
                }
            }
            stopped()?.let { status = it }
        }
    } catch (e: Exception) {
        status = "Failed"
        errors.add(e.toString())
    } finally {
        try { codec?.stop() } catch (e: Exception) { errors.add("Stop: $e") }
        try { codec?.release() } catch (e: Exception) { errors.add("Release: $e") }
        try { extractor?.release() } catch (e: Exception) { errors.add("Extractor release: $e") }
    }
    val span = lastOutput - firstOutput
    return buildString {
        appendLine("${Build.MODEL}, Android ${Build.VERSION.RELEASE} | $status")
        appendLine("Local AVC 2000×1200 @ 60 fps, 10 s, $expected frames")
        appendLine("Decoder: $decoder | hardware: $hardware")
        appendLine("Queued input frames: $input | output frames released to surface: $output")
        appendLine("Elapsed including setup/cleanup: ${(System.nanoTime()-start)/1_000_000} ms")
        if (output >= 2 && span > 0) {
            appendLine("First-to-last release: ${span/1_000_000} ms | media time: ${(lastPts-firstPts)/1000} ms")
            appendLine("Paced output: %.2f fps".format(java.util.Locale.US, (output-1)*1e9/span))
        }
        appendLine("Physical display presentations were not measured.")
        append("Errors: " + errors.joinToString("\n").ifEmpty { "none" })
    }
}
