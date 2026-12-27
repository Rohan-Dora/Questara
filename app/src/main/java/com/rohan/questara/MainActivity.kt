package com.rohan.questara

import android.app.Activity
import android.opengl.GLSurfaceView
import android.os.Bundle
import android.view.*
import android.widget.Button
import android.widget.FrameLayout
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.hypot

object Native {
    init { System.loadLibrary("questara") }
    external fun init()
    external fun resize(w: Int, h: Int)
    external fun frame(mx: Float, my: Float, lx: Float, ly: Float, jump: Boolean, hit: Boolean)
    external fun addAsset(name: String, data: ByteArray)
    external fun assetsReady()
    external fun nextItem(): String
    external fun place()
}

class MainActivity : Activity(), GLSurfaceView.Renderer {
    private lateinit var view: GLSurfaceView
    private val lock = Any()
    private var mx = 0f; private var my = 0f; private var lx = 0f; private var ly = 0f
    private var jump = false; private var hit = false
    private var moveId = -1; private var lookId = -1
    private var startX = 0f; private var startY = 0f; private var lastX = 0f; private var lastY = 0f
    private var downX = 0f; private var downY = 0f; private var downTime = 0L; private var dragged = false

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        view = GLSurfaceView(this).apply {
            setEGLContextClientVersion(3)
            setEGLConfigChooser(8, 8, 8, 8, 24, 0)
            preserveEGLContextOnPause = true
            setRenderer(this@MainActivity)
            setOnTouchListener { _, e -> touch(e) }
        }
        val button = Button(this).apply {
            text = "JUMP"; alpha = 0.6f
            setOnTouchListener { _, e ->
                synchronized(lock) { jump = e.actionMasked != MotionEvent.ACTION_UP && e.actionMasked != MotionEvent.ACTION_CANCEL }
                true
            }
        }
        // GL calls must run on the render thread, hence queueEvent
        val item = Button(this).apply {
            text = "ITEM"; alpha = 0.6f; isAllCaps = false
            setOnClickListener {
                view.queueEvent {
                    val name = Native.nextItem()
                    runOnUiThread { text = name }
                }
            }
        }
        val place = Button(this).apply {
            text = "PLACE"; alpha = 0.6f
            setOnClickListener { view.queueEvent { Native.place() } }
        }
        setContentView(FrameLayout(this).apply {
            isMotionEventSplittingEnabled = true
            addView(view)
            addView(button, FrameLayout.LayoutParams(220, 160, Gravity.BOTTOM or Gravity.END).apply { setMargins(0, 0, 60, 60) })
            addView(place, FrameLayout.LayoutParams(220, 160, Gravity.BOTTOM or Gravity.END).apply { setMargins(0, 0, 60, 240) })
            addView(item, FrameLayout.LayoutParams(320, 140, Gravity.TOP or Gravity.END).apply { setMargins(0, 40, 60, 0) })
        })
    }

    // Left half: drag to walk. Right half: drag to look, tap to break.
    private fun touch(e: MotionEvent): Boolean = synchronized(lock) {
        val i = e.actionIndex
        val id = e.getPointerId(i)
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val x = e.getX(i); val y = e.getY(i)
                if (x < view.width / 2 && moveId < 0) {
                    moveId = id; startX = x; startY = y
                } else if (lookId < 0) {
                    lookId = id; lastX = x; lastY = y; downX = x; downY = y
                    downTime = e.eventTime; dragged = false
                }
            }
            MotionEvent.ACTION_MOVE -> for (p in 0 until e.pointerCount) {
                val x = e.getX(p); val y = e.getY(p)
                if (e.getPointerId(p) == moveId) {
                    mx = ((x - startX) / 150f).coerceIn(-1f, 1f)
                    my = ((y - startY) / 150f).coerceIn(-1f, 1f)
                } else if (e.getPointerId(p) == lookId) {
                    lx += x - lastX; ly += y - lastY; lastX = x; lastY = y
                    if (hypot(x - downX, y - downY) > 25f) dragged = true
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP, MotionEvent.ACTION_CANCEL -> {
                val cancel = e.actionMasked == MotionEvent.ACTION_CANCEL
                if (cancel || id == moveId) { moveId = -1; mx = 0f; my = 0f }
                if (cancel || id == lookId) {
                    if (!cancel && !dragged && e.eventTime - downTime < 300) hit = true
                    lookId = -1
                }
            }
        }
        true
    }

    override fun onSurfaceCreated(gl: GL10?, c: EGLConfig?) {
        Native.init()
        // Every file in assets/questara is picked up; no code change needed for new ones
        assets.list("questara").orEmpty().filter { it.endsWith(".qasset") }.sorted().forEach { file ->
            Native.addAsset(file.removeSuffix(".qasset"), assets.open("questara/$file").use { it.readBytes() })
        }
        Native.assetsReady()
    }
    override fun onSurfaceChanged(gl: GL10?, w: Int, h: Int) { Native.resize(w, h) }
    override fun onDrawFrame(gl: GL10?) {
        synchronized(lock) {
            Native.frame(mx, my, lx, ly, jump, hit)
            lx = 0f; ly = 0f; hit = false
        }
    }

    override fun onPause() { super.onPause(); view.onPause() }
    override fun onResume() {
        super.onResume(); view.onResume()
        window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
    }
}
