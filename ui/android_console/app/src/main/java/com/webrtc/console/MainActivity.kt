package com.webrtc.console

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.ViewGroup
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import org.json.JSONObject
import org.webrtc.IceCandidate
import org.webrtc.SurfaceViewRenderer
import org.webrtc.VideoTrack
import java.io.File

class MainActivity : Activity(), UiActions {
    private val state = AppState.get()
    private val uiHandler = Handler(Looper.getMainLooper())
    private lateinit var sessionBar: SessionBarView
    private lateinit var rootLayout: LinearLayout
    private lateinit var contentRow: LinearLayout
    private lateinit var configFloat: Button
    private lateinit var videoInfo: android.widget.TextView
    private lateinit var tabsPane: LinearLayout
    private lateinit var logPane: LinearLayout
    private lateinit var logFilter: android.widget.Spinner
    private lateinit var logView: TextView
    private lateinit var videoPane: FrameLayout
    private lateinit var remoteView: SurfaceViewRenderer
    private lateinit var localView: SurfaceViewRenderer
    /** 视频预览页左下角摇杆（仅 controller 角色创建）。 */
    private lateinit var videoStick: JoystickView
    private lateinit var tabStrip: LinearLayout
    private lateinit var tabContent: FrameLayout

    private lateinit var session: WebRtcSession
    private lateinit var camera: CameraController
    private lateinit var audio: AudioController
    private lateinit var robot: RobotController
    private val signaling = SignalingClient(SignalingListener())

    private val tabs = ArrayList<BaseTab>()
    private var tabIndex = 0
    private var phoneConfig = false
    private val isTablet: Boolean by lazy {
        resources.configuration.smallestScreenWidthDp >= 600
    }
    private var lastServer = "120.79.210.6:8888"
    private var lastName = "android_min"
    private var rcSeq = 0
    private var autoReconnectTried = false
    private val pendingOps = HashMap<Int, Pair<String, JSONObject?>>()
    private var pendingOffer = ""

    private val refreshLoop = object : Runnable {
        override fun run() {
            tabs.getOrNull(tabIndex)?.refresh()
            sessionBar.update(state)
            refreshLogPane()
            refreshVideoInfo()
            uiHandler.postDelayed(this, 1000)
        }
    }
    private val persistLoop = object : Runnable {
        override fun run() {
            if (SessionDebug.persistLoop) {
                writeState()
                writeEvents()
            }
            uiHandler.postDelayed(this, 1000)
        }
    }

    companion object {
        @Volatile private var crashHandlerInstalled = false
        private const val PREFS = "console"
        private const val KEY_VIDEO_STICK = "video_joystick"
    }

    private fun installCrashHandler() {
        if (crashHandlerInstalled) return
        crashHandlerInstalled = true
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            try {
                File(filesDir, "crash.log").appendText(
                    "=== ${java.util.Date()} ${thread.name} ===\n" +
                        android.util.Log.getStackTraceString(error) + "\n")
            } catch (_: Exception) {
            }
            previous?.uncaughtException(thread, error)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        installCrashHandler()
        setContentView(R.layout.activity_main)
        val root = findViewById<android.view.ViewGroup>(android.R.id.content)
            .getChildAt(0) as LinearLayout
        sessionBar = SessionBarView(this)
        root.addView(sessionBar, 0, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        tabsPane = findViewById(R.id.tabsPane)
        logPane = findViewById(R.id.logPane)
        logFilter = findViewById(R.id.logFilter)
        logView = findViewById(R.id.logView)
        videoPane = findViewById(R.id.videoPane)
        remoteView = findViewById(R.id.videoView)
        localView = findViewById(R.id.localVideoView)
        tabStrip = findViewById(R.id.tabStrip)
        tabContent = findViewById(R.id.tabContent)
        rootLayout = root
        contentRow = videoPane.parent as LinearLayout
        videoInfo = findViewById(R.id.videoInfo)
        configFloat = findViewById(R.id.configFloat) ?: Button(this).apply {
            text = "配置"
            textSize = 12f
            alpha = 0.75f
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(10), dp(4), dp(10), dp(4))
            visibility = android.view.View.GONE
            setOnClickListener { setPhoneScreen(true) }
        }.also { cf ->
            videoPane.addView(cf, android.widget.FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.TOP or android.view.Gravity.END)
                .apply { setMargins(dp(8), dp(8), dp(8), dp(8)) })
        }
        videoInfo.visibility = android.view.View.VISIBLE
        localView.setOnClickListener { session.swapMainStream() }

        state.showVideoJoystick = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(KEY_VIDEO_STICK, true)
        if (BuildConfig.APP_ROLE != "call") {
            videoStick = JoystickView(this).also { stick ->
                stick.onAxis = { x, z -> robotAxis(x, z) }
                stick.onRelease = { robotAxis(0, 0) }
                stick.visibility = android.view.View.GONE
                videoPane.addView(stick, FrameLayout.LayoutParams(
                    dp(150), dp(150),
                    android.view.Gravity.BOTTOM or android.view.Gravity.START)
                    .apply { setMargins(dp(16), 0, 0, dp(16)) })
            }
        }

        camera = CameraController(this)
        audio = AudioController(this) { cat, msg -> EventLog.add(cat, msg) }
        robot = RobotController(state, { text -> session.sendDc(text) },
            { cat, msg -> EventLog.add(cat, msg) })
        robot.setSpeed(state.robotSpeed)
        session = WebRtcSession(this, SessionListener())
        // 单画布：无远端时主画布显示本端预览；PiP 暂时隐藏（渲染链路待修）。
        localView.visibility = android.view.View.GONE
        session.start(remoteView, localView, state.iceMode)

        state.videoDevices.clear()
        state.videoDevices.addAll(camera.devices())
        state.videoDevices.firstOrNull()?.let { dev ->
            state.localVideoDevice = dev.id
            state.setProfiles(camera.profiles(dev.id))
            camera.defaultProfile(dev.id)?.let {
                state.localWidth = it.width
                state.localHeight = it.height
                state.localFps = it.fps
            }
        }
        state.audioInDevices.clear()
        state.audioInDevices.addAll(audio.inputDevices())
        state.audioOutDevices.clear()
        state.audioOutDevices.addAll(audio.outputDevices())
        state.audioInDevices.firstOrNull()?.let {
            state.audioInId = it.id
            state.audioInName = it.name
        }
        val defaultOut = audio.defaultOutputId()
        state.audioOutId = defaultOut
        state.audioOutName = state.audioOutDevices
            .firstOrNull { it.id == defaultOut }?.name ?: ""
        state.volume = audio.volumePercent()

        state.uiRole = BuildConfig.APP_ROLE
        state.uiLayout = if (isTablet) "tablet" else "phone"
        // 两端统一：沉浸式全屏，视频/配置两个全屏界面。
        window.decorView.systemUiVisibility =
            (android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
                or android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                or android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                or android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION)
        rootLayout.setPadding(0, 0, 0, 0)
        contentRow.setPadding(0, 0, 0, 0)
        tabContent.setPadding(dp(6), 0, dp(6), 0)
        configFloat.setOnClickListener { setPhoneScreen(true) }

        sessionBar.onChipClick = { idx ->
            if (!phoneConfig) setPhoneScreen(true)
            selectTab(idx)
        }
        sessionBar.onLogToggle = { on ->
            if (phoneConfig) {
                state.logPaneVisible = on
                logPane.visibility = if (on) android.view.View.VISIBLE
                else android.view.View.GONE
                sessionBar.setLogVisible(on)
            }
        }
        sessionBar.onTabsToggle = { _ ->
            setPhoneScreen(!phoneConfig)
        }
        logFilter.adapter = android.widget.ArrayAdapter(this,
            android.R.layout.simple_spinner_item,
            ArrayList(listOf("全部") + LogCategory.values().map { it.label }))
        sessionBar.setCompact(!isTablet)
        applyResponsiveLayout(isTablet)
        applyVideoJoystick()
        state.logPaneVisible = false
        sessionBar.setLogVisible(false)
        setPhoneScreen(false)

        buildTabs()
        selectTab(0)
        uiHandler.post(refreshLoop)
        uiHandler.post(persistLoop)
        EventLog.add(LogCategory.CONNECTION, "app started")
        handleIntent(intent)
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        if (intent == null) return
        setIntent(intent)
        handleIntent(intent)
    }

    override fun onDestroy() {
        uiHandler.removeCallbacks(refreshLoop)
        uiHandler.removeCallbacks(persistLoop)
        signaling.close()
        if (::session.isInitialized) session.dispose()
        if (::audio.isInitialized) audio.stopCommunicationMode()
        super.onDestroy()
    }

    // ------------------------------------------------------------------ UI

    /** 两端统一双全屏，仅按屏幕尺寸调字号/PiP/日志高度。 */
    private fun applyResponsiveLayout(isTablet: Boolean) {
        logPane.layoutParams.height = dp(if (isTablet) 180 else 110)
        val pipW = dp(if (isTablet) 260 else 128)
        val pipH = dp(if (isTablet) 150 else 72)
        (localView.layoutParams as FrameLayout.LayoutParams).apply {
            width = pipW
            height = pipH
        }
        if (::videoStick.isInitialized) {
            val stickPx = dp(if (isTablet) 180 else 150)
            (videoStick.layoutParams as FrameLayout.LayoutParams).apply {
                width = stickPx
                height = stickPx
                setMargins(dp(16), 0, 0, dp(16))
            }
        }
    }

    /** 视频页摇杆：按开关显示；机器人未启用时半透明提示推了没用。 */
    private fun applyVideoJoystick() {
        if (!::videoStick.isInitialized) return
        videoStick.visibility = if (state.showVideoJoystick)
            android.view.View.VISIBLE else android.view.View.GONE
        videoStick.alpha = if (state.robotEnabled) 0.85f else 0.4f
    }

    /** 手机：视频全屏 / 配置全屏 两个界面。 */
    private fun setPhoneScreen(config: Boolean) {
        // 多指操作中途换页 / 摇杆被隐藏时，兜底把轴值归零，避免残留运动。
        if (config && ::robot.isInitialized) robotAxis(0, 0)
        phoneConfig = config
        state.uiScreen = if (config) "config" else "video"
        val showVideo = !config
        videoPane.visibility = if (showVideo) android.view.View.VISIBLE
        else android.view.View.GONE
        tabsPane.visibility = if (showVideo) android.view.View.GONE
        else android.view.View.VISIBLE
        val vp = videoPane.layoutParams as LinearLayout.LayoutParams
        val tp = tabsPane.layoutParams as LinearLayout.LayoutParams
        if (config) {
            vp.weight = 0f
            vp.width = 0
            tp.weight = 0f
            tp.width = LinearLayout.LayoutParams.MATCH_PARENT
        } else {
            vp.weight = 0f
            vp.width = LinearLayout.LayoutParams.MATCH_PARENT
            tp.weight = 0f
            tp.width = 0
        }
        logPane.visibility = if (config && state.logPaneVisible)
            android.view.View.VISIBLE else android.view.View.GONE
        state.tabsPaneVisible = config
        if (config) {
            sessionBar.visibility = android.view.View.VISIBLE
            sessionBar.setTabsToggleText("视频")
            sessionBar.setTabsToggleVisible(true)
            configFloat.visibility = android.view.View.GONE
        } else {
            sessionBar.visibility = android.view.View.GONE
            configFloat.text = "配置"
            configFloat.visibility = android.view.View.VISIBLE
        }
        sessionBar.setTabsVisible(true)
    }

    private fun dp(value: Int): Int = (value *
        resources.displayMetrics.density).toInt()

    private fun buildTabs() {
        tabs.add(ConnectionTab(this, state, this))
        tabs.add(VideoTab(this, state, this))
        tabs.add(AudioTab(this, state, this))
        val controller = BuildConfig.APP_ROLE != "call"
        if (controller) {
            tabs.add(RemoteTab(this, state, this))
            tabs.add(RobotTab(this, state, this))
        }
        tabs.add(DiagnosticsTab(this, state, this))
        val titles = if (controller)
            listOf("连接", "视频", "音频", "远端", "机器人", "诊断")
        else listOf("连接", "视频", "音频", "诊断")
        for (i in titles.indices) {
            val compact = resources.configuration.smallestScreenWidthDp < 600
            val b = Button(this).apply {
                text = titles[i]
                textSize = if (compact) 12f else 14f
                val pad = dp(if (compact) 6 else 10)
                setPadding(pad, dp(2), pad, dp(2))
                minWidth = 0
                minimumWidth = 0
                setOnClickListener { selectTab(i) }
            }
            tabStrip.addView(b, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT))
        }
    }

    private fun selectTab(index: Int) {
        if (index !in tabs.indices) return
        tabIndex = index
        state.uiTab = listOf("连接", "视频", "音频", "远端", "机器人", "诊断")
            .getOrNull(index) ?: ""
        val content = tabs[index].view
        (content.parent as? android.view.ViewGroup)?.removeView(content)
        tabContent.removeAllViews()
        // 手机横屏高度有限，Tab 内容必须可滚动，否则底部控件被裁掉。
        tabContent.addView(UiKit.scroll(this, content))
        tabs[index].refresh()
    }

    private fun refreshVideoInfo() {
        applyVideoJoystick()
        fun line(tag: String, codec: String, w: Int, h: Int, fps: Double): String {
            val c = if (codec.isNullOrEmpty()) "--" else codec
            val res = if (w > 0 && h > 0) "${w}x${h}" else "--"
            return "%s  %s @%dfps  %s".format(tag, res, fps.toInt(), c)
        }
        state.remoteActive = session.isRemoteActive()
        val remoteOn = state.remoteActive && state.inboundWidth > 0
            && state.inboundFramesDecoded > 0
        val localOn = state.localVideoOn && state.outboundWidth > 0
        videoInfo.text =
            line("remote", if (remoteOn) state.inboundCodec else "", 
                if (remoteOn) state.inboundWidth else 0,
                if (remoteOn) state.inboundHeight else 0,
                if (remoteOn) state.inboundFps else 0.0) + "\n" +
            line("local", if (localOn) state.outboundCodec else "",
                if (localOn) state.outboundWidth else 0,
                if (localOn) state.outboundHeight else 0,
                if (localOn) state.outboundFps else 0.0)
        state.uiMainStream = session.mainStream()
        state.uiPipVisible = localView.visibility == android.view.View.VISIBLE
        val loc = IntArray(2)
        localView.getLocationOnScreen(loc)
        state.uiPipRect = "%d,%d,%d,%d".format(loc[0], loc[1],
            localView.width, localView.height)
        if (::videoStick.isInitialized &&
            videoStick.visibility == android.view.View.VISIBLE &&
            videoPane.visibility == android.view.View.VISIBLE) {
            val sloc = IntArray(2)
            videoStick.getLocationOnScreen(sloc)
            state.uiVideoStickVisible = true
            state.uiVideoStickRect = "%d,%d,%d,%d".format(sloc[0], sloc[1],
                videoStick.width, videoStick.height)
        } else {
            state.uiVideoStickVisible = false
            state.uiVideoStickRect = "0,0,0,0"
        }
    }

    private fun refreshLogPane() {
        val cats = LogCategory.values()
        val idx = logFilter.selectedItemPosition
        val cat = if (idx <= 0) null else cats.getOrNull(idx - 1)
        val text = EventLog.entries(cat, 100).joinToString("\n")
        if (logView.text.toString() != text) logView.text = text
    }

    private fun writeEvents() {
        try {
            File(filesDir, "events.log").writeText(
                EventLog.entries(null, 300).joinToString("\n"))
        } catch (_: Exception) {
        }
    }

    private fun writeState() {
        try {
            File(filesDir, "state.json").writeText(state.toJson())
        } catch (e: Exception) {
            EventLog.add(LogCategory.ERROR, "write state: ${e.message}")
        }
    }

    // -------------------------------------------------------- 调试指令入口

    private fun handleIntent(intent: Intent) {
        val cmd = intent.getStringExtra("cmd") ?: return
        if (cmd != "freeze") {
            EventLog.add(LogCategory.CONNECTION, "debug cmd: $cmd")
        }
        when (cmd) {
            "connect" -> connect(
                intent.getStringExtra("server") ?: lastServer,
                intent.getStringExtra("name") ?: lastName)
            "logout" -> logout()
            "refresh" -> refreshRoster()
            "call" -> call(intent.getIntExtra("peer", -1))
            "answer" -> answerIncoming()
            "hangup" -> hangup()
            "ice" -> setIceMode(intent.getStringExtra("mode") ?: "relay")
            "reconnect" -> reconnectNow()
            "video_on" -> if (!state.localVideoOn) toggleLocalVideo()
            "video_off" -> if (state.localVideoOn) toggleLocalVideo()
            "video_device" -> intent.getStringExtra("id")?.let(::selectLocalDevice)
            "video_profile" -> applyLocalProfile(RemoteProfile(
                intent.getIntExtra("width", 0),
                intent.getIntExtra("height", 0),
                intent.getIntExtra("fps", 0)))
            "bitrate" -> applyLocalBitrate(intent.getIntExtra("kbps", 0))
            "framerate" -> applyLocalFramerate(intent.getIntExtra("fps", 0))
            "degradation" ->
                applyLocalDegradation(intent.getStringExtra("mode") ?: "balanced")
            "audio_on" -> if (!state.localAudioOn) toggleLocalAudio()
            "audio_off" -> if (state.localAudioOn) toggleLocalAudio()
            "audio_in" -> intent.getStringExtra("id")?.let(::selectAudioIn)
            "audio_out" -> intent.getStringExtra("id")?.let(::selectAudioOut)
            "volume" -> setVolume(intent.getIntExtra("percent", 50))
            "mic_mute" -> setMicMuted(intent.getBooleanExtra("on", false))
            "speaker_mute" ->
                setSpeakerMuted(intent.getBooleanExtra("on", false))
            "rc" -> sendRcFromIntent(intent)
            "robot_enable" ->
                robotEnable(intent.getBooleanExtra("on", false))
            "robot_speed" -> robotSpeed(intent.getIntExtra("percent", 50))
            "robot_move" -> robotAxis(
                intent.getIntExtra("x", 0), intent.getIntExtra("z", 0))
            "robot_stop" -> robotStop()
            "video_stick" ->
                setVideoJoystick(intent.getBooleanExtra("on", true))
            "screen" -> {
                val target = intent.getStringExtra("value") ?: "video"
                setPhoneScreen(target == "config")
            }
            "tab" -> {
                if (!phoneConfig) setPhoneScreen(true)
                selectTab(intent.getIntExtra("index", 0))
            }
            "pane" -> {
                val on = intent.getBooleanExtra("on", true)
                when (intent.getStringExtra("name")) {
                    "log" -> {
                        if (!phoneConfig) setPhoneScreen(true)
                        state.logPaneVisible = on
                        logPane.visibility = if (on) android.view.View.VISIBLE
                        else android.view.View.GONE
                        sessionBar.setLogVisible(on)
                    }
                    "tabs" -> if (isTablet) {
                        state.tabsPaneVisible = on
                        tabsPane.visibility = if (on) android.view.View.VISIBLE
                        else android.view.View.GONE
                        sessionBar.setTabsVisible(on)
                    } else {
                        setPhoneScreen(on)
                    }
                }
            }
            "render_local" ->
                setLocalRender(intent.getBooleanExtra("on", true))
            "render_remote" ->
                setRemoteRender(intent.getBooleanExtra("on", true))
            "dc_text" ->
                sendDcText(intent.getStringExtra("text") ?: "")
            "reject" -> rejectIncoming()
            "freeze" -> {
                val on = intent.getBooleanExtra("on", true)
                uiHandler.removeCallbacks(refreshLoop)
                if (!on) uiHandler.post(refreshLoop)
            }
            "dump" -> dumpState()
            else -> EventLog.add(LogCategory.ERROR, "unknown debug cmd $cmd")
        }
    }

    private fun sendRcFromIntent(intent: Intent) {
        val op = intent.getStringExtra("op") ?: return
        val params = JSONObject()
        when (op) {
            "video.device", "audio.in", "audio.out", "video.caps" ->
                intent.getStringExtra("id")?.let { params.put("id", it) }
            "video.profile" -> params.put("width", intent.getIntExtra("width", 0))
                .put("height", intent.getIntExtra("height", 0))
                .put("fps", intent.getIntExtra("fps", 0))
            "video.bitrate" -> params.put("kbps", intent.getIntExtra("kbps", 0))
            "video.framerate" -> params.put("fps", intent.getIntExtra("fps", 0))
            "video.degradation" ->
                params.put("mode", intent.getStringExtra("mode") ?: "")
            "audio.volume" ->
                params.put("percent", intent.getIntExtra("percent", 0))
            "audio.speaker_mute", "audio.mic_mute", "audio.speaker_power" ->
                params.put("on", intent.getBooleanExtra("on", false))
            "audio.processing" -> params.put("flag",
                intent.getStringExtra("flag") ?: "")
                .put("on", intent.getBooleanExtra("on", false))
        }
        remoteOp(op, if (params.length() == 0) null else params)
    }

    // ------------------------------------------------------------ UiActions

    override fun connect(server: String, name: String) {
        lastServer = server
        lastName = name
        session.closePeerConnection("connect")
        audio.stopCommunicationMode()
        state.localVideoOn = false
        state.localAudioOn = false
        state.localPreview = false
        robot.onDcClosed()
        state.resetForConnect()
        state.signaling = "connecting"
        signaling.connect(server, name)
        EventLog.add(LogCategory.CONNECTION, "connect $server as $name")
    }

    override fun logout() {
        signaling.close()
        session.closePeerConnection("logout")
        audio.stopCommunicationMode()
        state.localVideoOn = false
        state.localAudioOn = false
        state.localPreview = false
        state.signaling = "idle"
        EventLog.add(LogCategory.CONNECTION, "logout")
    }

    override fun refreshRoster() {
        signaling.send(SignalingMessages.getRoster())
    }

    override fun call(peer: Int) {
        if (peer <= 0 || state.signaling != "signed_in") {
            EventLog.add(LogCategory.ERROR, "call 失败：peer=$peer")
            return
        }
        session.setIds(state.myId, peer)
        state.callPeerId = peer
        state.callState = "calling"
        state.lastSdpType = ""
        if (!session.startCall()) {
            state.callState = "idle"
            EventLog.add(LogCategory.ERROR, "startCall 失败")
        }
    }

    override fun answerIncoming() {
        if (pendingOffer.isEmpty() || state.incomingFrom <= 0) return
        val from = state.incomingFrom
        session.setIds(state.myId, from)
        state.callPeerId = from
        state.callState = "connected"
        state.incomingFrom = -1
        if (!session.startAnswer(pendingOffer)) {
            state.callState = "idle"
            EventLog.add(LogCategory.ERROR, "startAnswer 失败")
        }
        pendingOffer = ""
    }

    override fun rejectIncoming() {
        if (state.incomingFrom <= 0) return
        signaling.send(SignalingMessages.leave())
        pendingOffer = ""
        state.incomingFrom = -1
        state.callState = "idle"
        EventLog.add(LogCategory.CONNECTION, "拒绝来电")
    }

    override fun hangup() {
        val peer = state.callPeerId
        disableRobotControl("hangup")
        session.closePeerConnection("hangup")
        audio.stopCommunicationMode()
        state.localVideoOn = false
        state.localAudioOn = false
        state.localPreview = false
        robot.onDcClosed()
        if (peer > 0) signaling.send(SignalingMessages.leave())
        state.callState = "ended"
        state.pcIce = "closed"
        state.dcState = "closed"
        EventLog.add(LogCategory.CONNECTION, "hangup")
    }

    override fun setIceMode(mode: String) {
        state.iceMode = mode
        state.iceTransport = mode
        val live = if (::session.isInitialized) session.setIceMode(mode) else false
        EventLog.add(LogCategory.CONNECTION,
            "ICE 模式=$mode（${if (live) "通话中，已重建 ICE" else "下次呼叫生效"}）")
    }

    override fun reconnectNow() {
        val server = lastServer
        val name = lastName
        signaling.send(SignalingMessages.leave())
        signaling.close()
        session.closePeerConnection("reconnect")
        audio.stopCommunicationMode()
        state.localVideoOn = false
        state.localAudioOn = false
        state.localPreview = false
        state.resetForConnect()
        signaling.connect(server, name)
    }

    override fun sendDcText(text: String) {
        if (!session.sendDc(text)) {
            EventLog.add(LogCategory.ERROR, "DC 未打开")
        } else {
            EventLog.add(LogCategory.DC, "发送: $text")
        }
    }

    override fun toggleLocalVideo() {
        if (state.localVideoOn) {
            session.stopCamera()
            state.localVideoOn = false
            EventLog.add(LogCategory.MEDIA, "本端视频关闭")
            return
        }
        val profile = RemoteProfile(
            state.localWidth.ifZero(1280), state.localHeight.ifZero(720),
            state.localFps.ifZero(30))
        if (session.startCamera(state.localVideoDevice, profile.width,
                profile.height, profile.fps)) {
            state.localVideoOn = true
            state.localPreview = session.localPreviewReady()
            EventLog.add(LogCategory.MEDIA,
                "preview renderer=${state.localPreview}")
            state.localWidth = profile.width
            state.localHeight = profile.height
            state.localFps = profile.fps
        }
    }

    override fun selectLocalDevice(id: String) {
        if (state.videoDevices.none { it.id == id }) return
        state.localVideoDevice = id
        val list = camera.profiles(id)
        state.setProfiles(list)
        camera.defaultProfile(id)?.let {
            state.localWidth = it.width
            state.localHeight = it.height
            state.localFps = it.fps
        }
        if (state.localVideoOn) {
            session.stopCamera()
            session.startCamera(id, state.localWidth, state.localHeight,
                state.localFps)
        }
        EventLog.add(LogCategory.MEDIA, "本端设备=$id")
    }

    override fun applyLocalProfile(profile: RemoteProfile) {
        if (profile.width <= 0 || profile.height <= 0 || profile.fps <= 0) {
            EventLog.add(LogCategory.ERROR, "档位参数非法")
            return
        }
        state.localWidth = profile.width
        state.localHeight = profile.height
        state.localFps = profile.fps
        if (state.localVideoOn) {
            session.stopCamera()
            session.startCamera(state.localVideoDevice, profile.width,
                profile.height, profile.fps)
        }
    }

    override fun applyLocalBitrate(kbps: Int) {
        state.localBitrateKbps = kbps
        session.applySenderParams(kbps, state.localEncodeFps,
            state.localDegradation)
    }

    override fun applyLocalFramerate(fps: Int) {
        state.localEncodeFps = fps
        session.applySenderParams(state.localBitrateKbps, fps,
            state.localDegradation)
    }

    override fun applyLocalDegradation(mode: String) {
        state.localDegradation = mode
        session.applySenderParams(state.localBitrateKbps,
            state.localEncodeFps, mode)
    }

    override fun setLocalRender(on: Boolean) {
        state.localRenderEnabled = on
        session.setLocalRenderEnabled(on)
    }

    override fun setRemoteRender(on: Boolean) {
        state.remoteRenderEnabled = on
        session.setRemoteRenderEnabled(on)
    }

    override fun toggleLocalAudio() {
        if (state.localAudioOn) {
            session.stopAudio()
            audio.stopCommunicationMode()
            state.localAudioOn = false
        } else {
            audio.startCommunicationMode()
            if (session.startAudio()) state.localAudioOn = true
        }
    }

    override fun selectAudioIn(id: String) {
        if (audio.communicateDevice(id, output = false)) {
            state.audioInId = id
            state.audioInName = state.audioInDevices.firstOrNull { it.id == id }
                ?.name ?: ""
        }
    }

    override fun selectAudioOut(id: String) {
        if (audio.communicateDevice(id, output = true)) {
            state.audioOutId = id
            state.audioOutName = state.audioOutDevices.firstOrNull { it.id == id }
                ?.name ?: ""
        }
    }

    override fun setVolume(percent: Int) {
        state.volume = percent.coerceIn(0, 100)
        audio.setVolumePercent(state.volume)
    }

    override fun setMicMuted(on: Boolean) {
        if (audio.setMicMuted(on)) state.micMuted = on
    }

    override fun setSpeakerMuted(on: Boolean) {
        audio.setSpeakerMuted(on)
        state.speakerMuted = on
    }

    override fun remoteOp(op: String, params: JSONObject?) {
        val error = RemoteProtocol.validate(op, params)
        if (error != null) {
            EventLog.add(LogCategory.ERROR, "rc $op: $error")
            return
        }
        sendRc(op, params)
    }

    override fun robotEnable(on: Boolean) {
        if (on && state.dcState != "open") {
            // 与 PC 一致：没有通话/DC 未打开时不允许启用，避免看门狗随后
            // 把复选框自动改回未勾选造成的“程序自己乱改”现象。
            state.robotEnabled = false
            EventLog.add(LogCategory.ERROR, "机器人控制未启用：DC 未打开")
            android.widget.Toast.makeText(this,
                "请先建立通话并等 DC 打开",
                android.widget.Toast.LENGTH_SHORT).show()
            return
        }
        robot.setEnabled(on)
        applyVideoJoystick()
        EventLog.add(LogCategory.DC, "机器人控制=${if (on) "开" else "关"}")
    }

    /** DC 断开/挂断/对端离开时统一关闭机器人控制，保证复选框与真实状态一致。 */
    private fun disableRobotControl(reason: String) {
        if (!state.robotEnabled) return
        robot.setEnabled(false)
        applyVideoJoystick()
        EventLog.add(LogCategory.CONNECTION, "机器人控制关闭：$reason")
    }

    override fun setVideoJoystick(on: Boolean) {
        state.showVideoJoystick = on
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_VIDEO_STICK, on).apply()
        if (!on) robotAxis(0, 0)
        applyVideoJoystick()
        EventLog.add(LogCategory.CONNECTION,
            "视频页摇杆=${if (on) "显示" else "隐藏"}")
    }

    override fun robotSpeed(percent: Int) {
        robot.setSpeed(percent)
    }

    override fun robotAxis(x: Int, z: Int) {
        robot.setAxis(x, z)
    }

    override fun robotStop() {
        robot.emergencyStop()
    }

    override fun dumpState() {
        writeState()
        EventLog.add(LogCategory.CONNECTION, "state: ${state.toJson()}")
    }

    private fun Int.ifZero(fallback: Int): Int = if (this > 0) this else fallback

    // ------------------------------------------------------------- 信令/会话

    private fun sendRc(op: String, params: JSONObject?) {
        if (state.dcState != "open") {
            EventLog.add(LogCategory.ERROR, "rc $op: DC 未打开")
            return
        }
        val id = ++rcSeq
        pendingOps[id] = op to params
        state.rcLastId = id
        state.rcLastOp = op
        state.rcDone = false
        state.rcOk = false
        state.rcCode = ""
        state.rcMsg = ""
        if (!session.sendDc(RemoteProtocol.request(id, op, params))) {
            EventLog.add(LogCategory.ERROR, "rc $op: 发送失败")
        } else {
            EventLog.add(LogCategory.DC, "rc $op id=$id")
        }
    }

    private fun handleRc(text: String) {
        val rc = RemoteProtocol.parseEnvelope(text) ?: run {
            EventLog.add(LogCategory.DC, "dc: $text")
            return
        }
        when {
            RemoteProtocol.isResponse(rc) -> {
                val id = rc.optInt("id", -1)
                val pending = pendingOps.remove(id)
                val ok = rc.optBoolean("ok", false)
                state.rcDone = true
                state.rcOk = ok
                state.rcCode = rc.optString("code", "")
                state.rcMsg = rc.optString("msg", "")
                RemoteProtocol.applyStatus(rc.optJSONObject("status"), state)
                when (pending?.first) {
                    "list" -> {
                        RemoteProtocol.applyDevices(rc, state)
                        if (state.remoteVideoDevice.isNotEmpty() &&
                            state.remoteProfiles.isEmpty()) {
                            sendRc("video.caps", JSONObject().put("id",
                                state.remoteVideoDevice))
                        }
                    }
                    "video.caps" -> RemoteProtocol.applyCaps(rc, state)
                    "video.device" -> if (ok) {
                        val p = pending.second?.optString("id") ?: ""
                        sendRc("video.caps", JSONObject().put("id", p))
                    }
                }
                EventLog.add(LogCategory.DC,
                    "rc resp ${pending?.first ?: "?"} ok=$ok " +
                        "${state.rcCode} ${state.rcMsg}")
            }
            RemoteProtocol.isEvent(rc) -> {
                val ev = rc.optString("ev")
                if (rc.has("status")) {
                    RemoteProtocol.applyStatus(rc.optJSONObject("status"), state)
                }
                EventLog.add(LogCategory.DC, "rc event $ev")
                if (ev == "devices_changed") sendRc("list", null)
            }
            else -> EventLog.add(LogCategory.DC, "rc: $text")
        }
    }

    private fun handleRobot(text: String) {
        val robotObj = RobotProtocol.parseEnvelope(text) ?: return
        RobotProtocol.parseAck(robotObj)?.let {
            robot.onAck(it)
            EventLog.add(LogCategory.DC, "robot ack ${it.seq}")
        }
        RobotProtocol.parseEvent(robotObj)?.let {
            robot.onSerialEvent(it)
            EventLog.add(LogCategory.DC,
                "robot serial ${if (it.open) "open" else "closed"} ${it.path}")
        }
    }

    private inner class SignalingListener : SignalingClient.Listener {
        override fun onEvent(event: SignalEvent) = runOnUiThread { onSignal(event) }
        override fun onDisconnected(reason: String) = runOnUiThread {
            state.signaling = "error"
            state.lastError = reason
            EventLog.add(LogCategory.ERROR, "signaling 断开: $reason")
        }
    }

    private fun onSignal(event: SignalEvent) {
        when (event) {
            is SignalEvent.Welcome -> {
                autoReconnectTried = false
                state.myId = event.id
                state.signaling = "signed_in"
                EventLog.add(LogCategory.CONNECTION, "signed in id=${event.id}")
                refreshRoster()
            }
            is SignalEvent.Roster -> {
                state.roster.clear()
                state.roster.addAll(event.peers)
                EventLog.add(LogCategory.CONNECTION,
                    "roster ${event.peers.size}")
            }
            is SignalEvent.Answer -> {
                session.setRemoteAnswer(event.sdp)
                state.callState = "connected"
            }
            is SignalEvent.Candidate -> session.addRemoteCandidate(
                IceCandidate(event.sdpMid, event.sdpMLineIndex, event.candidate))
            is SignalEvent.Reoffer -> {
                session.setIds(state.myId, event.from)
                state.callPeerId = event.from
                session.answerToOffer(event.sdp)
                EventLog.add(LogCategory.SIGNAL, "reoffer from ${event.from}")
            }
            is SignalEvent.Call -> {
                if (state.callState == "idle" || state.callState == "ended") {
                    session.setIds(state.myId, event.from)
                    pendingOffer = event.sdp
                    state.incomingFrom = event.from
                    state.callState = "incoming"
                    EventLog.add(LogCategory.CONNECTION,
                        "来电 from ${event.from}")
                } else {
                    signaling.send(SignalingMessages.leave())
                }
            }
            is SignalEvent.Leave -> {
                onPeerLeft(event.from)
            }
            is SignalEvent.PeerGone -> {
                onPeerLeft(event.from)
            }
            is SignalEvent.Error -> {
                state.lastError = "${event.code}: ${event.msg}"
                EventLog.add(LogCategory.ERROR, "signaling ${state.lastError}")
                if (event.code == "name_taken" && !autoReconnectTried) {
                    autoReconnectTried = true
                    uiHandler.postDelayed({ reconnectNow() }, 2000)
                }
            }
            is SignalEvent.Message ->
                EventLog.add(LogCategory.SIGNAL, "message: ${event.text}")
            else -> EventLog.add(LogCategory.SIGNAL, "signal $event")
        }
    }

    private fun onPeerLeft(from: Int) {
        if (state.callPeerId == from || state.incomingFrom == from) {
            disableRobotControl("peer left $from")
            session.closePeerConnection("peer left $from")
            audio.stopCommunicationMode()
            state.localVideoOn = false
            state.localAudioOn = false
            state.localPreview = false
            robot.onDcClosed()
            state.callState = "ended"
            state.pcIce = "closed"
            state.dcState = "closed"
        }
        EventLog.add(LogCategory.CONNECTION, "peer $from 离开")
    }

    private inner class SessionListener : WebRtcSession.Listener {
        override fun onLocalSdp(type: String, sdp: String) {
            runOnUiThread {
                state.lastSdpType = type
                val to = state.callPeerId
                when (type) {
                    "offer" -> signaling.send(SignalingMessages.call(to, sdp))
                    "reoffer" -> signaling.send(SignalingMessages.reoffer(to, sdp))
                    "answer" -> signaling.send(SignalingMessages.answer(to, sdp))
                }
                EventLog.add(LogCategory.SIGNAL, "local $type")
            }
        }

        override fun onIceCandidate(candidate: IceCandidate) {
            signaling.send(SignalingMessages.candidate(state.callPeerId,
                candidate.sdp, candidate.sdpMid ?: "0",
                candidate.sdpMLineIndex))
        }

        override fun onIceState(s: String) {
            runOnUiThread {
                state.pcIce = s
                EventLog.add(LogCategory.CONNECTION, "pc $s")
            }
        }

        override fun onDcState(s: String) {
            runOnUiThread {
                state.dcState = s.lowercase()
                EventLog.add(LogCategory.DC, "dc $s")
                if (state.dcState == "open") {
                    sendRc("hello", null)
                    sendRc("list", null)
                } else if (state.dcState == "closed") {
                    disableRobotControl("DC 已关闭")
                }
            }
        }

        override fun onDcMessage(text: String) {
            runOnUiThread {
                state.lastDcMessage = text
                if (text.contains("\"robot\"")) handleRobot(text)
                else handleRc(text)
            }
        }

        override fun onLayoutChanged(mainVisible: Boolean, main: String,
                                     pipVisible: Boolean, pip: String) {
            runOnUiThread {
                state.uiMainStream = main
                state.uiPipVisible = pipVisible
            }
        }

        override fun onRemoteVideo(track: VideoTrack) = Unit

        override fun onFirstFrame(width: Int, height: Int) {
            runOnUiThread {
                if (state.firstFrameAtMs == 0L) {
                    state.firstFrameAtMs = System.currentTimeMillis()
                }
            }
        }

        override fun onVideoStats(inner: WebRtcSession.Inbound,
                                  outer: WebRtcSession.Outbound) {
            runOnUiThread {
                state.inboundCodec = inner.codec
                state.inboundWidth = inner.width
                state.inboundHeight = inner.height
                state.inboundFramesDecoded = inner.framesDecoded
                state.inboundFps = inner.fps
                state.videoFrames = inner.framesDecoded
                state.outboundCodec = outer.codec
                state.outboundWidth = outer.width
                state.outboundHeight = outer.height
                state.outboundFramesEncoded = outer.framesEncoded
                state.outboundFps = outer.fps
                if (inner.width > 0 && state.firstFrameAtMs == 0L) {
                    state.firstFrameAtMs = System.currentTimeMillis()
                }
            }
        }

        override fun onCandidatePair(localType: String, remoteType: String) {
            runOnUiThread {
                state.localCandidateType = localType
                state.remoteCandidateType = remoteType
            }
        }

        override fun onAudioStats(inboundPackets: Long, outboundPackets: Long,
                                  level: Double) {
            runOnUiThread {
                state.audioInPackets = inboundPackets
                state.audioOutPackets = outboundPackets
                state.audioLevel = level
            }
        }

        override fun onLog(cat: LogCategory, msg: String) {
            runOnUiThread { EventLog.add(cat, msg) }
        }
    }
}
