package com.maxmetrics.pocketlink.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.maxmetrics.pocketlink.MainActivity
import java.util.Locale

/** Home: the robot, how the link is, the last answer and today. */
@Composable
fun HomeScreen(act: MainActivity, s: Snap, openMemory: () -> Unit) {
    val connect = rememberLinkStarter(act)
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 18.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Spacer(Modifier.height(10.dp))
        Text("MiniMux", color = Mx.Cyan, fontSize = 26.sp, fontWeight = FontWeight.Bold)
        val mood = when {
            !s.ready -> FaceMood.Sleeping
            s.busy -> FaceMood.Busy
            else -> FaceMood.Awake
        }
        // a screen reader says what the face shows (it is only a drawing)
        val faceText = when (mood) {
            FaceMood.Sleeping -> "MiniMux robot, asleep: not connected to the pod"
            FaceMood.Busy -> "MiniMux robot, busy carrying a question"
            else -> "MiniMux robot, awake and connected"
        }
        RobotFace(mood, Modifier.size(230.dp).semantics { contentDescription = faceText })
        Text(
            when {
                s.busy -> "Carrying a question…"
                s.ready -> "Connected to your pod"
                else -> s.status
            },
            color = if (s.ready) Mx.Good else MaterialTheme.colorScheme.onBackground,
            fontSize = 18.sp, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center,
        )
        if (s.ready) {
            PillRow {
                val low = s.podBattery in 0 until 15 && !s.podUsb
                if (s.podBattery >= 0) Pill("Pod ${s.podBattery}%" + if (s.podUsb) " ⚡" else "", if (low) Mx.Bad else Mx.Good)
                Pill(modeName(s.podMode))
            }
        } else {
            if (s.detail.isNotEmpty()) Hint(s.detail, Mx.Amber)
            Button(onClick = connect) { Text("Connect to my pod") }
        }

        SectionCard {
            Label("Last answer")
            if (s.lastAnswer.isEmpty()) {
                Text("Nothing yet. Hold the pod's screen and ask something.", color = Mx.Dim)
            } else {
                if (s.lastHeard.isNotEmpty()) {
                    Text("“${s.lastHeard}”", color = Mx.Dim, fontStyle = FontStyle.Italic)
                    Spacer(Modifier.height(6.dp))
                }
                Text(s.lastAnswer, style = MaterialTheme.typography.bodyLarge)
                Spacer(Modifier.height(6.dp))
                Text(ago(s.lastAnswerAt, s.now), color = Mx.Dim, fontSize = 12.sp)
            }
        }

        SectionCard {
            Label("Today")
            val asked = if (s.askedToday >= 0) s.askedToday else s.relayedToday
            val parts = mutableListOf("$asked question" + if (asked == 1) "" else "s")
            if (s.spentToday >= 0) parts += String.format(Locale.US, "$%.3f", s.spentToday)
            Text(parts.joinToString("  ·  "), style = MaterialTheme.typography.titleMedium)
            TextButton(onClick = openMemory, modifier = Modifier.padding(top = 4.dp)) { Text("To-dos and memory") }
        }
        Spacer(Modifier.fillMaxWidth().height(8.dp))
    }
}