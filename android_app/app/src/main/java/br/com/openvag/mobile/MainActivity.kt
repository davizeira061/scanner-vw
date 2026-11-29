package br.com.openvag.mobile

import android.annotation.SuppressLint
import android.app.Activity
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.Color
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.view.WindowManager
import android.webkit.JavascriptInterface
import android.webkit.WebSettings
import android.webkit.WebView
import com.hoho.android.usbserial.driver.UsbSerialProber

class MainActivity : Activity() {

    companion object {
        private const val ACTION_USB_PERMISSION = "br.com.openvag.mobile.USB_PERMISSION"
    }

    private lateinit var usbManager: UsbManager
    private lateinit var webView: WebView
    private val engine = KW1281AndroidEngine()

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> {
                    val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
                    if (granted) {
                        probeAndOpenKklCable()
                    }
                }
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                    probeAndOpenKklCable()
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    engine.detachUsbPort()
                }
            }
        }
    }

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // Mantém a tela sempre acesa enquanto estiver no painel do Gol!
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        usbManager = getSystemService(Context.USB_SERVICE) as UsbManager

        webView = WebView(this).apply {
            setBackgroundColor(Color.parseColor("#080C12"))
            settings.apply {
                javaScriptEnabled = true
                domStorageEnabled = true
                cacheMode = WebSettings.LOAD_NO_CACHE
                textZoom = 100
            }
            addJavascriptInterface(JsBridge(), "OpenVAGBridge")
        }
        setContentView(webView)

        val filter = IntentFilter().apply {
            addAction(ACTION_USB_PERMISSION)
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(usbReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            registerReceiver(usbReceiver, filter)
        }

        engine.startWorker()
        webView.loadUrl("file:///android_asset/cockpit.html")
        probeAndOpenKklCable()
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        if (intent?.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) {
            probeAndOpenKklCable()
        }
    }

    override fun onDestroy() {
        try { unregisterReceiver(usbReceiver) } catch (_: Exception) {}
        engine.stopWorker()
        super.onDestroy()
    }

    private fun probeAndOpenKklCable() {
        val drivers = UsbSerialProber.getDefaultProber().findAllDrivers(usbManager)
        if (drivers.isEmpty()) {
            engine.logDiagnostic("Nenhum cabo USB Serial (CH340/FTDI) encontrado no OTG.")
            return
        }
        val driver = drivers.first()
        val device: UsbDevice = driver.device
        engine.logDiagnostic("Dispositivo USB visto: VID=0x%04X PID=0x%04X".format(device.vendorId, device.productId))

        if (!usbManager.hasPermission(device)) {
            engine.logDiagnostic("Solicitando permissão USB OTG ao Android...")
            val explicitIntent = Intent(ACTION_USB_PERMISSION).apply {
                setPackage(packageName)
            }
            val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                PendingIntent.FLAG_MUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
            } else {
                PendingIntent.FLAG_UPDATE_CURRENT
            }
            val pi = PendingIntent.getBroadcast(this, 0, explicitIntent, flags)
            usbManager.requestPermission(device, pi)
            return
        }

        val conn = usbManager.openDevice(device)
        if (conn == null) {
            engine.logDiagnostic("Falha em usbManager.openDevice() — reconecte o OTG.")
            return
        }
        val serialPort = driver.ports.firstOrNull() ?: return
        try {
            serialPort.open(conn)
            val chipName = driver.javaClass.simpleName.replace("SerialDriver", "")
            engine.attachUsbPort(serialPort, chipName)
        } catch (e: Exception) {
            engine.logDiagnostic("Erro ao abrir porta serial: ${e.message}")
            try { serialPort.close() } catch (_: Exception) {}
        }
    }

    inner class JsBridge {
        @JavascriptInterface
        fun getStateJson(): String = engine.buildSnapshotJson()

        @JavascriptInterface
        fun requestUsbScan() {
            runOnUiThread { probeAndOpenKklCable() }
            engine.pendingAction = "reconnect"
        }

        @JavascriptInterface
        fun toggleDemo() {
            engine.pendingAction = "toggle_demo"
        }

        @JavascriptInterface
        fun scanDtcs() {
            engine.pendingAction = "scan_dtcs"
        }

        @JavascriptInterface
        fun clearDtcs() {
            engine.pendingAction = "clear_dtcs"
        }

        @JavascriptInterface
        fun runTba098() {
            engine.customGroup = 98
            engine.pendingAction = "run_tba"
        }

        @JavascriptInterface
        fun setCustomGroup(grp: Int) {
            engine.customGroup = grp.coerceIn(0, 99)
            engine.logDiagnostic("Grupo selecionado na tela: %03d".format(engine.customGroup))
        }

        @JavascriptInterface
        fun copyLogToClipboard(): Boolean {
            val txt = engine.getFullLogText()
            runOnUiThread {
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                cm.setPrimaryClip(ClipData.newPlainText("OpenVAG Log", txt))
            }
            return true
        }

        @JavascriptInterface
        fun setActiveTab(tab: String) {
            engine.activeTab = tab
        }
    }
}
