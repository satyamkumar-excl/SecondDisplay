package dev.display.probe

import android.media.MediaCodec
import android.media.MediaFormat
import java.io.Closeable
import java.util.ArrayDeque

internal class SurfaceDecoder(private val codec: MediaCodec, private val cancelled: () -> Boolean) : VideoSink, Closeable {
    private val pending = ArrayDeque<Long>()
    private val info = MediaCodec.BufferInfo()
    private var decoded = 0L
    private var eos = false
    private var draining = false
    private var formatChecked = false

    private fun checkFormat(f: MediaFormat) {
        fun dimension(key: String, low: String, high: String) =
            if (f.containsKey(low) && f.containsKey(high)) f.getInteger(high)-f.getInteger(low)+1
            else f.getInteger(key)
        check(dimension("width", "crop-left", "crop-right") == 2000 &&
            dimension("height", "crop-top", "crop-bottom") == 1200) { "Unexpected decoded dimensions: $f" }
        if (f.containsKey(MediaFormat.KEY_FRAME_RATE))
            check(f.getInteger(MediaFormat.KEY_FRAME_RATE) == 60) { "Unexpected output frame rate: $f" }
        formatChecked = true
    }

    private fun drainOne(waitUs: Long): Boolean {
        check(!cancelled()) { "Playback stopped" }
        val index = codec.dequeueOutputBuffer(info, waitUs)
        if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) { checkFormat(codec.outputFormat); return true }
        if (index < 0) return false
        val frame = info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0
        if (frame) {
            if (!formatChecked) checkFormat(codec.getOutputFormat(index))
            check(pending.pollFirst() == info.presentationTimeUs) { "Unexpected decoded frame timestamp" }
            decoded++
        }
        codec.releaseOutputBuffer(index, frame)
        if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
            check(draining) { "Unexpected decoder EOS" }
            eos = true
        }
        return true
    }
    override fun poll() { while (!eos && drainOne(0)) { /* drain available output */ } }

    private fun queue(data: ByteArray, pts: Long, flags: Int, deadline: Long) {
        var offset = 0
        do {
            check(System.nanoTime() < deadline) { "Decoder input deadline" }
            poll()
            val index = codec.dequeueInputBuffer(2000)
            if (index < 0) continue
            val buffer = requireNotNull(codec.getInputBuffer(index))
            buffer.clear()
            val size = minOf(data.size-offset, buffer.remaining())
            check(size > 0 || data.isEmpty())
            buffer.put(data, offset, size)
            offset += size
            val extra = if (offset < data.size) MediaCodec.BUFFER_FLAG_PARTIAL_FRAME else 0
            codec.queueInputBuffer(index, 0, size, pts, flags or extra)
            if (offset == data.size) return
        } while (true)
    }
    override fun submit(data: ByteArray, ptsUs: Long, config: ByteArray?) {
        val deadline = System.nanoTime()+3_000_000_000L
        while (pending.size >= 8) {
            check(System.nanoTime() < deadline) { "Decoder queue admission deadline" }
            drainOne(2000)
        }
        if (config != null) queue(config, ptsUs, MediaCodec.BUFFER_FLAG_CODEC_CONFIG, deadline)
        queue(data, ptsUs, 0, deadline)
        pending.addLast(ptsUs)
    }
    override fun finish(): Long {
        val deadline = System.nanoTime()+8_000_000_000L
        draining = true
        queue(ByteArray(0), 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM, deadline)
        while (!eos) {
            check(System.nanoTime() < deadline) { "Decoder EOS deadline" }
            drainOne(5000)
        }
        check(formatChecked && pending.isEmpty()) { "Decoder ended with missing output" }
        return decoded
    }
    override fun close() { try { codec.stop() } finally { codec.release() } }
}
