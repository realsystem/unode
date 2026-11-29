package com.unode.monitor

import android.Manifest
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.material3.Surface
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import com.unode.monitor.ui.MonitorScreen
import com.unode.monitor.ui.MonitorViewModel
import com.unode.monitor.ui.theme.UnodeTheme

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            UnodeTheme {
                Surface {
                    val context = LocalContext.current
                    val vm: MonitorViewModel = viewModel()
                    val ui by vm.ui.collectAsStateWithLifecycle()

                    // Monitor only while the screen is visible: stops discovery and checks when the app goes away.
                    LifecycleStartEffect(vm) {
                        vm.start()
                        onStopOrDispose { vm.stop() }
                    }

                    // Android 17 (API 37): runtime permission for local-network access. Older versions need nothing.
                    val permissionLauncher = rememberLauncherForActivityResult(
                        ActivityResultContracts.RequestPermission(),
                    ) { granted -> vm.setLocalNetworkAllowed(granted) }
                    LaunchedEffect(Unit) {
                        if (Build.VERSION.SDK_INT >= 37) {
                            val granted = context.checkSelfPermission(Manifest.permission.ACCESS_LOCAL_NETWORK) ==
                                PackageManager.PERMISSION_GRANTED
                            if (granted) vm.setLocalNetworkAllowed(true)
                            else permissionLauncher.launch(Manifest.permission.ACCESS_LOCAL_NETWORK)
                        } else {
                            vm.setLocalNetworkAllowed(true)
                        }
                    }

                    MonitorScreen(
                        ui = ui,
                        onRefresh = vm::rediscover,
                        onOpenWeb = { ui.endpoint?.let { openInBrowser(context, it.webUrl) } },
                        onSaveManual = vm::saveManual,
                        onTestManual = vm::testManual,
                        onTakePhoto = vm::takePhoto,
                        onSaveLogin = vm::saveLogin,
                        onGrantLocalNetwork = {
                            if (Build.VERSION.SDK_INT >= 37) permissionLauncher.launch(Manifest.permission.ACCESS_LOCAL_NETWORK)
                        },
                    )
                }
            }
        }
    }
}

/** Opens `http://<ip>:80/` in the default browser. */
private fun openInBrowser(context: Context, url: String) {
    val intent = Intent(Intent.ACTION_VIEW, Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE)
    try {
        context.startActivity(intent)
    } catch (e: ActivityNotFoundException) {
        Toast.makeText(context, "No browser app found", Toast.LENGTH_SHORT).show()
    }
}
