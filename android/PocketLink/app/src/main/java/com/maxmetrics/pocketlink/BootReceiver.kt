package com.maxmetrics.pocketlink

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * After the phone restarts, or after the app itself is updated: set the reminders' alarms again
 * (Android drops them both times) and go back to the pod, if one was paired.
 */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(c: Context, i: Intent) {
        if (i.action != Intent.ACTION_BOOT_COMPLETED && i.action != Intent.ACTION_MY_PACKAGE_REPLACED) return
        Reminders.forgetArmed(c)
        val paired = c.getSharedPreferences(LinkService.PREFS, Context.MODE_PRIVATE)
            .getString(LinkService.KEY_POD, null) != null
        if (paired && LinkService.hasPermissions(c)) runCatching { LinkService.start(c) }
    }
}