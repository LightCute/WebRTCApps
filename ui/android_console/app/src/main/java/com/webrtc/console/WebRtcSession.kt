package com.webrtc.console

import android.content.Context
import android.os.Handler
import android.os.Looper
import org.webrtc.Camera2Enumerator
import org.webrtc.CameraVideoCapturer
import org.webrtc.DataChannel
import org.webrtc.DefaultVideoDecoderFactory
import org.webrtc.DefaultVideoEncoderFactory
import org.webrtc.EglBase
import org.webrtc.IceCandidate
import org.webrtc.MediaConstraints
import org.webrtc.MediaStream
import org.webrtc.MediaStreamTrack
import org.webrtc.PeerConnection
import org.webrtc.PeerConnectionFactory
import org.webrtc.RTCStatsCollectorCallback
import org.webrtc.RTCStatsReport
import org.webrtc.RendererCommon
import org.webrtc.RtpParameters
import org.webrtc.RtpTransceiver
import org.webrtc.SdpObserver
import org.webrtc.SessionDescription
import org.webrtc.SurfaceTextureHelper
import org.webrtc.SurfaceViewRenderer
import org.webrtc.VideoSource
import org.webrtc.VideoTrack
import org.webrtc.AudioSource
import org.webrtc.AudioTrack
import org.webrtc.audio.JavaAudioDeviceModule
import java.nio.ByteBuffer

/**
 * 通话会话：PeerConnection + chat DataChannel + 双向音视频 + 统计。
 * 重协商规则与 PC 引擎一致：首次 offer 由 MainActivity 发 call，通话中发 reoffer。
 */
class WebRtcSession(
    private val context: Context,
    private val listener: Listener
) {
    interface Listener {
        fun onLocalSdp(type: String, sdp: String)  // offer|reoffer|answer
        fun onIceCandidate(candidate: IceCandidate)
        fun onIceState(state: String)
        fun onDcState(state: String)
        fun onDcMessage(text: String)
        fun onRemoteVideo(track: VideoTrack)
        fun onFirstFrame(width: Int, height: Int)
        fun onVideoStats(inner: Inbound, outer: Outbound)
        fun onAudioStats(inboundPackets: Long, outboundPackets: Long,
                         level: Double)
        fun onLog(cat: LogCategory, msg: String)
    }

    data class Inbound(
        val codec: String, val width: Int, val height: Int,
        val framesDecoded: Long, val fps: Double)

    data class Outbound(
        val codec: String, val width: Int, val height: Int,
        val framesEncoded: Long, val fps: Double)

    val eglBase: EglBase = EglBase.create()
    val eglContext: EglBase.Context get() = eglBase.eglBaseContext

    private var factory: PeerConnectionFactory? = null
    private var pc: PeerConnection? = null
    private var dc: DataChannel? = null
    private var renderer: SurfaceViewRenderer? = null
    private var localRenderer: SurfaceViewRenderer? = null
    private var remoteTrack: VideoTrack? = null
    private val main = Handler(Looper.getMainLooper())
    private var statsLoop: Runnable? = null
    @Volatile private var disposed = false
    @Volatile private var localSinkAdded = false

    private var capturer: CameraVideoCapturer? = null
    private var captureHelper: SurfaceTextureHelper? = null
    private var videoSource: VideoSource? = null
    private var videoTrack: VideoTrack? = null
    private var audioSource: AudioSource? = null
    private var audioTrack: AudioTrack? = null
    private val pendingCandidates = ArrayList<IceCandidate>()
    @Volatile private var remoteDescriptionSet = false

    private val factoryInit = PeerConnectionFactory.InitializationOptions
        .builder(context)
        .createInitializationOptions()

    fun start(view: SurfaceViewRenderer, local: SurfaceViewRenderer?,
              iceMode: String) {
        renderer = view
        localRenderer = local
        view.init(eglContext, firstFrameEvents)
        local?.init(eglContext, null)
        PeerConnectionFactory.initialize(factoryInit)
        val adm = JavaAudioDeviceModule.builder(context)
            .setUseHardwareAcousticEchoCanceler(false)
            .setUseHardwareNoiseSuppressor(false)
            .createAudioDeviceModule()
        factory = PeerConnectionFactory.builder()
            .setVideoDecoderFactory(DefaultVideoDecoderFactory(eglContext))
            .setVideoEncoderFactory(
                DefaultVideoEncoderFactory(eglContext, true, true))
            .setAudioDeviceModule(adm)
            .createPeerConnectionFactory()
        startStatsLoop()
        this.iceMode = iceMode
    }

    private var iceMode = "relay"

    private fun createConnection(): PeerConnection? {
        val f = factory ?: return null
        val config = PeerConnection.RTCConfiguration(iceServers()).apply {
            iceTransportsType = if (iceMode == "auto")
                PeerConnection.IceTransportsType.ALL
            else PeerConnection.IceTransportsType.RELAY
            continualGatheringPolicy =
                PeerConnection.ContinualGatheringPolicy.GATHER_CONTINUALLY
        }
        val connection = f.createPeerConnection(config, observer) ?: return null
        pc = connection
        remoteDescriptionSet = false
        dc = connection.createDataChannel("chat", DataChannel.Init())
            .also { observeDc(it) }
        return connection
    }

    /** 首轮呼叫：建立 PC + DC + recvonly 视频 transceiver，然后发 offer。 */
    fun startCall(): Boolean {
        closePeerConnection()
        pendingCandidates.clear()
        val connection = createConnection() ?: return false
        val transceiver = connection.addTransceiver(
            MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO,
            RtpTransceiver.RtpTransceiverInit(
                RtpTransceiver.RtpTransceiverDirection.RECV_ONLY))
        preferH265(transceiver)
        if (videoTrack != null || audioTrack != null) {
            addTracksToPc()
        }
        createOffer(renegotiation = false)
        return true
    }

    /** 被叫：建立 PC + DC，然后对远端 offer 应答。 */
    fun startAnswer(sdp: String): Boolean {
        closePeerConnection()
        if (createConnection() == null) return false
        if (videoTrack != null || audioTrack != null) addTracksToPc()
        answerToOffer(sdp)
        return true
    }

    fun answerToOffer(sdp: String) {
        val connection = pc ?: return
        connection.setRemoteDescription(object : SimpleSdpObserver() {
            override fun onSetSuccess() {
                remoteDescriptionSet = true
                flushCandidates()
                connection.createAnswer(object : SimpleSdpObserver() {
                    override fun onCreateSuccess(desc: SessionDescription) {
                        connection.setLocalDescription(
                            object : SimpleSdpObserver() {
                                override fun onSetSuccess() {
                                    listener.onLocalSdp(
                                        "answer", desc.description)
                                }
                            }, desc)
                    }
                }, MediaConstraints())
            }

            override fun onSetFailure(err: String?) {
                listener.onLog(LogCategory.ERROR, "setRemote(offer) failed: $err")
            }
        }, SessionDescription(SessionDescription.Type.OFFER, sdp))
    }

    fun setRemoteAnswer(sdp: String) {
        pc?.setRemoteDescription(object : SimpleSdpObserver() {
            override fun onSetSuccess() {
                remoteDescriptionSet = true
                flushCandidates()
            }

            override fun onSetFailure(err: String?) {
                listener.onLog(LogCategory.ERROR, "setRemote(answer) failed: $err")
            }
        }, SessionDescription(SessionDescription.Type.ANSWER, sdp))
    }

    fun addRemoteCandidate(candidate: IceCandidate) {
        val connection = pc
        if (connection == null || !remoteDescriptionSet) {
            pendingCandidates.add(candidate)
            return
        }
        connection.addIceCandidate(candidate)
    }

    private fun flushCandidates() {
        val connection = pc ?: return
        val list = ArrayList(pendingCandidates)
        pendingCandidates.clear()
        for (c in list) connection.addIceCandidate(c)
    }

    fun sendDc(text: String): Boolean {
        val channel = dc ?: return false
        if (channel.state() != DataChannel.State.OPEN) return false
        return channel.send(DataChannel.Buffer(
            ByteBuffer.wrap(text.toByteArray(Charsets.UTF_8)), false))
    }

    // ------------------------------------------------------------ 本端视频

    fun startCamera(device: String, width: Int, height: Int, fps: Int): Boolean {
        val f = factory ?: return false
        stopCamera()
        val enumerator = Camera2Enumerator(context)
        val c = enumerator.createCapturer(device, null)
        if (c == null) {
            listener.onLog(LogCategory.ERROR, "打开摄像头失败: $device")
            return false
        }
        val helper = SurfaceTextureHelper.create("CaptureThread", eglContext)
        val source = f.createVideoSource(c.isScreencast)
        c.initialize(helper, context, source.capturerObserver)
        try {
            c.startCapture(width, height, fps)
        } catch (e: Exception) {
            listener.onLog(LogCategory.ERROR, "startCapture 失败: ${e.message}")
            c.dispose()
            helper.dispose()
            source.dispose()
            return false
        }
        capturer = c
        captureHelper = helper
        videoSource = source
        videoTrack = f.createVideoTrack("camera0", source)
        pc?.let { connection ->
            // 复用已有的 recvonly 视频 transceiver（单条 m=video），但
            // takeOwnership=false：sink 由本类管理，避免 sender 提前 dispose。
            val existing = connection.transceivers.firstOrNull {
                it.mediaType == MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO &&
                    it.sender.track() == null
            }
            if (existing != null) {
                existing.sender.setTrack(videoTrack, false)
                existing.direction = RtpTransceiver.RtpTransceiverDirection.SEND_RECV
            } else {
                connection.addTrack(videoTrack)
            }
            preferH265OnVideoTransceivers()
            createOffer(renegotiation = true)
        }
        val live = (pc?.senders?.firstOrNull { it.track() != null }?.track()
            as? VideoTrack) ?: videoTrack
        if (live != null) {
            runCatching {
                localRenderer?.let { live.addSink(it) }
                if (remoteTrack == null) renderer?.let { live.addSink(it) }
                localSinkAdded = true
            }.onFailure {
                listener.onLog(LogCategory.ERROR, "addSink 失败: ${it.message}")
            }
        }
        listener.onLog(LogCategory.MEDIA, "摄像头启动 $device ${width}x$height@$fps")
        return true
    }

    fun stopCamera() {
        val track = videoTrack
        videoTrack = null
        if (track != null) {
            localRenderer?.let { r -> track.removeSink(r) }
            pc?.let { connection ->
                val transceiver = connection.transceivers.firstOrNull { t ->
                    t.sender.track() === track
                }
                var ownedBySender = false
                if (transceiver != null) {
                    ownedBySender = true
                    transceiver.sender.setTrack(null, false)
                    transceiver.direction =
                        RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
                } else {
                    connection.senders.firstOrNull { s -> s.track() === track }
                        ?.let { s -> connection.removeTrack(s) }
                }
                createOffer(renegotiation = true)
                if (!ownedBySender) track.dispose()
            }
        }
        try {
            capturer?.stopCapture()
        } catch (_: Exception) {
        }
        capturer?.dispose()
        capturer = null
        captureHelper?.dispose()
        captureHelper = null
        videoSource?.dispose()
        videoSource = null
    }

    // ------------------------------------------------------------ 本端音频

    fun startAudio(): Boolean {
        val f = factory ?: return false
        if (audioTrack != null) return true
        val source = f.createAudioSource(MediaConstraints())
        val track = f.createAudioTrack("audio0", source)
        audioSource = source
        audioTrack = track
        pc?.let {
            it.addTrack(track)
            createOffer(renegotiation = true)
        }
        listener.onLog(LogCategory.MEDIA, "本端音频开启")
        return true
    }

    fun stopAudio() {
        val track = audioTrack ?: return
        audioTrack = null
        pc?.let { c ->
            c.senders.firstOrNull { s -> s.track() == track }
                ?.let { s -> c.removeTrack(s) }
            createOffer(renegotiation = true)
        }
        track.dispose()
        audioSource?.dispose()
        audioSource = null
        listener.onLog(LogCategory.MEDIA, "本端音频关闭")
    }

    // ------------------------------------------------------- 编码参数 / 渲染

    fun applySenderParams(bitrateKbps: Int, fps: Int, degradation: String) {
        val connection = pc ?: return
        val sender = connection.senders.firstOrNull {
            it.track()?.kind() == MediaStreamTrack.VIDEO_TRACK_KIND
        } ?: return
        val params = sender.parameters
        if (params.encodings.isEmpty()) return
        for (enc in params.encodings) {
            if (bitrateKbps > 0) enc.maxBitrateBps = bitrateKbps * 1000
            if (fps > 0) enc.maxFramerate = fps
        }
        params.degradationPreference = when (degradation) {
            "maintain_framerate" ->
                RtpParameters.DegradationPreference.MAINTAIN_FRAMERATE
            "maintain_resolution" ->
                RtpParameters.DegradationPreference.MAINTAIN_RESOLUTION
            else -> RtpParameters.DegradationPreference.BALANCED
        }
        val ok = sender.setParameters(params)
        listener.onLog(LogCategory.MEDIA,
            "发送参数 bitrate=${bitrateKbps}kbps fps=$fps deg=$degradation ok=$ok")
    }

    fun setRemoteRenderEnabled(on: Boolean) {
        remoteTrack?.let { t ->
            renderer?.let { r ->
                if (on) t.addSink(r) else t.removeSink(r)
            }
        }
    }

    fun localPreviewReady(): Boolean = localSinkAdded

    fun setLocalRenderEnabled(on: Boolean) {
        videoTrack?.let { t ->
            localRenderer?.let { r ->
                if (on) t.addSink(r) else t.removeSink(r)
            }
        }
    }

    fun closePeerConnection() {
        remoteTrack?.let { t -> renderer?.let { t.removeSink(it) } }
        remoteTrack = null
        dc?.let { runCatching { it.unregisterObserver() } }
        dc = null
        pc?.let {
            it.close()
            it.dispose()
        }
        pc = null
    }

    fun dispose() {
        disposed = true
        statsLoop?.let { main.removeCallbacks(it) }
        stopCamera()
        if (audioTrack != null) {
            audioTrack?.dispose()
            audioSource?.dispose()
            audioTrack = null
            audioSource = null
        }
        closePeerConnection()
        factory?.dispose()
        factory = null
        eglBase.release()
    }

    // ---------------------------------------------------------------- 内部

    private fun addTracksToPc() {
        val connection = pc ?: return
        videoTrack?.let { connection.addTrack(it) }
        audioTrack?.let { connection.addTrack(it) }
    }

    private fun createOffer(renegotiation: Boolean) {
        val connection = pc ?: return
        connection.createOffer(object : SimpleSdpObserver() {
            override fun onCreateSuccess(desc: SessionDescription) {
                connection.setLocalDescription(
                    object : SimpleSdpObserver() {
                        override fun onSetSuccess() {
                            listener.onLocalSdp(
                                if (renegotiation) "reoffer" else "offer",
                                desc.description)
                        }
                    }, desc)
            }

            override fun onCreateFailure(err: String?) {
                listener.onLog(LogCategory.ERROR, "createOffer failed: $err")
            }
        }, MediaConstraints())
    }

    private fun preferH265OnVideoTransceivers() {
        val connection = pc ?: return
        for (t in connection.transceivers) {
            if (t.mediaType == MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO) {
                preferH265(t)
            }
        }
    }

    private fun preferH265(transceiver: RtpTransceiver) {
        val f = factory ?: return
        val caps = f.getRtpReceiverCapabilities(
            MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO) ?: return
        val order = listOf("H265", "H264", "VP8", "VP9", "AV1")
        val sorted = caps.codecs.sortedBy { c ->
            order.indexOf(c.name.uppercase()).let { if (it < 0) order.size else it }
        }
        transceiver.setCodecPreferences(sorted)
    }

    private val firstFrameEvents = object : RendererCommon.RendererEvents {
        override fun onFirstFrameRendered() {
            listener.onLog(LogCategory.MEDIA, "远端首帧渲染")
        }

        override fun onFrameResolutionChanged(width: Int, height: Int,
                                              rotation: Int) {
            listener.onFirstFrame(width, height)
        }
    }

    private val observer = object : PeerConnection.Observer {
        override fun onSignalingChange(state: PeerConnection.SignalingState) {
            listener.onLog(LogCategory.SIGNAL, "signaling: $state")
        }

        override fun onIceConnectionChange(
            state: PeerConnection.IceConnectionState
        ) {
            listener.onIceState(state.name)
        }

        override fun onConnectionChange(
            state: PeerConnection.PeerConnectionState
        ) {
            listener.onIceState(state.name)
        }

        override fun onIceConnectionReceivingChange(receiving: Boolean) = Unit
        override fun onIceGatheringChange(
            state: PeerConnection.IceGatheringState
        ) = Unit

        override fun onIceCandidate(candidate: IceCandidate) {
            listener.onIceCandidate(candidate)
        }

        override fun onIceCandidatesRemoved(
            candidates: Array<IceCandidate>
        ) = Unit

        override fun onAddStream(stream: MediaStream) {
            stream.videoTracks.firstOrNull()?.let { attachRemote(it) }
        }

        override fun onRemoveStream(stream: MediaStream) = Unit

        override fun onDataChannel(channel: DataChannel) {
            runCatching { dc?.unregisterObserver() }
            dc = channel
            observeDc(channel)
        }

        override fun onRenegotiationNeeded() {
            listener.onLog(LogCategory.SIGNAL, "renegotiation needed")
        }

        override fun onTrack(transceiver: RtpTransceiver) {
            val track = transceiver.receiver?.track()
            if (track is VideoTrack) attachRemote(track)
        }
    }

    private fun attachRemote(track: VideoTrack) {
        if (remoteTrack === track) return
        // 远端出现后主画布切到远端，本端预览只在 PiP 显示。
        videoTrack?.let { local -> renderer?.let { local.removeSink(it) } }
        remoteTrack?.let { t -> renderer?.let { t.removeSink(it) } }
        remoteTrack = track
        renderer?.let { track.addSink(it) }
        listener.onRemoteVideo(track)
        listener.onLog(LogCategory.MEDIA, "远端视频轨接入")
    }

    private fun observeDc(channel: DataChannel) {
        channel.registerObserver(object : DataChannel.Observer {
            override fun onBufferedAmountChange(previousAmount: Long) = Unit

            override fun onStateChange() {
                listener.onDcState(channel.state().name)
            }

            override fun onMessage(buffer: DataChannel.Buffer) {
                val bytes = ByteArray(buffer.data.remaining())
                buffer.data.get(bytes)
                listener.onDcMessage(String(bytes, Charsets.UTF_8))
            }
        })
    }

    private fun startStatsLoop() {
        val runnable = object : Runnable {
            override fun run() {
                if (disposed) return
                pc?.getStats(RTCStatsCollectorCallback { report ->
                    parseStats(report)
                })
                main.postDelayed(this, 1000)
            }
        }
        statsLoop = runnable
        main.postDelayed(runnable, 1000)
    }

    private fun parseStats(report: RTCStatsReport) {
        val stats = report.statsMap
        fun mime(id: Any?): String {
            val key = id as? String ?: return ""
            val mime = stats[key]?.members?.get("mimeType") as? String ?: ""
            return mime.removePrefix("video/").removePrefix("audio/")
        }
        val inboundList = ArrayList<Inbound>()
        val outboundList = ArrayList<Outbound>()
        var audioIn = 0L
        var audioOut = 0L
        var level = 0.0
        for ((_, st) in stats) {
            when (st.type) {
                "inbound-rtp" -> when (st.members["kind"]) {
                    "video" -> {
                        inboundList.add(Inbound(
                            mime(st.members["codecId"]),
                            (st.members["frameWidth"] as? Number)?.toInt() ?: 0,
                            (st.members["frameHeight"] as? Number)?.toInt() ?: 0,
                            (st.members["framesDecoded"] as? Number)?.toLong() ?: 0,
                            (st.members["framesPerSecond"] as? Number)
                                ?.toDouble() ?: 0.0))
                    }
                    "audio" -> {
                        audioIn = (st.members["packetsReceived"] as? Number)
                            ?.toLong() ?: 0
                        level = (st.members["audioLevel"] as? Number)
                            ?.toDouble() ?: 0.0
                    }
                }
                "outbound-rtp" -> when (st.members["kind"]) {
                    "video" -> {
                        outboundList.add(Outbound(
                            mime(st.members["codecId"]),
                            (st.members["frameWidth"] as? Number)?.toInt() ?: 0,
                            (st.members["frameHeight"] as? Number)?.toInt() ?: 0,
                            (st.members["framesEncoded"] as? Number)?.toLong() ?: 0,
                            (st.members["framesPerSecond"] as? Number)
                                ?.toDouble() ?: 0.0))
                    }
                    "audio" -> {
                        audioOut = (st.members["packetsSent"] as? Number)
                            ?.toLong() ?: 0
                    }
                }
            }
        }
        // 同一媒体可能有多条 outbound-rtp（RTX/RED 也报 kind=video），
        // 取编码帧数最大的那条作为主媒体流。
        val inbound = inboundList.maxByOrNull { it.framesDecoded }
        val outbound = outboundList.maxByOrNull { it.framesEncoded }
        if (inbound != null || outbound != null) {
            listener.onVideoStats(
                inbound ?: Inbound("", 0, 0, 0, 0.0),
                outbound ?: Outbound("", 0, 0, 0, 0.0))
        }
        if (audioIn > 0 || audioOut > 0) {
            listener.onAudioStats(audioIn, audioOut, level)
        }
    }

    private fun iceServers(): List<PeerConnection.IceServer> = listOf(
        PeerConnection.IceServer.builder("stun:stun.l.google.com:19302")
            .createIceServer(),
        PeerConnection.IceServer.builder("turn:120.79.210.6:3478")
            .setUsername("test")
            .setPassword("123")
            .createIceServer()
    )

    private open class SimpleSdpObserver : SdpObserver {
        override fun onCreateSuccess(desc: SessionDescription) = Unit
        override fun onSetSuccess() = Unit
        override fun onCreateFailure(error: String?) = Unit
        override fun onSetFailure(error: String?) = Unit
    }
}
