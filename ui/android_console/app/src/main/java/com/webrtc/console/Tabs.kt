package com.webrtc.console

import android.content.Context
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView
import org.json.JSONObject
import java.util.Locale

/** Tab → MainActivity 的动作出口。 */
interface UiActions {
    fun connect(server: String, name: String)
    fun logout()
    fun refreshRoster()
    fun call(peer: Int)
    fun answerIncoming()
    fun rejectIncoming()
    fun hangup()
    fun setIceMode(mode: String)
    fun reconnectNow()
    fun sendDcText(text: String)

    fun toggleLocalVideo()
    fun selectLocalDevice(id: String)
    fun applyLocalProfile(profile: RemoteProfile)
    fun applyLocalBitrate(kbps: Int)
    fun applyLocalFramerate(fps: Int)
    fun applyLocalDegradation(mode: String)
    fun setLocalRender(on: Boolean)
    fun setRemoteRender(on: Boolean)

    fun toggleLocalAudio()
    fun selectAudioIn(id: String)
    fun selectAudioOut(id: String)
    fun setVolume(percent: Int)
    fun setMicMuted(on: Boolean)
    fun setSpeakerMuted(on: Boolean)

    fun remoteOp(op: String, params: JSONObject? = null)
    fun robotEnable(on: Boolean)
    fun robotSpeed(percent: Int)
    fun robotAxis(x: Int, z: Int)
    fun robotStop()
    fun setVideoJoystick(on: Boolean)
    fun dumpState()
}

abstract class BaseTab(
    protected val ctx: Context,
    protected val state: AppState,
    protected val actions: UiActions
) {
    val view: LinearLayout = UiKit.column(ctx)
    abstract fun refresh()
    protected fun section(text: String) = view.addView(UiKit.section(ctx, text))
    protected fun row(label: String, v: View) =
        UiKit.addRow(view, ctx, label, v)
}

// ---------------------------------------------------------------------------

class ConnectionTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private val server = UiKit.edit(ctx, "host:port", "120.79.210.6:8888")
    private val name = UiKit.edit(ctx, "注册名", "android_min")
    private val roster = UiKit.spinner(ctx)
    private var visiblePeers: List<RosterPeer> = emptyList()
    private var iceSyncing = false
    private val iceModes = listOf("relay", "auto", "srflx", "host")
    private val ice = UiKit.spinner(ctx).also { sp ->
        UiKit.setItems(sp, iceModes, false)
        sp.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?,
                                        position: Int, id: Long) {
                if (iceSyncing) return
                val mode = iceModes.getOrNull(position) ?: return
                // 选中即提交；通话中由会话层立即重启 ICE。
                if (mode != state.iceMode) actions.setIceMode(mode)
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }
    }
    private val dcText = UiKit.edit(ctx, "DataChannel 文本")
    private val status = UiKit.label(ctx)
    private val answerBtn = UiKit.button(ctx, "接听来电") {
        actions.answerIncoming()
    }
    private val rejectBtn = UiKit.button(ctx, "拒绝来电") {
        actions.rejectIncoming()
    }

    init {
        section("连接")
        row("服务器", server)
        row("注册名", name)
        val reg = UiKit.row(ctx)
        reg.addView(UiKit.button(ctx, "注册") {
            actions.connect(server.text.toString(), name.text.toString())
        })
        reg.addView(UiKit.button(ctx, "注销") { actions.logout() })
        reg.addView(UiKit.button(ctx, "刷新名单") { actions.refreshRoster() })
        view.addView(reg)

        section("在线名单")
        row("对端", roster)
        val calls = UiKit.row(ctx)
        calls.addView(UiKit.button(ctx, "呼叫") {
            val peer = visiblePeers.getOrNull(roster.selectedItemPosition)?.id ?: -1
            actions.call(peer)
        })
        calls.addView(UiKit.button(ctx, "挂断") { actions.hangup() })
        calls.addView(answerBtn)
        calls.addView(rejectBtn)
        view.addView(calls)

        section("ICE")
        row("模式", ice)
        view.addView(UiKit.label(ctx, "空闲：下次呼叫生效；通话中：立即重建 ICE"))
        view.addView(UiKit.button(ctx, "立即重连") { actions.reconnectNow() })

        section("DataChannel")
        row("文本", dcText)
        view.addView(UiKit.button(ctx, "发送") {
            actions.sendDcText(dcText.text.toString())
        })
        view.addView(status)
    }

    override fun refresh() {
        // 只显示其他用户，不显示本机。
        visiblePeers = state.roster.filter { it.id > 0 && it.id != state.myId }
        val names = visiblePeers.map { "${it.id}:${it.name}(${it.state})" }
        UiKit.setItems(roster, names)
        val idx = iceModes.indexOf(state.iceMode)
        if (idx >= 0 && ice.selectedItemPosition != idx) {
            // 程序化同步时屏蔽 onItemSelected，避免再次触发提交。
            iceSyncing = true
            ice.setSelection(idx)
            ice.post { iceSyncing = false }
        }
        val incoming = state.incomingFrom > 0
        answerBtn.visibility = if (incoming) View.VISIBLE else View.GONE
        rejectBtn.visibility = if (incoming) View.VISIBLE else View.GONE
        status.text = "signaling=${state.signaling} my=${state.myId} " +
            "peer=${state.callPeerId} call=${state.callState} " +
            "ice=${state.iceMode} pc=${state.pcIce} dc=${state.dcState} " +
            "err=${state.lastError}"
    }
}

// ---------------------------------------------------------------------------

class VideoTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private val device = UiKit.spinner(ctx)
    private val profile = UiKit.spinner(ctx)
    private val bitrate = UiKit.edit(ctx, "kbps", "0", numeric = true)
    private val fps = UiKit.edit(ctx, "fps", "0", numeric = true)
    private val degradation = UiKit.spinner(ctx).also {
        UiKit.setItems(it, RemoteProtocol.DEGRADATION, false)
    }
    private val localRender = UiKit.check(ctx, "本端预览") {
        if (!syncing) actions.setLocalRender(it)
    }
    private val remoteRender = UiKit.check(ctx, "远端渲染") {
        if (!syncing) actions.setRemoteRender(it)
    }
    private val info = UiKit.label(ctx)
    private val toggle = UiKit.button(ctx, "开启视频") { actions.toggleLocalVideo() }
    private var lastDevices = ""
    private var lastProfiles = ""
    private var syncing = false

    init {
        section("本端视频")
        view.addView(toggle)
        row("设备", device)
        view.addView(UiKit.button(ctx, "应用设备") {
            val idx = device.selectedItemPosition
            state.videoDevices.getOrNull(idx)?.let {
                actions.selectLocalDevice(it.id)
            }
        })
        row("档位", profile)
        view.addView(UiKit.button(ctx, "应用档位") {
            val idx = profile.selectedItemPosition
            state.profiles().getOrNull(idx)?.let {
                actions.applyLocalProfile(it)
            }
        })
        row("码率(kbps)", bitrate)
        view.addView(UiKit.button(ctx, "应用码率") {
            actions.applyLocalBitrate(bitrate.text.toString().toIntOrNull() ?: 0)
        })
        row("帧率", fps)
        view.addView(UiKit.button(ctx, "应用帧率") {
            actions.applyLocalFramerate(fps.text.toString().toIntOrNull() ?: 0)
        })
        row("降级", degradation)
        view.addView(UiKit.button(ctx, "应用降级") {
            actions.applyLocalDegradation(
                degradation.selectedItem?.toString() ?: "balanced")
        })

        section("渲染")
        view.addView(localRender)
        view.addView(remoteRender)
        view.addView(info)
    }

    override fun refresh() {
        val devs = state.videoDevices.map { "${it.name} (${it.id})" }.joinToString("|")
        if (devs != lastDevices) {
            lastDevices = devs
            UiKit.setItems(device, devs.split("|").filter { it.isNotEmpty() })
        }
        val profs = state.profiles().joinToString("|")
        if (profs != lastProfiles) {
            lastProfiles = profs
            UiKit.setItems(profile,
                state.profiles().map { it.toString() })
        }
        toggle.text = if (state.localVideoOn) "关闭视频" else "开启视频"
        syncing = true
        localRender.isChecked = state.localRenderEnabled
        remoteRender.isChecked = state.remoteRenderEnabled
        syncing = false
        info.text = "状态=${if (state.localVideoOn) "开" else "关"} " +
            "发送=${state.outboundCodec} ${state.outboundWidth}x${state.outboundHeight}" +
            "@${state.outboundFps.toInt()} 帧=${state.outboundFramesEncoded}\n" +
            "档位=${state.localWidth}x${state.localHeight}@${state.localFps} " +
            "码率=${state.localBitrateKbps}kbps 降级=${state.localDegradation}"
    }
}

// ---------------------------------------------------------------------------

class AudioTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private val input = UiKit.spinner(ctx)
    private val output = UiKit.spinner(ctx)
    private val micMute = UiKit.check(ctx, "麦克风静音") {
        if (!syncing) actions.setMicMuted(it)
    }
    private val speakerMute = UiKit.check(ctx, "扬声器静音") {
        if (!syncing) actions.setSpeakerMuted(it)
    }
    private val volume = UiKit.slider(ctx, 100, 80) { actions.setVolume(it) }
    private val volumeLabel = UiKit.label(ctx, "音量 80%")
    private val info = UiKit.label(ctx)
    private val toggle = UiKit.button(ctx, "开启音频") { actions.toggleLocalAudio() }
    private var lastIn = ""
    private var lastOut = ""
    private var syncing = false

    init {
        section("本端音频")
        view.addView(toggle)
        row("输入设备", input)
        view.addView(UiKit.button(ctx, "应用输入") {
            state.audioInDevices.getOrNull(input.selectedItemPosition)?.let {
                actions.selectAudioIn(it.id)
            }
        })
        row("输出设备", output)
        view.addView(UiKit.button(ctx, "应用输出") {
            state.audioOutDevices.getOrNull(output.selectedItemPosition)?.let {
                actions.selectAudioOut(it.id)
            }
        })
        view.addView(micMute)
        view.addView(speakerMute)
        row("音量", volume)
        view.addView(volumeLabel)
        view.addView(info)
    }

    override fun refresh() {
        val ins = state.audioInDevices.joinToString("|") { "${it.name} (${it.id})" }
        if (ins != lastIn) {
            lastIn = ins
            UiKit.setItems(input, ins.split("|").filter { it.isNotEmpty() })
        }
        val outs = state.audioOutDevices.joinToString("|") { "${it.name} (${it.id})" }
        if (outs != lastOut) {
            lastOut = outs
            UiKit.setItems(output, outs.split("|").filter { it.isNotEmpty() })
        }
        toggle.text = if (state.localAudioOn) "关闭音频" else "开启音频"
        syncing = true
        micMute.isChecked = state.micMuted
        speakerMute.isChecked = state.speakerMuted
        volume.progress = state.volume
        syncing = false
        volumeLabel.text = "音量 ${state.volume}%"
        info.text = "状态=${if (state.localAudioOn) "开" else "关"} " +
            "收包=${state.audioInPackets} 发包=${state.audioOutPackets} " +
            "电平=${String.format(Locale.US, "%.3f", state.audioLevel)}"
    }
}

// ---------------------------------------------------------------------------

class RemoteTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private val status = UiKit.label(ctx)
    private val videoDevice = UiKit.spinner(ctx)
    private val profile = UiKit.spinner(ctx)
    private val audioIn = UiKit.spinner(ctx)
    private val audioOut = UiKit.spinner(ctx)
    private val bitrate = UiKit.edit(ctx, "kbps", "", numeric = true)
    private val fps = UiKit.edit(ctx, "fps", "", numeric = true)
    private val degradation = UiKit.spinner(ctx).also {
        UiKit.setItems(it, RemoteProtocol.DEGRADATION, false)
    }
    private val volume = UiKit.slider(ctx, 100, 50) {
        remote("audio.volume", JSONObject().put("percent", it))
    }
    private val speakerMute = UiKit.check(ctx, "扬声器静音") {
        if (!syncing) remote("audio.speaker_mute", JSONObject().put("on", it))
    }
    private val micMute = UiKit.check(ctx, "麦克风静音") {
        if (!syncing) remote("audio.mic_mute", JSONObject().put("on", it))
    }
    private val speakerPower = UiKit.check(ctx, "扬声器功放") {
        if (!syncing) remote("audio.speaker_power", JSONObject().put("on", it))
    }
    private val aec = UiKit.check(ctx, "AEC") {
        if (!syncing) remote("audio.processing",
            JSONObject().put("flag", "aec").put("on", it))
    }
    private val ns = UiKit.check(ctx, "NS") {
        if (!syncing) remote("audio.processing",
            JSONObject().put("flag", "ns").put("on", it))
    }
    private val agc = UiKit.check(ctx, "AGC") {
        if (!syncing) remote("audio.processing",
            JSONObject().put("flag", "agc").put("on", it))
    }
    private var lastDevices = ""
    private var lastProfiles = ""
    private var lastAudio = ""
    private var syncing = false

    init {
        section("对端设备")
        view.addView(UiKit.button(ctx, "刷新（list）") { remote("list") })
        view.addView(status)

        section("视频")
        view.addView(UiKit.button(ctx, "开 / 关视频") { remote("video.on") })
        view.addView(UiKit.button(ctx, "关闭视频") { remote("video.off") })
        row("设备", videoDevice)
        view.addView(UiKit.button(ctx, "应用视频设备") {
            val idx = videoDevice.selectedItemPosition
            state.remoteVideoDevices.getOrNull(idx)?.let {
                remote("video.device", JSONObject().put("id", it.id))
            }
        })
        row("档位", profile)
        view.addView(UiKit.button(ctx, "应用档位") {
            val p = state.remoteProfiles.getOrNull(profile.selectedItemPosition)
            if (p != null) {
                remote("video.profile", JSONObject().put("width", p.width)
                    .put("height", p.height).put("fps", p.fps))
            }
        })
        row("码率(kbps)", bitrate)
        view.addView(UiKit.button(ctx, "应用码率") {
            remote("video.bitrate", JSONObject().put("kbps",
                bitrate.text.toString().toIntOrNull() ?: 0))
        })
        row("帧率", fps)
        view.addView(UiKit.button(ctx, "应用帧率") {
            remote("video.framerate", JSONObject().put("fps",
                fps.text.toString().toIntOrNull() ?: 0))
        })
        row("降级", degradation)
        view.addView(UiKit.button(ctx, "应用降级") {
            remote("video.degradation", JSONObject().put("mode",
                degradation.selectedItem?.toString() ?: "balanced"))
        })
        view.addView(UiKit.button(ctx, "强制关键帧") { remote("video.keyframe") })

        section("音频")
        view.addView(UiKit.button(ctx, "开 / 关音频") { remote("audio.on") })
        view.addView(UiKit.button(ctx, "关闭音频") { remote("audio.off") })
        row("输入设备", audioIn)
        view.addView(UiKit.button(ctx, "应用音频输入") {
            state.remoteAudioIn.getOrNull(audioIn.selectedItemPosition)?.let {
                remote("audio.in", JSONObject().put("id", it.id))
            }
        })
        row("输出设备", audioOut)
        view.addView(UiKit.button(ctx, "应用音频输出") {
            state.remoteAudioOut.getOrNull(audioOut.selectedItemPosition)?.let {
                remote("audio.out", JSONObject().put("id", it.id))
            }
        })
        row("音量", volume)
        view.addView(speakerMute)
        view.addView(micMute)
        view.addView(speakerPower)
        view.addView(aec)
        view.addView(ns)
        view.addView(agc)
    }

    private fun remote(op: String, params: JSONObject? = null) {
        actions.remoteOp(op, params)
    }

    override fun refresh() {
        val devs = state.remoteVideoDevices.joinToString("|") {
            "${it.name} (${it.id})" }
        if (devs != lastDevices) {
            lastDevices = devs
            UiKit.setItems(videoDevice, devs.split("|").filter { it.isNotEmpty() })
        }
        val profs = state.remoteProfiles.joinToString("|") { it.toString() }
        if (profs != lastProfiles) {
            lastProfiles = profs
            UiKit.setItems(profile, state.remoteProfiles.map { it.toString() })
        }
        val ais = state.remoteAudioIn.joinToString("|") { "${it.name} (${it.id})" } +
            "#" + state.remoteAudioOut.joinToString("|") { "${it.name} (${it.id})" }
        if (ais != lastAudio) {
            lastAudio = ais
            UiKit.setItems(audioIn,
                state.remoteAudioIn.map { "${it.name} (${it.id})" })
            UiKit.setItems(audioOut,
                state.remoteAudioOut.map { "${it.name} (${it.id})" })
        }
        status.text = if (!state.remoteReady) "对端状态未知（点刷新）"
        else "视频=${if (state.remoteVideoOn) "开" else "关"} " +
            "${state.remoteWidth}x${state.remoteHeight}@${state.remoteFps} " +
            "码率=${state.remoteBitrateKbps} 降级=${state.remoteDegradation}\n" +
            "音频=${if (state.remoteAudioOn) "开" else "关"} " +
            "音量=${state.remoteVolume} 喇叭=${state.remoteSpeakerEnabled} " +
            "AEC=${state.remoteAec} NS=${state.remoteNs} AGC=${state.remoteAgc}\n" +
            "rc: ${state.rcLastOp} ok=${state.rcOk} ${state.rcCode} ${state.rcMsg}"
        syncing = true
        speakerMute.isChecked = state.remoteSpeakerMuted
        micMute.isChecked = state.remoteMicMuted
        speakerPower.isChecked = state.remoteSpeakerEnabled
        aec.isChecked = state.remoteAec
        ns.isChecked = state.remoteNs
        agc.isChecked = state.remoteAgc
        volume.progress = state.remoteVolume
        syncing = false
    }
}

// ---------------------------------------------------------------------------

class RobotTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private var syncing = false
    private val enable = UiKit.check(ctx, "允许机器人控制") {
        if (!syncing) actions.robotEnable(it)
    }
    private val showOnVideo = UiKit.check(ctx, "在视频预览页显示摇杆") {
        if (!syncing) actions.setVideoJoystick(it)
    }
    private val speed = UiKit.slider(ctx, 100, state.robotSpeed) { actions.robotSpeed(it) }
    private val speedLabel = UiKit.label(ctx, "速度 ${state.robotSpeed}%")
    private val info = UiKit.label(ctx)
    private val joystick = JoystickView(ctx).also {
        it.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            (240 * ctx.resources.displayMetrics.density).toInt())
        it.onAxis = { x, z -> actions.robotAxis(x, z) }
        it.onRelease = { actions.robotAxis(0, 0) }
    }

    init {
        section("机器人（串口由板卡输出）")
        view.addView(enable)
        view.addView(showOnVideo)
        row("速度", speed)
        view.addView(speedLabel)
        view.addView(joystick)
        view.addView(UiKit.button(ctx, "急停") { actions.robotStop() })
        view.addView(info)
    }

    override fun refresh() {
        speedLabel.text = "速度 ${state.robotSpeed}%"
        syncing = true
        enable.isChecked = state.robotEnabled
        showOnVideo.isChecked = state.showVideoJoystick
        syncing = false
        info.text = "启用=${state.robotEnabled} seq=${state.robotSeq} " +
            "ack=${state.robotAck} 串口=${if (state.robotSerial) "开" else "未知"} " +
            "轴=(${state.robotX}, ${state.robotZ})"
    }
}

// ---------------------------------------------------------------------------

class DiagnosticsTab(ctx: Context, state: AppState, actions: UiActions) :
    BaseTab(ctx, state, actions) {
    private val conn = UiKit.label(ctx)
    private val stats = UiKit.label(ctx)
    private val filter = UiKit.spinner(ctx).also {
        val items = listOf("全部") + LogCategory.values().map { c -> c.label }
        UiKit.setItems(it, items, false)
    }
    private val logText = UiKit.label(ctx).apply {
        textSize = 11f
        setTextIsSelectable(true)
    }
    private val json = UiKit.label(ctx).apply { textSize = 10f }

    init {
        section("连接")
        view.addView(conn)
        section("统计")
        view.addView(stats)
        section("日志")
        row("筛选", filter)
        view.addView(UiKit.button(ctx, "转储 state.json") { actions.dumpState() })
        view.addView(logText)
        section("参数（state.json）")
        view.addView(json)
    }

    override fun refresh() {
        conn.text = "signaling=${state.signaling} my=${state.myId} " +
            "peer=${state.callPeerId} call=${state.callState}\n" +
            "pc=${state.pcIce} sdp=${state.lastSdpType} ice=${state.iceTransport} " +
            "dc=${state.dcState}\n" +
            "in ${state.inboundCodec} ${state.inboundWidth}x${state.inboundHeight}" +
            " decoded=${state.inboundFramesDecoded} fps=${state.inboundFps.toInt()}\n" +
            "out ${state.outboundCodec} ${state.outboundWidth}x${state.outboundHeight}" +
            " encoded=${state.outboundFramesEncoded} fps=${state.outboundFps.toInt()}"
        stats.text = "音频 收包=${state.audioInPackets} 发包=${state.audioOutPackets} " +
            "电平=${state.audioLevel}\n" +
            "远端 视频=${state.remoteVideoOn} ${state.remoteWidth}x${state.remoteHeight}" +
            "@${state.remoteFps} 音量=${state.remoteVolume}"
        val cats = LogCategory.values()
        val idx = filter.selectedItemPosition
        val cat = if (idx <= 0) null else cats.getOrNull(idx - 1)
        logText.text = EventLog.entries(cat).joinToString("\n")
        json.text = state.toJson()
    }
}
