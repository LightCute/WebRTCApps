package com.webrtc.console

import org.json.JSONObject

/** 服务端下发的信令事件。字段与 ws_signaling_client.cc 一一对应。 */
sealed class SignalEvent {
    data class Welcome(val id: Int) : SignalEvent()
    data class Roster(val peers: List<RosterPeer>) : SignalEvent()
    data class Call(val from: Int, val sdp: String) : SignalEvent()
    data class Answer(val from: Int, val sdp: String) : SignalEvent()
    data class Candidate(
        val from: Int,
        val candidate: String,
        val sdpMid: String,
        val sdpMLineIndex: Int
    ) : SignalEvent()
    data class Reoffer(val from: Int, val sdp: String) : SignalEvent()
    data class Leave(val from: Int) : SignalEvent()
    data class PeerGone(val from: Int) : SignalEvent()
    data class Error(val code: String, val msg: String) : SignalEvent()
    data class Message(val from: Int, val text: String) : SignalEvent()
    data class Unknown(val type: String) : SignalEvent()
}

/** WebSocket 信令 JSON 编解码（纯函数，便于 JVM 单测）。 */
object SignalingMessages {
    fun register(name: String): String =
        JSONObject().put("type", "register").put("name", name).toString()

    fun getRoster(): String = JSONObject().put("type", "get_roster").toString()

    fun leave(): String = JSONObject().put("type", "leave").toString()

    fun call(to: Int, sdp: String): String =
        JSONObject().put("type", "call").put("to", to).put("sdp", sdp).toString()

    fun answer(to: Int, sdp: String): String =
        JSONObject().put("type", "answer").put("to", to).put("sdp", sdp)
            .toString()

    fun reoffer(to: Int, sdp: String): String =
        JSONObject().put("type", "reoffer").put("to", to).put("sdp", sdp)
            .toString()

    fun candidate(
        to: Int,
        candidate: String,
        sdpMid: String,
        sdpMLineIndex: Int
    ): String = JSONObject()
        .put("type", "candidate").put("to", to).put("candidate", candidate)
        .put("sdpMid", sdpMid).put("sdpMLineIndex", sdpMLineIndex).toString()

    fun parse(text: String): SignalEvent? {
        val j = try {
            JSONObject(text)
        } catch (_: Exception) {
            return null
        }
        val type = j.optString("type", "")
        return when (type) {
            "welcome" -> SignalEvent.Welcome(j.optInt("id", 0))
            "roster" -> {
                val arr = j.optJSONArray("peers")
                val peers = ArrayList<RosterPeer>()
                if (arr != null) {
                    for (i in 0 until arr.length()) {
                        val p = arr.optJSONObject(i) ?: continue
                        peers.add(
                            RosterPeer(
                                p.optInt("id", 0),
                                p.optString("name", ""),
                                p.optString("state", "")
                            )
                        )
                    }
                }
                SignalEvent.Roster(peers)
            }
            "call" -> SignalEvent.Call(
                j.optInt("from", 0), j.optString("sdp", ""))
            "answer" -> SignalEvent.Answer(
                j.optInt("from", 0), j.optString("sdp", ""))
            "candidate" -> SignalEvent.Candidate(
                j.optInt("from", 0),
                j.optString("candidate", ""),
                j.optString("sdpMid", ""),
                j.optInt("sdpMLineIndex", 0)
            )
            "reoffer" -> SignalEvent.Reoffer(
                j.optInt("from", 0), j.optString("sdp", ""))
            "leave" -> SignalEvent.Leave(j.optInt("from", 0))
            "peer_gone" -> SignalEvent.PeerGone(j.optInt("from", 0))
            "error" -> SignalEvent.Error(
                j.optString("code", ""), j.optString("msg", ""))
            "message" -> SignalEvent.Message(
                j.optInt("from", 0), j.optString("text", ""))
            else -> SignalEvent.Unknown(type)
        }
    }
}
