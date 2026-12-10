package com.webrtc.console

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageFormat
import android.graphics.YuvImage
import android.os.Handler
import android.os.Looper
import android.util.Log
import org.webrtc.Camera2Enumerator
import org.webrtc.CameraVideoCapturer
import org.webrtc.DataChannel
import org.webrtc.DefaultVideoDecoderFactory
import org.webrtc.DefaultVideoEncoderFactory
import org.webrtc.EglBase
import org.webrtc.HardwareVideoDecoderFactory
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
import org.webrtc.RtpReceiver
import org.webrtc.RtpTransceiver
import org.webrtc.SdpObserver
import org.webrtc.SessionDescription
import org.webrtc.SoftwareVideoDecoderFactory
import org.webrtc.SurfaceTextureHelper
import org.webrtc.SurfaceViewRenderer
import org.webrtc.VideoDecoderFactory
import org.webrtc.VideoFrame
import org.webrtc.VideoSink
import org.webrtc.VideoSource
import org.webrtc.VideoTrack
import org.webrtc.AudioSource
import org.webrtc.AudioTrack
import org.webrtc.audio.JavaAudioDeviceModule
import java.io.ByteArrayOutputStream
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
        fun onLayoutChanged(mainVisible: Boolean, main: String,
                            pipVisible: Boolean, pip: String)
        fun onRemoteVideo(track: VideoTrack)
        fun onFirstFrame(width: Int, height: Int)
        fun onVideoStats(inner: Inbound, outer: Outbound)
        fun onNetworkStats(net: NetStats)
        fun onCandidatePair(localType: String, remoteType: String)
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
    @Volatile private var localRenderOn = true
    @Volatile private var remoteRenderOn = true
    @Volatile private var mainStream = "remote"   // remote|local
    @Volatile private var localId = -1
    @Volatile private var peerId = -1
    @Volatile private var pendingRenegotiation = false
    @Volatile private var remoteActive = true
    @Volatile private var stableAtMs = 0L
    @Volatile private var lastRemoteFrameAtMs = 0L
    @Volatile private var lastRemoteDecoded = 0L
    @Volatile private var lastTickDecoded = 0L

    // 首页缩略图：每 ~30 帧把当前帧降采样拷贝成 NV21（不持有解码帧，
    // 否则会占住解码器输出缓冲池导致收帧停住）。
    private class ThumbFrame(val nv21: ByteArray, val w: Int, val h: Int)
    @Volatile private var latestThumb: ThumbFrame? = null
    private var thumbTick = 0L
    private val thumbSink = object : VideoSink {
        override fun onFrame(frame: VideoFrame) {
            if (thumbTick++ % 30 != 0L) return
            runCatching {
                val buf = frame.buffer
                val i420 = if (buf is VideoFrame.I420Buffer) buf
                           else buf.toI420() ?: return@runCatching
                try {
                    latestThumb = downsampleNv21(i420, 320)
                } finally {
                    if (i420 !== buf) i420.release()
                }
            }
        }
    }

    // 网络窗口码率：按字节差/时间差分。
    private var lastNetAtMs = 0L
    private var lastInVideoBytes = -1L
    private var lastOutVideoBytes = -1L
    private var lastInAudioBytes = -1L
    private var lastOutAudioBytes = -1L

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
        local?.setZOrderOnTop(true)
        local?.init(eglContext, null)
        PeerConnectionFactory.initialize(factoryInit)
        SessionDebug.load(context)
        val adm = JavaAudioDeviceModule.builder(context)
            .setUseHardwareAcousticEchoCanceler(false)
            .setUseHardwareNoiseSuppressor(false)
            .createAudioDeviceModule()
        val decoderFactory: VideoDecoderFactory = when (SessionDebug.decoder) {
            "sw" -> SoftwareVideoDecoderFactory()
            "hw" -> HardwareVideoDecoderFactory(eglContext)
            else -> DefaultVideoDecoderFactory(eglContext)
        }
        Log.i("WC_EVT", "decoder_factory=${SessionDebug.decoder}")
        factory = PeerConnectionFactory.builder()
            .setVideoDecoderFactory(decoderFactory)
            .setVideoEncoderFactory(
                DefaultVideoEncoderFactory(eglContext, true, true))
            .setAudioDeviceModule(adm)
            .createPeerConnectionFactory()
        startStatsLoop()
        this.iceMode = iceMode
    }

    private var iceMode = "relay"

    /** 按当前 iceMode 构造 PC 配置；建连和通话中切换共用。 */
    private fun rtcConfig(): PeerConnection.RTCConfiguration =
        PeerConnection.RTCConfiguration(iceServers()).apply {
            iceTransportsType = when (iceMode) {
                "relay" -> PeerConnection.IceTransportsType.RELAY
                // 仅 srflx：排除 host，且不配置 TURN，只留 STUN 反射候选。
                "srflx" -> PeerConnection.IceTransportsType.NOHOST
                // 仅 host：不配 STUN/TURN，只剩本机候选。
                else -> PeerConnection.IceTransportsType.ALL
            }
            continualGatheringPolicy =
                PeerConnection.ContinualGatheringPolicy.GATHER_CONTINUALLY
        }

    private fun createConnection(withDataChannel: Boolean = true): PeerConnection? {
        val f = factory ?: return null
        val config = rtcConfig()
        val connection = f.createPeerConnection(config, observer) ?: return null
        pc = connection
        remoteDescriptionSet = false
        dc = null
        if (withDataChannel) createChatChannel(connection)
        return connection
    }

    private fun createChatChannel(connection: PeerConnection) {
        dc = connection.createDataChannel("chat", DataChannel.Init())
            .also { channel ->
                observeDc(channel)
                // 立即上报初始状态，避免重建后 UI 残留旧 DC 的 open。
                listener.onDcState(channel.state().name)
            }
    }

    /** 首轮呼叫：建立 PC + DC + recvonly 视频 transceiver，然后发 offer。 */
    fun startCall(): Boolean {
        closePeerConnection()
        pendingCandidates.clear()
        val connection = createConnection(withDataChannel = false) ?: return false
        val transceiver = connection.addTransceiver(
            MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO,
            RtpTransceiver.RtpTransceiverInit(
                RtpTransceiver.RtpTransceiverDirection.RECV_ONLY))
        preferH265(transceiver)
        // 固定 m-line 顺序为 [video, audio, application]：先加媒体 transceiver，
        // 再建 DataChannel（libwebrtc 总把 data 段放在 offer 最后）。
        // 这样通话中重建 PC（切 ICE）时能复刻同样的顺序，对端不会拒绝 reoffer。
        connection.addTransceiver(
            MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO,
            RtpTransceiver.RtpTransceiverInit(
                RtpTransceiver.RtpTransceiverDirection.RECV_ONLY))
        if (videoTrack != null || audioTrack != null) {
            addTracksToPc()
        }
        createChatChannel(connection)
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

    /**
     * 空闲时只记下模式（下次呼叫生效）；通话中立即重建 PeerConnection。
     * 只做 ICE restart 不行：旧的 host 连接优先级高于新 relay 连接，
     * ICE 控制器会一直保留旧连接（generation 只是平手 tiebreaker），
     * 必须换新 PC 才能把旧候选彻底丢掉。
     * @return true 表示已即时重建到当前通话。
     */
    fun setIceMode(mode: String): Boolean {
        if (mode == iceMode) return false
        iceMode = mode
        if (pc == null) return false
        return rebuildPeerConnectionForIceMode()
    }

    private fun rebuildPeerConnectionForIceMode(): Boolean {
        val oldPc = pc ?: return false
        listener.onLog(LogCategory.SIGNAL, "ICE 重建：$iceMode")
        // 新 PC 的 m-line 顺序必须和对端现有 SDP 一致，否则对端会拒绝
        // offer。按旧本地 SDP 的 m= 行顺序复刻（application/video/audio）。
        val order = oldPc.localDescription?.description
            ?.lineSequence()
            ?.filter { it.startsWith("m=") }
            ?.map { it.removePrefix("m=").substringBefore(' ') }
            ?.toList()
            ?.ifEmpty { listOf("application", "video") }
            ?: listOf("application", "video")
        listener.onLog(LogCategory.SIGNAL,
            "rebuild m-order=${order.joinToString(",")}")
        // 远端 track 归旧 PC 的 receiver 所有，交给 oldPc.dispose() 释放；
        // 这里提前 dispose 会在 transceiver dispose 时二次释放并 abort。
        remoteTrack?.let { track ->
            renderer?.let { runCatching { track.removeSink(it) } }
            localRenderer?.let { runCatching { track.removeSink(it) } }
        }
        remoteTrack = null
        dc?.let { runCatching { it.unregisterObserver() } }
        dc = null
        pendingCandidates.clear()
        remoteDescriptionSet = false
        pendingRenegotiation = false
        pc = null
        runCatching { oldPc.close() }
        runCatching { oldPc.dispose() }
        // 本端 camera/source/track 保持不动，避免重建时重开摄像头。
        val connection = createConnection(withDataChannel = false) ?: run {
            listener.onLog(LogCategory.ERROR, "ICE 重建失败：createPC")
            listener.onDcState("CLOSED")
            return false
        }
        for (kindName in order) {
            when (kindName) {
                "application" -> {
                    dc = connection.createDataChannel("chat", DataChannel.Init())
                        .also { channel ->
                            observeDc(channel)
                            listener.onDcState(channel.state().name)
                        }
                }
                "video", "audio" -> {
                    val isVideo = kindName == "video"
                    val kind = if (isVideo)
                        MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO
                    else MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO
                    val track = if (isVideo) videoTrack else audioTrack
                    val direction = if (track != null)
                        RtpTransceiver.RtpTransceiverDirection.SEND_RECV
                    else RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
                    val transceiver = connection.addTransceiver(
                        kind, RtpTransceiver.RtpTransceiverInit(direction))
                    if (isVideo) preferH265(transceiver)
                    track?.let {
                        runCatching { transceiver.sender.setTrack(it, false) }
                    }
                }
            }
        }
        if (dc == null) {
            // 旧 SDP 没有 application 时按新 m-line 追加，顺序仍合法。
            dc = connection.createDataChannel("chat", DataChannel.Init())
                .also { channel ->
                    observeDc(channel)
                    listener.onDcState(channel.state().name)
                }
        }
        if (audioTrack != null) {
            connection.setAudioRecording(true)
            connection.setAudioPlayout(true)
        }
        applySinks()
        createOffer(renegotiation = true)
        return true
    }

    fun setIds(local: Int, peer: Int) {
        localId = local
        peerId = peer
    }

    /** 礼貌方（id 较大）在 glare 时回滚自己的 offer 并应答对方。 */
    private fun isPolite(): Boolean =
        localId > 0 && peerId > 0 && localId > peerId

    fun answerToOffer(sdp: String) {
        handleRemoteOffer(sdp, retried = false)
    }

    private fun handleRemoteOffer(sdp: String, retried: Boolean) {
        val connection = pc ?: return
        if (connection.signalingState() ==
            PeerConnection.SignalingState.HAVE_LOCAL_OFFER) {
            if (isPolite()) {
                listener.onLog(LogCategory.SIGNAL,
                    "glare: polite 回滚本地 offer 并应答")
                rollbackThenAnswer(sdp)
            } else {
                listener.onLog(LogCategory.SIGNAL,
                    "glare: 非礼貌方忽略冲突 offer")
            }
            return
        }
        connection.setRemoteDescription(object : SimpleSdpObserver() {
            override fun onSetSuccess() {
                remoteDescriptionSet = true
                flushCandidates()
                pendingRenegotiation = false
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
                if (!retried && err?.contains("have-local-offer") == true) {
                    if (isPolite()) {
                        rollbackThenAnswer(sdp)
                    } else {
                        listener.onLog(LogCategory.SIGNAL,
                            "glare: 非礼貌方忽略冲突 offer")
                    }
                } else {
                    listener.onLog(LogCategory.ERROR,
                        "setRemote(offer) failed: $err")
                }
            }
        }, SessionDescription(SessionDescription.Type.OFFER, sdp))
    }

    private fun rollbackThenAnswer(sdp: String) {
        val connection = pc ?: return
        connection.setLocalDescription(object : SimpleSdpObserver() {
            override fun onSetSuccess() {
                // 回滚后重新排队自己的改动，待稳定后再发一次 offer。
                pendingRenegotiation = true
                handleRemoteOffer(sdp, retried = true)
            }

            override fun onSetFailure(err: String?) {
                listener.onLog(LogCategory.ERROR, "rollback failed: $err")
            }
        }, SessionDescription(SessionDescription.Type.ROLLBACK, ""))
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
                // 不把所有权交给 sender：通话中重建 PC 时旧 sender 的
                // dispose 会连带释放本端轨，导致新 PC addTrack 失败。
                existing.sender.setTrack(videoTrack, false)
                existing.direction = RtpTransceiver.RtpTransceiverDirection.SEND_RECV
            } else {
                connection.addTrack(videoTrack)
            }
            preferH265OnVideoTransceivers()
            requestRenegotiation()
        }
        val live = (pc?.senders?.firstOrNull { it.track() != null }?.track()
            as? VideoTrack) ?: videoTrack
        if (live != null) {
            runCatching {
                localRenderer?.let { live.addSink(it) }
                localSinkAdded = true
            }.onFailure {
                listener.onLog(LogCategory.ERROR, "addSink 失败: ${it.message}")
            }
        }
        applySinks()
        listener.onLog(LogCategory.MEDIA, "摄像头启动 $device ${width}x$height@$fps")
        return true
    }

    fun stopCamera() {
        val track = videoTrack
        videoTrack = null
        if (track != null) {
            try {
                localRenderer?.let { r -> track.removeSink(r) }
            } catch (_: Exception) {
            }
            pc?.let { connection ->
                try {
                    val transceiver = connection.transceivers.firstOrNull { t ->
                        t.sender.track() === track
                    }
                    if (transceiver != null) {
                        transceiver.sender.setTrack(null, false)
                        transceiver.direction =
                            RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
                    } else {
                        connection.senders.firstOrNull { s -> s.track() === track }
                            ?.let { s -> connection.removeTrack(s) }
                    }
                    requestRenegotiation()
                } catch (_: Exception) {
                }
            }
            // sender 可能已持有并释放过 track，这里只做容错释放。
            try {
                track.dispose()
            } catch (_: Exception) {
            }
        }
        try {
            capturer?.stopCapture()
        } catch (_: Exception) {
        }
        try {
            capturer?.dispose()
        } catch (_: Exception) {
        }
        capturer = null
        try {
            captureHelper?.dispose()
        } catch (_: Exception) {
        }
        captureHelper = null
        try {
            videoSource?.dispose()
        } catch (_: Exception) {
        }
        videoSource = null
        applySinks()
        if (remoteTrack == null) renderer?.clearImage()
    }

    // ------------------------------------------------------------ 本端音频

    fun startAudio(): Boolean {
        val f = factory ?: return false
        if (audioTrack != null) return true
        val source = f.createAudioSource(MediaConstraints())
        val track = f.createAudioTrack("audio0", source)
        audioSource = source
        audioTrack = track
        pc?.let { connection ->
            connection.setAudioRecording(true)
            connection.setAudioPlayout(true)
            val existing = connection.transceivers.firstOrNull {
                it.mediaType == MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO &&
                    it.sender.track() == null
            }
            if (existing != null) {
                // 同上：轨道生命周期由本类管理，旧 PC dispose 不得释放它。
                existing.sender.setTrack(track, false)
                existing.direction = RtpTransceiver.RtpTransceiverDirection.SEND_RECV
            } else {
                connection.addTrack(track)
            }
            requestRenegotiation()
        }
        listener.onLog(LogCategory.MEDIA, "本端音频开启")
        return true
    }

    fun stopAudio() {
        val track = audioTrack ?: return
        audioTrack = null
        pc?.let { c ->
            // 仅本机静音：停止采集与播放，移除轨道；对端不受影响。
            c.setAudioRecording(false)
            c.setAudioPlayout(false)
            val transceiver = c.transceivers.firstOrNull { t ->
                t.sender.track() === track
            }
            if (transceiver != null) {
                transceiver.sender.setTrack(null, false)
                transceiver.direction =
                    RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
            } else {
                c.senders.firstOrNull { s -> s.track() === track }
                    ?.let { s -> c.removeTrack(s) }
            }
            requestRenegotiation()
        }
        // sender 不再持有所有权（setTrack(..., false)），由本类释放轨道。
        track.dispose()
        audioSource?.dispose()
        audioSource = null
        listener.onLog(LogCategory.MEDIA, "本端音频关闭")
    }

    // ------------------------------------------------------- 编码参数 / 渲染

    fun applySenderParams(bitrateKbps: Int, fps: Int, degradation: String) {
        val connection = pc ?: return
        val sender = runCatching {
            connection.senders.firstOrNull {
                it.track()?.kind() == MediaStreamTrack.VIDEO_TRACK_KIND
            }
        }.getOrNull() ?: return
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
        remoteRenderOn = on
        applySinks()
    }

    fun localPreviewReady(): Boolean = localSinkAdded

    fun setLocalRenderEnabled(on: Boolean) {
        localRenderOn = on
        applySinks()
    }

    fun mainStream(): String = mainStream

    fun isRemoteActive(): Boolean = remoteActive

    fun swapMainStream() {
        mainStream = if (mainStream == "remote") "local" else "remote"
        applySinks()
        listener.onLog(LogCategory.MEDIA, "主画面切换为 $mainStream")
    }

    fun clearRenderers() {
        renderer?.clearImage()
        localRenderer?.clearImage()
    }

    /**
     * 取最新降采样快照生成首页缩略图（NV21 → JPEG → Bitmap）。
     */
    fun captureThumbnail(): Bitmap? {
        val t = latestThumb ?: return null
        return try {
            val out = ByteArrayOutputStream()
            YuvImage(t.nv21, ImageFormat.NV21, t.w, t.h, null)
                .compressToJpeg(android.graphics.Rect(0, 0, t.w, t.h), 70, out)
            val bytes = out.toByteArray()
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
        } catch (e: Exception) {
            Log.w("WC_EVT", "thumbnail failed: ${e.message}")
            null
        }
    }

    /** I420 抽样降采样成 NV21（在解码回调里立即完成，不保留 I420Buffer）。 */
    private fun downsampleNv21(i420: VideoFrame.I420Buffer,
                              maxWidth: Int): ThumbFrame? {
        val srcW = i420.width
        val srcH = i420.height
        if (srcW < 2 || srcH < 2) return null
        var step = (srcW + maxWidth - 1) / maxWidth
        if (step < 1) step = 1
        val outW = ((srcW / step) / 2) * 2
        val outH = ((srcH / step) / 2) * 2
        if (outW < 2 || outH < 2) return null
        val y = i420.dataY
        val u = i420.dataU
        val v = i420.dataV
        val sy = i420.strideY
        val su = i420.strideU
        val sv = i420.strideV
        val nv21 = ByteArray(outW * outH * 3 / 2)
        var idx = 0
        for (j in 0 until outH) {
            val srcRow = (j * step) * sy
            for (i in 0 until outW) {
                nv21[idx++] = y.get(srcRow + i * step)
            }
        }
        for (j in 0 until outH / 2) {
            val cy = j * step
            for (i in 0 until outW / 2) {
                val cx = i * step
                nv21[idx++] = v.get(cy * sv + cx)
                nv21[idx++] = u.get(cy * su + cx)
            }
        }
        return ThumbFrame(nv21, outW, outH)
    }

    // ── 调试观测：远端解码帧时间戳/亮度指纹 ─────────────────────
    private var traceAttached: VideoTrack? = null
    private var traceCount = 0L
    private var traceLastTs = -1L

    private val traceSink = object : VideoSink {
        override fun onFrame(frame: VideoFrame) {
            val idx = traceCount++
            val ts = frame.timestampNs
            val dt = if (traceLastTs >= 0) ts - traceLastTs else 0L
            traceLastTs = ts
            var fp = "-"
            if (idx % SessionDebug.traceEvery == 0L) {
                fp = runCatching { fingerprint(frame) }.getOrDefault("err")
            }
            Log.i("WC_FRAME", "i=$idx ts=$ts dt=$dt " +
                "w=${frame.buffer.width} h=${frame.buffer.height} " +
                "rot=${frame.rotation} fp=$fp")
        }
    }

    /** 16x12 亮度网格；纹理帧会触发一次 GPU 读回，仅调试用。 */
    private fun fingerprint(frame: VideoFrame): String {
        val buf = frame.buffer
        val i420 = if (buf is VideoFrame.I420Buffer) buf
                   else buf.toI420() ?: return "null"
        try {
            val y = i420.dataY
            val stride = i420.strideY
            val w = i420.width
            val h = i420.height
            val gx = 16
            val gy = 12
            val sb = StringBuilder(gx * gy * 2)
            for (j in 0 until gy) {
                val yy = j * (h - 1) / (gy - 1)
                for (i in 0 until gx) {
                    val xx = i * (w - 1) / (gx - 1)
                    val v = y.get(yy * stride + xx).toInt() and 0xff
                    sb.append(String.format("%02x", v))
                }
            }
            return sb.toString()
        } finally {
            if (i420 !== buf) i420.release()
        }
    }

    private fun updateTraceSink() {
        val t = remoteTrack
        val old = traceAttached
        if (old != null && old !== t) {
            runCatching { old.removeSink(traceSink) }
            traceAttached = null
            Log.i("WC_EVT", "trace detach")
        }
        if (SessionDebug.frameTrace && t != null && traceAttached !== t) {
            runCatching {
                t.addSink(traceSink)
                traceAttached = t
                Log.i("WC_EVT", "trace attach")
            }
        }
    }

    /** 主画面/PiP 各挂一个 sink；只有一路时主画面显示该路，PiP 隐藏。 */
    private fun applySinks() {
        val main = renderer ?: return
        val pip = localRenderer
        val remote = remoteTrack
        val local = videoTrack
        remote?.let { t ->
            runCatching { t.removeSink(main) }
            pip?.let { p -> runCatching { t.removeSink(p) } }
        }
        local?.let { t ->
            runCatching { t.removeSink(main) }
            pip?.let { p -> runCatching { t.removeSink(p) } }
        }
        val remoteOk = remote != null && remoteRenderOn
        val localOk = local != null && localRenderOn
        val mainTrack = when {
            mainStream == "local" && localOk -> local
            remoteOk -> remote
            localOk -> local
            else -> null
        }
        val pipTrack = when {
            mainTrack === remote -> if (localOk) local else null
            mainTrack === local -> if (remoteOk) remote else null
            else -> null
        }
        if (mainTrack != null) runCatching { mainTrack.addSink(main) }
        if (pip != null) {
            if (pipTrack != null) {
                pip.visibility = android.view.View.VISIBLE
                runCatching { pipTrack.addSink(pip) }
            } else {
                pip.visibility = android.view.View.GONE
                pip.clearImage()
            }
        }
        listener.onLayoutChanged(mainTrack != null,
            if (mainTrack === local) "local" else "remote",
            pipTrack != null, if (pipTrack === local) "local" else
                if (pipTrack === remote) "remote" else "")
        Log.i("WC_EVT", "applySinks main=" +
            (if (mainTrack === local) "local" else if (mainTrack === remote) "remote" else "none") +
            " pip=" + (if (pipTrack === local) "local" else if (pipTrack === remote) "remote" else "none") +
            " remoteRenderOn=$remoteRenderOn")
        updateTraceSink()
    }

    /**
     * 挂断/重连/被叫离开时释放本端采集与轨道。
     * sender 可能已经持有并释放过 track，这里全部容错，避免下一次 startCall
     * 把已 dispose 的 track 加进新 PC（会抛 IllegalStateException）。
     */
    fun resetLocalMedia() {
        val vt = videoTrack
        if (vt != null) {
            try {
                vt.removeSink(localRenderer!!)
            } catch (_: Exception) {
            }
            try {
                vt.dispose()
            } catch (_: Exception) {
            }
        }
        videoTrack = null
        try {
            capturer?.stopCapture()
        } catch (_: Exception) {
        }
        try {
            capturer?.dispose()
        } catch (_: Exception) {
        }
        capturer = null
        try {
            captureHelper?.dispose()
        } catch (_: Exception) {
        }
        captureHelper = null
        try {
            videoSource?.dispose()
        } catch (_: Exception) {
        }
        videoSource = null
        try {
            audioTrack?.dispose()
        } catch (_: Exception) {
        }
        audioTrack = null
        try {
            audioSource?.dispose()
        } catch (_: Exception) {
        }
        audioSource = null
        localSinkAdded = false
    }

    fun closePeerConnection(reason: String = "unspecified") {
        if (pc != null) {
            listener.onLog(LogCategory.CONNECTION, "closePeerConnection: $reason")
        }
        resetLocalMedia()
        remoteTrack?.let { t ->
            // 轨道可能已随旧 PC 释放，removeSink 会抛 IllegalStateException。
            runCatching { renderer?.let { t.removeSink(it) } }
            runCatching { localRenderer?.let { t.removeSink(it) } }
            runCatching { t.removeSink(thumbSink) }
        }
        remoteTrack = null
        latestThumb = null
        lastInVideoBytes = -1
        lastOutVideoBytes = -1
        lastInAudioBytes = -1
        lastOutAudioBytes = -1
        applySinks()
        clearRenderers()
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
        videoTrack?.let {
            runCatching { connection.addTrack(it) }.onFailure { e ->
                listener.onLog(LogCategory.ERROR, "addTrack(video) failed: ${e.message}")
                videoTrack = null
            }
        }
        audioTrack?.let {
            runCatching { connection.addTrack(it) }.onFailure { e ->
                listener.onLog(LogCategory.ERROR, "addTrack(audio) failed: ${e.message}")
                audioTrack = null
            }
        }
    }

    /** 先排队，随机抖动后再检查状态发 offer，降低双向同时重协商撞车概率。 */
    private fun requestRenegotiation() {
        pendingRenegotiation = true
        val delay = 80L + (Math.random() * 250).toLong()
        main.postDelayed({ tryStartNegotiation() }, delay)
    }

    private fun tryStartNegotiation() {
        val connection = pc ?: return
        if (!pendingRenegotiation) return
        if (connection.signalingState() ==
            PeerConnection.SignalingState.STABLE) {
            pendingRenegotiation = false
            createOffer(renegotiation = true)
        } else {
            listener.onLog(LogCategory.SIGNAL,
                "renegotiation queued (${connection.signalingState()})")
        }
    }

    private fun createOffer(renegotiation: Boolean) {
        val connection = pc ?: return
        connection.createOffer(object : SimpleSdpObserver() {
            override fun onCreateSuccess(desc: SessionDescription) {
                connection.setLocalDescription(
                    object : SimpleSdpObserver() {
                        override fun onSetSuccess() {
                            val ml = desc.description.lineSequence()
                                .filter { it.startsWith("m=") }
                                .map { it.substringBefore(' ') }
                                .joinToString(",")
                            listener.onLog(LogCategory.SIGNAL,
                                "local ${if (renegotiation) "reoffer" else "offer"} m=$ml")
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
        val order = when (SessionDebug.codecPref) {
            "h264" -> listOf("H264", "H265", "VP8", "VP9", "AV1")
            "h265" -> listOf("H265", "H264", "VP8", "VP9", "AV1")
            else -> listOf("H265", "H264", "VP8", "VP9", "AV1")
        }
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
            if (state == PeerConnection.SignalingState.STABLE) {
                stableAtMs = System.currentTimeMillis()
            }
            if (state == PeerConnection.SignalingState.STABLE &&
                pendingRenegotiation) {
                main.postDelayed({ tryStartNegotiation() },
                    120L + (Math.random() * 200).toLong())
            }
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
            val track = stream.videoTracks.firstOrNull() ?: return
            main.post { if (pc != null) attachRemote(track) }
        }

        override fun onRemoveStream(stream: MediaStream) = Unit

        override fun onDataChannel(channel: DataChannel) {
            runCatching { dc?.unregisterObserver() }
            dc = channel
            observeDc(channel)
            listener.onDcState(channel.state().name)
        }

        override fun onRenegotiationNeeded() {
            listener.onLog(LogCategory.SIGNAL, "renegotiation needed")
        }

        override fun onRemoveTrack(receiver: RtpReceiver) {
            val track = receiver.track()
            if (track !is VideoTrack) return
            main.post {
                if (pc != null && remoteTrack === track) {
                    renderer?.let { runCatching { track.removeSink(it) } }
                    localRenderer?.let { runCatching { track.removeSink(it) } }
                    remoteTrack = null
                    applySinks()
                    clearRenderers()
                    listener.onLog(LogCategory.MEDIA, "远端视频轨移除，清屏")
                }
            }
        }

        override fun onTrack(transceiver: RtpTransceiver) {
            val track = transceiver.receiver?.track() as? VideoTrack ?: return
            // WebRTC 回调在 signaling 线程；渲染器操作必须回主线程，
            // 否则 Android 视图跨线程异常会让 JNI 层 CHECK abort。
            main.post { if (pc != null) attachRemote(track) }
        }
    }

    private fun attachRemote(track: VideoTrack) {
        if (pc == null) return
        if (remoteTrack === track) return
        // 旧 track 可能已随会话释放，所有 sink 操作都容错。
        val local = videoTrack
        if (local != null) {
            try {
                renderer?.let { local.removeSink(it) }
            } catch (_: Exception) {
            }
        }
        val old = remoteTrack
        if (old != null) {
            try {
                renderer?.let { old.removeSink(it) }
            } catch (_: Exception) {
            }
            try {
                localRenderer?.let { old.removeSink(it) }
            } catch (_: Exception) {
            }
        }
        val oldId = runCatching { old?.id() }.getOrNull()
        val newId = runCatching { track.id() }.getOrNull()
        Log.i("WC_EVT", "attachRemote old=$oldId new=$newId")
        if (old != null) runCatching { old.removeSink(thumbSink) }
        runCatching { track.addSink(thumbSink) }
        remoteTrack = track
        remoteActive = true
        lastRemoteDecoded = 0L
        lastTickDecoded = 0L
        lastRemoteFrameAtMs = System.currentTimeMillis()
        try {
            applySinks()
        } catch (_: Exception) {
        }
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
                // 只在稳定态计时，重协商期间不判停流；停流只清帧，不动 sink。
                val now = System.currentTimeMillis()
                if (remoteTrack != null && remoteActive &&
                    now - stableAtMs > 1500 &&
                    now - lastRemoteFrameAtMs > 3000) {
                    remoteActive = false
                    renderer?.clearImage()
                    localRenderer?.clearImage()
                    Log.i("WC_EVT", "remote stalled ${now - lastRemoteFrameAtMs}ms clearImage")
                    listener.onLog(LogCategory.MEDIA,
                        "远端停流（收帧停滞），清屏")
                }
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
        var inboundRawStats: org.webrtc.RTCStats? = null
        var inboundRawMax = -1L
        var audioIn = 0L
        var audioOut = 0L
        var level = 0.0
        var localCandType = ""
        var remoteCandType = ""
        var videoOutStats: org.webrtc.RTCStats? = null
        var videoOutMax = -1L
        var audioInStats: org.webrtc.RTCStats? = null
        var audioInMaxPackets = -1L
        var audioOutStats: org.webrtc.RTCStats? = null
        var audioOutMaxPackets = -1L
        for ((_, st) in stats) {
            when (st.type) {
                "inbound-rtp" -> when (st.members["kind"]) {
                    "video" -> {
                        val decoded = (st.members["framesDecoded"] as? Number)
                            ?.toLong() ?: 0
                        if (decoded > lastRemoteDecoded) {
                            lastRemoteDecoded = decoded
                            lastRemoteFrameAtMs = System.currentTimeMillis()
                            // 停流后偶发的少量残余帧不当作恢复，需明显增长。
                            if (!remoteActive && decoded - lastTickDecoded >= 2) {
                                remoteActive = true
                                listener.onLog(LogCategory.MEDIA,
                                    "远端恢复收帧")
                            }
                        }
                        lastTickDecoded = decoded
                        if (decoded > inboundRawMax) {
                            inboundRawMax = decoded
                            inboundRawStats = st
                        }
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
                        if (audioIn > audioInMaxPackets) {
                            audioInMaxPackets = audioIn
                            audioInStats = st
                        }
                        level = (st.members["audioLevel"] as? Number)
                            ?.toDouble() ?: 0.0
                    }
                }
                "outbound-rtp" -> when (st.members["kind"]) {
                    "video" -> {
                        val encoded = (st.members["framesEncoded"] as? Number)
                            ?.toLong() ?: 0
                        if (encoded > videoOutMax) {
                            videoOutMax = encoded
                            videoOutStats = st
                        }
                        outboundList.add(Outbound(
                            mime(st.members["codecId"]),
                            (st.members["frameWidth"] as? Number)?.toInt() ?: 0,
                            (st.members["frameHeight"] as? Number)?.toInt() ?: 0,
                            (st.members["framesEncoded"] as? Number)?.toLong() ?: 0,
                            (st.members["framesPerSecond"] as? Number)
                                ?.toDouble() ?: 0.0))
                    }
                    "audio" -> {
                        val sent = (st.members["packetsSent"] as? Number)
                            ?.toLong() ?: 0
                        if (sent > audioOutMaxPackets) {
                            audioOutMaxPackets = sent
                            audioOutStats = st
                        }
                        audioOut = sent
                    }
                }
            }
        }
        inboundRawStats?.let { st ->
            val m = st.members
            fun g(k: String): Any? = m[k]
            Log.i("WC_STATS", "fr=${g("framesReceived")} " +
                "fd=${g("framesDecoded")} fdrop=${g("framesDropped")} " +
                "key=${g("keyFramesDecoded")} lost=${g("packetsLost")} " +
                "nack=${g("nackCount")} jit=${g("jitter")} " +
                "jbDelay=${g("jitterBufferDelay")} " +
                "jbEmit=${g("jitterBufferEmittedCount")} " +
                "dec=${g("totalDecodeTime")} " +
                "proc=${g("totalProcessingDelay")} " +
                "freeze=${g("freezeCount")} " +
                "freezeDur=${g("totalFreezesDuration")} " +
                "impl=${g("decoderImplementation")}")
        }
        // 选中候选对：优先 transport.selectedCandidatePairId，退回 nominated/selected。
        val pairId = stats.values.firstOrNull { it.type == "transport" }
            ?.members?.get("selectedCandidatePairId") as? String
        val pair = if (pairId != null) stats[pairId] else
            stats.values.firstOrNull {
                it.type == "candidate-pair" &&
                    (it.members["nominated"] == true ||
                        it.members["selected"] == true)
            }
        val localCandId = pair?.members?.get("localCandidateId") as? String
        val remoteCandId = pair?.members?.get("remoteCandidateId") as? String
        fun candField(id: String?, key: String): Any? =
            id?.let { stats[it]?.members?.get(key) }
        if (pair != null) {
            localCandType =
                candField(localCandId, "candidateType") as? String ?: ""
            remoteCandType =
                candField(remoteCandId, "candidateType") as? String ?: ""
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
        if (localCandType.isNotEmpty() || remoteCandType.isNotEmpty()) {
            listener.onCandidatePair(localCandType, remoteCandType)
        }

        // ---- 网络窗口统计：字节/包/丢包/NACK/jitter/延时/RTT/DTLS ----
        fun num(m: Map<String, Any>?, k: String): Long =
            (m?.get(k) as? Number)?.toLong() ?: 0L
        fun dbl(m: Map<String, Any>?, k: String): Double =
            (m?.get(k) as? Number)?.toDouble() ?: 0.0
        val vm = inboundRawStats?.members
        val om = videoOutStats?.members
        val aim = audioInStats?.members
        val aom = audioOutStats?.members
        val inVideoBytes = num(vm, "bytesReceived")
        val outVideoBytes = num(om, "bytesSent")
        val inAudioBytes = num(aim, "bytesReceived")
        val outAudioBytes = num(aom, "bytesSent")
        val nowMs = System.currentTimeMillis()
        val dtMs = if (lastNetAtMs > 0) (nowMs - lastNetAtMs).coerceAtLeast(1)
                   else 0L
        fun kbps(cur: Long, last: Long): Double =
            if (last >= 0 && dtMs > 0 && cur >= last)
                (cur - last) * 8.0 / dtMs else 0.0
        val framesDecoded = num(vm, "framesDecoded")
        val procDelay = dbl(vm, "totalProcessingDelay")
        val jbEmitted = num(vm, "jitterBufferEmittedCount")
        val jbDelay = dbl(vm, "jitterBufferDelay")
        val rttSec = dbl(pair?.members, "currentRoundTripTime")
        val dtls = stats.values.firstOrNull { it.type == "transport" }
            ?.members?.get("dtlsState") as? String ?: ""
        listener.onNetworkStats(NetStats(
            inVideoKbps = kbps(inVideoBytes, lastInVideoBytes),
            outVideoKbps = kbps(outVideoBytes, lastOutVideoBytes),
            inVideoBytes = inVideoBytes,
            outVideoBytes = outVideoBytes,
            inVideoPackets = num(vm, "packetsReceived"),
            outVideoPackets = num(om, "packetsSent"),
            inVideoLost = num(vm, "packetsLost"),
            inVideoNack = num(vm, "nackCount"),
            inJitterMs = dbl(vm, "jitter") * 1000.0,
            inJbDelayMs = if (jbEmitted > 0) jbDelay / jbEmitted * 1000.0
                          else 0.0,
            inFreezeCount = num(vm, "freezeCount"),
            inFreezeMs = dbl(vm, "totalFreezesDuration") * 1000.0,
            videoDelayMs = if (framesDecoded > 0)
                procDelay / framesDecoded * 1000.0 else 0.0,
            decoderImpl = vm?.get("decoderImplementation") as? String ?: "",
            inAudioKbps = kbps(inAudioBytes, lastInAudioBytes),
            outAudioKbps = kbps(outAudioBytes, lastOutAudioBytes),
            inAudioPackets = num(aim, "packetsReceived"),
            outAudioPackets = num(aom, "packetsSent"),
            inAudioLost = num(aim, "packetsLost"),
            inAudioNack = num(aim, "nackCount"),
            inAudioJitterMs = dbl(aim, "jitter") * 1000.0,
            rttMs = if (rttSec > 0) rttSec * 1000.0 else -1.0,
            localCand = localCandType,
            remoteCand = remoteCandType,
            dtlsState = dtls,
            localAddress = candField(localCandId, "address") as? String ?: "",
            localPort = (candField(localCandId, "port") as? Number)?.toInt() ?: 0,
            localRelated = candField(localCandId, "relatedAddress") as? String ?: "",
            localRelatedPort =
                (candField(localCandId, "relatedPort") as? Number)?.toInt() ?: 0,
            remoteAddress = candField(remoteCandId, "address") as? String ?: "",
            remotePort =
                (candField(remoteCandId, "port") as? Number)?.toInt() ?: 0,
            remoteRelated =
                candField(remoteCandId, "relatedAddress") as? String ?: "",
            remoteRelatedPort =
                (candField(remoteCandId, "relatedPort") as? Number)?.toInt() ?: 0,
            protocol = candField(localCandId, "protocol") as? String ?: ""))
        lastNetAtMs = nowMs
        lastInVideoBytes = inVideoBytes
        lastOutVideoBytes = outVideoBytes
        lastInAudioBytes = inAudioBytes
        lastOutAudioBytes = outAudioBytes
    }

    private fun iceServers(): List<PeerConnection.IceServer> {
        val stun = PeerConnection.IceServer
            .builder("stun:stun.l.google.com:19302").createIceServer()
        val turn = PeerConnection.IceServer
            .builder("turn:120.79.210.6:3478")
            .setUsername("test").setPassword("123").createIceServer()
        return when (iceMode) {
            "host" -> emptyList()
            "relay" -> listOf(turn)
            "srflx" -> listOf(stun)
            else -> listOf(stun, turn)
        }
    }

    private open class SimpleSdpObserver : SdpObserver {
        override fun onCreateSuccess(desc: SessionDescription) = Unit
        override fun onSetSuccess() = Unit
        override fun onCreateFailure(error: String?) = Unit
        override fun onSetFailure(error: String?) = Unit
    }
}
