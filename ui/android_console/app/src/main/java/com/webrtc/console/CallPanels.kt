package com.webrtc.console

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import org.json.JSONObject
import java.util.Locale

/** 通话页动作出口（悬浮球/设置面板用）。 */
interface CallHost {
    fun hangup()
    fun openDebug()
    fun setAudioBoth(on: Boolean)
    fun setLocalVideo(on: Boolean)
    fun selectLocalDevice(id: String)
    fun applyLocalProfile(p: RemoteProfile)
    fun remoteOp(op: String, params: JSONObject?)
    fun sendCaption(text: String)
}

/**
 * 通话页浮层：主悬浮球展开 4 个功能球（网络/设置/调试/挂断），
 * 网络状态窗口（实时统计 + 码率柱状图）与设置面板。
 */
class CallPanels(c: Context, private val host: CallHost) : FrameLayout(c) {

    private val ctx = c

    var onBallsChanged: (Boolean) -> Unit = {}
    var onOverlayChanged: (String) -> Unit = {}

    private val mainBall: Button
    private val ballsColumn: LinearLayout
    private val dim: FrameLayout
    private val networkCard: LinearLayout
    private val settingsCard: LinearLayout
    private val captionCard: LinearLayout
    private val captionEdit = android.widget.EditText(ctx)
    private class TableCells(val row: android.widget.TableRow,
                             val down: TextView, val up: TextView,
                             val loss: TextView)

    private val videoCells: TableCells
    private val audioCells: TableCells
    private val dataCells: TableCells
    private val totalCells: TableCells
    private val netConn: TextView
    private val netCodec: TextView
    private val chart: NetChartView

    private val remoteHint = TextView(ctx)
    private val audioSwitch = Switch(ctx)
    private val localVideoSwitch = Switch(ctx)
    private val localCam = Spinner(ctx)
    private val localProf = Spinner(ctx)
    private val remoteVideoSwitch = Switch(ctx)
    private val remoteCam = Spinner(ctx)
    private val remoteProf = Spinner(ctx)
    private val bitrateText = TextView(ctx)

    private var syncing = false
    private var lastLocalCams = ""
    private var lastLocalProfs = ""
    private var lastRemoteCams = ""
    private var lastRemoteProfs = ""

    init {
        layoutParams = LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT)
        isClickable = false

        // ---- 悬浮球 ----
        mainBall = ball("≡", Color.parseColor("#2A3B4D")) {
            setBallsOpen(ballsColumn.visibility != View.VISIBLE)
        }
        addView(mainBall, LayoutParams(dp(58), dp(58),
            Gravity.TOP or Gravity.END).apply {
            setMargins(0, dp(16), dp(16), 0)
        })

        ballsColumn = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            visibility = View.GONE
        }
        ballsColumn.addView(ball("网络", Color.parseColor("#1F6FEB")) {
            setBallsOpen(false); setOverlay("network")
        }, LinearLayout.LayoutParams(dp(58), dp(58)).apply {
            setMargins(0, dp(8), 0, 0)
        })
        ballsColumn.addView(ball("设置", Color.parseColor("#8957E5")) {
            setBallsOpen(false); setOverlay("settings")
        }, LinearLayout.LayoutParams(dp(58), dp(58)).apply {
            setMargins(0, dp(8), 0, 0)
        })
        ballsColumn.addView(ball("字幕", Color.parseColor("#1A7F37")) {
            setBallsOpen(false); setOverlay("caption")
        }, LinearLayout.LayoutParams(dp(58), dp(58)).apply {
            setMargins(0, dp(8), 0, 0)
        })
        ballsColumn.addView(ball("调试", Color.parseColor("#6E7A86")) {
            setBallsOpen(false); setOverlay(""); host.openDebug()
        }, LinearLayout.LayoutParams(dp(58), dp(58)).apply {
            setMargins(0, dp(8), 0, 0)
        })
        ballsColumn.addView(ball("挂断", Color.parseColor("#DA3633")) {
            setBallsOpen(false); setOverlay(""); host.hangup()
        }, LinearLayout.LayoutParams(dp(58), dp(58)).apply {
            setMargins(0, dp(8), 0, 0)
        })
        // 主球在右上角，展开的 4 个功能球向下排列。
        addView(ballsColumn, LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP or Gravity.END).apply {
            setMargins(0, dp(82), dp(16), 0)
        })

        // ---- 浮层容器 ----
        dim = FrameLayout(ctx).apply {
            setBackgroundColor(Color.parseColor("#99000000"))
            visibility = View.GONE
            isClickable = true
            setOnClickListener { setOverlay("") }
        }
        addView(dim, LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))

        // 网络窗口
        networkCard = card()
        networkCard.addView(cardTitle("网络状态") { setOverlay("") })
        chart = NetChartView(ctx)
        networkCard.addView(chart, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(64)).apply {
            setMargins(dp(12), dp(4), dp(12), dp(6))
        })
        // 通道统计表：通道 | 下行 | 上行 | 丢包
        val table = android.widget.TableLayout(ctx).apply {
            isStretchAllColumns = false
        }
        table.addView(makeRow("通道", header = true).row)
        videoCells = makeRow("视频")
        audioCells = makeRow("音频")
        dataCells = makeRow("数据")
        totalCells = makeRow("总计")
        for (cells in listOf(videoCells, audioCells, dataCells, totalCells)) {
            table.addView(cells.row)
        }
        networkCard.addView(table, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            setMargins(dp(6), dp(2), dp(6), dp(4))
        })
        netConn = bodyText()
        netCodec = bodyText()
        networkCard.addView(netConn)
        networkCard.addView(netCodec)
        networkCard.addView(TextView(ctx).apply {
            text = "码率由 WebRTC BWE 自动控制"
            textSize = 10f
            setTextColor(Color.parseColor("#6E7A86"))
            setPadding(dp(12), dp(6), dp(12), dp(10))
        })
        dim.addView(networkCard, LayoutParams(
            cardWidth(), ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER))

        // 设置面板
        settingsCard = card()
        settingsCard.addView(cardTitle("设置") { setOverlay("") })
        val scroll = ScrollView(ctx)
        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), 0, dp(12), dp(10))
        }
        remoteHint.apply {
            text = "对端为 Android 客户端，不支持远端控制"
            textSize = 11f
            setTextColor(Color.parseColor("#D29922"))
            setPadding(0, dp(2), 0, dp(4))
            visibility = View.GONE
        }
        body.addView(remoteHint)
        body.addView(section("音频通话"))
        body.addView(audioSwitch.apply {
            text = "开启音频（本端 + 远端）"
            setTextColor(Color.WHITE)
            textSize = 13f
            setPadding(0, dp(2), 0, dp(6))
        })
        body.addView(section("本端视频"))
        body.addView(localVideoSwitch.apply {
            text = "启用本端视频"
            setTextColor(Color.WHITE)
            textSize = 13f
        })
        body.addView(labeled("摄像头", localCam))
        body.addView(labeled("档位", localProf))
        body.addView(section("远端视频"))
        body.addView(remoteVideoSwitch.apply {
            text = "启用远端视频"
            setTextColor(Color.WHITE)
            textSize = 13f
        })
        body.addView(labeled("摄像头", remoteCam))
        body.addView(labeled("档位", remoteProf))
        body.addView(section("码率"))
        body.addView(bitrateText.apply {
            text = "自动（WebRTC BWE）"
            textSize = 12f
            setTextColor(Color.parseColor("#8B98A5"))
            setPadding(0, dp(2), 0, dp(6))
        })
        scroll.addView(body)
        settingsCard.addView(scroll, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(360)))
        dim.addView(settingsCard, LayoutParams(
            cardWidth(), ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER))

        // 文本字幕输入
        captionCard = card()
        captionCard.addView(cardTitle("字幕") { setOverlay("") })
        val capRow = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(12), dp(2), dp(12), dp(12))
        }
        captionEdit.apply {
            hint = "输入字幕（≤200字）"
            textSize = 13f
            isSingleLine = true
            setTextColor(Color.WHITE)
            setHintTextColor(Color.parseColor("#6E7A86"))
        }
        capRow.addView(captionEdit, LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        capRow.addView(Button(ctx).apply {
            text = "发送"
            textSize = 13f
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(14), dp(2), dp(14), dp(2))
            setOnClickListener {
                val text = captionEdit.text.toString()
                host.sendCaption(text)
                captionEdit.setText("")
            }
        }, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT).apply { marginStart = dp(8) })
        captionCard.addView(capRow)
        dim.addView(captionCard, LayoutParams(
            cardWidth(), ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER))

        audioSwitch.setOnCheckedChangeListener { _, on ->
            if (!syncing) host.setAudioBoth(on)
        }
        localVideoSwitch.setOnCheckedChangeListener { _, on ->
            if (!syncing) host.setLocalVideo(on)
        }
        remoteVideoSwitch.setOnCheckedChangeListener { _, on ->
            if (!syncing) host.remoteOp(if (on) "video.on" else "video.off", null)
        }
        localCam.onItemSelectedListener = picker { idx ->
            stateVideoDevices.getOrNull(idx)?.let { host.selectLocalDevice(it.id) }
        }
        localProf.onItemSelectedListener = picker { idx ->
            localProfiles.getOrNull(idx)?.let { host.applyLocalProfile(it) }
        }
        remoteCam.onItemSelectedListener = picker { idx ->
            stateRemoteDevices.getOrNull(idx)?.let {
                host.remoteOp("video.device", JSONObject().put("id", it.id))
            }
        }
        remoteProf.onItemSelectedListener = picker { idx ->
            stateRemoteProfiles.getOrNull(idx)?.let { p ->
                host.remoteOp("video.profile", JSONObject()
                    .put("width", p.width).put("height", p.height)
                    .put("fps", p.fps))
            }
        }
    }

    // 最近一次 refresh 的快照，供 Spinner 回调使用。
    private var stateVideoDevices: List<NamedId> = emptyList()
    private var localProfiles: List<RemoteProfile> = emptyList()
    private var stateRemoteDevices: List<NamedId> = emptyList()
    private var stateRemoteProfiles: List<RemoteProfile> = emptyList()

    /** 主悬浮球屏幕坐标（自动化断言用）。 */
    fun mainBallRect(): String {
        if (mainBall.width == 0) return "0,0,0,0"
        val loc = IntArray(2)
        mainBall.getLocationOnScreen(loc)
        return "${loc[0]},${loc[1]},${mainBall.width},${mainBall.height}"
    }

    fun setBallsOpen(open: Boolean) {
        ballsColumn.visibility = if (open) View.VISIBLE else View.GONE
        onBallsChanged(open)
    }

    fun setOverlay(name: String) {
        val target =
            if (name == "network" || name == "settings" || name == "caption")
                name else ""
        dim.visibility = if (target.isEmpty()) View.GONE else View.VISIBLE
        networkCard.visibility =
            if (target == "network") View.VISIBLE else View.GONE
        settingsCard.visibility =
            if (target == "settings") View.VISIBLE else View.GONE
        captionCard.visibility =
            if (target == "caption") View.VISIBLE else View.GONE
        val imm = ctx.getSystemService(android.content.Context.INPUT_METHOD_SERVICE)
            as android.view.inputmethod.InputMethodManager
        if (target == "caption") {
            captionEdit.post {
                captionEdit.requestFocus()
                imm.showSoftInput(captionEdit,
                    android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT)
            }
        } else {
            imm.hideSoftInputFromWindow(captionEdit.windowToken, 0)
        }
        onOverlayChanged(target)
    }

    /** 每秒随 refreshLoop 更新。 */
    fun refresh(state: AppState) {
        val n = state.net
        chart.push(n.inVideoKbps, n.outVideoKbps)
        val inLoss = lossRate(n.inVideoPackets, n.inVideoLost)
        val aInLoss = lossRate(n.inAudioPackets, n.inAudioLost)
        fun mbps(k: Double) = String.format(Locale.US, "%.2f Mbps", k / 1000.0)
        fun kbps(k: Double) = String.format(Locale.US, "%.0f kbps", k)
        fun pct(v: Double) = String.format(Locale.US, "%.2f%%", v)
        videoCells.down.text = mbps(n.inVideoKbps)
        videoCells.up.text = mbps(n.outVideoKbps)
        videoCells.loss.text = pct(inLoss)
        audioCells.down.text = kbps(n.inAudioKbps)
        audioCells.up.text = kbps(n.outAudioKbps)
        audioCells.loss.text = pct(aInLoss)
        dataCells.down.text = "—"
        dataCells.up.text = "—"
        dataCells.loss.text = "0.00%"
        totalCells.down.text = mbps(n.inVideoKbps + n.inAudioKbps)
        totalCells.up.text = mbps(n.outVideoKbps + n.outAudioKbps)
        val totalLost = n.inVideoLost + n.inAudioLost
        val totalPkts = n.inVideoPackets + n.inAudioPackets + totalLost
        totalCells.loss.text =
            pct(if (totalPkts > 0) totalLost * 100.0 / totalPkts else 0.0)

        val relay = n.localCand == "relay" || n.remoteCand == "relay"
        fun ep(addr: String, port: Int): String =
            if (addr.isEmpty() || port == 0) "—" else "$addr:$port"
        val relayEp = when {
            n.localCand == "relay" -> ep(n.localAddress, n.localPort)
            n.remoteCand == "relay" -> ep(n.remoteAddress, n.remotePort)
            else -> ""
        }
        netConn.text = buildString {
            append(String.format(Locale.US, "连接  %s  RTT %s",
                if (relay) "中继（TURN）" else "直连（P2P）",
                if (n.rttMs >= 0)
                    String.format(Locale.US, "%.0fms", n.rttMs) else "–"))
            append("\n本端  ").append(ep(n.localAddress, n.localPort))
                .append("  (").append(n.localCand.ifEmpty { "—" }).append(")")
            append("\n对端  ").append(ep(n.remoteAddress, n.remotePort))
                .append("  (").append(n.remoteCand.ifEmpty { "—" }).append(")")
            if (relayEp.isNotEmpty() && relayEp != "—") {
                append("\n中继服务器  ").append(relayEp)
            }
            append("\n协议  ").append(n.protocol.ifEmpty { "—" })
                .append(" · DTLS-SRTP ")
                .append(if (n.dtlsState == "connected") "是" else "—")
            append("\n视频  ").append(state.inboundWidth).append("x")
                .append(state.inboundHeight).append("@")
                .append(String.format(Locale.US, "%.0f", state.inboundFps))
                .append("fps · 延时 ")
                .append(String.format(Locale.US, "%.0fms", n.videoDelayMs))
                .append(" · jitter ")
                .append(String.format(Locale.US, "%.0fms", n.inJitterMs))
                .append(" · NACK ").append(n.inVideoNack)
                .append(" · 冻结 ").append(n.inFreezeCount)
        }
        netCodec.text = String.format(Locale.US,
            "编码  被控端: Rockchip MPP\n控制端解码: %s",
            n.decoderImpl.ifEmpty { "–" })

        // 设置面板回显
        syncing = true
        try {
            syncSettings(state)
        } finally {
            syncing = false
        }
    }

    private fun syncSettings(state: AppState) {
        // 对端是 Android（无远端控制 agent）时：音频通话/远端视频整块置灰。
        val canRemote = state.remoteAgent != false
        remoteHint.visibility = if (canRemote) View.GONE else View.VISIBLE
        for (v in listOf(audioSwitch, remoteVideoSwitch, remoteCam, remoteProf)) {
            v.isEnabled = canRemote
            v.alpha = if (canRemote) 1f else 0.4f
        }
        // 本端音频是唯一权威：开关显示本端状态，远端随开关一起动。
        audioSwitch.isChecked = state.localAudioOn
        localVideoSwitch.isChecked = state.localVideoOn
        remoteVideoSwitch.isChecked = state.remoteVideoOn

        stateVideoDevices = state.videoDevices.toList()
        localProfiles = standardProfiles(state.profiles())
        stateRemoteDevices = state.remoteVideoDevices.toList()
        stateRemoteProfiles = standardProfiles(state.remoteProfiles)

        val lc = stateVideoDevices.joinToString("|") { "${it.name}(${it.id})" }
        if (lc != lastLocalCams) {
            lastLocalCams = lc
            setItems(localCam, stateVideoDevices.map { "${it.name} (${it.id})" })
        }
        val lp = localProfiles.joinToString("|") { it.toString() }
        if (lp != lastLocalProfs) {
            lastLocalProfs = lp
            setItems(localProf, localProfiles.map { it.toString() })
        }
        val rc = stateRemoteDevices.joinToString("|") { "${it.name}(${it.id})" }
        if (rc != lastRemoteCams) {
            lastRemoteCams = rc
            setItems(remoteCam, stateRemoteDevices.map { "${it.name} (${it.id})" })
        }
        val rp = stateRemoteProfiles.joinToString("|") { it.toString() }
        if (rp != lastRemoteProfs) {
            lastRemoteProfs = rp
            setItems(remoteProf, stateRemoteProfiles.map { it.toString() })
        }
        // 选中项回显
        val lcIdx = stateVideoDevices.indexOfFirst { it.id == state.localVideoDevice }
        if (lcIdx >= 0 && localCam.selectedItemPosition != lcIdx)
            localCam.setSelection(lcIdx)
        val lpIdx = localProfiles.indexOfFirst {
            it.width == state.localWidth && it.height == state.localHeight &&
                it.fps == state.localFps
        }
        if (lpIdx >= 0 && localProf.selectedItemPosition != lpIdx)
            localProf.setSelection(lpIdx)
        val rcIdx = stateRemoteDevices.indexOfFirst {
            it.id == state.remoteVideoDevice
        }
        if (rcIdx >= 0 && remoteCam.selectedItemPosition != rcIdx)
            remoteCam.setSelection(rcIdx)
        val rpIdx = stateRemoteProfiles.indexOfFirst {
            it.width == state.remoteWidth && it.height == state.remoteHeight &&
                it.fps == state.remoteFps
        }
        if (rpIdx >= 0 && remoteProf.selectedItemPosition != rpIdx)
            remoteProf.setSelection(rpIdx)
        syncing = false
    }

    private fun lossRate(packets: Long, lost: Long): Double {
        val total = packets + lost
        return if (total > 0) lost * 100.0 / total else 0.0
    }

    private fun standardProfiles(list: List<RemoteProfile>): List<RemoteProfile> {
        val std = list.filter {
            ProfileUtil.labelOf(it.width, it.height) in
                setOf("480p", "720p", "1080p")
        }
        return if (std.isNotEmpty()) std else list
    }

    private fun picker(onPick: (Int) -> Unit) =
        object : android.widget.AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: android.widget.AdapterView<*>?,
                                        view: View?, position: Int, id: Long) {
                if (!syncing) onPick(position)
            }

            override fun onNothingSelected(parent: android.widget.AdapterView<*>?) {}
        }

    private fun setItems(sp: Spinner, items: List<String>) {
        val adapter = android.widget.ArrayAdapter(ctx,
            android.R.layout.simple_spinner_item, items)
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item)
        sp.adapter = adapter
    }

    // ------------------------------------------------------------- 构造助手

    private fun ball(text: String, color: Int, onClick: () -> Unit): Button =
        Button(ctx).apply {
            this.text = text
            textSize = if (text.length <= 1) 18f else 11f
            setTextColor(Color.WHITE)
            minWidth = 0
            minimumWidth = 0
            setPadding(0, 0, 0, 0)
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(color)
                setStroke(dp(1), Color.parseColor("#80FFFFFF"))
            }
            setOnClickListener { onClick() }
        }

    private fun card(): LinearLayout = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        background = GradientDrawable().apply {
            cornerRadius = dp(14).toFloat()
            setColor(Color.parseColor("#0F151B"))
            setStroke(dp(1), Color.parseColor("#2A3B4D"))
        }
        setPadding(0, dp(4), 0, 0)
        visibility = View.GONE
    }

    private fun cardTitle(text: String, onClose: () -> Unit): LinearLayout {
        val row = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(14), dp(6), dp(8), dp(4))
        }
        row.addView(TextView(ctx).apply {
            this.text = text
            textSize = 16f
            setTextColor(Color.WHITE)
            setTypeface(Typeface.DEFAULT_BOLD)
        }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        row.addView(Button(ctx).apply {
            this.text = "×"
            textSize = 18f
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(10), 0, dp(10), 0)
            setOnClickListener { onClose() }
        })
        return row
    }

    private fun section(text: String): TextView = TextView(ctx).apply {
        this.text = text
        textSize = 12f
        setTextColor(Color.parseColor("#8B98A5"))
        setPadding(0, dp(8), 0, dp(2))
    }

    private fun bodyText(): TextView = TextView(ctx).apply {
        textSize = 12f
        setTextColor(Color.parseColor("#DDE3EA"))
        setPadding(dp(12), dp(2), dp(12), dp(2))
    }

    /** 网络表格的一行：通道名 + 下行/上行/丢包（数字右对齐、等宽）。 */
    private fun makeRow(label: String, header: Boolean = false): TableCells {
        val row = android.widget.TableRow(ctx)
        row.addView(TextView(ctx).apply {
            text = label
            textSize = 11f
            setTextColor(Color.parseColor(if (header) "#8B98A5" else "#DDE3EA"))
            if (header) setTypeface(Typeface.DEFAULT_BOLD)
            setPadding(dp(12), dp(2), dp(6), dp(2))
        }, android.widget.TableRow.LayoutParams(dp(56),
            ViewGroup.LayoutParams.WRAP_CONTENT))
        val cells = ArrayList<TextView>()
        val titles = listOf("下行", "上行", "丢包")
        for (i in 0 until 3) {
            val tv = TextView(ctx).apply {
                text = if (header) titles[i] else ""
                textSize = 11f
                gravity = Gravity.END
                typeface = Typeface.MONOSPACE
                setTextColor(Color.parseColor(if (header) "#8B98A5" else "#DDE3EA"))
                if (header) setTypeface(Typeface.DEFAULT_BOLD)
                setPadding(dp(4), dp(2), dp(12), dp(2))
            }
            row.addView(tv, android.widget.TableRow.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            cells.add(tv)
        }
        return TableCells(row, cells[0], cells[1], cells[2])
    }

    private fun labeled(label: String, v: View): LinearLayout {
        val row = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(2), 0, dp(2))
        }
        row.addView(TextView(ctx).apply {
            text = label
            textSize = 12f
            setTextColor(Color.parseColor("#8B98A5"))
            setPadding(0, 0, dp(8), 0)
        }, LinearLayout.LayoutParams(dp(60), ViewGroup.LayoutParams.WRAP_CONTENT))
        row.addView(v, LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        return row
    }

    private fun cardWidth(): Int {
        val screen = resources.displayMetrics.widthPixels
        return minOf(dp(620), screen - dp(80))
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    /** 双色码率柱状图（最近 40 个 1s 采样）。 */
    private class NetChartView(ctx: Context) : View(ctx) {
        private val inseq = ArrayList<Double>()
        private val outseq = ArrayList<Double>()
        private val inPaint = Paint().apply { color = Color.parseColor("#3FB950") }
        private val outPaint = Paint().apply { color = Color.parseColor("#1F6FEB") }
        private val bg = Paint().apply { color = Color.parseColor("#1B2836") }

        fun push(inKbps: Double, outKbps: Double) {
            inseq.add(inKbps)
            outseq.add(outKbps)
            while (inseq.size > 40) inseq.removeAt(0)
            while (outseq.size > 40) outseq.removeAt(0)
            invalidate()
        }

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), bg)
            val max = (inseq + outseq).maxOrNull()?.coerceAtLeast(100.0) ?: 100.0
            val n = 40
            val bw = width.toFloat() / n
            fun bars(seq: List<Double>, paint: Paint) {
                val off = (n - seq.size).coerceAtLeast(0)
                for (i in seq.indices) {
                    val x = (off + i) * bw
                    val h = (seq[i] / max * height).toFloat()
                    canvas.drawRect(x, height - h, x + bw * 0.6f,
                        height.toFloat(), paint)
                }
            }
            bars(inseq, inPaint)
            bars(outseq, outPaint)
        }
    }
}
