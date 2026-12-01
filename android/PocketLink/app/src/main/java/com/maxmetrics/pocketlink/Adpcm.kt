package com.maxmetrics.pocketlink

import java.io.ByteArrayOutputStream

/**
 * The pod sends its recording as 4-bit IMA ADPCM (4 times smaller over
 * Bluetooth). Layout, from pod/src/Net.cpp adpcmEncode(): the first sample
 * (int16 little endian), the step index, a 0 byte, then one nibble per further
 * sample, low nibble first. This turns it back into 16 kHz 16-bit WAV for the
 * Worker, which never sees the difference.
 */
object Adpcm {
    private val STEP = intArrayOf(
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
        88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
        658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
        3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
        16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    )
    private val INDEX = intArrayOf(-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8)

    fun decode(b: ByteArray): ShortArray {
        if (b.size < 4) return ShortArray(0)
        val nibbles = (b.size - 4) * 2
        val out = ShortArray(1 + nibbles)
        var pred = ((b[0].toInt() and 0xFF) or (b[1].toInt() shl 8)).toShort().toInt()
        var idx = (b[2].toInt() and 0xFF).coerceIn(0, 88)
        out[0] = pred.toShort()
        for (i in 0 until nibbles) {
            val byte = b[4 + i / 2].toInt() and 0xFF
            val code = if (i % 2 == 0) byte and 0x0F else byte shr 4
            val step = STEP[idx]
            var delta = step shr 3
            if (code and 4 != 0) delta += step
            if (code and 2 != 0) delta += step shr 1
            if (code and 1 != 0) delta += step shr 2
            pred += if (code and 8 != 0) -delta else delta
            pred = pred.coerceIn(-32768, 32767)
            idx = (idx + INDEX[code]).coerceIn(0, 88)
            out[1 + i] = pred.toShort()
        }
        return out
    }

    /**
     * Packs the natural voice for the pod (protocol v3): each block holds its
     * own start (first sample, step index), so the pod decodes every frame on
     * its own; the index carries over between blocks so the sound stays even.
     */
    class Encoder {
        private var idx = 0
        fun block(s: ShortArray, n: Int): ByteArray {
            val out = ByteArray(4 + (n - 1 + 1) / 2)
            var pred = s[0].toInt()
            out[0] = (pred and 0xFF).toByte(); out[1] = ((pred shr 8) and 0xFF).toByte()
            out[2] = idx.toByte(); out[3] = 0
            for (i in 1 until n) {
                val step = STEP[idx]
                var diff = s[i] - pred
                var code = 0
                if (diff < 0) { code = 8; diff = -diff }
                var delta = step shr 3
                if (diff >= step) { code = code or 4; diff -= step; delta += step }
                if (diff >= step shr 1) { code = code or 2; diff -= step shr 1; delta += step shr 1 }
                if (diff >= step shr 2) { code = code or 1; delta += step shr 2 }
                pred += if (code and 8 != 0) -delta else delta
                pred = pred.coerceIn(-32768, 32767)
                idx = (idx + INDEX[code]).coerceIn(0, 88)
                val o = 4 + (i - 1) / 2
                if ((i - 1) % 2 == 0) out[o] = code.toByte()
                else out[o] = (out[o].toInt() or (code shl 4)).toByte()
            }
            return out
        }
    }

    fun toWav(adpcm: ByteArray, rate: Int = 16000): ByteArray {
        val s = decode(adpcm)
        val data = s.size * 2
        val o = ByteArrayOutputStream(44 + data)
        fun le(v: Int, n: Int) { for (k in 0 until n) o.write((v shr (8 * k)) and 0xFF) }
        o.write("RIFF".toByteArray()); le(36 + data, 4)
        o.write("WAVEfmt ".toByteArray()); le(16, 4); le(1, 2); le(1, 2)
        le(rate, 4); le(rate * 2, 4); le(2, 2); le(16, 2)
        o.write("data".toByteArray()); le(data, 4)
        for (v in s) le(v.toInt(), 2)
        return o.toByteArray()
    }
}