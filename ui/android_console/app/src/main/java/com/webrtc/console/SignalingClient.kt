package com.webrtc.console

import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import java.util.concurrent.TimeUnit

/**
 * 云端 WebSocket 信令：协议与 webrtc_client 的 ws_signaling_client.cc 一致。
 * 回调在 OkHttp 线程触发，调用方负责切回主线程。
 */
class SignalingClient(private val listener: Listener) {
    interface Listener {
        fun onEvent(event: SignalEvent)
        fun onDisconnected(reason: String)
    }

    private val http = OkHttpClient.Builder()
        .pingInterval(20, TimeUnit.SECONDS)
        .build()

    @Volatile private var socket: WebSocket? = null
    @Volatile private var registeredName: String = ""
    @Volatile private var closing = false

    fun connect(server: String, name: String): Boolean {
        close()
        closing = false
        registeredName = name
        val (host, port) = parseServer(server)
        val url = "ws://$host:$port/"
        CommandBus.log("signaling connect $url name=$name")
        val req = Request.Builder().url(url).build()
        socket = http.newWebSocket(req, object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                webSocket.send(SignalingMessages.register(registeredName))
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                val ev = SignalingMessages.parse(text)
                if (ev == null) {
                    CommandBus.log("signaling bad json: $text")
                    return
                }
                listener.onEvent(ev)
            }

            override fun onFailure(
                webSocket: WebSocket,
                t: Throwable,
                response: Response?
            ) {
                if (closing) return
                CommandBus.log("signaling failure: ${t.message}")
                listener.onDisconnected(t.message ?: "failure")
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                if (closing || reason == "bye") return
                CommandBus.log("signaling closed: $code $reason")
                listener.onDisconnected(reason)
            }
        })
        return true
    }

    fun send(text: String): Boolean {
        val s = socket ?: return false
        return s.send(text)
    }

    fun close() {
        closing = true
        socket?.close(1000, "bye")
        socket = null
    }

    private fun parseServer(server: String): Pair<String, Int> {
        val trimmed = server.trim().removePrefix("ws://").removeSuffix("/")
        val parts = trimmed.split(":")
        val host = parts[0].ifEmpty { "127.0.0.1" }
        val port = parts.getOrNull(1)?.toIntOrNull() ?: 8888
        return host to port
    }
}
