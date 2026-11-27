package com.webrtc.console

import org.json.JSONArray
import org.json.JSONObject

/**
 * chat DataChannel 上的远端控制信封（与 qt_console remote_protocol 一致）：
 *   请求 {"rc":{"v":1,"id":N,"op":"video.on","params":{...}}}
 *   回执 {"rc":{"v":1,"id":N,"ok":true,"code":...,"msg":...,"status":{...}}}
 *   事件 {"rc":{"v":1,"ev":"state","status":{...}}}
 */
object RemoteProtocol {
    const val VERSION = 1
    val DEGRADATION = listOf("balanced", "maintain_framerate",
        "maintain_resolution")
    val PROCESSING = listOf("aec", "ns", "agc")

    val OPS = setOf(
        "hello", "list", "status", "video.caps",
        "video.on", "video.off", "video.device", "video.profile",
        "video.bitrate", "video.framerate", "video.degradation",
        "video.keyframe",
        "audio.on", "audio.off", "audio.in", "audio.out",
        "audio.volume", "audio.speaker_mute", "audio.mic_mute",
        "audio.speaker_power", "audio.processing"
    )

    fun request(id: Int, op: String, params: JSONObject? = null): String {
        val rc = JSONObject().put("v", VERSION).put("id", id).put("op", op)
        if (params != null && params.length() > 0) rc.put("params", params)
        return JSONObject().put("rc", rc).toString()
    }

    fun parseEnvelope(text: String): JSONObject? {
        val root = try {
            JSONObject(text)
        } catch (_: Exception) {
            return null
        }
        if (!root.has("rc")) return null
        return root.optJSONObject("rc")
    }

    fun isRequest(rc: JSONObject): Boolean = rc.has("op")
    fun isResponse(rc: JSONObject): Boolean = rc.has("id") && !rc.has("op")
    fun isEvent(rc: JSONObject): Boolean = rc.has("ev")

    /** 参数校验：返回错误文案，合法返回 null（与 C++ BuildParams 对齐）。 */
    fun validate(op: String, params: JSONObject?): String? {
        if (op !in OPS) return "未知操作 $op"
        val p = params ?: JSONObject()
        return when (op) {
            "video.caps", "video.device", "audio.in", "audio.out" ->
                if (p.optString("id").isEmpty()) "缺少参数 id" else null
            "video.profile" -> if (p.optInt("width", 0) <= 0 ||
                p.optInt("height", 0) <= 0 || p.optInt("fps", 0) <= 0)
                "档位参数必须是正整数" else null
            "video.bitrate" -> if (p.optInt("kbps", 0) <= 0)
                "码率必须是正整数" else null
            "video.framerate" -> if (p.optInt("fps", 0) <= 0 ||
                p.optInt("fps", 0) > 120) "帧率必须在 1–120 之间" else null
            "video.degradation" ->
                if (p.optString("mode") !in DEGRADATION) "降级策略取值非法" else null
            "audio.volume" -> {
                val v = p.optInt("percent", -1)
                if (v < 0 || v > 100) "音量必须在 0–100 之间" else null
            }
            "audio.speaker_mute", "audio.mic_mute", "audio.speaker_power" ->
                if (!p.has("on") || p.opt("on") !is Boolean)
                    "参数 on 必须是布尔值" else null
            "audio.processing" -> {
                if (p.optString("flag") !in PROCESSING) "音频处理项必须是 aec/ns/agc"
                else if (!p.has("on") || p.opt("on") !is Boolean)
                    "参数 on 必须是布尔值" else null
            }
            else -> null
        }
    }

    /** 把回执/事件里的 status 合并进状态。 */
    fun applyStatus(status: JSONObject?, state: AppState) {
        if (status == null) return
        state.remoteReady = true
        state.remoteVideoOn = status.optBoolean("video_enabled",
            state.remoteVideoOn)
        state.remoteVideoDevice = status.optString("video_device_id",
            state.remoteVideoDevice)
        state.remoteWidth = status.optInt("width", state.remoteWidth)
        state.remoteHeight = status.optInt("height", state.remoteHeight)
        state.remoteFps = status.optInt("fps", state.remoteFps)
        state.remoteBitrateKbps = status.optInt("bitrate_kbps",
            state.remoteBitrateKbps)
        state.remoteEncodeFps = status.optInt("encode_fps",
            state.remoteEncodeFps)
        state.remoteDegradation = status.optString("degradation",
            state.remoteDegradation)
        state.remoteAudioOn = status.optBoolean("audio_enabled",
            state.remoteAudioOn)
        state.remoteAudioInId = status.optString("audio_device_id",
            state.remoteAudioInId)
        state.remoteAudioOutId = status.optString("audio_output_device_id",
            state.remoteAudioOutId)
        state.remoteVolume = status.optInt("speaker_volume", state.remoteVolume)
        state.remoteSpeakerMuted = status.optBoolean("speaker_muted",
            state.remoteSpeakerMuted)
        state.remoteMicMuted = status.optBoolean("mic_muted",
            state.remoteMicMuted)
        state.remoteSpeakerEnabled = status.optBoolean("speaker_enabled",
            state.remoteSpeakerEnabled)
        state.remoteAec = status.optBoolean("aec", state.remoteAec)
        state.remoteNs = status.optBoolean("ns", state.remoteNs)
        state.remoteAgc = status.optBoolean("agc", state.remoteAgc)
    }

    /** rc 的 list 回执：video_devices / audio_in / audio_out / status。 */
    fun applyDevices(rc: JSONObject, state: AppState) {
        rc.optJSONArray("video_devices")?.let { applyNamed(it,
            state.remoteVideoDevices) }
        rc.optJSONArray("audio_in")?.let { applyNamed(it,
            state.remoteAudioIn) }
        rc.optJSONArray("audio_out")?.let { applyNamed(it,
            state.remoteAudioOut) }
        applyStatus(rc.optJSONObject("status"), state)
    }

    /** rc 的 video.caps 回执：formats[].sizes[] → 档位列表。 */
    fun applyCaps(rc: JSONObject, state: AppState) {
        val out = ArrayList<RemoteProfile>()
        val formats = rc.optJSONArray("formats") ?: return
        for (i in 0 until formats.length()) {
            val f = formats.optJSONObject(i) ?: continue
            val sizes = f.optJSONArray("sizes") ?: continue
            for (j in 0 until sizes.length()) {
                val s = sizes.optJSONObject(j) ?: continue
                if (s.has("selectable") && !s.optBoolean("selectable")) continue
                val w = s.optInt("width")
                val h = s.optInt("height")
                val fpsArr = s.optJSONArray("fps")
                if (fpsArr != null && fpsArr.length() > 0) {
                    for (k in 0 until fpsArr.length()) {
                        out.add(RemoteProfile(w, h, fpsArr.optInt(k)))
                    }
                } else {
                    out.add(RemoteProfile(w, h, 30))
                }
            }
        }
        state.remoteProfiles.clear()
        state.remoteProfiles.addAll(ProfileUtil.standardize(out))
    }

    private fun applyNamed(arr: JSONArray, dst: MutableList<NamedId>) {
        dst.clear()
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            dst.add(NamedId(o.optString("id"), o.optString("name")))
        }
    }
}
