package com.webrtc.console

import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.CopyOnWriteArrayList

data class RosterPeer(val id: Int, val name: String, val state: String)
data class NamedId(val id: String, val name: String)
data class RemoteProfile(val width: Int, val height: Int, val fps: Int,
                         val label: String = "") {
    override fun toString(): String =
        if (label.isNotEmpty()) "$label (${width}x${height}@${fps})"
        else "${width}x${height}@${fps}"
}

/** 网络窗口用的实时统计（每秒刷新；码率由会话层按字节增量计算）。 */
data class NetStats(
    val inVideoKbps: Double = 0.0,
    val outVideoKbps: Double = 0.0,
    val inVideoBytes: Long = 0,
    val outVideoBytes: Long = 0,
    val inVideoPackets: Long = 0,
    val outVideoPackets: Long = 0,
    val inVideoLost: Long = 0,
    val inVideoNack: Long = 0,
    val inJitterMs: Double = 0.0,
    val inJbDelayMs: Double = 0.0,
    val inFreezeCount: Long = 0,
    val inFreezeMs: Double = 0.0,
    val videoDelayMs: Double = 0.0,
    val decoderImpl: String = "",
    val inAudioKbps: Double = 0.0,
    val outAudioKbps: Double = 0.0,
    val inAudioPackets: Long = 0,
    val outAudioPackets: Long = 0,
    val inAudioLost: Long = 0,
    val inAudioNack: Long = 0,
    val inAudioJitterMs: Double = 0.0,
    val rttMs: Double = -1.0,
    val localCand: String = "",
    val remoteCand: String = "",
    val dtlsState: String = "",
    val localAddress: String = "",
    val localPort: Int = 0,
    val localRelated: String = "",
    val localRelatedPort: Int = 0,
    val remoteAddress: String = "",
    val remotePort: Int = 0,
    val remoteRelated: String = "",
    val remoteRelatedPort: Int = 0,
    val protocol: String = ""
)

/**
 * 全局可观测状态：UI 展示 + `state.json` 转储（adb 自动化断言用）。
 * version=1 是 P1；version=2 增加本地音视频、上行、机器人、远端全量。
 */
class AppState private constructor() {
    @Volatile var signaling: String = "idle"
    @Volatile var myId: Int = -1
    @Volatile var lastError: String = ""
    @Volatile var iceMode: String = "auto"
    @Volatile var uiRole: String = "controller"
    @Volatile var uiLayout: String = "tablet"
    /** home（设备卡片首页）/ video（通话页）/ config（旧 Tab 调试页）。 */
    @Volatile var uiScreen: String = "home"
    @Volatile var uiBallsOpen: Boolean = false
    /** 通话页浮层："" | network | settings。 */
    @Volatile var uiOverlay: String = ""
    @Volatile var uiHomeCards: Int = 0
    @Volatile var uiTab: String = "连接"
    @Volatile var uiMainStream: String = "remote"
    @Volatile var uiPipVisible: Boolean = false
    @Volatile var uiPipRect: String = "0,0,0,0"
    @Volatile var uiBallRect: String = "0,0,0,0"
    /** 是否在视频预览页左下角显示摇杆（机器人 Tab 里开关）。 */
    @Volatile var showVideoJoystick: Boolean = true
    @Volatile var uiVideoStickVisible: Boolean = false
    @Volatile var uiVideoStickRect: String = "0,0,0,0"
    @Volatile var logPaneVisible: Boolean = true
    @Volatile var tabsPaneVisible: Boolean = true

    @Volatile var callPeerId: Int = -1
    @Volatile var callState: String = "idle"   // idle|incoming|calling|connected|ended
    @Volatile var incomingFrom: Int = -1

    @Volatile var pcIce: String = "new"
    @Volatile var lastSdpType: String = ""
    @Volatile var localCandidateType: String = ""
    @Volatile var remoteCandidateType: String = ""
    @Volatile var remoteActive: Boolean = true
    @Volatile var iceTransport: String = "auto"

    @Volatile var dcState: String = "closed"
    @Volatile var lastDcMessage: String = ""

    // 字幕：顶部=对端文本字幕，底部=对端 ASR 识别回显（各自 30s 隐藏）
    @Volatile var captionTop: String = ""
    @Volatile var captionTopAt: Long = 0
    @Volatile var captionBottom: String = ""
    @Volatile var captionBottomAt: Long = 0

    // 本端
    @Volatile var localVideoOn: Boolean = false
    @Volatile var localVideoDevice: String = ""
    @Volatile var localWidth: Int = 0
    @Volatile var localHeight: Int = 0
    @Volatile var localFps: Int = 0
    @Volatile var localBitrateKbps: Int = 0
    @Volatile var localEncodeFps: Int = 0
    @Volatile var localDegradation: String = "balanced"
    @Volatile var localPreview: Boolean = false
    @Volatile var localRenderEnabled: Boolean = true
    @Volatile var remoteRenderEnabled: Boolean = true

    @Volatile var localAudioOn: Boolean = false
    @Volatile var audioInId: String = ""
    @Volatile var audioInName: String = ""
    @Volatile var audioOutId: String = ""
    @Volatile var audioOutName: String = ""
    @Volatile var micMuted: Boolean = false
    @Volatile var speakerMuted: Boolean = false
    @Volatile var volume: Int = 80

    val videoDevices = CopyOnWriteArrayList<NamedId>()
    val audioInDevices = CopyOnWriteArrayList<NamedId>()
    val audioOutDevices = CopyOnWriteArrayList<NamedId>()
    private val profileList = CopyOnWriteArrayList<RemoteProfile>()

    // 接收 / 发送
    @Volatile var inboundCodec: String = ""
    @Volatile var inboundWidth: Int = 0
    @Volatile var inboundHeight: Int = 0
    @Volatile var inboundFramesDecoded: Long = 0
    @Volatile var inboundFps: Double = 0.0
    @Volatile var outboundCodec: String = ""
    @Volatile var outboundWidth: Int = 0
    @Volatile var outboundHeight: Int = 0
    @Volatile var outboundFramesEncoded: Long = 0
    @Volatile var outboundFps: Double = 0.0
    @Volatile var audioInPackets: Long = 0
    @Volatile var audioOutPackets: Long = 0
    @Volatile var audioLevel: Double = 0.0

    /** 网络窗口统计（会话层每秒推送）。 */
    @Volatile var net: NetStats = NetStats()

    // 远端设备
    @Volatile var remoteReady: Boolean = false
    @Volatile var remoteVideoOn: Boolean = false
    @Volatile var remoteVideoDevice: String = ""
    @Volatile var remoteWidth: Int = 0
    @Volatile var remoteHeight: Int = 0
    @Volatile var remoteFps: Int = 0
    @Volatile var remoteBitrateKbps: Int = 0
    @Volatile var remoteEncodeFps: Int = 0
    @Volatile var remoteDegradation: String = ""
    @Volatile var remoteAudioOn: Boolean = false
    @Volatile var remoteAudioInId: String = ""
    @Volatile var remoteAudioOutId: String = ""
    @Volatile var remoteVolume: Int = 0
    @Volatile var remoteSpeakerMuted: Boolean = false
    @Volatile var remoteMicMuted: Boolean = false
    @Volatile var remoteSpeakerEnabled: Boolean = true
    @Volatile var remoteAec: Boolean = false
    @Volatile var remoteNs: Boolean = false
    @Volatile var remoteAgc: Boolean = false
    val remoteVideoDevices = CopyOnWriteArrayList<NamedId>()
    val remoteAudioIn = CopyOnWriteArrayList<NamedId>()
    val remoteAudioOut = CopyOnWriteArrayList<NamedId>()
    val remoteProfiles = CopyOnWriteArrayList<RemoteProfile>()

    // rc 请求跟踪
    @Volatile var rcLastId: Int = -1
    @Volatile var rcLastOp: String = ""
    @Volatile var rcOk: Boolean = false
    @Volatile var rcDone: Boolean = false
    @Volatile var rcCode: String = ""
    @Volatile var rcMsg: String = ""
    /** 对端是否实现了远端控制 agent：null=未探测，false=Android 对端（不可控）。 */
    @Volatile var remoteAgent: Boolean? = null

    // 机器人
    @Volatile var robotEnabled: Boolean = false
    @Volatile var robotSpeed: Int = 30
    @Volatile var robotSeq: Int = 0
    @Volatile var robotAck: Int = -1
    @Volatile var robotSerial: Boolean = false
    @Volatile var robotX: Int = 0
    @Volatile var robotZ: Int = 0

    @Volatile var videoFrames: Long = 0
    @Volatile var firstFrameAtMs: Long = 0

    val roster = CopyOnWriteArrayList<RosterPeer>()
    /** 当前有本地缩略图的设备名（首页卡片重建时刷新）。 */
    val thumbNames = CopyOnWriteArrayList<String>()

    fun setProfiles(list: List<RemoteProfile>) {
        profileList.clear()
        profileList.addAll(list)
    }

    fun profiles(): List<RemoteProfile> = profileList.toList()

    fun resetForConnect() {
        myId = -1
        roster.clear()
        callPeerId = -1
        callState = "idle"
        incomingFrom = -1
        pcIce = "new"
        lastSdpType = ""
        dcState = "closed"
        lastDcMessage = ""
        inboundCodec = ""
        inboundWidth = 0
        inboundHeight = 0
        inboundFramesDecoded = 0
        inboundFps = 0.0
        outboundCodec = ""
        outboundWidth = 0
        outboundHeight = 0
        outboundFramesEncoded = 0
        outboundFps = 0.0
        audioInPackets = 0
        audioOutPackets = 0
        audioLevel = 0.0
        net = NetStats()
        uiBallsOpen = false
        uiOverlay = ""
        rcLastId = -1
        rcLastOp = ""
        rcOk = false
        rcDone = false
        rcCode = ""
        rcMsg = ""
        remoteAgent = null
        captionTop = ""
        captionTopAt = 0
        captionBottom = ""
        captionBottomAt = 0
        videoFrames = 0
        firstFrameAtMs = 0
        remoteReady = false
        remoteVideoDevices.clear()
        remoteAudioIn.clear()
        remoteAudioOut.clear()
        remoteProfiles.clear()
    }

    fun toJson(): String {
        val root = JSONObject()
        root.put("version", 2)
        root.put("signaling", signaling)
        root.put("myId", myId)
        root.put("lastError", lastError)
        root.put("iceMode", iceMode)
        root.put("ui", JSONObject().put("role", uiRole)
            .put("layout", uiLayout).put("screen", uiScreen)
            .put("tab", uiTab).put("mainStream", uiMainStream)
            .put("pipVisible", uiPipVisible).put("pipRect", uiPipRect)
            .put("ballRect", uiBallRect)
            .put("ballsOpen", uiBallsOpen).put("overlay", uiOverlay)
            .put("homeCards", uiHomeCards)
            .put("caption", JSONObject().put("top", captionTop)
                .put("topAgeMs", ageOf(captionTopAt))
                .put("bottom", captionBottom)
                .put("bottomAgeMs", ageOf(captionBottomAt)))
            .put("videoJoystick", showVideoJoystick)
            .put("videoStickVisible", uiVideoStickVisible)
            .put("videoStickRect", uiVideoStickRect)
            .put("logPane", logPaneVisible).put("tabsPane", tabsPaneVisible))
        val peers = JSONArray()
        for (p in roster) {
            peers.put(JSONObject().put("id", p.id).put("name", p.name)
                .put("state", p.state))
        }
        root.put("roster", peers)
        root.put("call", JSONObject().put("peerId", callPeerId)
            .put("state", callState).put("incomingFrom", incomingFrom))
        root.put("pc", JSONObject().put("ice", pcIce)
            .put("sdp", lastSdpType).put("iceTransport", iceTransport)
            .put("localCandidateType", localCandidateType)
            .put("remoteCandidateType", remoteCandidateType)
            .put("remoteActive", remoteActive))
        root.put("dc", JSONObject().put("state", dcState)
            .put("lastMessage", lastDcMessage))
        root.put("local", JSONObject()
            .put("video", JSONObject().put("on", localVideoOn)
                .put("device", localVideoDevice)
                .put("width", localWidth).put("height", localHeight)
                .put("fps", localFps)
                .put("bitrateKbps", localBitrateKbps)
                .put("encodeFps", localEncodeFps)
                .put("degradation", localDegradation)
                .put("preview", localPreview)
                .put("localRender", localRenderEnabled)
                .put("remoteRender", remoteRenderEnabled)
                .put("devices", arr(videoDevices))
                .put("profiles", arrStr(profileList.map { it.toString() })))
            .put("audio", JSONObject().put("on", localAudioOn)
                .put("in", audioInId).put("inName", audioInName)
                .put("out", audioOutId).put("outName", audioOutName)
                .put("micMuted", micMuted).put("speakerMuted", speakerMuted)
                .put("volume", volume)
                .put("devicesIn", arr(audioInDevices))
                .put("devicesOut", arr(audioOutDevices))))
        root.put("inbound", JSONObject().put("codec", inboundCodec)
            .put("width", inboundWidth).put("height", inboundHeight)
            .put("framesDecoded", inboundFramesDecoded)
            .put("fps", inboundFps))
        root.put("outbound", JSONObject().put("codec", outboundCodec)
            .put("width", outboundWidth).put("height", outboundHeight)
            .put("framesEncoded", outboundFramesEncoded)
            .put("fps", outboundFps))
        root.put("audioStream", JSONObject()
            .put("inPackets", audioInPackets)
            .put("outPackets", audioOutPackets)
            .put("level", audioLevel))
        val n = net
        root.put("net", JSONObject()
            .put("inVideoKbps", n.inVideoKbps)
            .put("outVideoKbps", n.outVideoKbps)
            .put("inVideoBytes", n.inVideoBytes)
            .put("outVideoBytes", n.outVideoBytes)
            .put("inVideoPackets", n.inVideoPackets)
            .put("outVideoPackets", n.outVideoPackets)
            .put("inVideoLost", n.inVideoLost)
            .put("inVideoNack", n.inVideoNack)
            .put("inJitterMs", n.inJitterMs)
            .put("inJbDelayMs", n.inJbDelayMs)
            .put("inFreezeCount", n.inFreezeCount)
            .put("inFreezeMs", n.inFreezeMs)
            .put("videoDelayMs", n.videoDelayMs)
            .put("decoderImpl", n.decoderImpl)
            .put("inAudioKbps", n.inAudioKbps)
            .put("outAudioKbps", n.outAudioKbps)
            .put("inAudioPackets", n.inAudioPackets)
            .put("outAudioPackets", n.outAudioPackets)
            .put("inAudioLost", n.inAudioLost)
            .put("inAudioNack", n.inAudioNack)
            .put("inAudioJitterMs", n.inAudioJitterMs)
            .put("rttMs", n.rttMs)
            .put("localCand", n.localCand)
            .put("remoteCand", n.remoteCand)
            .put("dtlsState", n.dtlsState)
            .put("localAddress", n.localAddress)
            .put("localPort", n.localPort)
            .put("localRelated", n.localRelated)
            .put("localRelatedPort", n.localRelatedPort)
            .put("remoteAddress", n.remoteAddress)
            .put("remotePort", n.remotePort)
            .put("remoteRelated", n.remoteRelated)
            .put("remoteRelatedPort", n.remoteRelatedPort)
            .put("protocol", n.protocol)
            .put("dataLost", 0))
        val cards = JSONArray()
        for (p in roster) {
            if (p.id <= 0 || p.id == myId) continue
            cards.put(JSONObject().put("id", p.id).put("name", p.name)
                .put("online", true)
                .put("thumb", thumbNames.contains(p.name)))
        }
        root.put("home", JSONObject().put("cards", cards))
        root.put("rc", JSONObject().put("lastId", rcLastId)
            .put("lastOp", rcLastOp).put("ok", rcOk).put("done", rcDone)
            .put("code", rcCode).put("msg", rcMsg).put("ready", remoteReady)
            .put("agentSupported", remoteAgent ?: JSONObject.NULL)
            .put("video", JSONObject().put("on", remoteVideoOn)
                .put("device", remoteVideoDevice)
                .put("width", remoteWidth).put("height", remoteHeight)
                .put("fps", remoteFps)
                .put("bitrateKbps", remoteBitrateKbps)
                .put("encodeFps", remoteEncodeFps)
                .put("degradation", remoteDegradation))
            .put("audio", JSONObject().put("on", remoteAudioOn)
                .put("in", remoteAudioInId).put("out", remoteAudioOutId)
                .put("volume", remoteVolume)
                .put("speakerMuted", remoteSpeakerMuted)
                .put("micMuted", remoteMicMuted)
                .put("speakerEnabled", remoteSpeakerEnabled)
                .put("aec", remoteAec).put("ns", remoteNs)
                .put("agc", remoteAgc))
            .put("devices", JSONObject()
                .put("video", arr(remoteVideoDevices))
                .put("audioIn", arr(remoteAudioIn))
                .put("audioOut", arr(remoteAudioOut))
                .put("profiles", arrStr(remoteProfiles.map { it.toString() }))))
        root.put("robot", JSONObject().put("enabled", robotEnabled)
            .put("speed", robotSpeed).put("seq", robotSeq)
            .put("ack", robotAck).put("serial", robotSerial)
            .put("x", robotX).put("z", robotZ))
        root.put("video", JSONObject().put("frames", videoFrames)
            .put("firstFrameAtMs", firstFrameAtMs))
        val chips = StatusChips.all(this)
        root.getJSONObject("ui").put("status", JSONObject()
            .put("signaling", chips[0].text)
            .put("dc", chips[1].text)
            .put("video", chips[2].text)
            .put("audio", chips[3].text)
            .put("speaker", chips[4].text))
        root.put("logs", JSONObject().apply {
            for (c in LogCategory.values()) put(c.name.lowercase(), EventLog.count(c))
        })
        return root.toString()
    }

    private fun ageOf(at: Long): Long =
        if (at <= 0) -1 else System.currentTimeMillis() - at

    private fun arr(list: List<NamedId>): JSONArray {
        val out = JSONArray()
        for (item in list) {
            out.put(JSONObject().put("id", item.id).put("name", item.name))
        }
        return out
    }

    private fun arrStr(list: List<String>): JSONArray {
        val out = JSONArray()
        for (s in list) out.put(s)
        return out
    }

    companion object {
        private val instance = AppState()
        @JvmStatic fun get(): AppState = instance
    }
}
