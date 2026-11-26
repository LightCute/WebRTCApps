package com.webrtc.console

import android.os.Handler
import android.os.Looper

/**
 * 机器人控制：10Hz 心跳、松手 stop、800ms ack 看门狗、急停。
 * 语义与 qt_console RobotController 对齐（x/z 为 -1000..1000）。
 */
class RobotController(
    private val state: AppState,
    private val send: (String) -> Boolean,
    private val log: (LogCategory, String) -> Unit
) {
    private val main = Handler(Looper.getMainLooper())
    private var enabled = false
    private var speed = 50
    private var axisX = 0
    private var axisZ = 0
    private var seq = 0
    private var lastAckSeq = -1
    private var lastAckAt = 0L
    private var moving = false

    private val tick = object : Runnable {
        override fun run() {
            if (!enabled) return
            val x = RobotProtocol.clamp(axisX * speed / 100)
            val z = RobotProtocol.clamp(axisZ * speed / 100)
            val now = System.currentTimeMillis()
            if (x == 0 && z == 0) {
                if (moving) {
                    sendStop("轴归零")
                }
            } else {
                if (lastAckSeq >= 0 && lastAckAt > 0 &&
                    now - lastAckAt > ACK_TIMEOUT_MS) {
                    log(LogCategory.ERROR,
                        "robot ack 超时 ${now - lastAckAt}ms，自动停止")
                    sendStop("ack 超时")
                    enabled = false
                    state.robotEnabled = false
                    return
                }
                moving = true
                state.robotX = x
                state.robotZ = z
                seq += 1
                state.robotSeq = seq
                if (!send(RobotProtocol.move(seq, x, z))) {
                    log(LogCategory.ERROR, "robot 发送失败（DC 未开）")
                }
            }
            main.postDelayed(this, TICK_MS)
        }
    }

    fun setEnabled(on: Boolean) {
        enabled = on
        state.robotEnabled = on
        if (on) {
            lastAckAt = System.currentTimeMillis()
            main.postDelayed(tick, TICK_MS)
        } else {
            main.removeCallbacks(tick)
            sendStop("关闭控制")
        }
    }

    fun setSpeed(percent: Int) {
        speed = percent.coerceIn(10, 100)
        state.robotSpeed = speed
    }

    /** 摇杆输入：x/z 为 -1000..1000（已经过死区/归一化）。 */
    fun setAxis(x: Int, z: Int) {
        axisX = RobotProtocol.clamp(x)
        axisZ = RobotProtocol.clamp(z)
        state.robotX = axisX
        state.robotZ = axisZ
    }

    fun emergencyStop() {
        axisX = 0
        axisZ = 0
        sendStop("急停")
    }

    fun onAck(ack: RobotProtocol.Ack) {
        if (ack.seq <= lastAckSeq) return
        lastAckSeq = ack.seq
        lastAckAt = System.currentTimeMillis()
        state.robotAck = ack.seq
        state.robotSerial = ack.serial
        if (!ack.ok) log(LogCategory.ERROR, "robot ack ${ack.seq} 失败")
    }

    fun onSerialEvent(ev: RobotProtocol.SerialEvent) {
        state.robotSerial = ev.open
        if (!ev.open && ev.error.isNotEmpty()) {
            log(LogCategory.ERROR, "robot 串口未打开: ${ev.error}")
        }
    }

    fun onDcClosed() {
        main.removeCallbacks(tick)
        moving = false
    }

    private fun sendStop(reason: String) {
        seq += 1
        state.robotSeq = seq
        state.robotX = 0
        state.robotZ = 0
        moving = false
        send(RobotProtocol.stop(seq))
        log(LogCategory.DC, "robot stop ($reason)")
    }

    companion object {
        private const val TICK_MS = 100L
        private const val ACK_TIMEOUT_MS = 800L
    }
}
