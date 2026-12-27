package com.rohan.questara

import android.app.Activity
import android.graphics.Color
import android.opengl.GLSurfaceView
import android.os.Bundle
import android.view.*
import android.widget.*
import java.io.File
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.abs

object Native {
    init { System.loadLibrary("questara") }
    external fun open(path: String, seed: Int)
    external fun save()
    external fun init()
    external fun resize(w: Int, h: Int)
    external fun frame(mx: Float, my: Float, lx: Float, ly: Float, jump: Boolean, hit: Boolean)
    external fun addAsset(name: String, data: ByteArray)
    external fun assetsReady()
    external fun nextItem(): String
    external fun place()
    external fun item(): String
    external fun stat(i: Int): Int
}

class MainActivity : Activity(), GLSurfaceView.Renderer {
    private var view: GLSurfaceView? = null
    private lateinit var hud: TextView
    private lateinit var itemButton: ImageButton
    private val lock = Any()
    private val held = BooleanArray(5) // up, down, left, right, jump
    private var lx = 0f; private var ly = 0f; private var action = 0; private var frames = 0
    private var lastX = 0f; private var lastY = 0f; private var moved = 0f; private var downTime = 0L

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        menu()
    }

    private fun screen(title: String, items: List<Triple<String, Int, () -> Unit>>) {
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER_HORIZONTAL; setPadding(0, dp(24), 0, dp(24)) }
        box.addView(TextView(this).apply { text = title; textSize = 40f; setTextColor(Color.WHITE); gravity = Gravity.CENTER })
        for ((label, image, run) in items) box.addView(Button(this).apply {
            text = label
            setCompoundDrawablesRelativeWithIntrinsicBounds(image, 0, 0, 0)
            setOnClickListener { run() }
        }, dp(280), dp(64))
        setContentView(ScrollView(this).apply { setBackgroundColor(Color.rgb(36, 60, 92)); addView(box) })
    }

    private fun menu() = screen("QUESTARA", listOf(Triple("Play", R.drawable.ic_play, { worlds() }), Triple("Quit", R.drawable.ic_quit, { finish() })))

    private fun worlds() {
        val saved = filesDir.listFiles { f -> f.name.endsWith(".dat") }.orEmpty().sortedBy { it.name }
        val items = mutableListOf<Triple<String, Int, () -> Unit>>()
        for (f in saved) items.add(Triple("World ${f.nameWithoutExtension}", R.drawable.ic_world, { play(f) }))
        items.add(Triple("New world", R.drawable.ic_new, { play(File(filesDir, "${System.currentTimeMillis() / 1000}.dat")) }))
        if (saved.isNotEmpty()) items.add(Triple("Delete oldest world", R.drawable.ic_delete, { saved.first().delete(); worlds() }))
        items.add(Triple("Back", R.drawable.ic_back, { menu() }))
        screen("Worlds", items)
    }

    private fun play(file: File) {
        synchronized(lock) { Native.open(file.path, (file.nameWithoutExtension.toLong() % 9973).toInt()) }
        val gl = GLSurfaceView(this).apply {
            setEGLContextClientVersion(3)
            setEGLConfigChooser(8, 8, 8, 8, 24, 0)
            setRenderer(this@MainActivity)
            setOnTouchListener { _, e -> look(e) }
        }
        view = gl
        val root = FrameLayout(this)
        root.addView(gl)
        hud = TextView(this).apply { textSize = 18f; setTextColor(Color.WHITE); setShadowLayer(4f, 2f, 2f, Color.BLACK)
            gravity = Gravity.CENTER_VERTICAL; compoundDrawablePadding = dp(6)
            setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.ic_heart, 0, 0, 0) }
        root.addView(hud, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.CENTER_HORIZONTAL))
        fun button(image: Int, gravity: Int, x: Int, y: Int, onTouch: (Boolean) -> Unit) {
            val b = ImageButton(this).apply {
                setImageResource(image); setBackgroundColor(Color.TRANSPARENT)
                scaleType = ImageView.ScaleType.FIT_CENTER; setPadding(0, 0, 0, 0)
                setOnTouchListener { _, e ->
                    val a = e.actionMasked
                    synchronized(lock) { onTouch(a != MotionEvent.ACTION_UP && a != MotionEvent.ACTION_CANCEL) }
                    true
                }
            }
            val p = FrameLayout.LayoutParams(dp(64), dp(64), gravity)
            if (gravity and Gravity.END == Gravity.END) p.marginEnd = dp(x) else p.marginStart = dp(x)
            p.bottomMargin = dp(y)
            root.addView(b, p)
            if (image == R.drawable.block_dirt) itemButton = b
        }
        val left = Gravity.BOTTOM or Gravity.START
        val right = Gravity.BOTTOM or Gravity.END
        button(R.drawable.ic_up, left, 84, 140) { held[0] = it }
        button(R.drawable.ic_down, left, 84, 12) { held[1] = it }
        button(R.drawable.ic_left, left, 16, 76) { held[2] = it }
        button(R.drawable.ic_right, left, 152, 76) { held[3] = it }
        button(R.drawable.ic_jump, right, 24, 24) { held[4] = it }
        button(R.drawable.ic_put, right, 100, 24) { if (it) action = 2 }
        button(R.drawable.block_dirt, right, 24, 100) { if (it) Native.nextItem() }
        setContentView(root)
        immersive()
    }

    // Drag to look around; a short tap breaks a block or hits a mob
    private fun look(e: MotionEvent): Boolean = synchronized(lock) {
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> { lastX = e.x; lastY = e.y; moved = 0f; downTime = e.eventTime }
            MotionEvent.ACTION_MOVE -> {
                lx += e.x - lastX; ly += e.y - lastY
                moved += abs(e.x - lastX) + abs(e.y - lastY)
                lastX = e.x; lastY = e.y
            }
            MotionEvent.ACTION_UP -> if (moved < dp(16) && e.eventTime - downTime < 300) action = 1
        }
        true
    }

    override fun onSurfaceCreated(gl: GL10?, c: EGLConfig?) { synchronized(lock) {
        Native.init()
        assets.list("questara").orEmpty().filter { it.endsWith(".qasset") }.sorted().forEach { f ->
            Native.addAsset(f.removeSuffix(".qasset"), assets.open("questara/$f").use { it.readBytes() })
        }
        Native.assetsReady()
    } }
    override fun onSurfaceChanged(gl: GL10?, w: Int, h: Int) { Native.resize(w, h) }
    override fun onDrawFrame(gl: GL10?) {
        synchronized(lock) {
            val mx = (if (held[3]) 1f else 0f) - (if (held[2]) 1f else 0f)
            val my = (if (held[1]) 1f else 0f) - (if (held[0]) 1f else 0f)
            Native.frame(mx, my, lx, ly, held[4], action == 1)
            if (action == 2) Native.place()
            lx = 0f; ly = 0f; action = 0
            if (frames++ % 10 == 0) {
                val images = mapOf("grass" to R.drawable.block_grass, "log" to R.drawable.block_wood, "leaves" to R.drawable.block_leaves)
                val name = Native.item(); val n = Native.stat(2)
                val image = images[name] ?: R.drawable.block_dirt
                val text = "${Native.stat(0)}/20   Food ${Native.stat(1)}/20   $name" + if (n >= 0) " x$n" else ""
                runOnUiThread { itemButton.setImageResource(image); hud.text = text }
            }
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        val gl = view ?: return finish()
        synchronized(lock) { Native.save() }
        gl.onPause(); view = null; held.fill(false)
        worlds()
    }

    private fun immersive() {
        window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
    }
    override fun onPause() {
        super.onPause()
        view?.let { synchronized(lock) { Native.save() }; it.onPause() }
        held.fill(false)
    }
    override fun onResume() { super.onResume(); view?.onResume(); immersive() }
}
