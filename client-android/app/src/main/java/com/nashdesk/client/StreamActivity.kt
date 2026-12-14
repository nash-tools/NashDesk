package com.nashdesk.client

import android.annotation.SuppressLint
import android.content.BroadcastReceiver
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ApplicationInfo
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Rect
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.text.Editable
import android.text.TextWatcher
import android.util.Log
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import java.io.ByteArrayOutputStream
import java.io.File
import java.security.MessageDigest
import kotlin.math.abs
import kotlin.math.hypot

class StreamActivity : AppCompatActivity(), SurfaceHolder.Callback, NativeBridge.SessionCallback {

    companion object {
        private const val IDLE_AUTO_DIM_MS = 5 * 60 * 1000L
        private const val MAX_CLIPBOARD_BYTES = 8 * 1024 * 1024

        private const val VK_BACK = 0x08
        private const val VK_TAB = 0x09
        private const val VK_RETURN = 0x0D
        private const val VK_ESCAPE = 0x1B
        private const val VK_LEFT = 0x25
        private const val VK_UP = 0x26
        private const val VK_RIGHT = 0x27
        private const val VK_DOWN = 0x28
        private const val VK_C = 0x43
        private const val VK_V = 0x56

        private const val MOD_CTRL = 0x01
        private const val MOD_ALT = 0x02
        private const val KEY_EVENT_VK_TAP = 3

        private const val MOUSE_LEFT_DOWN = 0x01
        private const val MOUSE_LEFT_UP = 0x02
        private const val MOUSE_RIGHT_DOWN = 0x04
        private const val MOUSE_RIGHT_UP = 0x08

        private const val CLIP_FORMAT_TEXT = 0
        private const val CLIP_FORMAT_PNG = 1
    }

    private lateinit var prefs: PairingPrefs
    private lateinit var rootContainer: View
    private lateinit var videoSurface: SurfaceView
    private lateinit var imeInputBridge: EditText
    private lateinit var overlayPillRoot: LinearLayout
    private lateinit var pillHeader: View
    private lateinit var pillExpandedPanel: View
    private lateinit var modifierBarScroll: HorizontalScrollView
    private lateinit var txtPillSummary: TextView
    private lateinit var txtHudStats: TextView
    private lateinit var btnToggleExpand: TextView
    private lateinit var btnInputMode: Button
    private lateinit var btnAutoDim: Button

    private var wifiLock: WifiManager.WifiLock? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private val uiHandler = Handler(Looper.getMainLooper())
    private var isExpanded = false
    private var isKeyboardOpen = false
    private var ctrlLatched = false
    private var altLatched = false
    private var idleAutoDimEnabled = false
    private var inputMode = InputMode.TOUCH
    private var isDimmed = false
    private var lastTouchOrFrameMs = System.currentTimeMillis()
    private var lastFrameCounterSeenMs = 0L

    // Orientation tracking
    private var activeStreamWidth = 2712
    private var activeStreamHeight = 1220

    // Clipboard sync
    private lateinit var clipboardManager: ClipboardManager
    @Volatile
    private var lastSyncedClipHash: String? = null
    @Volatile
    private var suppressLocalClipUntilMs: Long = 0L
    private var debugClipReceiver: BroadcastReceiver? = null
    private val clipListener = ClipboardManager.OnPrimaryClipChangedListener {
        syncLocalClipboardIfChanged()
    }

    // 3-finger double-tap state
    private var lastThreeFingerTapMs = 0L
    private var pillHiddenByGesture = false

    // Pill drag state
    private var dragStartRawX = 0f
    private var dragStartRawY = 0f
    private var dragStartTransX = 0f
    private var dragStartTransY = 0f
    private var isDraggingPill = false

    // Trackpad gesture state
    private var tpDownMs = 0L
    private var tpDownX = 0f
    private var tpDownY = 0f
    private var tpLastX = 0f
    private var tpLastY = 0f
    private var tpAccumDx = 0f
    private var tpAccumDy = 0f
    private var tpMaxTravel = 0f
    private var tpLastTapUpMs = 0L
    private var tpDragLocked = false
    private var tpTwoFingerMode = false
    private var tpTwoFingerDownMs = 0L
    private var tpTwoFingerTravel = 0f
    private var tpPrevMidX = 0f
    private var tpPrevMidY = 0f
    private var tpScrollAccumX = 0f
    private var tpScrollAccumY = 0f

    private val hudRunnable = object : Runnable {
        override fun run() {
            updateHudAndAutoDim()
            uiHandler.postDelayed(this, 500)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_stream)

        prefs = PairingPrefs(this)
        idleAutoDimEnabled = prefs.idleAutoDimEnabled
        inputMode = prefs.inputMode
        clipboardManager = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager

        rootContainer = findViewById(R.id.rootContainer)
        videoSurface = findViewById(R.id.videoSurface)
        videoSurface.keepScreenOn = true
        imeInputBridge = findViewById(R.id.imeInputBridge)
        overlayPillRoot = findViewById(R.id.overlayPillRoot)
        pillHeader = findViewById(R.id.pillHeader)
        pillExpandedPanel = findViewById(R.id.pillExpandedPanel)
        modifierBarScroll = findViewById(R.id.modifierBarScroll)
        txtPillSummary = findViewById(R.id.txtPillSummary)
        txtHudStats = findViewById(R.id.txtHudStats)
        btnToggleExpand = findViewById(R.id.btnToggleExpand)
        btnInputMode = findViewById(R.id.btnInputMode)
        btnAutoDim = findViewById(R.id.btnAutoDim)

        applyFullBleed120HzMode()
        setupSurfaceTouchForwarding()
        setupOverlayPill()
        setupKeyboardBridge()

        videoSurface.holder.addCallback(this)
        clipboardManager.addPrimaryClipChangedListener(clipListener)
        registerDebugClipReceiverIfDebuggable()

        val hostIp = intent.getStringExtra("host_ip") ?: ""
        val controlPort = intent.getIntExtra("control_port", 48200)

        NativeBridge.startSession(
            hostIp = hostIp,
            controlPort = controlPort,
            deviceName = Build.MODEL ?: "RedmiNote14ProPlus",
            pinDigits = "",
            useToken = false,
            tokenId = null,
            tokenSecret = null,
            callback = this
        )
    }

    override fun onStart() {
        super.onStart()
        Log.i("NashDeskUI", "StreamActivity.onStart")
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        videoSurface.keepScreenOn = true
        acquireLocks()
        uiHandler.post(hudRunnable)
    }

    override fun onResume() {
        super.onResume()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        videoSurface.keepScreenOn = true
        hideSystemBars()
    }

    override fun onStop() {
        Log.i("NashDeskUI", "StreamActivity.onStop")
        uiHandler.removeCallbacks(hudRunnable)
        releaseLocks()
        super.onStop()
    }

    override fun onDestroy() {
        debugClipReceiver?.let {
            try {
                unregisterReceiver(it)
            } catch (_: Exception) {
            }
            debugClipReceiver = null
        }
        try {
            clipboardManager.removePrimaryClipChangedListener(clipListener)
        } catch (_: Exception) {
        }
        NativeBridge.setSurface(null)
        NativeBridge.stopSession()
        super.onDestroy()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        applyFullBleed120HzMode()
        overlayPillRoot.translationX = 0f
        overlayPillRoot.translationY = 0f
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            hideSystemBars()
            syncLocalClipboardIfChanged()
        }
    }

    private fun hideSystemBars() {
        val controller = WindowInsetsControllerCompat(window, rootContainer)
        controller.hide(WindowInsetsCompat.Type.systemBars())
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
    }

    private fun applyFullBleed120HzMode() {
        val lp = window.attributes
        lp.layoutInDisplayCutoutMode =
            WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS

        val disp = display
        if (disp != null) {
            val mode120 = disp.supportedModes.maxByOrNull { it.refreshRate }
            if (mode120 != null) {
                lp.preferredDisplayModeId = mode120.modeId
                lp.preferredRefreshRate = mode120.refreshRate
            }
        }
        window.attributes = lp
        hideSystemBars()

        rootContainer.post {
            val h = rootContainer.height
            val w = rootContainer.width
            if (h > 0 && w > 0) {
                val edgePx = (24 * resources.displayMetrics.density).toInt()
                val midY = h / 2
                val halfBand = (100 * resources.displayMetrics.density).toInt()
                rootContainer.systemGestureExclusionRects = listOf(
                    Rect(0, (midY - halfBand).coerceAtLeast(0), edgePx, (midY + halfBand).coerceAtMost(h)),
                    Rect((w - edgePx).coerceAtLeast(0), (midY - halfBand).coerceAtLeast(0), w, (midY + halfBand).coerceAtMost(h))
                )
            }
        }
    }

    private fun acquireLocks() {
        try {
            val wm = applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager
            if (wm != null) {
                if (wifiLock == null) {
                    @Suppress("DEPRECATION")
                    wifiLock = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "NashDesk:LowLatencyWifi").apply {
                        setReferenceCounted(false)
                    }
                }
                if (wifiLock?.isHeld == false) wifiLock?.acquire()
            }
        } catch (_: Exception) {
        }
        try {
            val pm = applicationContext.getSystemService(Context.POWER_SERVICE) as? PowerManager
            if (pm != null) {
                if (wakeLock == null) {
                    wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "NashDesk:StreamWakeLock").apply {
                        setReferenceCounted(false)
                    }
                }
                if (wakeLock?.isHeld == false) wakeLock?.acquire(12 * 60 * 60 * 1000L)
            }
        } catch (_: Exception) {
        }
    }

    private fun releaseLocks() {
        try {
            if (wifiLock?.isHeld == true) wifiLock?.release()
        } catch (_: Exception) {
        }
        try {
            if (wakeLock?.isHeld == true) wakeLock?.release()
        } catch (_: Exception) {
        }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val surface = holder.surface
        if (surface != null && surface.isValid) {
            try {
                surface.setFrameRate(
                    120f,
                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                    Surface.CHANGE_FRAME_RATE_ALWAYS
                )
            } catch (_: Exception) {
            }
            NativeBridge.setSurface(surface)

            uiHandler.postDelayed({
                val hz = display?.mode?.refreshRate ?: 0f
                if (hz in 1f..115f) {
                    Toast.makeText(
                        this,
                        "HyperOS throttled display to ${hz.toInt()} Hz — set 120 Hz in Settings > Display",
                        Toast.LENGTH_LONG
                    ).show()
                }
            }, 1200)
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (width <= 0 || height <= 0) return
        val isPortrait = height > width
        val targetW = if (isPortrait) 1220 else 2712
        val targetH = if (isPortrait) 2712 else 1220
        if (targetW != activeStreamWidth || targetH != activeStreamHeight) {
            activeStreamWidth = targetW
            activeStreamHeight = targetH
            Log.i("NashDeskUI", "surfaceChanged ${width}x${height} -> setOrientation(${targetW}x${targetH})")
            NativeBridge.setOrientation(targetW, targetH, 120)
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        NativeBridge.setSurface(null)
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun setupSurfaceTouchForwarding() {
        videoSurface.setOnTouchListener { view, event ->
            wakeFromIdleDim()
            lastTouchOrFrameMs = System.currentTimeMillis()

            val actionMasked = event.actionMasked
            if (actionMasked == MotionEvent.ACTION_POINTER_DOWN && event.pointerCount == 3) {
                val now = System.currentTimeMillis()
                if (now - lastThreeFingerTapMs <= 450L) {
                    pillHiddenByGesture = !pillHiddenByGesture
                    overlayPillRoot.visibility = if (pillHiddenByGesture) View.GONE else View.VISIBLE
                    lastThreeFingerTapMs = 0L
                } else {
                    lastThreeFingerTapMs = now
                }
            }

            when (inputMode) {
                InputMode.DISABLED -> return@setOnTouchListener true
                InputMode.TRACKPAD -> {
                    handleTrackpadTouch(event)
                    return@setOnTouchListener true
                }
                InputMode.TOUCH -> Unit
            }

            val w = view.width.coerceAtLeast(1).toFloat()
            val h = view.height.coerceAtLeast(1).toFloat()
            val count = event.pointerCount.coerceAtMost(10)
            val actionIdx = event.actionIndex

            val ids = IntArray(count)
            val actions = IntArray(count)
            val xs = FloatArray(count)
            val ys = FloatArray(count)
            val pressures = IntArray(count)

            for (i in 0 until count) {
                ids[i] = event.getPointerId(i)
                xs[i] = (event.getX(i) / w).coerceIn(0f, 1f)
                ys[i] = (event.getY(i) / h).coerceIn(0f, 1f)
                pressures[i] = (event.getPressure(i) * 1024f).toInt().coerceIn(1, 1024)

                actions[i] = when (actionMasked) {
                    MotionEvent.ACTION_DOWN -> 0 // Down
                    MotionEvent.ACTION_POINTER_DOWN -> if (i == actionIdx) 0 else 1
                    MotionEvent.ACTION_UP -> 2 // Up
                    MotionEvent.ACTION_POINTER_UP -> if (i == actionIdx) 2 else 1
                    MotionEvent.ACTION_CANCEL -> 3 // Cancel
                    else -> 1 // Move
                }
            }

            NativeBridge.sendTouchBatch(ids, actions, xs, ys, pressures)
            true
        }
    }

    private fun handleTrackpadTouch(event: MotionEvent) {
        val now = System.currentTimeMillis()
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                tpDownMs = now
                tpDownX = event.x
                tpDownY = event.y
                tpLastX = event.x
                tpLastY = event.y
                tpAccumDx = 0f
                tpAccumDy = 0f
                tpMaxTravel = 0f
                tpTwoFingerMode = false
                if (now - tpLastTapUpMs <= 280L) {
                    tpDragLocked = true
                    NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_LEFT_DOWN, 0)
                } else {
                    tpDragLocked = false
                }
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                if (event.pointerCount == 2) {
                    if (tpDragLocked) {
                        NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_LEFT_UP, 0)
                        tpDragLocked = false
                    }
                    tpTwoFingerMode = true
                    tpTwoFingerDownMs = now
                    tpTwoFingerTravel = 0f
                    tpPrevMidX = (event.getX(0) + event.getX(1)) * 0.5f
                    tpPrevMidY = (event.getY(0) + event.getY(1)) * 0.5f
                    tpScrollAccumX = 0f
                    tpScrollAccumY = 0f
                }
            }
            MotionEvent.ACTION_MOVE -> {
                if (tpTwoFingerMode && event.pointerCount >= 2) {
                    val midX = (event.getX(0) + event.getX(1)) * 0.5f
                    val midY = (event.getY(0) + event.getY(1)) * 0.5f
                    val mdx = midX - tpPrevMidX
                    val mdy = midY - tpPrevMidY
                    tpPrevMidX = midX
                    tpPrevMidY = midY
                    tpTwoFingerTravel += hypot(mdx, mdy)

                    tpScrollAccumX += mdx * 2.0f
                    tpScrollAccumY += mdy * 2.0f
                    val wheel = tpScrollAccumY.toInt()
                    val hwheel = -tpScrollAccumX.toInt()
                    if (abs(wheel) >= 12 || abs(hwheel) >= 12) {
                        tpScrollAccumY -= wheel
                        tpScrollAccumX += hwheel
                        NativeBridge.sendMouseInput(0, 0, wheel, hwheel, 0, 0)
                    }
                } else if (!tpTwoFingerMode && event.pointerCount == 1) {
                    val rawDx = event.x - tpLastX
                    val rawDy = event.y - tpLastY
                    tpLastX = event.x
                    tpLastY = event.y
                    tpMaxTravel = maxOf(tpMaxTravel, hypot(event.x - tpDownX, event.y - tpDownY))

                    // Sensitivity ~1.6x for crisp 120Hz trackpad control
                    tpAccumDx += rawDx * 1.6f
                    tpAccumDy += rawDy * 1.6f
                    val ix = tpAccumDx.toInt()
                    val iy = tpAccumDy.toInt()
                    if (ix != 0 || iy != 0) {
                        tpAccumDx -= ix
                        tpAccumDy -= iy
                        NativeBridge.sendMouseInput(ix, iy, 0, 0, 0, 0)
                    }
                }
            }
            MotionEvent.ACTION_POINTER_UP -> {
                if (tpTwoFingerMode && event.pointerCount == 2) {
                    if (now - tpTwoFingerDownMs <= 260L && tpTwoFingerTravel < 28f) {
                        NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_RIGHT_DOWN or MOUSE_RIGHT_UP, 0)
                    }
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                if (tpDragLocked) {
                    NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_LEFT_UP, 0)
                    tpDragLocked = false
                    tpLastTapUpMs = 0L
                } else if (!tpTwoFingerMode && (now - tpDownMs <= 220L) && tpMaxTravel < 18f) {
                    NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_LEFT_DOWN or MOUSE_LEFT_UP, 0)
                    tpLastTapUpMs = now
                }
                tpTwoFingerMode = false
            }
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun setupOverlayPill() {
        btnAutoDim.text = if (idleAutoDimEnabled) "AutoDim: ON" else "AutoDim: OFF"
        updateInputModeButton()

        val toggleExpandFn = {
            isExpanded = !isExpanded
            pillExpandedPanel.visibility = if (isExpanded) View.VISIBLE else View.GONE
            btnToggleExpand.text = if (isExpanded) "▼" else "▲"
        }

        pillHeader.setOnTouchListener { _, ev ->
            when (ev.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    dragStartRawX = ev.rawX
                    dragStartRawY = ev.rawY
                    dragStartTransX = overlayPillRoot.translationX
                    dragStartTransY = overlayPillRoot.translationY
                    isDraggingPill = false
                    true
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = ev.rawX - dragStartRawX
                    val dy = ev.rawY - dragStartRawY
                    if (abs(dx) > 10f || abs(dy) > 10f) {
                        isDraggingPill = true
                    }
                    if (isDraggingPill) {
                        overlayPillRoot.translationX = dragStartTransX + dx
                        overlayPillRoot.translationY = dragStartTransY + dy
                    }
                    true
                }
                MotionEvent.ACTION_UP -> {
                    if (!isDraggingPill) {
                        toggleExpandFn()
                    }
                    true
                }
                else -> false
            }
        }

        btnInputMode.setOnClickListener {
            if (tpDragLocked) {
                NativeBridge.sendMouseInput(0, 0, 0, 0, MOUSE_LEFT_UP, 0)
                tpDragLocked = false
            }
            tpTwoFingerMode = false
            inputMode = when (inputMode) {
                InputMode.TOUCH -> InputMode.TRACKPAD
                InputMode.TRACKPAD -> InputMode.DISABLED
                InputMode.DISABLED -> InputMode.TOUCH
            }
            prefs.inputMode = inputMode
            updateInputModeButton()
            if (inputMode == InputMode.TRACKPAD) {
                NativeBridge.sendMouseInput(0, 0, 0, 0, 0, 1) // Snap cursor onto virtual display if outside
            }
        }

        val brButtons = listOf(
            R.id.btnBr15 to 15_000_000,
            R.id.btnBr25 to 25_000_000,
            R.id.btnBr40 to 40_000_000,
            R.id.btnBr60 to 60_000_000,
            R.id.btnBr80 to 80_000_000
        )
        for ((id, bps) in brButtons) {
            findViewById<Button>(id).setOnClickListener {
                NativeBridge.setBitrateBps(bps)
                for ((otherId, _) in brButtons) {
                    findViewById<Button>(otherId).setTextColor(
                        if (otherId == id) 0xFFC9A84C.toInt() else 0xFFE8ECF1.toInt()
                    )
                }
            }
        }

        btnAutoDim.setOnClickListener {
            idleAutoDimEnabled = !idleAutoDimEnabled
            prefs.idleAutoDimEnabled = idleAutoDimEnabled
            btnAutoDim.text = if (idleAutoDimEnabled) "AutoDim: ON" else "AutoDim: OFF"
            if (!idleAutoDimEnabled) {
                wakeFromIdleDim()
            }
        }

        findViewById<Button>(R.id.btnDisconnect).setOnClickListener {
            NativeBridge.stopSession()
            finish()
        }
    }

    private fun updateInputModeButton() {
        val (label, color) = when (inputMode) {
            InputMode.TOUCH -> "Touch" to 0xFFE8ECF1.toInt()
            InputMode.TRACKPAD -> "Trackpad" to 0xFFC9A84C.toInt()
            InputMode.DISABLED -> "Touch: OFF" to 0xFF8892A0.toInt()
        }
        Log.i("NashDeskUI", "InputMode=$label")
        btnInputMode.text = label
        btnInputMode.setTextColor(color)
    }

    private fun setupKeyboardBridge() {
        val imm = getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager

        findViewById<Button>(R.id.btnKeyboard).setOnClickListener {
            isKeyboardOpen = !isKeyboardOpen
            modifierBarScroll.visibility = if (isKeyboardOpen) View.VISIBLE else View.GONE
            if (isKeyboardOpen) {
                imeInputBridge.requestFocus()
                imm.showSoftInput(imeInputBridge, InputMethodManager.SHOW_IMPLICIT)
            } else {
                imm.hideSoftInputFromWindow(imeInputBridge.windowToken, 0)
                imeInputBridge.clearFocus()
            }
        }

        var internalEdit = true
        imeInputBridge.setText(" ")
        imeInputBridge.setSelection(1)
        internalEdit = false

        imeInputBridge.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                if (internalEdit || s == null) return
                if (count == 0 && before > 0 && s.isEmpty()) {
                    NativeBridge.sendVirtualKey(VK_BACK, currentModMask(), KEY_EVENT_VK_TAP)
                    return
                }
                if (count > 0) {
                    val inserted = s.subSequence(start, start + count).toString()
                    if (inserted == "\n") {
                        NativeBridge.sendVirtualKey(VK_RETURN, currentModMask(), KEY_EVENT_VK_TAP)
                    } else if (inserted.isNotEmpty()) {
                        NativeBridge.sendUnicodeText(inserted)
                    }
                }
            }

            override fun afterTextChanged(s: Editable?) {
                if (internalEdit || s == null) return
                if (s.toString() != " ") {
                    internalEdit = true
                    s.replace(0, s.length, " ")
                    imeInputBridge.setSelection(1)
                    internalEdit = false
                }
            }
        })

        imeInputBridge.setOnKeyListener { _, keyCode, event ->
            if (event.action == KeyEvent.ACTION_DOWN) {
                when (keyCode) {
                    KeyEvent.KEYCODE_DEL -> {
                        NativeBridge.sendVirtualKey(VK_BACK, currentModMask(), KEY_EVENT_VK_TAP)
                        return@setOnKeyListener true
                    }
                    KeyEvent.KEYCODE_ENTER -> {
                        NativeBridge.sendVirtualKey(VK_RETURN, currentModMask(), KEY_EVENT_VK_TAP)
                        return@setOnKeyListener true
                    }
                    KeyEvent.KEYCODE_TAB -> {
                        NativeBridge.sendVirtualKey(VK_TAB, currentModMask(), KEY_EVENT_VK_TAP)
                        return@setOnKeyListener true
                    }
                    KeyEvent.KEYCODE_ESCAPE -> {
                        NativeBridge.sendVirtualKey(VK_ESCAPE, currentModMask(), KEY_EVENT_VK_TAP)
                        return@setOnKeyListener true
                    }
                }
            }
            false
        }

        val btnCtrl = findViewById<Button>(R.id.keyCtrl)
        val btnAlt = findViewById<Button>(R.id.keyAlt)
        btnCtrl.setOnClickListener {
            ctrlLatched = !ctrlLatched
            btnCtrl.setTextColor(if (ctrlLatched) 0xFFC9A84C.toInt() else 0xFFE8ECF1.toInt())
        }
        btnAlt.setOnClickListener {
            altLatched = !altLatched
            btnAlt.setTextColor(if (altLatched) 0xFFC9A84C.toInt() else 0xFFE8ECF1.toInt())
        }

        findViewById<Button>(R.id.keyEsc).setOnClickListener { NativeBridge.sendVirtualKey(VK_ESCAPE, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyTab).setOnClickListener { NativeBridge.sendVirtualKey(VK_TAB, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyEnter).setOnClickListener { NativeBridge.sendVirtualKey(VK_RETURN, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyBksp).setOnClickListener { NativeBridge.sendVirtualKey(VK_BACK, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyCopy).setOnClickListener { NativeBridge.sendVirtualKey(VK_C, MOD_CTRL, KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyPaste).setOnClickListener { NativeBridge.sendVirtualKey(VK_V, MOD_CTRL, KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyLeft).setOnClickListener { NativeBridge.sendVirtualKey(VK_LEFT, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyUp).setOnClickListener { NativeBridge.sendVirtualKey(VK_UP, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyDown).setOnClickListener { NativeBridge.sendVirtualKey(VK_DOWN, currentModMask(), KEY_EVENT_VK_TAP) }
        findViewById<Button>(R.id.keyRight).setOnClickListener { NativeBridge.sendVirtualKey(VK_RIGHT, currentModMask(), KEY_EVENT_VK_TAP) }
    }

    private fun currentModMask(): Int {
        var m = 0
        if (ctrlLatched) m = m or MOD_CTRL
        if (altLatched) m = m or MOD_ALT
        return m
    }

    private fun sha256Hex(prefix: Byte, bytes: ByteArray): String {
        val md = MessageDigest.getInstance("SHA-256")
        md.update(prefix)
        md.update(bytes)
        return md.digest().joinToString("") { "%02x".format(it) }
    }

    private fun syncLocalClipboardIfChanged() {
        if (!hasWindowFocus()) return
        if (System.currentTimeMillis() < suppressLocalClipUntilMs) return
        try {
            val clip = clipboardManager.primaryClip ?: return
            if (clip.itemCount == 0) return
            val desc = clip.description
            val item = clip.getItemAt(0)

            // 1. Picture / Snapshot clipboard sync
            val uri = item.uri
            if (uri != null &&
                (desc.hasMimeType("image/*") ||
                    (contentResolver.getType(uri)?.startsWith("image/") == true))) {
                if (uri.authority == "${packageName}.fileprovider" && uri.lastPathSegment == "snapshot.png") return
                Thread {
                    try {
                        val rawBytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return@Thread
                        var bmp = BitmapFactory.decodeByteArray(rawBytes, 0, rawBytes.size) ?: return@Thread
                        var pngOut = ByteArrayOutputStream()
                        bmp.compress(Bitmap.CompressFormat.PNG, 100, pngOut)
                        while (pngOut.size() > MAX_CLIPBOARD_BYTES && bmp.width > 320 && bmp.height > 320) {
                            val scaled = Bitmap.createScaledBitmap(
                                bmp, (bmp.width * 3) / 4, (bmp.height * 3) / 4, true
                            )
                            bmp.recycle()
                            bmp = scaled
                            pngOut = ByteArrayOutputStream()
                            bmp.compress(Bitmap.CompressFormat.PNG, 100, pngOut)
                        }
                        bmp.recycle()
                        val pngBytes = pngOut.toByteArray()
                        if (pngBytes.size <= MAX_CLIPBOARD_BYTES) {
                            val h = sha256Hex(CLIP_FORMAT_PNG.toByte(), pngBytes)
                            if (h != lastSyncedClipHash) {
                                lastSyncedClipHash = h
                                Log.i("NashDeskUI", "Sending local PNG clipboard (${pngBytes.size} bytes)")
                                NativeBridge.sendClipboard(CLIP_FORMAT_PNG, pngBytes)
                            }
                        }
                    } catch (_: Exception) {
                    }
                }.start()
                return
            }

            // 2. Text clipboard sync
            val text = item.coerceToText(this)?.toString() ?: return
            if (text.isEmpty()) return
            val utf8 = text.toByteArray(Charsets.UTF_8)
            if (utf8.size <= MAX_CLIPBOARD_BYTES) {
                val h = sha256Hex(CLIP_FORMAT_TEXT.toByte(), utf8)
                if (h != lastSyncedClipHash) {
                    lastSyncedClipHash = h
                    Log.i("NashDeskUI", "Sending local text clipboard (${utf8.size} bytes)")
                    NativeBridge.sendClipboard(CLIP_FORMAT_TEXT, utf8)
                }
            }
        } catch (_: Exception) {
        }
    }

    private fun registerDebugClipReceiverIfDebuggable() {
        if ((applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) == 0) return
        val recv = object : BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: Intent?) {
                if (intent == null) return
                val txt = intent.getStringExtra("text")
                if (!txt.isNullOrEmpty()) {
                    clipboardManager.setPrimaryClip(ClipData.newPlainText("NashDeskTest", txt))
                    return
                }
                if (intent.getBooleanExtra("png_test", false)) {
                    val bmp = Bitmap.createBitmap(240, 160, Bitmap.Config.ARGB_8888)
                    val c = Canvas(bmp)
                    c.drawColor(Color.rgb(28, 35, 51))
                    val dir = File(cacheDir, "clipboard").apply { mkdirs() }
                    val file = File(dir, "local_test.png")
                    file.outputStream().use { out ->
                        bmp.compress(Bitmap.CompressFormat.PNG, 100, out)
                    }
                    bmp.recycle()
                    val uri = FileProvider.getUriForFile(this@StreamActivity, "${packageName}.fileprovider", file)
                    clipboardManager.setPrimaryClip(ClipData.newUri(contentResolver, "LocalTestPng", uri))
                }
            }
        }
        debugClipReceiver = recv
        ContextCompat.registerReceiver(
            this,
            recv,
            IntentFilter("com.nashdesk.client.TEST_SET_CLIPBOARD"),
            ContextCompat.RECEIVER_EXPORTED
        )
    }

    override fun onClipboardReceived(format: Int, data: ByteArray) {
        if (data.isEmpty()) return
        val h = sha256Hex(format.toByte(), data)
        lastSyncedClipHash = h
        suppressLocalClipUntilMs = System.currentTimeMillis() + 1000L

        if (format == CLIP_FORMAT_TEXT) {
            val text = String(data, Charsets.UTF_8)
            Log.i("NashDeskUI", "onClipboardReceived TEXT (${data.size} bytes)")
            runOnUiThread {
                try {
                    clipboardManager.setPrimaryClip(ClipData.newPlainText("NashDesk", text))
                } catch (e: Exception) {
                    Log.e("NashDeskUI", "setPrimaryClip text failed", e)
                }
            }
        } else if (format == CLIP_FORMAT_PNG) {
            Log.i("NashDeskUI", "onClipboardReceived PNG (${data.size} bytes)")
            Thread {
                try {
                    val dir = File(cacheDir, "clipboard").apply { mkdirs() }
                    val file = File(dir, "snapshot.png")
                    file.writeBytes(data)
                    val uri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
                    runOnUiThread {
                        try {
                            clipboardManager.setPrimaryClip(ClipData.newUri(contentResolver, "NashDesk Snapshot", uri))
                        } catch (e: Exception) {
                            Log.e("NashDeskUI", "setPrimaryClip PNG failed", e)
                        }
                    }
                } catch (e: Exception) {
                    Log.e("NashDeskUI", "save snapshot.png failed", e)
                }
            }.start()
        }
    }

    private fun updateHudAndAutoDim() {
        val s = NativeBridge.getStatsArray()
        val connected = s[0] != 0L
        val rxFps = s[1]
        val decFps = s[2]
        val rttMs = s[3] / 1000.0
        val decMs = s[4] / 1000.0
        val encMs = s[5] / 1000.0
        val mbps = s[6] / 1_000_000
        val pli = s[7]
        val lastFrameMs = s[8]

        if (lastFrameMs > lastFrameCounterSeenMs) {
            lastFrameCounterSeenMs = lastFrameMs
            lastTouchOrFrameMs = System.currentTimeMillis()
            wakeFromIdleDim()
        }

        if (connected) {
            txtPillSummary.text = "${decFps}fps | ${mbps}M"
            txtHudStats.text = String.format(
                "RX:%d Dec:%d | RTT:%.1fms Enc:%.1fms Dec:%.1fms | PLI:%d",
                rxFps, decFps, rttMs, encMs, decMs, pli
            )
        } else {
            txtPillSummary.text = "Connecting..."
        }

        if (idleAutoDimEnabled && !isDimmed &&
            (System.currentTimeMillis() - lastTouchOrFrameMs >= IDLE_AUTO_DIM_MS)) {
            isDimmed = true
            val lp = window.attributes
            lp.screenBrightness = 0.02f
            window.attributes = lp
        }
    }

    private fun wakeFromIdleDim() {
        if (isDimmed) {
            isDimmed = false
            val lp = window.attributes
            lp.screenBrightness = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
            window.attributes = lp
        }
    }

    override fun onTokenIssued(tokenId: ByteArray, tokenSecret: ByteArray) {
        prefs.saveToken(tokenId, tokenSecret)
    }

    override fun onDisconnected(reason: String) {
        Log.i("NashDeskUI", "onDisconnected: $reason")
        runOnUiThread {
            if (reason == "INVALID_TOKEN") {
                prefs.clearToken()
                Toast.makeText(this, "Host rejected saved token", Toast.LENGTH_LONG).show()
            } else {
                Toast.makeText(this, reason, Toast.LENGTH_SHORT).show()
            }
            finish()
        }
    }
}
