package biz.adenix.browser

import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import android.util.Log
import java.io.File
import java.nio.ByteBuffer

/**
 * Losslessly muxes separate video (H.264/AVC or VP9/WebM) and audio (AAC or Opus) streams
 * into a single standard MP4 or WebM file using Android's native MediaExtractor and MediaMuxer APIs.
 * Zero transcoding, runs at disk write speed, adding 0 KB of external libraries.
 */
object MediaMuxerHelper {
    private const val TAG = "MediaMuxerHelper"
    private const val BUFFER_SIZE = 4 * 1024 * 1024 // 4 MB direct buffer

    fun mux(videoFile: File, audioFile: File, outputFile: File): Boolean {
        if (!videoFile.exists() || videoFile.length() == 0L) {
            Log.e(TAG, "Video file missing or empty: ${videoFile.absolutePath}")
            return false
        }
        if (!audioFile.exists() || audioFile.length() == 0L) {
            Log.e(TAG, "Audio file missing or empty: ${audioFile.absolutePath}")
            return false
        }

        var muxer: MediaMuxer? = null
        val videoExtractor = MediaExtractor()
        val audioExtractor = MediaExtractor()

        try {
            videoExtractor.setDataSource(videoFile.absolutePath)
            audioExtractor.setDataSource(audioFile.absolutePath)

            var videoTrackIndex = -1
            var videoFormat: MediaFormat? = null
            var videoMime = ""
            var maxVideoBuf = BUFFER_SIZE

            for (i in 0 until videoExtractor.trackCount) {
                val format = videoExtractor.getTrackFormat(i)
                val mime = format.getString(MediaFormat.KEY_MIME) ?: ""
                if (mime.startsWith("video/")) {
                    videoTrackIndex = i
                    videoFormat = format
                    videoMime = mime.lowercase()
                    if (format.containsKey(MediaFormat.KEY_MAX_INPUT_SIZE)) {
                        val sz = format.getInteger(MediaFormat.KEY_MAX_INPUT_SIZE)
                        if (sz > maxVideoBuf) maxVideoBuf = sz
                    }
                    break
                }
            }

            var audioTrackIndex = -1
            var audioFormat: MediaFormat? = null
            var audioMime = ""
            var maxAudioBuf = BUFFER_SIZE

            for (i in 0 until audioExtractor.trackCount) {
                val format = audioExtractor.getTrackFormat(i)
                val mime = format.getString(MediaFormat.KEY_MIME) ?: ""
                if (mime.startsWith("audio/")) {
                    audioTrackIndex = i
                    audioFormat = format
                    audioMime = mime.lowercase()
                    if (format.containsKey(MediaFormat.KEY_MAX_INPUT_SIZE)) {
                        val sz = format.getInteger(MediaFormat.KEY_MAX_INPUT_SIZE)
                        if (sz > maxAudioBuf) maxAudioBuf = sz
                    }
                    break
                }
            }

            if (videoTrackIndex == -1 || videoFormat == null) {
                Log.e(TAG, "No video track found in ${videoFile.name}")
                return false
            }
            if (audioTrackIndex == -1 || audioFormat == null) {
                Log.e(TAG, "No audio track found in ${audioFile.name}")
                return false
            }

            if (outputFile.exists()) outputFile.delete()
            outputFile.parentFile?.mkdirs()

            val isWebM = videoMime.contains("vp8") || videoMime.contains("vp9") ||
                         videoMime.contains("webm") || audioMime.contains("opus") ||
                         audioMime.contains("vorbis")

            val outputFormat = if (isWebM) {
                MediaMuxer.OutputFormat.MUXER_OUTPUT_WEBM
            } else {
                MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4
            }

            Log.d(TAG, "Muxing formats: video=$videoMime, audio=$audioMime -> outputFormat=${if (isWebM) "WEBM" else "MP4"}")
            muxer = MediaMuxer(outputFile.absolutePath, outputFormat)

            videoExtractor.selectTrack(videoTrackIndex)
            val muxerVideoTrack = muxer.addTrack(videoFormat)

            audioExtractor.selectTrack(audioTrackIndex)
            val muxerAudioTrack = muxer.addTrack(audioFormat)

            muxer.start()

            val maxBuf = maxOf(maxVideoBuf, maxAudioBuf, BUFFER_SIZE)
            val buffer = ByteBuffer.allocateDirect(maxBuf)
            val bufferInfo = MediaCodec.BufferInfo()

            var hasVideo = true
            var hasAudio = true
            var lastVideoPts = -1L
            var lastAudioPts = -1L

            // Interleave video and audio samples by timestamp for standard compliant MP4
            while (hasVideo || hasAudio) {
                val videoTime = if (hasVideo) videoExtractor.sampleTime else Long.MAX_VALUE
                val audioTime = if (hasAudio) audioExtractor.sampleTime else Long.MAX_VALUE

                if (hasVideo && (videoTime <= audioTime || !hasAudio)) {
                    buffer.clear()
                    val sampleSize = videoExtractor.readSampleData(buffer, 0)
                    if (sampleSize < 0) {
                        hasVideo = false
                    } else {
                        var pts = videoExtractor.sampleTime
                        if (pts < 0L) pts = 0L
                        if (pts <= lastVideoPts) pts = lastVideoPts + 1000L
                        lastVideoPts = pts

                        bufferInfo.offset = 0
                        bufferInfo.size = sampleSize
                        bufferInfo.presentationTimeUs = pts
                        bufferInfo.flags = videoExtractor.sampleFlags

                        buffer.position(0)
                        buffer.limit(sampleSize)

                        muxer.writeSampleData(muxerVideoTrack, buffer, bufferInfo)
                        videoExtractor.advance()
                    }
                } else if (hasAudio) {
                    buffer.clear()
                    val sampleSize = audioExtractor.readSampleData(buffer, 0)
                    if (sampleSize < 0) {
                        hasAudio = false
                    } else {
                        var pts = audioExtractor.sampleTime
                        if (pts < 0L) pts = 0L
                        if (pts <= lastAudioPts) pts = lastAudioPts + 1000L
                        lastAudioPts = pts

                        bufferInfo.offset = 0
                        bufferInfo.size = sampleSize
                        bufferInfo.presentationTimeUs = pts
                        bufferInfo.flags = audioExtractor.sampleFlags

                        buffer.position(0)
                        buffer.limit(sampleSize)

                        muxer.writeSampleData(muxerAudioTrack, buffer, bufferInfo)
                        audioExtractor.advance()
                    }
                }
            }

            try {
                muxer.stop()
            } catch (e: Exception) {
                Log.w(TAG, "MediaMuxer stop warning: ${e.message}")
            }

            val success = outputFile.exists() && outputFile.length() > (videoFile.length() / 2)
            Log.d(TAG, "Muxing finished: success=$success, outputLen=${outputFile.length()}")
            return success
        } catch (e: Exception) {
            Log.e(TAG, "Muxing exception: ${e.message}", e)
            if (outputFile.exists()) outputFile.delete()
            return false
        } finally {
            try { videoExtractor.release() } catch (_: Exception) {}
            try { audioExtractor.release() } catch (_: Exception) {}
            try { muxer?.release() } catch (_: Exception) {}
        }
    }

    /**
     * Remuxes an MPEG-TS / fragmented-MP4 container into a clean standard MP4 file
     * without transcoding so HLS (.m3u8) downloads play smoothly in every Android player.
     */
    fun remuxToMp4(inputFile: File, outputFile: File): Boolean {
        if (!inputFile.exists() || inputFile.length() == 0L) return false
        var muxer: MediaMuxer? = null
        val extractor = MediaExtractor()
        try {
            extractor.setDataSource(inputFile.absolutePath)
            val trackCount = extractor.trackCount
            if (trackCount <= 0) return false

            if (outputFile.exists()) outputFile.delete()
            outputFile.parentFile?.mkdirs()

            muxer = MediaMuxer(outputFile.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
            val trackMap = HashMap<Int, Int>()
            var maxBuf = BUFFER_SIZE
            for (i in 0 until trackCount) {
                val fmt = extractor.getTrackFormat(i)
                val mime = (fmt.getString(MediaFormat.KEY_MIME) ?: "").lowercase()
                if (mime.startsWith("video/") || mime.startsWith("audio/")) {
                    val dstTrack = muxer.addTrack(fmt)
                    trackMap[i] = dstTrack
                    extractor.selectTrack(i)
                    if (fmt.containsKey(MediaFormat.KEY_MAX_INPUT_SIZE)) {
                        val sz = fmt.getInteger(MediaFormat.KEY_MAX_INPUT_SIZE)
                        if (sz > maxBuf) maxBuf = sz
                    }
                }
            }
            if (trackMap.isEmpty()) return false

            muxer.start()
            val buffer = ByteBuffer.allocateDirect(maxBuf)
            val bufferInfo = MediaCodec.BufferInfo()
            val lastPtsMap = HashMap<Int, Long>()

            while (true) {
                val srcTrack = extractor.sampleTrackIndex
                if (srcTrack < 0) break
                val dstTrack = trackMap[srcTrack]
                if (dstTrack == null) {
                    extractor.advance()
                    continue
                }
                buffer.clear()
                val sampleSize = extractor.readSampleData(buffer, 0)
                if (sampleSize < 0) break

                var pts = extractor.sampleTime
                if (pts < 0L) pts = 0L
                val lastPts = lastPtsMap[srcTrack] ?: -1L
                if (pts <= lastPts) pts = lastPts + 1L
                lastPtsMap[srcTrack] = pts

                bufferInfo.offset = 0
                bufferInfo.size = sampleSize
                bufferInfo.presentationTimeUs = pts
                bufferInfo.flags = extractor.sampleFlags
                buffer.position(0)
                buffer.limit(sampleSize)

                muxer.writeSampleData(dstTrack, buffer, bufferInfo)
                extractor.advance()
            }

            try { muxer.stop() } catch (_: Exception) {}
            return outputFile.exists() && outputFile.length() > (inputFile.length() / 3)
        } catch (e: Exception) {
            Log.w(TAG, "remuxToMp4 failed: ${e.message}")
            if (outputFile.exists()) outputFile.delete()
            return false
        } finally {
            try { extractor.release() } catch (_: Exception) {}
            try { muxer?.release() } catch (_: Exception) {}
        }
    }
}
