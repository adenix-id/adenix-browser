package biz.adenix.browser

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

data class VideoHistoryItem(
    val id: Long,
    val pageUrl: String,
    val videoUrl: String,
    val title: String,
    val positionMs: Long,
    val durationMs: Long,
    val serverName: String?,
    val timestamp: Long
) {
    val progressPercent: Int
        get() = if (durationMs > 0) ((positionMs.toDouble() / durationMs.toDouble()) * 100).toInt().coerceIn(0, 100) else 0

    val isFinished: Boolean
        get() = durationMs > 0 && positionMs >= (durationMs - 15000)

    val formattedProgress: String
        get() {
            val cur = formatTime(positionMs)
            val dur = if (durationMs > 0) formatTime(durationMs) else "--:--"
            return "$cur / $dur"
        }

    val formattedDate: String
        get() {
            val now = System.currentTimeMillis()
            val diff = now - timestamp
            return when {
                diff < 60 * 1000 -> "Baru saja"
                diff < 60 * 60 * 1000 -> "${diff / (60 * 1000)} menit lalu"
                diff < 24 * 60 * 60 * 1000 -> "Hari ini, " + SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date(timestamp))
                diff < 48 * 60 * 60 * 1000 -> "Kemarin, " + SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date(timestamp))
                else -> SimpleDateFormat("dd MMM yyyy, HH:mm", Locale.getDefault()).format(Date(timestamp))
            }
        }

    companion object {
        fun formatTime(millis: Long): String {
            val totalSecs = (millis / 1000).coerceAtLeast(0)
            val hours = totalSecs / 3600
            val minutes = (totalSecs % 3600) / 60
            val seconds = totalSecs % 60
            return if (hours > 0) {
                String.format(Locale.US, "%d:%02d:%02d", hours, minutes, seconds)
            } else {
                String.format(Locale.US, "%02d:%02d", minutes, seconds)
            }
        }
    }
}

class VideoHistoryDbHelper(
    context: Context,
    dbName: String = DATABASE_NAME
) : SQLiteOpenHelper(context, dbName, null, DATABASE_VERSION) {
    companion object {
        const val DATABASE_NAME = "adenix_video_history.db"
        const val DATABASE_VERSION = 1
        const val TABLE_HISTORY = "video_history"
        const val COL_ID = "id"
        const val COL_PAGE_URL = "page_url"
        const val COL_VIDEO_URL = "video_url"
        const val COL_TITLE = "title"
        const val COL_POSITION_MS = "position_ms"
        const val COL_DURATION_MS = "duration_ms"
        const val COL_SERVER_NAME = "server_name"
        const val COL_TIMESTAMP = "timestamp"
    }

    override fun onCreate(db: SQLiteDatabase) {
        db.execSQL(
            """
            CREATE TABLE $TABLE_HISTORY (
                $COL_ID INTEGER PRIMARY KEY AUTOINCREMENT,
                $COL_PAGE_URL TEXT NOT NULL,
                $COL_VIDEO_URL TEXT NOT NULL,
                $COL_TITLE TEXT NOT NULL,
                $COL_POSITION_MS INTEGER NOT NULL,
                $COL_DURATION_MS INTEGER NOT NULL,
                $COL_SERVER_NAME TEXT,
                $COL_TIMESTAMP INTEGER NOT NULL
            )
            """.trimIndent()
        )
        db.execSQL("CREATE INDEX idx_vhist_page ON $TABLE_HISTORY ($COL_PAGE_URL)")
        db.execSQL("CREATE INDEX idx_vhist_time ON $TABLE_HISTORY ($COL_TIMESTAMP DESC)")
    }

    override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) {
        db.execSQL("DROP TABLE IF EXISTS $TABLE_HISTORY")
        onCreate(db)
    }
}

object VideoHistoryManager {

    private var dbHelper: VideoHistoryDbHelper? = null
    private var currentDbName: String? = null

    @Synchronized
    private fun getHelper(context: Context): VideoHistoryDbHelper {
        val targetDb = ProfileManager.getVideoHistoryDbName(context)
        if (dbHelper == null || currentDbName != targetDb) {
            try { dbHelper?.close() } catch (_: Exception) {}
            currentDbName = targetDb
            dbHelper = VideoHistoryDbHelper(context.applicationContext, targetDb)
        }
        return dbHelper!!
    }

    /**
     * Saves an initial history entry immediately upon video opening.
     */
    fun saveInitialEntry(
        context: Context,
        pageUrl: String?,
        title: String?,
        videoUrl: String,
        serverName: String? = null
    ) {
        saveProgress(context, pageUrl, title, videoUrl, 0L, 0L, serverName)
    }

    /**
     * Saves or updates watch progress.
     */
    fun saveProgress(
        context: Context,
        pageUrl: String?,
        title: String?,
        videoUrl: String,
        positionMs: Long,
        durationMs: Long,
        serverName: String? = null
    ) {
        if (videoUrl.isBlank()) return
        val effPageUrl = if (!pageUrl.isNullOrBlank()) pageUrl.trim() else videoUrl.trim()
        val effTitle = if (!title.isNullOrBlank() && title != "Adenix Clean Player") {
            title.trim()
        } else {
            try {
                android.net.Uri.parse(effPageUrl).lastPathSegment ?: "Video Tontonan"
            } catch (_: Exception) {
                "Video Tontonan"
            }
        }

        Thread {
            try {
                val db = getHelper(context).writableDatabase
                val now = System.currentTimeMillis()

                val cleanPage = effPageUrl.substringBefore("#").substringBefore("?").trimEnd('/')
                val cleanVid = videoUrl.substringBefore("#").substringBefore("?").trimEnd('/')

                // Check if entry already exists for this pageUrl or videoUrl
                val cursor = db.query(
                    VideoHistoryDbHelper.TABLE_HISTORY,
                    arrayOf(VideoHistoryDbHelper.COL_ID, VideoHistoryDbHelper.COL_POSITION_MS, VideoHistoryDbHelper.COL_DURATION_MS),
                    "${VideoHistoryDbHelper.COL_PAGE_URL} = ? OR ${VideoHistoryDbHelper.COL_VIDEO_URL} = ? OR ${VideoHistoryDbHelper.COL_PAGE_URL} LIKE ? OR ${VideoHistoryDbHelper.COL_VIDEO_URL} LIKE ?",
                    arrayOf(effPageUrl, videoUrl, "$cleanPage%", "$cleanVid%"),
                    null, null,
                    "${VideoHistoryDbHelper.COL_TIMESTAMP} DESC",
                    "1"
                )

                val values = ContentValues().apply {
                    put(VideoHistoryDbHelper.COL_PAGE_URL, effPageUrl)
                    put(VideoHistoryDbHelper.COL_VIDEO_URL, videoUrl)
                    put(VideoHistoryDbHelper.COL_TITLE, effTitle)
                    put(VideoHistoryDbHelper.COL_POSITION_MS, positionMs)
                    put(VideoHistoryDbHelper.COL_DURATION_MS, durationMs)
                    put(VideoHistoryDbHelper.COL_SERVER_NAME, serverName)
                    put(VideoHistoryDbHelper.COL_TIMESTAMP, now)
                }

                if (cursor.moveToFirst()) {
                    val existingId = cursor.getLong(0)
                    val existingPos = cursor.getLong(1)
                    val existingDur = cursor.getLong(2)
                    cursor.close()

                    // If incoming position is 0 or very small (e.g. initial startup handshake),
                    // NEVER overwrite an established resume progress (> 3000ms) with 0!
                    if (positionMs <= 3000L && existingPos > 3000L) {
                        values.put(VideoHistoryDbHelper.COL_POSITION_MS, existingPos)
                        if (durationMs <= 0L && existingDur > 0L) {
                            values.put(VideoHistoryDbHelper.COL_DURATION_MS, existingDur)
                        }
                    }

                    db.update(
                        VideoHistoryDbHelper.TABLE_HISTORY,
                        values,
                        "${VideoHistoryDbHelper.COL_ID} = ?",
                        arrayOf(existingId.toString())
                    )
                } else {
                    cursor.close()
                    db.insert(VideoHistoryDbHelper.TABLE_HISTORY, null, values)
                }

                // Keep only top 100 most recent records
                db.execSQL(
                    """
                    DELETE FROM ${VideoHistoryDbHelper.TABLE_HISTORY} 
                    WHERE ${VideoHistoryDbHelper.COL_ID} NOT IN (
                        SELECT ${VideoHistoryDbHelper.COL_ID} FROM ${VideoHistoryDbHelper.TABLE_HISTORY} 
                        ORDER BY ${VideoHistoryDbHelper.COL_TIMESTAMP} DESC LIMIT 100
                    )
                    """.trimIndent()
                )
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }.start()
    }

    /**
     * Retrieves saved watch progress for a pageUrl or videoUrl.
     */
    fun getProgress(context: Context, keyUrl: String?): VideoHistoryItem? {
        if (keyUrl.isNullOrBlank()) return null
        val trimmed = keyUrl.trim()
        val cleanUrl = trimmed.substringBefore("#").substringBefore("?").trimEnd('/')
        return try {
            val db = getHelper(context).readableDatabase
            val cursor = db.query(
                VideoHistoryDbHelper.TABLE_HISTORY,
                null,
                "${VideoHistoryDbHelper.COL_PAGE_URL} = ? OR ${VideoHistoryDbHelper.COL_VIDEO_URL} = ? OR ${VideoHistoryDbHelper.COL_PAGE_URL} LIKE ? OR ${VideoHistoryDbHelper.COL_VIDEO_URL} LIKE ?",
                arrayOf(trimmed, trimmed, "$cleanUrl%", "$cleanUrl%"),
                null, null,
                "${VideoHistoryDbHelper.COL_TIMESTAMP} DESC",
                "1"
            )
            cursor.use { c ->
                if (c.moveToFirst()) {
                    VideoHistoryItem(
                        id = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_ID)),
                        pageUrl = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_PAGE_URL)),
                        videoUrl = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_VIDEO_URL)),
                        title = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_TITLE)),
                        positionMs = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_POSITION_MS)),
                        durationMs = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_DURATION_MS)),
                        serverName = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_SERVER_NAME)),
                        timestamp = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_TIMESTAMP))
                    )
                } else {
                    null
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
            null
        }
    }

    /**
     * Returns all video history records sorted descending by timestamp.
     */
    fun getAllHistory(context: Context): List<VideoHistoryItem> {
        val list = mutableListOf<VideoHistoryItem>()
        try {
            val db = getHelper(context).readableDatabase
            val cursor = db.query(
                VideoHistoryDbHelper.TABLE_HISTORY,
                null,
                null,
                null,
                null,
                null,
                "${VideoHistoryDbHelper.COL_TIMESTAMP} DESC"
            )
            cursor.use { c ->
                while (c.moveToNext()) {
                    list.add(
                        VideoHistoryItem(
                            id = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_ID)),
                            pageUrl = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_PAGE_URL)),
                            videoUrl = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_VIDEO_URL)),
                            title = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_TITLE)),
                            positionMs = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_POSITION_MS)),
                            durationMs = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_DURATION_MS)),
                            serverName = c.getString(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_SERVER_NAME)),
                            timestamp = c.getLong(c.getColumnIndexOrThrow(VideoHistoryDbHelper.COL_TIMESTAMP))
                        )
                    )
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
        return list
    }

    fun deleteItem(context: Context, id: Long) {
        Thread {
            try {
                val db = getHelper(context).writableDatabase
                db.delete(
                    VideoHistoryDbHelper.TABLE_HISTORY,
                    "${VideoHistoryDbHelper.COL_ID} = ?",
                    arrayOf(id.toString())
                )
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }.start()
    }

    fun clearAll(context: Context) {
        Thread {
            try {
                val db = getHelper(context).writableDatabase
                db.delete(VideoHistoryDbHelper.TABLE_HISTORY, null, null)
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }.start()
    }
}

