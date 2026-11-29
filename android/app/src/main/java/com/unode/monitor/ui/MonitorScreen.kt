package com.unode.monitor.ui

import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CenterAlignedTopAppBar
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.input.PasswordVisualTransformation
import com.unode.monitor.model.CamperUiState
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.unode.monitor.model.ConnectionState
import com.unode.monitor.model.Endpoint
import com.unode.monitor.model.ManualTest
import com.unode.monitor.model.MonitorUiState
import com.unode.monitor.ui.theme.StatusAmber
import com.unode.monitor.ui.theme.StatusGreen
import com.unode.monitor.ui.theme.StatusRed
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.delay

/** The whole app: one screen, no navigation. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun MonitorScreen(
    ui: MonitorUiState,
    onRefresh: () -> Unit,
    onOpenWeb: () -> Unit,
    onSaveManual: (enabled: Boolean, address: String) -> Unit,
    onTestManual: (address: String) -> Unit,
    onGrantLocalNetwork: () -> Unit,
    onTakePhoto: () -> Unit,
    onSaveLogin: (user: String, password: String) -> Unit,
) {
    Scaffold(
        topBar = {
            CenterAlignedTopAppBar(
                title = { Text("UNODE Monitor", fontWeight = FontWeight.SemiBold) },
                colors = TopAppBarDefaults.topAppBarColors(),
            )
        },
    ) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp, vertical = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            StatusIndicator(ui.state)
            ui.message?.let {
                Text(it, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (!ui.localNetworkAllowed) PermissionCard(onGrantLocalNetwork)
            DeviceCard(ui)
            if (ui.state == ConnectionState.CONNECTED) CamperCard(ui.camper, onTakePhoto)
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.fillMaxWidth()) {
                OutlinedButton(onClick = onRefresh, modifier = Modifier.weight(1f)) { Text("Rediscover") }
                Button(onClick = onOpenWeb, enabled = ui.endpoint != null, modifier = Modifier.weight(1f)) {
                    Text("Open UNODE webpage")
                }
            }
            LoginCard(ui.camper.hasLogin, onSaveLogin)
            ManualCard(ui, onSaveManual, onTestManual)
            Spacer(Modifier.height(8.dp))
        }
    }
}

@Composable
private fun StatusIndicator(state: ConnectionState) {
    val (color, label) = when (state) {
        ConnectionState.CONNECTED -> StatusGreen to "CONNECTED"
        ConnectionState.SEARCHING -> StatusAmber to "SEARCHING"
        ConnectionState.DISCONNECTED -> StatusRed to "DISCONNECTED"
    }
    // The pulse only animates while searching; Compose animations stop by themselves when the app is not visible.
    val pulse = if (state == ConnectionState.SEARCHING) {
        rememberInfiniteTransition(label = "pulse").animateFloat(
            initialValue = 0.4f,
            targetValue = 1f,
            animationSpec = infiniteRepeatable(tween(900), RepeatMode.Reverse),
            label = "pulseAlpha",
        ).value
    } else {
        1f
    }
    Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Box(
            modifier = Modifier
                .size(160.dp)
                .clip(CircleShape)
                .background(color.copy(alpha = 0.18f))
                .semantics { contentDescription = "Connection status: $label" },
            contentAlignment = Alignment.Center,
        ) {
            Box(Modifier.size(120.dp).alpha(pulse).clip(CircleShape).background(color))
        }
        Text(label, style = MaterialTheme.typography.headlineMedium, fontWeight = FontWeight.Bold, color = color)
    }
}

@Composable
private fun DeviceCard(ui: MonitorUiState) {
    val now = rememberSecondTicker()
    val timeFormat = remember { DateFormat.getTimeInstance(DateFormat.MEDIUM) }
    Card(modifier = Modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            InfoRow("Device", ui.deviceName ?: "-")
            InfoRow("IP address", ui.endpoint?.display ?: "-")
            InfoRow("HTTP port", ui.endpoint?.port?.toString() ?: "-")
            InfoRow("Status", ui.state.name.lowercase().replaceFirstChar { it.uppercase() })
            InfoRow("Response time", ui.responseMs?.let { "$it ms" } ?: "-")
            InfoRow(
                "Last response",
                ui.lastSuccessMillis?.let { "${timeFormat.format(Date(it))} (${formatAgo(now - it)})" } ?: "never",
            )
            InfoRow("Device uptime", ui.uptimeSeconds?.let { formatUptime(it) } ?: "-")
            InfoRow("Found by", ui.foundBy ?: "-")
        }
    }
}

/** Cabin temperature and humidity, "Take photo" with the last photo, and the last daily stats from the SD card. */
@Composable
private fun CamperCard(camper: CamperUiState, onTakePhoto: () -> Unit) {
    Card(modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text("Camper", fontWeight = FontWeight.SemiBold, style = MaterialTheme.typography.titleMedium)
            if (!camper.hasLogin) {
                Text(
                    "Enter the node login below to see the temperature, the photo and the daily stats.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                return@Column
            }
            val d = camper.data
            Text("Solar controller (live)", fontWeight = FontWeight.SemiBold)
            val l = d?.live
            if (l == null || !l.roverLink) {
                Text(
                    "Not connected to the solar controller",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else {
                InfoRow("Battery", "${formatNumber(l.batteryV, " V", 2)}, ${formatNumber(l.batteryA, " A", 1)} (${formatNumber(l.socPct, " %", 0)})")
                InfoRow("Solar panel", "${formatNumber(l.pvW, " W", 0)} (${formatNumber(l.pvV, " V", 1)}, ${formatNumber(l.pvA, " A", 1)})")
                InfoRow("Load", "${formatNumber(l.loadW, " W", 0)} (${formatNumber(l.loadV, " V", 1)}, ${formatNumber(l.loadA, " A", 1)}), ${l.loadOutput ?: "-"}")
                InfoRow("Charging", l.chargeState ?: "-")
                InfoRow("Today", "${formatNumber(l.generationTodayWh, " Wh in", 0)}, ${formatNumber(l.consumptionTodayWh, " Wh out", 0)}, ${formatNumber(l.chargeTodayAh, " Ah", 0)}")
                InfoRow("Total generation", formatNumber(l.generationTotalKwh, " kWh", 1))
                InfoRow("Temperature", "battery ${formatNumber(l.batteryTempC, " °C", 0)}, controller ${formatNumber(l.controllerTempC, " °C", 0)}")
            }
            HorizontalDivider()
            Text("Cabin", fontWeight = FontWeight.SemiBold)
            InfoRow("Temperature", formatTemperature(d?.tempC))
            InfoRow("Humidity", d?.humidityPct?.let { "${it.toInt()} %" } ?: "-")
            Button(onClick = onTakePhoto, enabled = !camper.takingPhoto, modifier = Modifier.fillMaxWidth()) {
                Text(if (camper.takingPhoto) "Taking photo..." else "Take photo")
            }
            camper.photo?.let {
                Image(
                    bitmap = it.asImageBitmap(),
                    contentDescription = "Last photo from the camper",
                    modifier = Modifier.fillMaxWidth().clip(MaterialTheme.shapes.medium),
                    contentScale = ContentScale.FillWidth,
                )
                Text(
                    formatPhotoName(camper.photoName),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } ?: Text(
                if (d?.photo == null) "No photo yet" else "Loading the photo...",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            HorizontalDivider()
            Text("Last daily stats", fontWeight = FontWeight.SemiBold)
            val s = d?.stats
            if (s == null) {
                Text("No stats yet", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            } else {
                InfoRow("When", "${s.date} ${s.time}")
                InfoRow("Battery", "${formatNumber(s.batteryV, " V", 2)} (${formatNumber(s.socPct, " %", 0)})")
                InfoRow("Generation", formatNumber(s.generationWh, " Wh", 0))
                InfoRow("Consumption", formatNumber(s.consumptionWh, " Wh", 0))
                InfoRow("Charge", formatNumber(s.chargeAh, " Ah", 0))
                InfoRow("Cabin", "${formatTemperature(s.cabinC)}, ${formatNumber(s.cabinHumidityPct, " %", 0)}")
            }
            camper.message?.let { Text(it, color = StatusRed, style = MaterialTheme.typography.bodyMedium) }
        }
    }
}

/** User and password of the node web page (the same as in the browser). Stored on this phone only; the password encrypted. */
@Composable
private fun LoginCard(hasLogin: Boolean, onSave: (String, String) -> Unit) {
    var user by rememberSaveable { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var editing by rememberSaveable { mutableStateOf(false) }
    if (hasLogin && !editing) {
        Card(modifier = Modifier.fillMaxWidth()) {
            Row(
                Modifier.fillMaxWidth().padding(16.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column {
                    Text("Node login", fontWeight = FontWeight.SemiBold)
                    Text("Logged in", color = StatusGreen, style = MaterialTheme.typography.bodyMedium)
                }
                OutlinedButton(onClick = { editing = true }) { Text("Change") }
            }
        }
        return
    }
    Card(modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text("Node login", fontWeight = FontWeight.SemiBold)
            Text(
                if (hasLogin) "Type the new user and password."
                else "The photo and the stats are password protected. Use the same user and password as the UNODE webpage.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            OutlinedTextField(
                value = user,
                onValueChange = { user = it },
                label = { Text("User") },
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            OutlinedTextField(
                value = password,
                onValueChange = { password = it },
                label = { Text("Password") },
                singleLine = true,
                visualTransformation = PasswordVisualTransformation(),
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                modifier = Modifier.fillMaxWidth(),
            )
            Button(
                onClick = { onSave(user, password); password = ""; editing = false },
                enabled = user.isNotBlank() && password.isNotEmpty(),
                modifier = Modifier.fillMaxWidth(),
            ) { Text("Save login") }
            if (hasLogin) OutlinedButton(onClick = { editing = false; password = "" }, modifier = Modifier.fillMaxWidth()) { Text("Cancel") }
        }
    }
}

@Composable
private fun InfoRow(label: String, value: String) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(value, style = MaterialTheme.typography.bodyLarge, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun PermissionCard(onGrant: () -> Unit) {
    Card(
        modifier = Modifier.fillMaxWidth(),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.errorContainer),
    ) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Local network access is off", fontWeight = FontWeight.SemiBold)
            Text(
                "Android 17 asks for permission before an app may talk to devices on your Wi-Fi or hotspot. " +
                    "Without it the UNODE node cannot be found.",
                style = MaterialTheme.typography.bodyMedium,
            )
            Button(onClick = onGrant) { Text("Allow") }
        }
    }
}

@Composable
private fun ManualCard(
    ui: MonitorUiState,
    onSave: (Boolean, String) -> Unit,
    onTest: (String) -> Unit,
) {
    var enabled by remember(ui.manual.enabled) { mutableStateOf(ui.manual.enabled) }
    var address by rememberSaveable(ui.manual.address) { mutableStateOf(ui.manual.address) }
    val parsed = Endpoint.parse(address)
    val invalid = address.isNotBlank() && parsed == null

    Card(modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
                Column(Modifier.weight(1f)) {
                    Text("Manual address", fontWeight = FontWeight.SemiBold)
                    Text(
                        "Only if automatic discovery does not find the UNODE node.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                Switch(checked = enabled, onCheckedChange = { enabled = it })
            }
            OutlinedTextField(
                value = address,
                onValueChange = { address = it },
                label = { Text("IP address (for example 192.168.43.20)") },
                isError = invalid,
                supportingText = if (invalid) ({ Text("Not a valid IP address or host name") }) else null,
                singleLine = true,
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                modifier = Modifier.fillMaxWidth(),
            )
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.fillMaxWidth()) {
                OutlinedButton(
                    onClick = { onTest(address) },
                    enabled = parsed != null && ui.manualTest != ManualTest.Running,
                    modifier = Modifier.weight(1f),
                ) { Text(if (ui.manualTest == ManualTest.Running) "Testing..." else "Test") }
                Button(
                    onClick = { onSave(enabled, address) },
                    enabled = !(enabled && parsed == null),
                    modifier = Modifier.weight(1f),
                ) { Text("Save") }
            }
            when (val t = ui.manualTest) {
                is ManualTest.Done -> Text(
                    if (t.ok) "OK: ${t.text}" else "Failed: ${t.text}",
                    color = if (t.ok) StatusGreen else StatusRed,
                    style = MaterialTheme.typography.bodyMedium,
                )
                else -> {}
            }
            if (!enabled && ui.manual.enabled) {
                Text("Press Save to return to automatic discovery.", style = MaterialTheme.typography.bodySmall)
            }
            HorizontalDivider()
            Text(
                "Automatic discovery needs no setup: it browses mDNS and, if that fails, scans the phone's own network.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

/** Current time that updates once a second, but only while the app is visible (no wake-ups in the background). */
@Composable
private fun rememberSecondTicker(): Long {
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(lifecycle) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (true) {
                now = System.currentTimeMillis()
                delay(1000)
            }
        }
    }
    return now
}
