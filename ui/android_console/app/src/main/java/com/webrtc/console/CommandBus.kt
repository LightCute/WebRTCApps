package com.webrtc.console

import android.util.Log

/**
 * 日志与调试入口。
 *
 * 注意：HarmonyOS 4.2 会拦截发往 App 的自定义广播
 * （BroadcastQueue: shouldPreventSendBroadcast），所以自动化命令改走
 * Activity intent（MainActivity singleTop + onNewIntent）：
 *
 *   adb shell am start -n com.webrtc.console/.MainActivity --es cmd dump
 */
object CommandBus {
    const val TAG = "WCCONSOLE"

    fun log(msg: String) = Log.i(TAG, msg)
}
