package com.webrtc.console

import org.json.JSONObject

/**
 * 机器人串口控制的 DataChannel 信封（与 qt_console robot_protocol 一致）：
 *   请求 {"robot":{"v":1,"seq":N,"type":"move","x":..,"z":..}} / type=stop
 *   回执 {"robot":{"v":1,"ack":N,"ok":bool,"serial":bool}}
 *   事件 {"robot":{"v":1,"ev":"serial","open":bool,"path":"..","error":".."}}
 */
object RobotProtocol {
    const val VERSION = 1
    const val MAX_AXIS = 1000

    data class Move(val seq: Int, val x: Int, val z: Int)

    fun clamp(value: Int): Int = value.coerceIn(-MAX_AXIS, MAX_AXIS)

    fun move(seq: Int, x: Int, z: Int): String {
        val robot = JSONObject().put("v", VERSION).put("seq", seq)
            .put("type", "move").put("x", clamp(x)).put("z", clamp(z))
        return JSONObject().put("robot", robot).toString()
    }

    fun stop(seq: Int): String {
        val robot = JSONObject().put("v", VERSION).put("seq", seq)
            .put("type", "stop")
        return JSONObject().put("robot", robot).toString()
    }

    fun parseEnvelope(text: String): JSONObject? {
        val root = try {
            JSONObject(text)
        } catch (_: Exception) {
            return null
        }
        if (!root.has("robot")) return null
        return root.optJSONObject("robot")
    }

    fun isAck(robot: JSONObject): Boolean = robot.has("ack")
    fun isEvent(robot: JSONObject): Boolean = robot.has("ev")

    data class Ack(val seq: Int, val ok: Boolean, val serial: Boolean)

    fun parseAck(robot: JSONObject): Ack? {
        if (!isAck(robot)) return null
        return Ack(robot.optInt("ack", -1),
            robot.optBoolean("ok", false),
            robot.optBoolean("serial", false))
    }

    data class SerialEvent(val open: Boolean, val path: String, val error: String)

    fun parseEvent(robot: JSONObject): SerialEvent? {
        if (!isEvent(robot)) return null
        return SerialEvent(robot.optBoolean("open", false),
            robot.optString("path", ""), robot.optString("error", ""))
    }
}
