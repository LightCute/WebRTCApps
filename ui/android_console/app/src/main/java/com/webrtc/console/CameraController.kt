package com.webrtc.console

import android.content.Context
import android.graphics.SurfaceTexture
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraManager
import android.util.Size
import org.webrtc.Camera2Enumerator

/** 安卓摄像头枚举与档位（以设备实际支持的尺寸/帧率为准）。 */
class CameraController(private val context: Context) {

    fun devices(): List<NamedId> {
        val enumerator = Camera2Enumerator(context)
        return enumerator.deviceNames.map { name ->
            NamedId(name, friendlyName(name))
        }
    }

    /** 默认摄像头：优先前置，设备没有前置时退回第一个。 */
    fun frontDevice(): NamedId? {
        val enumerator = Camera2Enumerator(context)
        val front = enumerator.deviceNames.firstOrNull {
            enumerator.isFrontFacing(it)
        }
        if (front != null) return NamedId(front, friendlyName(front))
        return devices().firstOrNull()
    }

    fun profiles(deviceName: String): List<RemoteProfile> {
        val manager =
            context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
        val id = cameraId(deviceName) ?: return emptyList()
        val chars = try {
            manager.getCameraCharacteristics(id)
        } catch (_: Exception) {
            return emptyList()
        }
        val config = chars.get(
            CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP) ?: return emptyList()
        val out = ArrayList<RemoteProfile>()
        val sizes = config.getOutputSizes(SurfaceTexture::class.java)
            ?: return fallbackProfiles()
        for (size in sizes.sortedByDescending { it.width * it.height }) {
            // 太小的档位没有意义；上限交给相机本身。
            if (size.width < 320 || size.height < 240) continue
            for (fps in listOf(30, 15)) {
                val clamped = Size(size.width, size.height)
                val minNs = try {
                    config.getOutputMinFrameDuration(
                        SurfaceTexture::class.java, clamped)
                } catch (_: Exception) {
                    0L
                }
                if (minNs > 0 && minNs <= 1_000_000_000L / fps) {
                    out.add(RemoteProfile(size.width, size.height, fps))
                }
            }
        }
        if (out.isEmpty()) return fallbackProfiles()
        return ProfileUtil.standardize(out)
    }

    fun defaultProfile(deviceName: String): RemoteProfile? {
        val list = profiles(deviceName)
        return list.firstOrNull { it.width == 1280 && it.height == 720 && it.fps == 30 }
            ?: list.firstOrNull { it.width == 640 && it.height == 480 }
            ?: list.firstOrNull()
    }

    private fun fallbackProfiles(): List<RemoteProfile> =
        ProfileUtil.standardize(listOf(
            RemoteProfile(1280, 720, 30),
            RemoteProfile(640, 480, 30)
        ))

    private fun cameraId(deviceName: String): String? {
        val enumerator = Camera2Enumerator(context)
        if (!enumerator.isFrontFacing(deviceName) &&
            !enumerator.isBackFacing(deviceName)) {
            return deviceName.takeIf { it.all(Char::isDigit) }
        }
        // Camera2Enumerator 按名字顺序对应 CameraManager 列表。
        val manager =
            context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
        val ids = try {
            manager.cameraIdList.toList()
        } catch (_: Exception) {
            return null
        }
        val index = enumerator.deviceNames.indexOf(deviceName)
        return ids.getOrNull(index)
    }

    private fun friendlyName(deviceName: String): String {
        val enumerator = Camera2Enumerator(context)
        return when {
            enumerator.isFrontFacing(deviceName) -> "前置摄像头"
            enumerator.isBackFacing(deviceName) -> "后置摄像头"
            else -> deviceName
        }
    }
}
