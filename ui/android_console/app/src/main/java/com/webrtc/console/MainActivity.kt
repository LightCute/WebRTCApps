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
    private lateinit var rootLayout: FrameLayout
    private lateinit var homePane: FrameLayout
    private lateinit var callPane: FrameLayout
    private lateinit var configPane: LinearLayout
    private lateinit var contentRow: LinearLayout
    private lateinit var videoInfo: android.widget.TextView
    private lateinit var tabsPane: LinearLayout
    private lateinit var logPane: LinearLayout
    private lateinit var logFilter: android.widget.Spinner
    private lateinit var logView: TextView
    private lateinit var remoteView: SurfaceViewRenderer
    private lateinit var localView: SurfaceViewRenderer
    private lateinit var homeView: HomeView
    private lateinit var panels: CallPanels
    private lateinit var thumbs: ThumbStore
    private lateinit var captionTopView: StrokeTextView
    private lateinit var captionBottomView: StrokeTextView
    private var captionSeq = 0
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
    private var lastThumbAt = 0L
    private var incomingDialog: android.widget.LinearLayout? = null
    /** 控制端：每通电话只自动开一次媒体。 */
    private var autoMediaDone = false
    /** 远端控制能力探测代号（DC 每次打开递增，屏蔽过期定时器）。 */
    private var agentProbeToken = 0

    private val refreshLoop = object : Runnable {
        override fun run() {
            tabs.getOrNull(tabIndex)?.refresh()
            sessionBar.update(state)
            refreshLogPane()
            refreshVideoInfo()
            updateCaptions()
            homeView.rebuild(state, thumbs)
            panels.refresh(state)
            maybeCaptureThumbnail()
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
        rootLayout = findViewById(R.id.root)
        homePane = findViewById(R.id.homePane)
        callPane = findViewById(R.id.callPane)
        configPane = findViewById(R.id.configPane)
        homeView = HomeView(this)
        homePane.addView(homeView, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))
        thumbs = ThumbStore(this)

        sessionBar = SessionBarView(this)
        configPane.addView(sessionBar, 0, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        tabsPane = findViewById(R.id.tabsPane)
        logPane = findViewById(R.id.logPane)
        logFilter = findViewById(R.id.logFilter)
        logView = findViewById(R.id.logView)
        remoteView = findViewById(R.id.videoView)
        localView = findViewById(R.id.localVideoView)
        tabStrip = findViewById(R.id.tabStrip)
        tabContent = findViewById(R.id.tabContent)
        contentRow = findViewById(R.id.contentRow)
        videoInfo = findViewById(R.id.videoInfo)
        videoInfo.visibility = android.view.View.VISIBLE
        installPipDrag()

        state.showVideoJoystick = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(KEY_VIDEO_STICK, true)
        if (BuildConfig.APP_ROLE != "call") {
            videoStick = JoystickView(this).also { stick ->
                stick.onAxis = { x, z -> robotAxis(x, z) }
                stick.onRelease = { robotAxis(0, 0) }
                stick.visibility = android.view.View.GONE
                callPane.addView(stick, FrameLayout.LayoutParams(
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
        // 主画布显示远端；本端视频开启时作为右下角 PiP。
        localView.visibility = android.view.View.GONE
        session.start(remoteView, localView, state.iceMode)

        state.videoDevices.clear()
        state.videoDevices.addAll(camera.devices())
        // 默认前置摄像头；没有前置时退回第一个。
        (camera.frontDevice() ?: state.videoDevices.firstOrNull())?.let { dev ->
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

        captionTopView = StrokeTextView(this).apply {
            textSize = 20f
            maxLines = 2
            ellipsize = android.text.TextUtils.TruncateAt.END
            gravity = android.view.Gravity.CENTER
            setPadding(dp(8), dp(4), dp(8), dp(4))
            visibility = android.view.View.GONE
        }
        callPane.addView(captionTopView, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            android.view.Gravity.TOP or android.view.Gravity.CENTER_HORIZONTAL)
            .apply {
                setMargins(dp(32), dp(16), dp(32), 0)
                width = (resources.displayMetrics.widthPixels * 0.86).toInt()
            })
        captionBottomView = StrokeTextView(this).apply {
            textSize = 16f
            maxLines = 2
            ellipsize = android.text.TextUtils.TruncateAt.END
            gravity = android.view.Gravity.CENTER
            setPadding(dp(8), dp(4), dp(8), dp(4))
            visibility = android.view.View.GONE
        }
        callPane.addView(captionBottomView, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            android.view.Gravity.BOTTOM or android.view.Gravity.CENTER_HORIZONTAL)
            .apply {
                setMargins(dp(32), 0, dp(32), dp(24))
                width = (resources.displayMetrics.widthPixels * 0.86).toInt()
            })

        panels = CallPanels(this, callHost)
        callPane.addView(panels, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))
        panels.onBallsChanged = { open -> state.uiBallsOpen = open }
        panels.onOverlayChanged = { name -> state.uiOverlay = name }
        homeView.onCall = { peer -> call(peer) }
        homeView.onAdvanced = { showScreen("config") }
        homeView.onRefresh = { refreshRoster() }
        homeView.onReconnect = { connect(lastServer, lastName) }

        sessionBar.onChipClick = { idx ->
            if (!phoneConfig) showScreen("config")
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
            showScreen(if (phoneConfig) "video" else "config")
        }
        logFilter.adapter = android.widget.ArrayAdapter(this,
            android.R.layout.simple_spinner_item,
            ArrayList(listOf("全部") + LogCategory.values().map { it.label }))
        sessionBar.setCompact(!isTablet)
        applyResponsiveLayout(isTablet)
        applyVideoJoystick()
        state.logPaneVisible = false
        sessionBar.setLogVisible(false)

        buildTabs()
        selectTab(0)
        uiHandler.post(refreshLoop)
        uiHandler.post(persistLoop)
        EventLog.add(LogCategory.CONNECTION, "app started")
        showScreen("home")

        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        prefs.getString("server", null)?.let { if (it.isNotEmpty()) lastServer = it }
        val savedName = prefs.getString("name", null)
        // 首次安装按设备生成唯一注册名，避免两台安卓都叫 android_min 冲突。
        lastName = if (!savedName.isNullOrEmpty()) savedName else defaultDeviceName()
        handleIntent(intent)
        // 启动即连信令：首页直接显示在线设备卡片。
        if (intent.getStringExtra("cmd") == null &&
            state.signaling != "signed_in" && state.signaling != "connecting") {
            connect(lastServer, lastName)
        }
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
        val onCallScreen = state.uiScreen == "video" || state.uiScreen == "call"
        // 对端是 Android（无控制 agent）时摇杆无意义，直接隐藏。
        val controllable = state.remoteAgent != false
        videoStick.visibility =
            if (state.showVideoJoystick && onCallScreen && controllable)
                android.view.View.VISIBLE else android.view.View.GONE
        videoStick.alpha = if (state.robotEnabled) 0.85f else 0.4f
    }

    /**
     * 三界面切换：home（设备卡片）/ video（通话全屏）/ config（旧 Tab）。
     * "video" 保持旧状态名，兼容既有自动化断言。
     */
    private fun showScreen(screen: String) {
        val target = if (screen == "call") "video" else screen
        if (target != "video" && ::robot.isInitialized) robotAxis(0, 0)
        state.uiScreen = target
        phoneConfig = target == "config"
        homePane.visibility = if (target == "home")
            android.view.View.VISIBLE else android.view.View.GONE
        callPane.visibility = if (target == "video")
            android.view.View.VISIBLE else android.view.View.GONE
        configPane.visibility = if (target == "config")
            android.view.View.VISIBLE else android.view.View.GONE
        logPane.visibility = if (target == "config" && state.logPaneVisible)
            android.view.View.VISIBLE else android.view.View.GONE
        state.tabsPaneVisible = target == "config"
        if (target == "config") {
            sessionBar.visibility = android.view.View.VISIBLE
            sessionBar.setTabsToggleText("视频")
            sessionBar.setTabsToggleVisible(true)
        } else {
            sessionBar.visibility = android.view.View.GONE
        }
        if (target != "video" && ::panels.isInitialized) {
            panels.setOverlay("")
            panels.setBallsOpen(false)
        }
        if (target == "home") homeView.rebuild(state, thumbs)
        applyVideoJoystick()
    }

    private fun setPhoneScreen(config: Boolean) {
        showScreen(if (config) "config" else "video")
    }

    /** 通话页浮层回调。 */
    private val callHost = object : CallHost {
        override fun hangup() {
            this@MainActivity.hangup()
        }

        override fun openDebug() {
            showScreen("config")
            if (state.uiScreen == "config") selectTab(tabIndex)
        }

        override fun setAudioBoth(on: Boolean) {
            if (on) {
                if (!state.localAudioOn) toggleLocalAudio()
                if (state.dcState == "open" && !state.remoteAudioOn)
                    remoteOp("audio.on")
            } else {
                if (state.localAudioOn) toggleLocalAudio()
                if (state.dcState == "open" && state.remoteAudioOn)
                    remoteOp("audio.off")
            }
        }

        override fun setLocalVideo(on: Boolean) {
            if (on != state.localVideoOn) toggleLocalVideo()
        }

        override fun selectLocalDevice(id: String) {
            this@MainActivity.selectLocalDevice(id)
        }

        override fun applyLocalProfile(p: RemoteProfile) {
            this@MainActivity.applyLocalProfile(p)
        }

        override fun remoteOp(op: String, params: JSONObject?) {
            this@MainActivity.remoteOp(op, params)
        }

        override fun sendCaption(text: String) {
            this@MainActivity.sendCaption(text)
        }
    }

    /**
     * PiP 可拖动：移动超过 8dp 视为拖动（限制在通话页内），
     * 轻点仍保持原来的"切换主/次画面"行为。
     */
    private fun installPipDrag() {
        val threshold = dp(8)
        var downRawX = 0f
        var downRawY = 0f
        var startX = 0f
        var startY = 0f
        var moved = false
        localView.setOnTouchListener { v, e ->
            when (e.actionMasked) {
                android.view.MotionEvent.ACTION_DOWN -> {
                    downRawX = e.rawX
                    downRawY = e.rawY
                    startX = v.x
                    startY = v.y
                    moved = false
                }
                android.view.MotionEvent.ACTION_MOVE -> {
                    val dx = e.rawX - downRawX
                    val dy = e.rawY - downRawY
                    if (!moved && (kotlin.math.abs(dx) > threshold ||
                            kotlin.math.abs(dy) > threshold)) {
                        moved = true
                    }
                    if (moved) {
                        val maxX = (callPane.width - v.width)
                            .coerceAtLeast(0).toFloat()
                        val maxY = (callPane.height - v.height)
                            .coerceAtLeast(0).toFloat()
                        v.x = (startX + dx).coerceIn(0f, maxX)
                        v.y = (startY + dy).coerceIn(0f, maxY)
                    }
                }
                android.view.MotionEvent.ACTION_UP -> {
                    if (!moved) session.swapMainStream()
                }
            }
            true
        }
    }

    /** 首次安装的默认注册名：角色_型号_ANDROID_ID 尾号（两台设备不会重名）。 */
    private fun defaultDeviceName(): String {
        val role = if (BuildConfig.APP_ROLE == "call") "phone" else "pad"
        val model = android.os.Build.MODEL.orEmpty()
            .replace(Regex("[^A-Za-z0-9]"), "").take(10)
        val androidId = try {
            android.provider.Settings.Secure.getString(
                contentResolver,
                android.provider.Settings.Secure.ANDROID_ID).orEmpty()
        } catch (_: Exception) {
            ""
        }
        val tail = androidId.takeLast(4).ifEmpty {
            (System.currentTimeMillis() % 10000).toString()
        }
        return if (model.isNotEmpty()) "${role}_${model}_$tail" else "${role}_$tail"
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
        if (::panels.isInitialized) state.uiBallRect = panels.mainBallRect()
        val loc = IntArray(2)
        localView.getLocationOnScreen(loc)
        state.uiPipRect = "%d,%d,%d,%d".format(loc[0], loc[1],
            localView.width, localView.height)
        if (::videoStick.isInitialized &&
            videoStick.visibility == android.view.View.VISIBLE &&
            callPane.visibility == android.view.View.VISIBLE) {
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

    /** 顶部文本字幕 / 底部 ASR 回显，各自 30 秒后自动隐藏。 */
    private fun updateCaptions() {
        val now = System.currentTimeMillis()
        if (state.captionTop.isNotEmpty() && now - state.captionTopAt > 30_000L) {
            state.captionTop = ""
        }
        if (state.captionBottom.isNotEmpty() &&
            now - state.captionBottomAt > 30_000L) {
            state.captionBottom = ""
        }
        captionTopView.text = state.captionTop
        captionTopView.visibility = if (state.captionTop.isEmpty())
            android.view.View.GONE else android.view.View.VISIBLE
        captionBottomView.text =
            if (state.captionBottom.isEmpty()) "" else "识别：${state.captionBottom}"
        captionBottomView.visibility = if (state.captionBottom.isEmpty())
            android.view.View.GONE else android.view.View.VISIBLE
    }

    /** 收到 DataChannel 字幕（kind=text 顶部 / kind=asr 底部）。 */
    private fun handleCaption(cap: CaptionProtocol.Caption) {
        val now = System.currentTimeMillis()
        if (cap.kind == "asr") {
            state.captionBottom = cap.text
            state.captionBottomAt = now
        } else {
            state.captionTop = cap.text
            state.captionTopAt = now
        }
        EventLog.add(LogCategory.DC, "字幕(${cap.kind}): ${cap.text}")
        updateCaptions()
    }

    /** 本地发送文本字幕：DC 发送 + 本端顶部回显。 */
    fun sendCaption(text: String) {
        val clean = CaptionProtocol.sanitize(text)
        if (clean.isEmpty()) return
        if (state.dcState != "open") {
            EventLog.add(LogCategory.ERROR, "字幕发送失败：DC 未打开")
            return
        }
        val seq = ++captionSeq
        if (!session.sendDc(CaptionProtocol.build(seq, clean))) {
            EventLog.add(LogCategory.ERROR, "字幕发送失败")
            return
        }
        state.captionTop = clean
        state.captionTopAt = System.currentTimeMillis()
        updateCaptions()
        EventLog.add(LogCategory.DC, "字幕发送: $clean")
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
                showScreen(if (target == "call") "video" else target)
            }
            "tab" -> {
                if (!phoneConfig) showScreen("config")
                selectTab(intent.getIntExtra("index", 0))
            }
            "balls" -> {
                if (!phoneConfig) showScreen("video")
                panels.setBallsOpen(intent.getBooleanExtra("on", true))
            }
            "overlay" -> {
                val name = intent.getStringExtra("value") ?: ""
                if (!phoneConfig) showScreen("video")
                panels.setOverlay(name)
            }
            "pane" -> {
                val on = intent.getBooleanExtra("on", true)
                when (intent.getStringExtra("name")) {
                    "log" -> {
                        if (!phoneConfig) showScreen("config")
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
            "thumb" -> captureThumbnailNow()
            "subtitle" -> sendCaption(intent.getStringExtra("text") ?: "")
            "caption_show" -> handleCaption(CaptionProtocol.Caption(
                0, CaptionProtocol.sanitize(intent.getStringExtra("text") ?: ""),
                intent.getStringExtra("kind") ?: "text"))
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

    // ------------------------------------------------------ 缩略图 / 来电弹窗

    private fun peerName(id: Int): String =
        state.roster.firstOrNull { it.id == id }?.name ?: "peer_$id"

    /** 通话中每 10s 抓一帧远端画面，存成该设备的首页缩略图。 */
    private fun maybeCaptureThumbnail() {
        if (state.callState != "connected" && state.callState != "calling") return
        val now = System.currentTimeMillis()
        if (now - lastThumbAt < 10_000L) return
        captureThumbnailNow()
    }

    private fun captureThumbnailNow() {
        val peer = state.callPeerId
        if (peer <= 0) return
        val bmp = session.captureThumbnail() ?: return
        thumbs.save(peerName(peer), bmp)
        lastThumbAt = System.currentTimeMillis()
        state.thumbNames.clear()
        for (p in state.roster) if (thumbs.has(p.name)) state.thumbNames.add(p.name)
        EventLog.add(LogCategory.MEDIA, "缩略图已保存: ${peerName(peer)}")
    }

    private fun showIncomingDialog(from: Int) {
        if (incomingDialog != null) return
        val dim = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            gravity = android.view.Gravity.CENTER
            setBackgroundColor(android.graphics.Color.parseColor("#AA000000"))
            isClickable = true
        }
        val card = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            gravity = android.view.Gravity.CENTER_HORIZONTAL
            setPadding(dp(28), dp(20), dp(28), dp(20))
            background = android.graphics.drawable.GradientDrawable().apply {
                cornerRadius = dp(16).toFloat()
                setColor(android.graphics.Color.parseColor("#131A22"))
                setStroke(dp(1), android.graphics.Color.parseColor("#2A3B4D"))
            }
        }
        card.addView(TextView(this).apply {
            text = "来电"
            textSize = 16f
            setTextColor(android.graphics.Color.parseColor("#8B98A5"))
        })
        card.addView(TextView(this).apply {
            text = peerName(from) + "  #$from"
            textSize = 22f
            setTextColor(android.graphics.Color.WHITE)
            setPadding(0, dp(6), 0, dp(16))
        })
        val row = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.HORIZONTAL
        }
        row.addView(Button(this).apply {
            text = "拒绝"
            textSize = 15f
            setOnClickListener { rejectIncoming() }
        }, LinearLayout.LayoutParams(dp(110), ViewGroup.LayoutParams.WRAP_CONTENT)
            .apply { setMargins(dp(6), 0, dp(6), 0) })
        row.addView(Button(this).apply {
            text = "接听"
            textSize = 15f
            setOnClickListener { answerIncoming() }
        }, LinearLayout.LayoutParams(dp(110), ViewGroup.LayoutParams.WRAP_CONTENT)
            .apply { setMargins(dp(6), 0, dp(6), 0) })
        card.addView(row)
        dim.addView(card, LinearLayout.LayoutParams(
            dp(380), ViewGroup.LayoutParams.WRAP_CONTENT))
        rootLayout.addView(dim, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))
        incomingDialog = dim
    }

    private fun dismissIncoming() {
        incomingDialog?.let { rootLayout.removeView(it) }
        incomingDialog = null
    }

    /**
     * 通话建立后自动开媒体（每通电话一次）：
     * - 控制端（controller）：本端前置 720p@30 + 音频，稳定后再用 rc 让被控端
     *   开 480p@30 视频 + 音频；
     * - 被控端（call，如安卓手机）：自己开本端前置 720p@30 + 音频，
     *   不依赖 rc（Android 端没有远端控制 agent）。
     */
    private fun maybeAutoStartMedia() {
        if (autoMediaDone) return
        if (state.callState != "connected" || state.dcState != "open") return
        autoMediaDone = true
        val isCallRole = BuildConfig.APP_ROLE == "call"
        EventLog.add(LogCategory.MEDIA,
            "自动开媒体（${if (isCallRole) "被控端" else "控制端"}）")
        // 1) 先完成本端音视频的 reoffer。若立刻发 rc，板卡会同时开媒体并
        //    reoffer，双方 offer 撞车（glare）后媒体协商会卡死。
        if (!state.localAudioOn) toggleLocalAudio()
        (camera.frontDevice() ?: state.videoDevices.firstOrNull())?.let { front ->
            if (state.localVideoDevice != front.id) selectLocalDevice(front.id)
        }
        val p720 = state.profiles().firstOrNull {
            it.width == 1280 && it.height == 720 && it.fps == 30
        }
        if (p720 != null && (state.localWidth != p720.width ||
                state.localHeight != p720.height ||
                state.localFps != p720.fps)) {
            applyLocalProfile(p720)
        }
        if (!state.localVideoOn) toggleLocalVideo()
        if (isCallRole) return
        // 2) 控制端：等本端 reoffer 稳定后再让被控端开媒体（音频 + 480p@30）。
        uiHandler.postDelayed({
            if (state.callState != "connected" || state.dcState != "open") {
                return@postDelayed
            }
            if (state.remoteAgent == false) return@postDelayed
            if (!state.remoteAudioOn) remoteOp("audio.on")
            remoteOp("video.profile", JSONObject().put("width", 640)
                .put("height", 480).put("fps", 30))
            remoteOp("video.on")
        }, 1500)
    }

    // ------------------------------------------------------------ UiActions

    override fun connect(server: String, name: String) {
        lastServer = server
        lastName = name
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putString("server", server).putString("name", name).apply()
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
        autoMediaDone = false
        if (!session.startCall()) {
            state.callState = "idle"
            EventLog.add(LogCategory.ERROR, "startCall 失败")
        } else {
            showScreen("video")
            lastThumbAt = 0L
        }
    }

    override fun answerIncoming() {
        if (pendingOffer.isEmpty() || state.incomingFrom <= 0) return
        val from = state.incomingFrom
        session.setIds(state.myId, from)
        state.callPeerId = from
        state.callState = "connected"
        state.incomingFrom = -1
        autoMediaDone = false
        if (!session.startAnswer(pendingOffer)) {
            state.callState = "idle"
            EventLog.add(LogCategory.ERROR, "startAnswer 失败")
        } else {
            showScreen("video")
            lastThumbAt = 0L
        }
        pendingOffer = ""
        dismissIncoming()
    }

    override fun rejectIncoming() {
        if (state.incomingFrom <= 0) return
        signaling.send(SignalingMessages.leave())
        pendingOffer = ""
        state.incomingFrom = -1
        state.callState = "idle"
        dismissIncoming()
        EventLog.add(LogCategory.CONNECTION, "拒绝来电")
    }

    override fun hangup() {
        val peer = state.callPeerId
        if (peer > 0) signaling.send(SignalingMessages.leave())
        endCallLocally("hangup", forceHome = true)
    }

    /**
     * 统一通话收尾：挂断、对端离开、信令断开、ICE 失败都走这里。
     * 在通话中：抓缩略图 → 拆 PC → 停音频/清媒体状态 → 回首页。
     */
    private fun endCallLocally(reason: String, forceHome: Boolean = false) {
        val wasInCall = state.callState == "incoming" ||
            state.callState == "calling" || state.callState == "connected" ||
            state.callPeerId > 0 || state.incomingFrom > 0
        if (!wasInCall && !forceHome) {
            if (state.uiScreen == "video") showScreen("home")
            return
        }
        disableRobotControl(reason)
        captureThumbnailNow()
        dismissIncoming()
        session.closePeerConnection(reason)
        audio.stopCommunicationMode()
        state.localVideoOn = false
        state.localAudioOn = false
        state.localPreview = false
        robot.onDcClosed()
        pendingOffer = ""
        state.incomingFrom = -1
        state.callState = "ended"
        state.pcIce = "closed"
        state.dcState = "closed"
        autoMediaDone = false
        state.remoteAgent = null
        agentProbeToken++
        showScreen("home")
        EventLog.add(LogCategory.CONNECTION, "通话结束: $reason")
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
        if (state.remoteAgent == false) {
            EventLog.add(LogCategory.DC,
                "rc $op 跳过：对端不支持远端控制（Android 客户端）")
            return
        }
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
        if (on && state.remoteAgent == false) {
            state.robotEnabled = false
            EventLog.add(LogCategory.ERROR,
                "机器人控制未启用：对端不支持远端控制")
            android.widget.Toast.makeText(this,
                "对端是 Android 客户端，没有机器人代理",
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
                if (pending?.first == "hello") {
                    state.remoteAgent = true
                    EventLog.add(LogCategory.DC, "对端支持远端控制 agent")
                    if (::panels.isInitialized) panels.refresh(state)
                    applyVideoJoystick()
                }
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
            // 信令没了通话不可能继续：拆掉本端状态并回首页。
            endCallLocally("signaling 断开")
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
                maybeAutoStartMedia()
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
                    showIncomingDialog(event.from)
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
            endCallLocally("peer left $from")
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
                if (s == "FAILED") endCallLocally("ice failed")
            }
        }

        override fun onDcState(s: String) {
            runOnUiThread {
                state.dcState = s.lowercase()
                EventLog.add(LogCategory.DC, "dc $s")
                if (state.dcState == "open") {
                    // 能力探测：板卡/PC 会立刻回 hello；Android 对端没人回。
                    state.remoteAgent = null
                    val token = ++agentProbeToken
                    sendRc("hello", null)
                    sendRc("list", null)
                    uiHandler.postDelayed({
                        if (token == agentProbeToken &&
                            state.dcState == "open" &&
                            state.remoteAgent == null) {
                            state.remoteAgent = false
                            EventLog.add(LogCategory.DC,
                                "对端无远端控制 agent（Android 客户端）")
                            panels.refresh(state)
                            applyVideoJoystick()
                        }
                    }, 1500)
                    maybeAutoStartMedia()
                } else if (state.dcState == "closed") {
                    disableRobotControl("DC 已关闭")
                }
            }
        }

        override fun onDcMessage(text: String) {
            runOnUiThread {
                state.lastDcMessage = text
                val cap = CaptionProtocol.parse(text)
                if (cap != null) {
                    handleCaption(cap)
                    return@runOnUiThread
                }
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

        override fun onNetworkStats(net: NetStats) {
            runOnUiThread { state.net = net }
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
