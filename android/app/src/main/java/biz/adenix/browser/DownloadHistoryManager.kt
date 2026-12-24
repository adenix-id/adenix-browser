package biz.adenix.browser

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import java.io.File

data class DownloadHistoryItem(
    val id: Long,
    val filename: String,
    val filePath: String,
    val fileSize: Long,
    val mimeType: String,
    val url: String,
    val timestamp: Long
)

class DownloadHistoryManager(
    context: Context,
    dbName: String = DB_NAME
) : SQLiteOpenHelper(context, dbName, null, DB_VERSION) {

    companion object {
        private const val DB_NAME = "adenix_downloads.db"
        private const val DB_VERSION = 1
        private const val TABLE_DOWNLOADS = "downloads"

        private const val COL_ID = "id"
        private const val COL_FILENAME = "filename"
        private const val COL_FILE_PATH = "file_path"
        private const val COL_FILE_SIZE = "file_size"
        private const val COL_MIME_TYPE = "mime_type"
        private const val COL_URL = "url"
        private const val COL_TIMESTAMP = "timestamp"

        @Volatile
        private var instance: DownloadHistoryManager? = null
        @Volatile
        private var currentDbName: String? = null

        fun getInstance(context: Context): DownloadHistoryManager {
            val targetDb = ProfileManager.getDownloadsDbName(context)
            val existing = instance
            if (existing != null && currentDbName == targetDb) return existing
            return synchronized(this) {
                val cur = instance
                if (cur != null && currentDbName == targetDb) {
                    cur
                } else {
                    try { cur?.close() } catch (_: Exception) {}
                    currentDbName = targetDb
                    DownloadHistoryManager(context.applicationContext, targetDb).also { instance = it }
                }
            }
        }

        fun addDownload(
            context: Context,
            filename: String,
            filePath: String,
            fileSize: Long,
            mimeType: String,
            url: String
        ): Long {
            return try {
                val db = getInstance(context).writableDatabase
                val values = ContentValues().apply {
                    put(COL_FILENAME, filename)
                    put(COL_FILE_PATH, filePath)
                    put(COL_FILE_SIZE, fileSize)
                    put(COL_MIME_TYPE, mimeType)
                    put(COL_URL, url)
                    put(COL_TIMESTAMP, System.currentTimeMillis())
                }
                db.insertWithOnConflict(TABLE_DOWNLOADS, null, values, SQLiteDatabase.CONFLICT_REPLACE)
            } catch (e: Exception) {
                e.printStackTrace()
                -1L
            }
        }

        fun getDownloads(context: Context, query: String? = null): List<DownloadHistoryItem> {
            val list = mutableListOf<DownloadHistoryItem>()
            try {
                val db = getInstance(context).readableDatabase
                val cursor = if (query.isNullOrBlank()) {
                    db.query(
                        TABLE_DOWNLOADS,
                        null,
                        null,
                        null,
                        null,
                        null,
                        "$COL_TIMESTAMP DESC",
                        "200"
                    )
                } else {
                    val pattern = "%${query.trim()}%"
                    db.query(
                        TABLE_DOWNLOADS,
                        null,
                        "$COL_FILENAME LIKE ? OR $COL_URL LIKE ?",
                        arrayOf(pattern, pattern),
                        null,
                        null,
                        "$COL_TIMESTAMP DESC",
                        "200"
                    )
                }

                cursor.use { c ->
                    val idxId = c.getColumnIndexOrThrow(COL_ID)
                    val idxFilename = c.getColumnIndexOrThrow(COL_FILENAME)
                    val idxPath = c.getColumnIndexOrThrow(COL_FILE_PATH)
                    val idxSize = c.getColumnIndexOrThrow(COL_FILE_SIZE)
                    val idxMime = c.getColumnIndexOrThrow(COL_MIME_TYPE)
                    val idxUrl = c.getColumnIndexOrThrow(COL_URL)
                    val idxTime = c.getColumnIndexOrThrow(COL_TIMESTAMP)

                    while (c.moveToNext()) {
                        list.add(
                            DownloadHistoryItem(
                                id = c.getLong(idxId),
                                filename = c.getString(idxFilename) ?: "download",
                                filePath = c.getString(idxPath) ?: "",
                                fileSize = c.getLong(idxSize),
                                mimeType = c.getString(idxMime) ?: "application/octet-stream",
                                url = c.getString(idxUrl) ?: "",
                                timestamp = c.getLong(idxTime)
                            )
                        )
                    }
                }
            } catch (e: Exception) {
                e.printStackTrace()
            }
            return list
        }

        fun deleteDownload(context: Context, id: Long, deleteFileFromStorage: Boolean = false): Boolean {
            return try {
                val db = getInstance(context).writableDatabase
                if (deleteFileFromStorage) {
                    val cursor = db.query(TABLE_DOWNLOADS, arrayOf(COL_FILE_PATH), "$COL_ID = ?", arrayOf(id.toString()), null, null, null)
                    cursor.use { c ->
                        if (c.moveToFirst()) {
                            val path = c.getString(0)
                            if (!path.isNullOrBlank()) {
                                try { File(path).delete() } catch (_: Exception) {}
                            }
                        }
                    }
                }
                db.delete(TABLE_DOWNLOADS, "$COL_ID = ?", arrayOf(id.toString())) > 0
            } catch (e: Exception) {
                e.printStackTrace()
                false
            }
        }

        fun clearAll(context: Context) {
            try {
                val db = getInstance(context).writableDatabase
                db.delete(TABLE_DOWNLOADS, null, null)
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }
    }

    override fun onCreate(db: SQLiteDatabase) {
        db.execSQL(
            """
            CREATE TABLE IF NOT EXISTS $TABLE_DOWNLOADS (
                $COL_ID INTEGER PRIMARY KEY AUTOINCREMENT,
                $COL_FILENAME TEXT NOT NULL,
                $COL_FILE_PATH TEXT,
                $COL_FILE_SIZE INTEGER DEFAULT 0,
                $COL_MIME_TYPE TEXT,
                $COL_URL TEXT,
                $COL_TIMESTAMP INTEGER NOT NULL
            )
            """.trimIndent()
        )
    }

    override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) {
        db.execSQL("DROP TABLE IF EXISTS $TABLE_DOWNLOADS")
        onCreate(db)
    }
}

