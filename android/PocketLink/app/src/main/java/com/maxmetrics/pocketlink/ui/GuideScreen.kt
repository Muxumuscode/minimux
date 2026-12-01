package com.maxmetrics.pocketlink.ui

import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.maxmetrics.pocketlink.LinkService
import com.maxmetrics.pocketlink.MainActivity

/**
 * The first-run guide (and "Pairing help" in Settings): permissions, pairing
 * with the 6-digit code, keeping the link running. Back steps back; Skip leaves.
 */
@Composable
fun GuideScreen(act: MainActivity, s: Snap, onDone: () -> Unit) {
    var step by remember { mutableIntStateOf(if (LinkService.hasPermissions(act)) 1 else 0) }
    val connect = rememberLinkStarter(act) { if (step == 0) step = 1 }
    BackHandler { if (step > 0) step-- else onDone() }

    Column(Modifier.fillMaxSize().padding(horizontal = 24.dp)) {
        TopBar("Set up MiniMux Link", onBack = if (step > 0) ({ step-- }) else null) {
            TextButton(onClick = onDone) { Text("Skip") }
        }
        // step dots
        Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.Center) {
            for (i in 0 until 3) {
                Surface(
                    shape = RoundedCornerShape(50), color = if (i == step) Mx.Cyan else Mx.CardHi,
                    modifier = Modifier.padding(horizontal = 4.dp).size(width = if (i == step) 22.dp else 8.dp, height = 8.dp),
                ) {}
            }
        }
        Column(
            Modifier.weight(1f).verticalScroll(rememberScrollState()),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            RobotFace(if (step == 1 && !s.ready) FaceMood.Sleeping else FaceMood.Awake, Modifier.size(170.dp))
            when (step) {
                0 -> Step(
                    "Let the app reach your pod",
                    "MiniMux Link talks to the pod over Bluetooth, and shows reminders as notifications. " +
                        "Android will ask you to allow both.",
                ) { Button(onClick = connect, Modifier.fillMaxWidth()) { Text("Allow") } }
                1 -> Step(
                    "Pair with your pod",
                    "1.  On the pod, swipe up from the face and tap Connections.\n" +
                        "2.  Tap Pair a phone. The pod shows a 6-digit code.\n" +
                        "3.  Tap Connect below and type that code when Android asks.",
                ) {
                    if (s.ready) {
                        Pill("Connected to your pod", Mx.Good)
                        Spacer(Modifier.height(16.dp))
                        Button(onClick = { step = 2 }, Modifier.fillMaxWidth()) { Text("Next") }
                    } else {
                        Text(s.status, color = Mx.Dim, textAlign = TextAlign.Center)
                        if (s.detail.isNotEmpty()) Hint(s.detail, Mx.Amber)
                        Spacer(Modifier.height(16.dp))
                        Button(onClick = connect, Modifier.fillMaxWidth()) { Text("Connect") }
                        TextButton(onClick = { step = 2 }) { Text("I'll pair later") }
                    }
                }
                else -> Step(
                    "Keep it running",
                    "Two permissions keep the link alive with the screen off and make reminders ring on time.",
                ) {
                    OutlinedButton(
                        onClick = { act.startActivity(Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) },
                        modifier = Modifier.fillMaxWidth(),
                    ) { Text("Run in the background") }
                    Spacer(Modifier.height(8.dp))
                    OutlinedButton(
                        onClick = {
                            act.startActivity(Intent(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, Uri.parse("package:${act.packageName}")))
                        },
                        modifier = Modifier.fillMaxWidth(),
                    ) { Text("Reminders on time") }
                    Spacer(Modifier.height(16.dp))
                    Button(onClick = onDone, Modifier.fillMaxWidth()) { Text("Done") }
                }
            }
        }
    }
}

@Composable
private fun Step(title: String, body: String, actions: @Composable () -> Unit) {
    Spacer(Modifier.height(12.dp))
    Text(title, fontSize = 24.sp, fontWeight = FontWeight.Bold, textAlign = TextAlign.Center)
    Spacer(Modifier.height(12.dp))
    Text(body, style = MaterialTheme.typography.bodyLarge, color = Mx.Dim, modifier = Modifier.fillMaxWidth())
    Spacer(Modifier.height(24.dp))
    Column(Modifier.fillMaxWidth().width(320.dp), horizontalAlignment = Alignment.CenterHorizontally) { actions() }
}