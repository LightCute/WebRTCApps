package com.webrtc.console

import android.content.Context
import android.util.Log
import org.json.JSONObject
import java.io.File

/**
 * 调试开关：由 files/debug.json 控制，缺省全关，不影响正式行为。
 *
 * 例：
 *   {"frame_trace": true, "trace_every": 3, "decoder": "sw", "codec_pref": "h264"}
 *
 * decoder: auto | sw | hw
 * codec_pref: auto | h264 | h265
 */
object SessionDebug {
    private const val TAG = "WC_DBG"

    @Volatile var frameTrace = false
    @Volatile var traceEvery = 3
    @Volatile var decoder = "auto"
    @Volatile var codecPref = "auto"
    /** 非空时强制指定 MediaCodec 名称（调试）。 */
    @Volatile var forceCodec = ""
    /** 每秒把 state/events 写盘（主线程 IO）。调试时可关闭对照。 */
    @Volatile var persistLoop = true

    fun load(context: Context) {
        runCatching {
            val f = File(context.filesDir, "debug.json")
            if (!f.exists()) return
            val o = JSONObject(f.readText())
            frameTrace = o.optBoolean("frame_trace", false)
            traceEvery = o.optInt("trace_every", 3).coerceIn(1, 60)
            decoder = o.optString("decoder", "auto")
            codecPref = o.optString("codec_pref", "auto")
            forceCodec = o.optString("force_codec", "")
            persistLoop = o.optBoolean("persist_loop", true)
        }.onFailure { Log.w(TAG, "load debug.json failed", it) }
        Log.i(TAG, "frame_trace=$frameTrace every=$traceEvery " +
            "decoder=$decoder codec_pref=$codecPref persist=$persistLoop")
    }
}
