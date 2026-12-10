package com.webrtc.console

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * 首页：在线设备卡片网格（crossdesk 风格）。
 * 每张卡片 = 缩略图 + 名称 + 在线状态；点击直接呼叫。
 */
class HomeView(c: Context) : LinearLayout(c) {

    private val ctx = c

    var onCall: (Int) -> Unit = {}
    var onAdvanced: () -> Unit = {}
    var onRefresh: () -> Unit = {}
    var onReconnect: () -> Unit = {}

    private val title: TextView
    private val statusDot: TextView
    private val statusText: TextView
    private val grid: LinearLayout
    private val empty: TextView
    private val footer: TextView
    private var lastSig = ""

    init {
        orientation = VERTICAL
        setBackgroundColor(Color.parseColor("#0B1015"))
        setPadding(0, dp(6), 0, 0)

        val header = LinearLayout(ctx).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(18), dp(8), dp(14), dp(8))
        }
        title = TextView(ctx).apply {
            text = "在线设备"
            textSize = 21f
            setTextColor(Color.WHITE)
            setTypeface(Typeface.DEFAULT_BOLD)
        }
        header.addView(title, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        statusDot = TextView(ctx).apply {
            text = "●"
            textSize = 12f
            setTextColor(Color.parseColor("#8B98A5"))
            setPadding(dp(10), 0, dp(4), 0)
        }
        header.addView(statusDot, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        statusText = TextView(ctx).apply {
            text = "未连接"
            textSize = 12f
            setTextColor(Color.parseColor("#8B98A5"))
        }
        header.addView(statusText, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        header.addView(View(ctx), LinearLayout.LayoutParams(0, 1, 1f))
        header.addView(smallButton("刷新") { onRefresh() })
        header.addView(smallButton("⚙ 高级") { onAdvanced() })
        addView(header, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))

        val scroll = ScrollView(ctx).apply { isFillViewport = true }
        val body = LinearLayout(ctx).apply {
            orientation = VERTICAL
            setPadding(dp(12), dp(4), dp(12), dp(12))
        }
        grid = LinearLayout(ctx).apply { orientation = VERTICAL }
        body.addView(grid, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        empty = TextView(ctx).apply {
            text = "暂无在线设备\n请确认机器人 / PC 已上线"
            textSize = 14f
            gravity = Gravity.CENTER
            setTextColor(Color.parseColor("#6E7A86"))
            setPadding(0, dp(48), 0, 0)
            visibility = View.GONE
        }
        body.addView(empty, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        scroll.addView(body, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
        addView(scroll, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))

        footer = TextView(ctx).apply {
            text = "点击设备卡片即可呼叫"
            textSize = 11f
            setTextColor(Color.parseColor("#6E7A86"))
            setPadding(dp(18), dp(4), dp(18), dp(8))
        }
        addView(footer, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT))
    }

    /** 状态变了才重建（roster/登录态/缩略图版本）。 */
    fun rebuild(state: AppState, thumbs: ThumbStore) {
        val peers = state.roster.filter { it.id > 0 && it.id != state.myId }
        val sig = peers.joinToString("|") {
            "${it.id}:${it.name}:${it.state}:${thumbs.has(it.name)}"
        } + "#" + state.signaling + "#${state.myId}"
        if (sig == lastSig) return
        lastSig = sig

        val online = state.signaling == "signed_in"
        statusDot.setTextColor(Color.parseColor(
            if (online) "#3FB950" else "#D29922"))
        statusText.text = when {
            online -> "已登录 · #${state.myId}"
            state.signaling == "connecting" -> "连接中…"
            state.signaling == "error" -> "连接失败 · 点此重连"
            else -> "未连接 · 点此重连"
        }
        statusText.isClickable = !online
        statusText.setOnClickListener { if (!online) onReconnect() }
        footer.text = if (online) "点击设备卡片即可呼叫 · 共 ${peers.size} 台"
        else "服务器未登录，可在 ⚙ 高级 → 连接 中注册"

        grid.removeAllViews()
        empty.visibility = if (peers.isEmpty()) View.VISIBLE else View.GONE
        state.uiHomeCards = peers.size
        state.thumbNames.clear()
        for (p in peers) if (thumbs.has(p.name)) state.thumbNames.add(p.name)

        val cols = if (resources.configuration.smallestScreenWidthDp >= 600)
            3 else 2
        for (chunk in peers.chunked(cols)) {
            val row = LinearLayout(ctx).apply { orientation = HORIZONTAL }
            for (p in chunk) {
                val lp = LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                    setMargins(dp(6), dp(6), dp(6), dp(6))
                }
                row.addView(card(p, thumbs), lp)
            }
            for (i in chunk.size until cols) {
                row.addView(View(ctx), LinearLayout.LayoutParams(
                    0, 1, 1f).apply {
                    setMargins(dp(6), dp(6), dp(6), dp(6))
                })
            }
            grid.addView(row, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT))
        }
    }

    private fun card(peer: RosterPeer, thumbs: ThumbStore): View {
        val card = LinearLayout(ctx).apply {
            orientation = VERTICAL
            setPadding(dp(2), dp(2), dp(2), dp(8))
            background = GradientDrawable().apply {
                cornerRadius = dp(12).toFloat()
                setColor(Color.parseColor("#131A22"))
                setStroke(dp(1), Color.parseColor("#22303C"))
            }
            setOnClickListener { onCall(peer.id) }
        }
        val img = ImageView(ctx).apply {
            scaleType = ImageView.ScaleType.CENTER_CROP
            background = GradientDrawable(
                GradientDrawable.Orientation.TL_BR,
                intArrayOf(Color.parseColor("#1B2836"),
                    Color.parseColor("#101820")))
            setImageBitmap(thumbs.load(peer.name))
        }
        card.addView(img, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(110)))

        val nameRow = LinearLayout(ctx).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(10), dp(6), dp(10), 0)
        }
        val dot = TextView(ctx).apply {
            text = "●"
            textSize = 11f
            setTextColor(Color.parseColor(
                if (peer.state == "busy") "#D29922" else "#3FB950"))
            setPadding(0, 0, dp(5), 0)
        }
        nameRow.addView(dot)
        nameRow.addView(TextView(ctx).apply {
            text = peer.name
            textSize = 15f
            setTextColor(Color.WHITE)
            setTypeface(Typeface.DEFAULT_BOLD)
        }, LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        card.addView(nameRow)

        card.addView(TextView(ctx).apply {
            text = "${if (peer.state == "busy") "忙线中" else "在线"} · #${peer.id}"
            textSize = 11f
            setTextColor(Color.parseColor("#8B98A5"))
            setPadding(dp(10), dp(2), dp(10), 0)
        })
        return card
    }

    private fun smallButton(text: String, onClick: () -> Unit): Button =
        Button(ctx).apply {
            this.text = text
            textSize = 12f
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(10), dp(2), dp(10), dp(2))
            setOnClickListener { onClick() }
        }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()
}
