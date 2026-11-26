package com.webrtc.console

import android.util.Log

/** 日志分类，与 PC 控制台的筛选一致。 */
enum class LogCategory(val label: String) {
    CONNECTION("连接"),
    SIGNAL("信令"),
    DC("DC"),
    MEDIA("媒体"),
    ERROR("错误")
}

/**
 * 环形事件日志（最多 500 条），供 UI 分类筛选和 state.json 计数。
 */
object EventLog {
    data class Entry(val at: Long, val cat: LogCategory, val text: String)

    private const val CAPACITY = 500
    private val buffer = ArrayDeque<Entry>()
    private val counts = IntArray(LogCategory.values().size)

    fun add(cat: LogCategory, text: String) {
        val entry = Entry(System.currentTimeMillis(), cat, text)
        synchronized(this) {
            buffer.addLast(entry)
            counts[cat.ordinal]++
            while (buffer.size > CAPACITY) buffer.removeFirst()
        }
        Log.i(CommandBus.TAG, "[${cat.label}] $text")
    }

    fun entries(cat: LogCategory? = null, limit: Int = 200): List<String> {
        synchronized(this) {
            val src = if (cat == null) buffer else buffer.filter { it.cat == cat }
            return src.takeLast(limit).map { format(it) }
        }
    }

    fun count(cat: LogCategory): Int = synchronized(this) { counts[cat.ordinal] }

    private fun format(e: Entry): String {
        val t = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.US)
            .format(java.util.Date(e.at))
        return "$t [${e.cat.label}] ${e.text}"
    }
}
