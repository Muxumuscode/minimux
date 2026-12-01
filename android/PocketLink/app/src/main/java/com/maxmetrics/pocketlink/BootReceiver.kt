package com.maxmetrics.pocketlink

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** After the phone restarts: back to the pod, if one was paired. */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(c: Context, i: Intent) {
        if (i.action != Intent.ACTION_BOOT_COMPLETED) return
        val paired = c.getSharedPreferences(LinkService.PREFS, Context.MODE_PRIVATE)
            .getString(LinkService.KEY_POD, null) != null
        if (paired && LinkService.hasPermissions(c)) LinkService.start(c)
    }
}