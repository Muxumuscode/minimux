@file:OptIn(ExperimentalMaterial3Api::class)

package com.maxmetrics.pocketlink.ui

import android.content.Context
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.List
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationBarItemDefaults
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import com.maxmetrics.pocketlink.LinkState
import com.maxmetrics.pocketlink.MainActivity
import kotlinx.coroutines.delay

/** A copy of LinkState taken every second, so the screens recompose on changes. */
data class Snap(
    val ready: Boolean, val status: String, val detail: String,
    val podBattery: Int, val podUsb: Boolean, val podMode: String,
    val lastHeard: String, val lastAnswer: String, val lastAnswerAt: Long,
    val askedToday: Int, val spentToday: Double, val relayedToday: Int,
    val lastRelayAt: Long, val now: Long,
) {
    /** Carrying a question right now (a request in the last few seconds). */
    val busy get() = ready && now - lastRelayAt < 4000
}

fun snap() = Snap(
    LinkState.ready, LinkState.status, LinkState.detail,
    LinkState.podBattery, LinkState.podUsb, LinkState.podMode,
    LinkState.lastHeard, LinkState.lastAnswer, LinkState.lastAnswerAt,
    LinkState.askedToday, LinkState.spentToday, LinkState.today,
    LinkState.lastRelayAt, System.currentTimeMillis(),
)

enum class Tab { Home, Memory, Settings }

private const val GUIDE_DONE = "guide_done"

@Composable
fun MiniMuxApp(act: MainActivity) {
    MiniMuxTheme {
        val prefs = remember { act.getSharedPreferences("ui", Context.MODE_PRIVATE) }
        var s by remember { mutableStateOf(snap()) }
        LaunchedEffect(Unit) {
            while (true) {
                s = snap()
                delay(1000)
            }
        }
        var guide by remember { mutableStateOf(!prefs.getBoolean(GUIDE_DONE, false)) }
        var tab by remember { mutableStateOf(Tab.Home) }
        var memoryTab by remember { mutableStateOf("todos") }
        var approvals by remember { mutableIntStateOf(0) }
        val snack = remember { SnackbarHostState() }

        // a notification asked for a tab
        val want = act.openTab.value
        LaunchedEffect(want) {
            if (want != null) {
                tab = Tab.Memory
                memoryTab = if (want == "approve") "approve" else "todos"
                act.openTab.value = null
            }
        }

        if (guide) {
            // The guide is not inside the Scaffold, which is what gives the other screens their
            // black background and light text. Without this Surface its headings came out black
            // on the window's dark gray (seen on the phone, 2026-12-01).
            Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
                GuideScreen(act, s, onDone = {
                    prefs.edit().putBoolean(GUIDE_DONE, true).apply()
                    guide = false
                })
            }
            return@MiniMuxTheme
        }

        // back: an inner tab goes back to Home; Home leaves the app
        BackHandler(enabled = tab != Tab.Home) { tab = Tab.Home }

        Scaffold(
            snackbarHost = { SnackbarHost(snack) },
            bottomBar = {
                NavigationBar(containerColor = Mx.Card) {
                    val colors = NavigationBarItemDefaults.colors(
                        selectedIconColor = Mx.Cyan, selectedTextColor = Mx.Cyan,
                        indicatorColor = Mx.CardHi, unselectedIconColor = Mx.Dim, unselectedTextColor = Mx.Dim,
                    )
                    NavigationBarItem(tab == Tab.Home, { tab = Tab.Home },
                        icon = { Icon(Icons.Filled.Home, null) }, label = { Text("Home") }, colors = colors)
                    NavigationBarItem(tab == Tab.Memory, { tab = Tab.Memory },
                        icon = {
                            BadgedBox(badge = { if (approvals > 0) Badge { Text("$approvals") } }) {
                                Icon(Icons.AutoMirrored.Filled.List, null)
                            }
                        }, label = { Text("Memory") }, colors = colors)
                    NavigationBarItem(tab == Tab.Settings, { tab = Tab.Settings },
                        icon = { Icon(Icons.Filled.Settings, null) }, label = { Text("Settings") }, colors = colors)
                }
            },
        ) { pad ->
            Box(Modifier.padding(pad)) {
                when (tab) {
                    Tab.Home -> HomeScreen(act, s, openMemory = { tab = Tab.Memory })
                    Tab.Memory -> MemoryScreen(act, memoryTab, { memoryTab = it }, snack,
                        onApprovals = { approvals = it }, onBack = { tab = Tab.Home })
                    Tab.Settings -> SettingsScreen(act, s, snack, openGuide = { guide = true }, onBack = { tab = Tab.Home })
                }
            }
        }
    }
}