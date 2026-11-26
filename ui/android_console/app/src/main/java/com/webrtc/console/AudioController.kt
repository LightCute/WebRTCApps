package com.webrtc.console

import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioManager

/**
 * 本端音频设备/音量/静音。AEC/NS/AGC 按约定不在 P2 实现。
 * 设备 id 用 AudioDeviceInfo.id 的字符串形式，UI 显示 productName。
 */
class AudioController(
    private val context: Context,
    private val log: (LogCategory, String) -> Unit
) {
    private val manager =
        context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    private var savedVolume = -1

    fun inputDevices(): List<NamedId> = manager.getDevices(
        AudioManager.GET_DEVICES_INPUTS).map { NamedId(it.id.toString(), name(it)) }

    fun outputDevices(): List<NamedId> = manager.getDevices(
        AudioManager.GET_DEVICES_OUTPUTS).map { NamedId(it.id.toString(), name(it)) }

    /** 手机默认听筒，通话默认用扬声器更符合控制台场景。 */
    fun defaultOutputId(): String {
        val devices = manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS)
        val speaker =
            devices.firstOrNull { it.type == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER }
        return (speaker ?: devices.firstOrNull())?.id?.toString() ?: ""
    }

    fun communicateDevice(id: String, output: Boolean): Boolean {
        val deviceId = id.toIntOrNull() ?: return false
        val type = if (output) AudioManager.GET_DEVICES_OUTPUTS
        else AudioManager.GET_DEVICES_INPUTS
        val target = manager.getDevices(type).firstOrNull { it.id == deviceId }
        if (target == null) {
            log(LogCategory.ERROR, "音频设备不存在: $id")
            return false
        }
        return try {
            manager.setCommunicationDevice(target)
        } catch (e: Exception) {
            log(LogCategory.ERROR, "切换音频设备失败: ${e.message}")
            false
        }
    }

    fun setVolumePercent(percent: Int) {
        val max = manager.getStreamMaxVolume(AudioManager.STREAM_VOICE_CALL)
        val value = (percent.coerceIn(0, 100) * max + 50) / 100
        manager.setStreamVolume(AudioManager.STREAM_VOICE_CALL, value, 0)
        manager.setStreamVolume(AudioManager.STREAM_MUSIC, value, 0)
        log(LogCategory.MEDIA, "音量 $percent% (stream $value/$max)")
    }

    fun volumePercent(): Int {
        val max = manager.getStreamMaxVolume(AudioManager.STREAM_VOICE_CALL)
        if (max <= 0) return 0
        val value = manager.getStreamVolume(AudioManager.STREAM_VOICE_CALL)
        return value * 100 / max
    }

    fun setMicMuted(muted: Boolean): Boolean = try {
        manager.isMicrophoneMute = muted
        true
    } catch (e: Exception) {
        log(LogCategory.ERROR, "麦克风静音失败: ${e.message}")
        false
    }

    fun setSpeakerMuted(muted: Boolean) {
        val stream = AudioManager.STREAM_VOICE_CALL
        if (muted) {
            if (savedVolume < 0) savedVolume = manager.getStreamVolume(stream)
            manager.setStreamVolume(stream, 0, 0)
            manager.setStreamVolume(AudioManager.STREAM_MUSIC, 0, 0)
        } else {
            val max = manager.getStreamMaxVolume(stream)
            val v = if (savedVolume >= 0) savedVolume else max / 2
            manager.setStreamVolume(stream, v, 0)
            manager.setStreamVolume(AudioManager.STREAM_MUSIC, v, 0)
            savedVolume = -1
        }
    }

    fun startCommunicationMode() {
        manager.mode = AudioManager.MODE_IN_COMMUNICATION
        manager.isSpeakerphoneOn = true
    }

    fun stopCommunicationMode() {
        manager.mode = AudioManager.MODE_NORMAL
    }

    private fun name(device: AudioDeviceInfo): String {
        val type = when (device.type) {
            AudioDeviceInfo.TYPE_BUILTIN_MIC -> "内置麦克风"
            AudioDeviceInfo.TYPE_BUILTIN_SPEAKER -> "扬声器"
            AudioDeviceInfo.TYPE_BUILTIN_EARPIECE -> "听筒"
            AudioDeviceInfo.TYPE_WIRED_HEADSET -> "有线耳机"
            AudioDeviceInfo.TYPE_WIRED_HEADPHONES -> "有线耳机"
            AudioDeviceInfo.TYPE_BLUETOOTH_SCO -> "蓝牙 SCO"
            AudioDeviceInfo.TYPE_BLUETOOTH_A2DP -> "蓝牙 A2DP"
            AudioDeviceInfo.TYPE_USB_HEADSET -> "USB 耳机"
            else -> "音频设备"
        }
        return "$type #${device.id}"
    }
}
