package com.webrtc.console

import org.json.JSONObject

/**
 * DataChannel 字幕协议（与 Qt remote_controller 侧保持一致）：
 *   {"cap":{"v":1,"seq":N,"text":"...","kind":"text|asr"}}
 * - kind=text：用户输入的字幕，接收方显示在视频页顶部；
 * - kind=asr：对端对"我"说话的识别回显，接收方显示在视频页底部。
 */
object CaptionProtocol {
    const val VERSION = 1
    const val MAX_CHARS = 200

    data class Caption(val seq: Int, val text: String, val kind: String)

    fun build(seq: Int, text: String, kind: String = "text"): String {
        val cap = JSONObject()
            .put("v", VERSION)
            .put("seq", seq)
            .put("text", sanitize(text))
            .put("kind", kind)
        return JSONObject().put("cap", cap).toString()
    }

    fun parse(raw: String): Caption? {
        val root = try {
            JSONObject(raw)
        } catch (_: Exception) {
            return null
        }
        val cap = root.optJSONObject("cap") ?: return null
        if (cap.optInt("v", 0) != VERSION) return null
        val text = sanitize(cap.optString("text", ""))
        if (text.isEmpty()) return null
        return Caption(
            cap.optInt("seq", 0), text,
            cap.optString("kind", "text").ifEmpty { "text" })
    }

    /** 单行展示：换行/制表折叠为空格，截断到 200 字。 */
    fun sanitize(text: String): String =
        text.replace('\n', ' ').replace('\r', ' ').replace('\t', ' ')
            .trim().take(MAX_CHARS)
}
