package com.maxmetrics.pocketlink

/** What the screen and the notification show (written by LinkService). */
object LinkState {
    @Volatile var status: String = "Not started"
    @Volatile var detail: String = ""
    @Volatile var ready: Boolean = false
    @Volatile var relayed: Int = 0
    @Volatile var lastRelay: String = ""
    @Volatile var lastRelayAt: Long = 0

    // Phase 7b: what the pod says about itself (status characteristic)
    @Volatile var podBattery: Int = -1
    @Volatile var podUsb: Boolean = false
    @Volatile var podMode: String = ""  // "both", "phone", "wifi"; "" = not known yet

    // the last question and answer the phone carried (the app's Home)
    @Volatile var lastHeard: String = ""
    @Volatile var lastAnswer: String = ""
    @Volatile var lastAnswerAt: Long = 0
    @Volatile var askedToday: Int = -1     // the brain's count of questions today (-1 = not known)
    @Volatile var spentToday: Double = -1.0  // USD today, from the brain

    // requests relayed today (resets at midnight)
    @Volatile var today: Int = 0
    @Volatile var todayDay: Int = 0
}