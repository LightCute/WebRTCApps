package com.webrtc.console

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import java.io.File
import java.io.FileOutputStream

/** 首页设备卡片缩略图：通话中抓远端帧存成 <设备名>.jpg。 */
class ThumbStore(private val ctx: Context) {
    private val dir: File = File(ctx.filesDir, "thumbs").apply { mkdirs() }

    /** 每次保存自增，供首页判断是否需要重建。 */
    @Volatile var version: Int = 0
        private set

    fun safeName(name: String): String =
        name.replace(Regex("[^A-Za-z0-9._-]"), "_").ifEmpty { "peer" }

    fun file(name: String): File = File(dir, safeName(name) + ".jpg")

    fun has(name: String): Boolean = file(name).exists()

    fun save(name: String, bmp: Bitmap) {
        try {
            FileOutputStream(file(name)).use {
                bmp.compress(Bitmap.CompressFormat.JPEG, 75, it)
            }
            version++
        } catch (_: Exception) {
        }
    }

    fun load(name: String): Bitmap? = try {
        BitmapFactory.decodeFile(file(name).path)
    } catch (_: Exception) {
        null
    }
}
