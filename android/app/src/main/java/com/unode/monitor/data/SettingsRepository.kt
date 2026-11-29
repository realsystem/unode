package com.unode.monitor.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import com.unode.monitor.model.Login
import com.unode.monitor.model.ManualSettings
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

private val Context.dataStore: DataStore<Preferences> by preferencesDataStore(name = "unode_settings")

/** Stored on the phone: the optional manual address and the node login (password encrypted). Nothing leaves the device. */
class SettingsRepository(context: Context) {
    private val store = context.applicationContext.dataStore

    val manual: Flow<ManualSettings> = store.data.map { prefs ->
        ManualSettings(
            enabled = prefs[KEY_ENABLED] ?: false,
            address = prefs[KEY_ADDRESS] ?: "",
        )
    }

    /** The node web login. The password is stored encrypted (see [SecretBox]). */
    val login: Flow<Login> = store.data.map { prefs ->
        Login(
            user = prefs[KEY_USER] ?: "",
            password = prefs[KEY_PASSWORD]?.let { SecretBox.decrypt(it) } ?: "",
        )
    }

    suspend fun saveLogin(user: String, password: String) {
        val encrypted = if (password.isEmpty()) "" else SecretBox.encrypt(password) ?: return
        store.edit { prefs ->
            prefs[KEY_USER] = user.trim()
            if (encrypted.isEmpty()) prefs.remove(KEY_PASSWORD) else prefs[KEY_PASSWORD] = encrypted
        }
    }

    suspend fun saveManual(enabled: Boolean, address: String) {
        store.edit { prefs ->
            prefs[KEY_ENABLED] = enabled
            prefs[KEY_ADDRESS] = address.trim()
        }
    }

    private companion object {
        val KEY_ENABLED = booleanPreferencesKey("manual_enabled")
        val KEY_ADDRESS = stringPreferencesKey("manual_address")
        val KEY_USER = stringPreferencesKey("node_user")
        val KEY_PASSWORD = stringPreferencesKey("node_password_enc")
    }
}
