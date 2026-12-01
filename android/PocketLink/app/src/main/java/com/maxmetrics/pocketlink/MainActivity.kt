package com.maxmetrics.pocketlink

import android.Manifest
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.runtime.mutableStateOf
import com.maxmetrics.pocketlink.ui.MiniMuxApp

/**
 * MiniMux Link's one window (redesign 2026-11-27, the design notes):
 * Home, Memory and Settings as tabs at the bottom, a first-run guide. The
 * Bluetooth work is in LinkService; the screens are in ui/.
 */
class MainActivity : ComponentActivity() {

    // the tab a notification asked for ("todos", "approve"), consumed by the UI
    val openTab = mutableStateOf<String?>(null)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.statusBarColor = Color.BLACK
        window.navigationBarColor = Color.BLACK
        restoreLastAnswer(this)
        openTab.value = intent?.getStringExtra("tab")
        setContent { MiniMuxApp(this) }
        if (LinkService.hasPermissions(this)) LinkService.start(this)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        intent.getStringExtra("tab")?.let { openTab.value = it }
    }

    companion object {
        val PERMISSIONS = arrayOf(
            Manifest.permission.BLUETOOTH_SCAN,
            Manifest.permission.BLUETOOTH_CONNECT,
            Manifest.permission.POST_NOTIFICATIONS,
        )

        /** The last question and answer survive the app being closed. */
        fun restoreLastAnswer(ctx: Context) {
            if (LinkState.lastAnswer.isNotEmpty()) return
            val p = ctx.getSharedPreferences(LinkService.PREFS, Context.MODE_PRIVATE)
            LinkState.lastHeard = p.getString("last_heard", "") ?: ""
            LinkState.lastAnswer = p.getString("last_answer", "") ?: ""
            LinkState.lastAnswerAt = p.getLong("last_answer_at", 0)
        }
    }
}