package com.nashdesk.client

import android.content.Context
import android.util.Base64

data class SavedToken(val tokenId: ByteArray, val tokenSecret: ByteArray)

enum class InputMode(val prefValue: String) {
    TOUCH("TOUCH"),
    TRACKPAD("TRACKPAD"),
    DISABLED("DISABLED");

    companion object {
        fun fromPref(value: String?): InputMode =
            entries.firstOrNull { it.prefValue == value } ?: TOUCH
    }
}

class PairingPrefs(context: Context) {
    private val prefs = context.getSharedPreferences("nashdesk_prefs", Context.MODE_PRIVATE)

    var lastHostIp: String
        get() = prefs.getString("last_host_ip", "") ?: ""
        set(value) = prefs.edit().putString("last_host_ip", value).apply()

    var idleAutoDimEnabled: Boolean
        get() = prefs.getBoolean("idle_auto_dim", false)
        set(value) = prefs.edit().putBoolean("idle_auto_dim", value).apply()

    var inputMode: InputMode
        get() {
            val saved = prefs.getString("input_mode", null)
            if (saved != null) return InputMode.fromPref(saved)
            return if (prefs.getBoolean("trackpad_mode", false)) InputMode.TRACKPAD else InputMode.TOUCH
        }
        set(value) = prefs.edit().putString("input_mode", value.prefValue).apply()

    fun getSavedToken(): SavedToken? {
        val tidStr = prefs.getString("token_id", null) ?: return null
        val tsecStr = prefs.getString("token_secret", null) ?: return null
        val tid = Base64.decode(tidStr, Base64.NO_WRAP)
        val tsec = Base64.decode(tsecStr, Base64.NO_WRAP)
        if (tid.size != 16 || tsec.size != 32) return null
        return SavedToken(tid, tsec)
    }

    fun saveToken(tokenId: ByteArray, tokenSecret: ByteArray) {
        prefs.edit()
            .putString("token_id", Base64.encodeToString(tokenId, Base64.NO_WRAP))
            .putString("token_secret", Base64.encodeToString(tokenSecret, Base64.NO_WRAP))
            .apply()
    }

    fun clearToken() {
        prefs.edit().remove("token_id").remove("token_secret").apply()
    }
}
