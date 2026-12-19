// SPDX-License-Identifier: GPL-2.0-or-later
// On-screen touch controls for the Android app: two RadialGamePad views over the
// game (recomp/android/third_party/radialgamepad, GPL-3.0-or-later): the d-pad,
// L and SELECT on the left; the face buttons, R and START on the right. What they
// hold goes to the host as PSP button bits (nativeSetButtons), which
// platform_sdl.cpp adds to the keyboard's and the gamepad's.
//
// settings.ini [input], passed on by the host when it has read its settings and
// when GAME SETTINGS > TOUCHSCREEN changes them (configure): touch_controls 0 off,
// 1 always shown, 2 automatic: hidden while a controller (or a handheld's own
// buttons) is used, and from the start when one is connected; shown again as soon
// as the screen is touched; touch_vibration
// (a click on each press and release); touch_size -9..+9, the pads x 2^(n/9), half
// to double. While TOUCHSCREEN is open they are shown whatever the mode (preview).
// Hidden until the host says.
package io.github.greenstrangerjr.aljibaxc

import android.app.Activity
import android.os.SystemClock
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.RelativeLayout
import com.swordfish.radialgamepad.library.RadialGamePad
import com.swordfish.radialgamepad.library.config.ButtonConfig
import com.swordfish.radialgamepad.library.config.CrossConfig
import com.swordfish.radialgamepad.library.config.PrimaryDialConfig
import com.swordfish.radialgamepad.library.config.RadialGamePadConfig
import com.swordfish.radialgamepad.library.config.SecondaryDialConfig
import com.swordfish.radialgamepad.library.event.Event
import com.swordfish.radialgamepad.library.haptics.HapticConfig
import kotlin.math.pow

object TouchControls {
    // The PSP's button bits, as sceCtrl reports them (platform_sdl.cpp uses the same).
    private const val SELECT = 0x1
    private const val START = 0x8
    private const val UP = 0x10
    private const val RIGHT = 0x20
    private const val DOWN = 0x40
    private const val LEFT = 0x80
    private const val L = 0x100
    private const val R = 0x200
    private const val TRIANGLE = 0x1000
    private const val CIRCLE = 0x2000
    private const val CROSS = 0x4000
    private const val SQUARE = 0x8000

    // The d-pad's id in RadialGamePad's events (not a PSP bit).
    private const val DPAD_ID = 1

    private const val MODE_OFF = 0
    private const val MODE_ON = 1
    private const val MODE_AUTO = 2

    private var pads: List<RadialGamePad> = emptyList()
    private var host: Pair<Activity, ViewGroup>? = null
    private var mode = MODE_OFF
    private var vibration = true
    private var size = 0         // -9..+9
    private var preview = false
    private var controllerInUse = false
    private var startChecked = false   // controllerAtStart(): once, at the first attach
    private var held = 0         // buttons held on the touch screen
    private var directions = 0   // directions held on the d-pad
    private var sent = 0

    @JvmStatic
    private external fun nativeSetButtons(buttons: Int)

    /** Puts the controls over the game: [layout] is SDL's layout, its surface in it. */
    @JvmStatic
    fun attach(activity: Activity, layout: ViewGroup) {
        // Automatic mode starts hidden when a controller is connected (a handheld's own
        // buttons are one): shown again as soon as the screen is touched, as after a
        // controller's press.
        if (!startChecked) {
            startChecked = true
            controllerInUse = controllerAtStart()
        }
        host?.let { (_, old) -> pads.forEach { old.removeView(it) } }
        pads = emptyList()
        host = activity to layout
        held = 0
        directions = 0
        send()
        val haptic = if (vibration) HapticConfig.PRESS else HapticConfig.OFF
        val left = RadialGamePad(leftConfig(activity, haptic), 16f, activity)
        val right = RadialGamePad(rightConfig(activity, haptic), 16f, activity)
        left.gravityX = -1f
        left.gravityY = 1f
        right.gravityX = 1f
        right.gravityY = 1f
        // Each pad's box: the lower corner of its side, so the middle of the
        // picture stays free and touches there reach the game's window.
        // SIZE scales both the pads and their boxes (each box at most half the width).
        val scale = 2f.pow(size / 9f)
        val metrics = activity.resources.displayMetrics
        val long = maxOf(metrics.widthPixels, metrics.heightPixels)
        val short = minOf(metrics.widthPixels, metrics.heightPixels)
        val width = minOf(long * 0.36f * scale, long * 0.5f).toInt()
        val height = minOf(short * 0.62f * scale, short.toFloat()).toInt()
        left.primaryDialMaxSizeDp = 150f * scale
        right.primaryDialMaxSizeDp = 150f * scale
        val leftParams = RelativeLayout.LayoutParams(width, height).apply {
            addRule(RelativeLayout.ALIGN_PARENT_LEFT)
            addRule(RelativeLayout.ALIGN_PARENT_BOTTOM)
        }
        val rightParams = RelativeLayout.LayoutParams(width, height).apply {
            addRule(RelativeLayout.ALIGN_PARENT_RIGHT)
            addRule(RelativeLayout.ALIGN_PARENT_BOTTOM)
        }
        layout.addView(left, leftParams)
        layout.addView(right, rightParams)
        pads = listOf(left, right)
        pads.forEach { pad -> pad.setEventListener { onEvent(it) } }
        apply()
    }

    /** settings.ini's touch_controls (0 off, 1 on, 2 automatic), touch_vibration, touch_size; from the host. */
    @JvmStatic
    fun configure(newMode: Int, newVibration: Int, newSize: Int, newPreview: Boolean) {
        mode = newMode.coerceIn(MODE_OFF, MODE_AUTO)
        preview = newPreview
        val v = newVibration != 0
        val s = newSize.coerceIn(-9, 9)
        if (v != vibration || s != size) {
            vibration = v
            size = s
            host?.let { (activity, layout) -> attach(activity, layout) }   // a new size or haptics: new pads
        }
        apply()
    }

    /** A finger on the screen: in automatic mode the controls come back. */
    @JvmStatic
    fun onScreenTouched() {
        if (!controllerInUse) return
        controllerInUse = false
        apply()
    }

    /** A controller's key or stick: in automatic mode the controls step aside. */
    @JvmStatic
    fun onControllerUsed() {
        if (controllerInUse) return
        controllerInUse = true
        apply()
    }

    /** A connected controller: a device with gamepad or joystick input that is not the system's virtual one. */
    private fun controllerAtStart(): Boolean = InputDevice.getDeviceIds().any { id ->
        val device = InputDevice.getDevice(id) ?: return@any false
        !device.isVirtual && (device.supportsSource(InputDevice.SOURCE_GAMEPAD) ||
            device.supportsSource(InputDevice.SOURCE_JOYSTICK))
    }

    private fun visible() = preview || mode == MODE_ON || (mode == MODE_AUTO && !controllerInUse)

    private fun apply() {
        val show = visible()
        for (pad in pads) {
            if (!show && pad.visibility == View.VISIBLE) {
                // Fingers still down are let go first, so nothing stays held.
                val now = SystemClock.uptimeMillis()
                val cancel = MotionEvent.obtain(now, now, MotionEvent.ACTION_CANCEL, 0f, 0f, 0)
                pad.onTouchEvent(cancel)
                cancel.recycle()
            }
            pad.visibility = if (show) View.VISIBLE else View.GONE
        }
        if (!show) {
            held = 0
            directions = 0
            send()
        }
    }

    private fun onEvent(event: Event) {
        when (event) {
            is Event.Button -> held = if (event.action == KeyEvent.ACTION_DOWN) held or event.id else held and event.id.inv()
            is Event.Direction -> if (event.id == DPAD_ID) {
                directions = (if (event.xAxis < -0.5f) LEFT else 0) or (if (event.xAxis > 0.5f) RIGHT else 0) or
                    (if (event.yAxis < -0.5f) UP else 0) or (if (event.yAxis > 0.5f) DOWN else 0)
            }
            else -> return
        }
        send()
    }

    private fun send() {
        val buttons = held or directions
        if (buttons == sent) return
        sent = buttons
        try {
            nativeSetButtons(buttons)
        } catch (missing: UnsatisfiedLinkError) {
            // libmain not loaded yet (SDL loads it in onCreate): nothing to tell.
        }
    }

    private fun icon(activity: Activity, name: String): Int? {
        // The resources keep the European package's name in the US app
        // (aapt2 --rename-manifest-package renames the manifest only).
        val id = activity.resources.getIdentifier(name, "drawable", activity.packageName)
            .takeIf { it != 0 } ?: activity.resources.getIdentifier(name, "drawable", "io.github.greenstrangerjr.aljibaxc")
        return id.takeIf { it != 0 }
    }

    private fun face(activity: Activity, bit: Int, drawable: String, label: String, description: String): ButtonConfig {
        val id = icon(activity, drawable)
        return if (id != null) ButtonConfig(id = bit, iconId = id, contentDescription = description)
        else ButtonConfig(id = bit, label = label, contentDescription = description)
    }

    private fun leftConfig(activity: Activity, haptic: HapticConfig) = RadialGamePadConfig(
        haptic = haptic,
        sockets = 12,
        primaryDial = PrimaryDialConfig.Cross(CrossConfig(DPAD_ID)),
        secondaryDials = listOf(
            SecondaryDialConfig.SingleButton(2, 1f, 0f, ButtonConfig(id = SELECT, label = "SELECT")),
            SecondaryDialConfig.DoubleButton(3, 0f, ButtonConfig(id = L, label = "L"))
        )
    )

    private fun rightConfig(activity: Activity, haptic: HapticConfig) = RadialGamePadConfig(
        haptic = haptic,
        sockets = 12,
        primaryDial = PrimaryDialConfig.PrimaryButtons(
            listOf(
                // Around the circle from the right, counter-clockwise: the PSP's diamond.
                face(activity, CIRCLE, "psp_circle", "O", "Circle"),
                face(activity, TRIANGLE, "psp_triangle", "T", "Triangle"),
                face(activity, SQUARE, "psp_square", "S", "Square"),
                face(activity, CROSS, "psp_cross", "X", "Cross")
            )
        ),
        secondaryDials = listOf(
            SecondaryDialConfig.DoubleButton(2, 0f, ButtonConfig(id = R, label = "R")),
            SecondaryDialConfig.SingleButton(4, 1f, 0f, ButtonConfig(id = START, label = "START"))
        )
    )
}
