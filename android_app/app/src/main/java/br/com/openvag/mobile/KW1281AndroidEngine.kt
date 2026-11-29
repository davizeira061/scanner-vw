package br.com.openvag.mobile

import android.os.Process
import com.hoho.android.usbserial.driver.UsbSerialPort
import org.json.JSONArray
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.ArrayDeque
import java.util.Date
import java.util.Locale
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sin

data class DecodedField(
    val name: String,
    val value: Double,
    val unit: String,
    val text: String,
    val isText: Boolean = false
)

data class DtcItem(
    val code: String,
    val status: Int,
    val description: String,
    val fixTip: String
)

class KW1281AndroidEngine {

    companion object {
        const val CMD_ACK = 0x09
        const val CMD_NAK = 0x0A
        const val CMD_READ_DTC = 0x07
        const val CMD_CLEAR_DTC = 0x05
        const val CMD_END_SESSION = 0x06
        const val CMD_BASIC_SETTING = 0x28
        const val CMD_MEASURING_BLOCK = 0x29

        private val VAG_TABLE_37 = mapOf(
            0x00 to "-",
            0x01 to "ADP. RUN (Ajustando...)",
            0x02 to "ADP. OK (Alinhado)",
            0x03 to "ADP. ERROR (Erro TBA)",
            0x04 to "Marcha Lenta",
            0x05 to "LEERLAUF (Marcha Lenta)",
            0x06 to "TEILLAST (Carga Parcial)",
            0x07 to "VOLLLAST (Plena Carga)",
            0x08 to "SCHUB (Cut-Off)",
            0x09 to "ANREICH. (Enriquecimento)",
            0x1B to "ADP. OK",
            0x58 to "Interruptor ON",
            0x59 to "I.O. (ADP. OK)",
            0x5A to "ERROR / Sem Ajuste Básico"
        )

        private val MP90_GROUP_LABELS = mapOf(
            1 to arrayOf("Rotação (G28)", "Temp. Água (G62)", "Sonda Lambda (G39)", "Condições Ajuste"),
            2 to arrayOf("Rotação (G28)", "Tempo Injeção", "Tensão Bateria", "Temp. Ar (G42)"),
            3 to arrayOf("Rotação (G28)", "Carga Motor (tL)", "Ângulo TPS (G69)", "Tensão Pista TBI"),
            4 to arrayOf("Rotação (G28)", "Carga Motor (tL)", "Velocidade (G22)", "Estado Operacional"),
            5 to arrayOf("Rotação (G28)", "Cânister N80", "Fator Adap. Lambda", "Estado Mistura"),
            6 to arrayOf("Adap. Mistura Lenta", "Adap. Mistura Carga", "Tensão TPS G69", "Tensão Atuador G88"),
            98 to arrayOf("Pista TPS (G69)", "Posicionador (G88)", "Modo Operação TBI", "Status TBA 098")
        )

        private val MARELLI_1AVP_LABELS = mapOf(
            1 to arrayOf("Rotação Motor", "Temp. Água (ECT)", "Sonda Lambda", "Avanço Ignição"),
            2 to arrayOf("Rotação Motor", "Pressão Coletor MAP", "Posição TPS", "Tensão Bateria"),
            3 to arrayOf("Rotação Motor", "Tempo Injeção", "Temp. Ar (IAT)", "Velocidade")
        )

        private val DTC_CATALOG = mapOf(
            "00513" to Pair("Sensor de Rotação RPM (G28)", "Medir 750–1000 Ω entre pinos 1-2 e checar entreferro da roda fônica."),
            "00514" to Pair("Sensor de Ponto Morto Superior (G4)", "Medir enrolamento (~800–1100 Ω) e integridade do chicote à ECU."),
            "00515" to Pair("Sensor Hall do Distribuidor (G40)", "Com chave ligada medir 12V nos pinos 1-3 e pulso 0V/5V no pino 2 ao girar."),
            "00516" to Pair("Interruptor de Marcha Lenta (F60)", "Conferir folga livre no cabo do acelerador e batente da borboleta."),
            "00518" to Pair("Potenciômetro da Borboleta TPS (G69)", "Fechada: 0.4–0.9V; varrer suavemente até ~4.6V sem saltos."),
            "00519" to Pair("Sensor MAP Pressão Coletor (G71)", "Inspecionar mangueira de vácuo ressecada/furada e bocal no coletor."),
            "00522" to Pair("Sensor Temp. Água Arrefecimento (G62)", "Conector 4 vias no cavalete: ~1700 Ω a 25°C, ~320 Ω a 80°C e 5V no chicote."),
            "00523" to Pair("Sensor Temp. Ar Admissão (G42)", "Limpar óleo de respiro no NTC com limpa-contato e checar 5V."),
            "00524" to Pair("Sensor de Detonação 1 (G61)", "Torque exato de 20 Nm (2.0 kgfm) no bloco e checar malha do conector."),
            "00525" to Pair("Sonda Lambda Sinal (G39)", "Motor >80°C: sinal preto deve oscilar 0.1V a 0.9V; aquecedor branco 2–14 Ω."),
            "00528" to Pair("Sensor de Altitude / Baro (F96)", "Conferir linha de 5V de referência da ECU."),
            "00532" to Pair("Tensão Bateria Linha 30 / Alternador", "Revisar malha de aterramento motor-chassi e regulador (13.5–14.4V)."),
            "00533" to Pair("Regulação de Marcha Lenta (Limite)", "Descarbonizar TBI, checar ar falso e calibrar TBA no Grupo 098."),
            "00537" to Pair("Regulação Lambda Fora da Faixa", "Checar entrada de ar falso (hidrovácuo/coletor) e pressão de bomba (3 bar)."),
            "00540" to Pair("Sensor de Detonação 2 (G66)", "Isolamento >1 MΩ e aperto exato a 20 Nm."),
            "00543" to Pair("Rotação Máxima Ultrapassada", "Sobregiro mecânico registrado em redução de marcha."),
            "00545" to Pair("Conexão Elétrica Motor/Transmissão", "Verificar chicote e codificação da ECU."),
            "00561" to Pair("Adaptação da Mistura no Limite", "Equalizar bicos injetores, revisar pressão na flauta e corrigir G62 se ativo."),
            "00609" to Pair("Saída de Ignição 1 (Cil. 1 e 4)", "Inspecionar trincas na bobina dupla, cabos (<5 kΩ) e pulso da ECU."),
            "00610" to Pair("Saída de Ignição 2 (Cil. 2 e 3)", "Inspecionar bobina dupla (torres 2-3 ~5 kΩ) e chicote da ECU."),
            "00670" to Pair("Posicionador de Marcha Lenta (G88)", "Motor DC integrado ao TBI Bosch MP 9.0 (3–15 Ω) e trilha de feedback 5V."),
            "01087" to Pair("Ajuste Básico Não Realizado (TBA 098)", "Com motor desligado, chave ligada e sem erro 00522, calibrar TBI Grupo 098."),
            "01165" to Pair("Unidade de Borboleta J338 Sem Adap.", "Bateria >11.5V, cabo com folga livre e rodar calibração TBA Grupo 098."),
            "01247" to Pair("Válvula de Purga do Cânister (N80)", "Resistência 22–30 Ω; soprar desligada (deve vedar 100%)."),
            "01249" to Pair("Bico Injetor Cilindro 1 (N30)", "Bobina 12–17 Ω, 12V pós-relé e pulso negativo na partida."),
            "01250" to Pair("Bico Injetor Cilindro 2 (N31)", "Bobina 12–17 Ω, 12V pós-relé e pulso negativo na partida."),
            "01251" to Pair("Bico Injetor Cilindro 3 (N32)", "Bobina 12–17 Ω, 12V pós-relé e pulso negativo na partida."),
            "01252" to Pair("Bico Injetor Cilindro 4 (N33)", "Bobina 12–17 Ω, 12V pós-relé e pulso negativo na partida."),
            "01259" to Pair("Relé da Bomba de Combustível (J17)", "Testar atracamento pinos 85-86 e continuidade 30-87 na caixa de fusíveis."),
            "01314" to Pair("Módulo do Motor ECM Sem Comunicação", "Conferir fusíveis da injeção, relé principal, terras e pino 7 K-Line."),
            "01316" to Pair("Módulo dos Freios ABS (J104)", "Conferir fusíveis de alta corrente na bateria e conector do ABS."),
            "01317" to Pair("Painel de Instrumentos (J285)", "Verificar alimentação e conectores traseiros do painel."),
            "16955" to Pair("Interruptor de Luz de Freio (F/F47)", "Testar comutação simultânea dos 4 pinos no pedal de freio."),
            "17978" to Pair("Motor Bloqueado pelo Imobilizador", "Verificar antena leitora no tambor da chave (20–40 Ω) e chip transponder."),
            "17987" to Pair("Borboleta J338 Adaptação Interrompida", "Garantir bateria >12.0V e repetir calibração TBA."),
            "65535" to Pair("Erro Interno de Memória ECU", "Checar infiltração de umidade no conector da ECU e estabilidade 12V/GND.")
        )
    }

    private val lock = Any()
    private val rxQueue = ArrayDeque<Int>(512)
    private val logLines = ArrayDeque<String>(80)
    private val usbScratch = ByteArray(64)
    private val timeFmt = SimpleDateFormat("HH:mm:ss.SSS", Locale.US)

    @Volatile var port: UsbSerialPort? = null
    @Volatile var usbCablePresent: Boolean = false
    @Volatile var usbDeviceName: String = ""

    @Volatile var connected: Boolean = false
    @Volatile var demoMode: Boolean = false
    @Volatile var activeTab: String = "cockpit"
    @Volatile var customGroup: Int = 98
    @Volatile var pendingAction: String = ""

    private var currentBaud: Int = 9600
    private var blockCounter: Int = 0
    private var optionalAddrComp: Int? = null
    private var echoMismatchCount: Int = 0

    // Estado de Telemetria Compartilhado com a UI
    private var partNumber = "---"
    private var component = "---"
    private var codingInfo = ""
    private var ecuFamily = "VAG KW1281"
    private var statusMessage = "Conecte o cabo KKL no OTG (ou toque em DEMO)"

    private var rpm = 0.0
    private var coolantTempC = 0.0
    private var lambdaVolts = 0.0
    private var adjustBits = "--------"
    private var dtcBit7 = false

    private var injTimeMs = 0.0
    private var batteryVolts = 0.0
    private var intakeAirTempC = 0.0

    private var engineLoad = 0.0
    private var loadUnit = "ms"
    private var throttleAngleDeg = 0.0

    private var tpsVolts = 0.0
    private var idleActuatorVolts = 0.0
    private var idleStateText = "---"
    private var tbaStatusText = "---"

    private var customFields = listOf<DecodedField>()
    private var g62LimpSuspected = false
    private var dtcList = mutableListOf<DtcItem>()
    private var updateCounter = 0L

    private var workerThread: Thread? = null
    @Volatile private var running = false

    fun logDiagnostic(msg: String) {
        synchronized(logLines) {
            val ts = timeFmt.format(Date())
            if (logLines.size >= 70) logLines.pollFirst()
            logLines.addLast("[$ts] $msg")
        }
    }

    fun getFullLogText(): String {
        synchronized(logLines) {
            return logLines.joinToString("\n")
        }
    }

    fun startWorker() {
        if (running) return
        running = true
        logDiagnostic("Motor OpenVAG Mobile KW1281 iniciado.")
        workerThread = Thread({
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
            workerLoop()
        }, "OpenVAG-KW1281-Worker").apply {
            isDaemon = true
            start()
        }
    }

    fun stopWorker() {
        running = false
        disconnectCleanly()
    }

    fun attachUsbPort(serialPort: UsbSerialPort, deviceLabel: String) {
        synchronized(lock) {
            try { port?.close() } catch (_: Exception) {}
            port = serialPort
            usbCablePresent = true
            usbDeviceName = deviceLabel
            connected = false
            rxQueue.clear()
            echoMismatchCount = 0
            statusMessage = "Cabo $deviceLabel detectado! Sincronizando K-Line..."
            logDiagnostic("USB OTG conectado: driver=$deviceLabel")
        }
    }

    fun detachUsbPort() {
        synchronized(lock) {
            try { port?.close() } catch (_: Exception) {}
            port = null
            usbCablePresent = false
            usbDeviceName = ""
            connected = false
            rxQueue.clear()
            if (!demoMode) {
                statusMessage = "Cabo KKL desconectado. Conecte no adaptador OTG."
            }
            logDiagnostic("Cabo USB OTG desconectado.")
        }
    }

    private fun waitUntilNano(deadlineNs: Long) {
        while (true) {
            val remNs = deadlineNs - System.nanoTime()
            if (remNs <= 0L) break
            if (remNs > 4_000_000L) {
                try {
                    Thread.sleep(1L)
                } catch (_: InterruptedException) {
                    break
                }
            }
        }
    }

    private fun preciseSleepMs(ms: Double) {
        if (ms <= 0.0) return
        val deadline = System.nanoTime() + (ms * 1_000_000.0).toLong()
        waitUntilNano(deadline)
    }

    private fun purgeBuffers(p: UsbSerialPort) {
        rxQueue.clear()
        try {
            p.purgeHwBuffers(true, true)
        } catch (_: Exception) {
        }
        // Drena qualquer byte residual na fila USB Bulk do CH340/FTDI (ex: 0x00 do break)
        for (i in 0 until 8) {
            val n = try { p.read(usbScratch, 4) } catch (_: Exception) { 0 }
            if (n <= 0) break
        }
    }

    private fun readByte(p: UsbSerialPort, timeoutMs: Int): Int? {
        if (rxQueue.isNotEmpty()) {
            return rxQueue.pollFirst()
        }
        val deadline = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < deadline) {
            val remain = (deadline - System.currentTimeMillis()).toInt().coerceIn(5, 80)
            val n = try {
                p.read(usbScratch, remain)
            } catch (e: Exception) {
                logDiagnostic("Erro USB read: ${e.message}")
                return null
            }
            if (n > 0) {
                for (idx in 0 until n) {
                    rxQueue.addLast(usbScratch[idx].toInt() and 0xFF)
                }
                return rxQueue.pollFirst()
            }
        }
        return null
    }

    private fun writeByteWithEcho(p: UsbSerialPort, b: Int): Boolean {
        // CInt ~2.5ms exigido pela Bosch Motronic MP 9.0 / Marelli 1AVP (paridade com hardware.py)
        preciseSleepMs(2.5)
        val target = b and 0xFF
        val raw = byteArrayOf(target.toByte())
        try {
            p.write(raw, 350)
        } catch (e: Exception) {
            logDiagnostic("Erro USB write 0x%02X: %s".format(target, e.message))
            return false
        }

        val echo = readByte(p, 400)
        if (echo == null) {
            echoMismatchCount++
            logDiagnostic("Sem eco na Linha K p/ 0x%02X (alimentação 12V OBD2 ativa?)".format(target))
            return false
        }
        if (echo != target) {
            echoMismatchCount++
            logDiagnostic("Aviso eco: TX=0x%02X RX=0x%02X (#%d)".format(target, echo, echoMismatchCount))
            if (echoMismatchCount >= 5) return false
        } else {
            echoMismatchCount = 0
        }
        return true
    }

    /**
     * Inicialização lenta ISO 9141-2 a 5 bauds (200.0ms/bit, 7O1 Paridade Ímpar)
     * com linha do tempo absoluta em nanossegundos (ZERO drift cumulativo de USB Control!).
     */
    private fun send5BaudSlowInit(p: UsbSerialPort, address: Int, baud: Int): Boolean {
        return try {
            p.setParameters(baud, 8, UsbSerialPort.STOPBITS_1, UsbSerialPort.PARITY_NONE)
            try {
                p.setDTR(false)
                p.setRTS(false)
            } catch (_: Exception) {}

            // W5 >= 350ms com K-Line livre em nível alto antes do Start Bit
            var currentBreak = false
            p.setBreak(false)
            preciseSleepMs(350.0)
            purgeBuffers(p)

            val dataBits = IntArray(7) { i -> (address shr i) and 1 }
            val parity = 1 - (dataBits.sum() % 2) // Paridade estritamente ÍMPAR
            val frame9 = intArrayOf(0) + dataBits + intArrayOf(parity)

            // Inicia o Start Bit e grava o marco zero absoluto t0 em nanossegundos!
            p.setBreak(true)
            currentBreak = true
            val tStartNs = System.nanoTime()
            val bitNs = 200_000_000L // Exatos 200.000.000 ns = 200.0 ms

            // Transita pelos bits 1..8 nos marcos exatos t0 + k*200ms (só envia USB se o nível mudar!)
            for (idx in 1 until frame9.size) {
                waitUntilNano(tStartNs + idx * bitNs)
                val wantBreak = (frame9[idx] == 0)
                if (wantBreak != currentBreak) {
                    p.setBreak(wantBreak)
                    currentBreak = wantBreak
                }
            }

            // Aguarda fim do bit de paridade (t0 + 1800.0ms) e sobe Stop Bit (HIGH)
            waitUntilNano(tStartNs + 9 * bitNs)
            if (currentBreak) {
                p.setBreak(false)
            }

            // Purga o 0x00 gerado pelo break aos 20ms do Stop Bit, deixando 180ms livres pro 0x55!
            waitUntilNano(tStartNs + 9 * bitNs + 20_000_000L)
            purgeBuffers(p)
            true
        } catch (e: Exception) {
            logDiagnostic("Exceção no 5-baud init: ${e.message}")
            try { p.setBreak(false) } catch (_: Exception) {}
            false
        }
    }

    private fun connectKLine(p: UsbSerialPort, address: Int = 0x01): Boolean {
        val bauds = intArrayOf(9600, 10400, 4800)
        for ((idx, baud) in bauds.withIndex()) {
            if (!running || !usbCablePresent) return false
            if (idx > 0) preciseSleepMs(800.0)
            currentBaud = baud
            echoMismatchCount = 0
            statusMessage = "5-baud Init -> ECU 0x%02X (%d bps)...".format(address, baud)
            logDiagnostic("Tentando 5-baud 0x%02X @ %d bps...".format(address, baud))

            if (!send5BaudSlowInit(p, address, baud)) continue

            var gotSync = false
            val rxTrace = mutableListOf<String>()
            val syncDeadline = System.currentTimeMillis() + 2000
            while (System.currentTimeMillis() < syncDeadline) {
                val b = readByte(p, 250)
                if (b != null) {
                    rxTrace.add("0x%02X".format(b))
                    if (b == 0x55) {
                        gotSync = true
                        break
                    }
                }
            }

            if (!gotSync) {
                val seen = if (rxTrace.isEmpty()) "nenhum byte" else rxTrace.joinToString(",")
                logDiagnostic("Sem 0x55 @ $baud bps (RX: $seen)")
                continue
            }

            val kb1 = readByte(p, 1000)
            val kb2 = readByte(p, 1000)
            if (kb1 == null || kb2 == null) {
                logDiagnostic("0x55 recebido, mas timeout aguardando KB1/KB2 @ $baud bps")
                continue
            }

            val ackKb2 = (kb2 xor 0xFF) and 0xFF
            logDiagnostic("SYNC OK @ %d bps! KB1=0x%02X KB2=0x%02X -> TX ~KB2=0x%02X".format(baud, kb1, kb2, ackKb2))

            // KP2 Delay (~25ms) e envio de ~KB2 (0x75 para KB1=0x01, KB2=0x8A)
            preciseSleepMs(25.0)
            if (!writeByteWithEcho(p, ackKb2)) continue

            // Suporte transparente à Bosch MP 9.0 (377 906 021 FH):
            // Não envia ~address (0xFE), mandando direto o length (0x0F) do primeiro bloco ASCII!
            optionalAddrComp = (address xor 0xFF) and 0xFF

            readInitialIdentification(p)
            detectEcuFamily()
            connected = true
            statusMessage = "ONLINE $baud bps • $partNumber"
            logDiagnostic("Conectado! PN=$partNumber | Comp=$component | Família=$ecuFamily")
            return true
        }
        return false
    }

    private fun readBlock(p: UsbSerialPort): Pair<Int, IntArray>? {
        var rawLen = readByte(p, 1500) ?: run {
            optionalAddrComp = null
            return null
        }

        optionalAddrComp?.let { expectedComp ->
            optionalAddrComp = null
            if (rawLen == expectedComp) {
                logDiagnostic("Complemento opcional 0x%02X recebido; lendo len...".format(rawLen))
                rawLen = readByte(p, 1500) ?: return null
            }
        }

        if (rawLen < 3 || rawLen > 64) {
            logDiagnostic("Tamanho de bloco fora de faixa: 0x%02X".format(rawLen))
            return null
        }
        if (!writeByteWithEcho(p, (rawLen xor 0xFF) and 0xFF)) return null

        val payload = IntArray(rawLen)
        for (i in 0 until rawLen) {
            val b = readByte(p, 1000) ?: run {
                logDiagnostic("Timeout no byte ${i + 1}/$rawLen do bloco RX")
                return null
            }
            payload[i] = b
            if (i < rawLen - 1) {
                if (!writeByteWithEcho(p, (b xor 0xFF) and 0xFF)) return null
            }
        }

        if (payload.last() != 0x03) {
            logDiagnostic("Terminador inválido: 0x%02X (esperado 0x03)".format(payload.last()))
            return null
        }
        blockCounter = payload[0]
        val title = payload[1]
        val data = payload.copyOfRange(2, rawLen - 1)
        return Pair(title, data)
    }

    private fun sendBlock(p: UsbSerialPort, title: Int, data: IntArray = intArrayOf()): Boolean {
        // BInt ~15ms (paridade exata com core/kw1281.py)
        preciseSleepMs(15.0)
        blockCounter = (blockCounter + 1) and 0xFF
        val length = 3 + data.size
        val frame = IntArray(length + 1)
        frame[0] = length
        frame[1] = blockCounter
        frame[2] = title
        for (i in data.indices) frame[3 + i] = data[i] and 0xFF
        frame[3 + data.size] = 0x03

        for (i in frame.indices) {
            if (!writeByteWithEcho(p, frame[i])) return false
            if (i < frame.size - 1) {
                val comp = readByte(p, 1000) ?: run {
                    logDiagnostic("Timeout aguardando ~ACK da ECU no byte $i")
                    return false
                }
                val expected = (frame[i] xor 0xFF) and 0xFF
                if (comp != expected) {
                    logDiagnostic("Aviso ~ACK byte $i: RX=0x%02X esp=0x%02X".format(comp, expected))
                }
            }
        }
        return true
    }

    private fun readInitialIdentification(p: UsbSerialPort) {
        val strings = mutableListOf<String>()
        for (i in 0 until 12) {
            val blk = readBlock(p) ?: break
            val (title, data) = blk
            if (title == CMD_ACK) break
            if (data.isNotEmpty() && (title == 0xF6 || title == 0xF7 || title == 0x00)) {
                val txt = buildString {
                    for (b in data) {
                        if (b in 32..126) append(b.toChar())
                    }
                }.trim()
                if (txt.isNotEmpty()) strings.add(txt)
            }
            if (!sendBlock(p, CMD_ACK)) break
        }
        partNumber = strings.getOrNull(0) ?: "ECU VAG"
        component = strings.getOrNull(1) ?: "KW1281"
        codingInfo = if (strings.size > 2) strings.drop(2).joinToString(" / ") else ""
    }

    private fun detectEcuFamily() {
        val all = "$partNumber $component $codingInfo".uppercase(Locale.ROOT).replace(" ", "").replace(".", "").replace("-", "")
        ecuFamily = when {
            "MP9" in all || "1HS908258" in all || "377906021" in all || "030906027" in all -> "BOSCH MP 9.0"
            "1AVP" in all || "1AVB" in all || "IAW" in all || "MARELLI" in all || "030906032" in all -> "MARELLI 1AVP"
            "ME7" in all || "06A906032" in all -> "BOSCH ME 7.x"
            else -> "VAG KW1281"
        }
    }

    /**
     * Port 1:1 das 27 fórmulas VAG KW1281 validadas em core/sensor_decoder.py!
     */
    private fun decodeField(label: String, formula: Int, bRaw: Int, cRaw: Int): DecodedField {
        val b = bRaw and 0xFF
        val c = cRaw and 0xFF
        return when (formula) {
            1 -> { // RPM: 0.2 * A * B
                val v = b * 0.2 * c
                DecodedField(label, v, "RPM", "${v.roundToInt()} RPM")
            }
            2 -> { // Carga / %: 0.002 * A * B
                val v = if (c != 0) b * 0.002 * c else b * 100.0 / 255.0
                DecodedField(label, v, "%", String.format(Locale.US, "%.1f %%", v))
            }
            3 -> { // Ângulo Borboleta TPS (°): 0.002 * A * B
                val v = if (c != 0) b * 0.002 * c else b * 0.75
                DecodedField(label, v, "°", String.format(Locale.US, "%.1f °", v))
            }
            4 -> { // Ângulo Ignição (° APMS)
                val v = if (c != 0) (127 - c) * 0.01 * b else (b - 78) * 0.5
                DecodedField(label, v, "° APMS", String.format(Locale.US, "%.1f ° APMS", v))
            }
            5 -> { // Temperatura (°C): A * (B - 100) * 0.1
                val v = if (c != 0) b * (c - 100) * 0.1 else (b - 50).toDouble()
                DecodedField(label, v, "°C", String.format(Locale.US, "%.1f °C", v))
            }
            6 -> { // Tensão (V): 0.001 * A * B
                val v = if (c != 0) b * 0.001 * c else b * 0.00488
                DecodedField(label, v, "V", String.format(Locale.US, "%.3f V", v))
            }
            7 -> { // Velocidade (km/h): 0.01 * A * B
                val v = b * 0.01 * c
                DecodedField(label, v, "km/h", "${v.roundToInt()} km/h")
            }
            8 -> { // Grandeza Geral / Tensão (V): 0.01 * A * B
                val v = if (c != 0) b * 0.01 * c else b * 0.02
                DecodedField(label, v, "V", String.format(Locale.US, "%.2f V", v))
            }
            9 -> { // Variação Ângulo / %
                val v = if (c != 0) (c - 127) * 0.02 * b else (b - 128) * 100.0 / 128.0
                val u = if (c != 0) "°" else "%"
                DecodedField(label, v, u, String.format(Locale.US, "%+.1f %s", v, u))
            }
            10 -> { // Estado Frio / Quente
                val txt = if (c == 0) (if (b == 0) "FRIO" else String.format("%8s", Integer.toBinaryString(b)).replace(' ', '0')) else "QUENTE"
                DecodedField(label, c.toDouble(), "bits", txt, isText = true)
            }
            11 -> { // Fator Adaptação Lambda: 1 + 0.0001 * A * (B - 128)
                if (c != 0) {
                    val v = 1.0 + 0.0001 * b * (c - 128)
                    DecodedField(label, v, "λ", String.format(Locale.US, "%.3f λ", v))
                } else {
                    val v = 0.75 * (b - 48)
                    DecodedField(label, v, "°C", String.format(Locale.US, "%.1f °C", v))
                }
            }
            12 -> { // Pressão MAP / Resistência
                val v = if (c == 0) b * 2.0 else (b * c) / 100.0
                DecodedField(label, v, "mbar", "${v.roundToInt()} mbar")
            }
            13 -> { // Tensão Sonda Lambda / Deslocamento
                val v = if (c == 0) (b - 128) * 0.0078125 + 1.0 else b * 0.001 * c
                DecodedField(label, v, "V", String.format(Locale.US, "%.3f V", v))
            }
            14 -> { // Pressão bar / %
                val v = if (c == 0) b * 100.0 / 255.0 else 0.005 * b * c
                val u = if (c == 0) "%" else "bar"
                DecodedField(label, v, u, String.format(Locale.US, "%.2f %s", v, u))
            }
            15 -> { // Tempo de Injeção / Carga tL (ms): 0.01 * A * B
                val v = if (c == 0) b * 0.05 else b * 0.01 * c
                DecodedField(label, v, "ms", String.format(Locale.US, "%.2f ms", v))
            }
            16 -> { // Bits Mascarados por `b` (ex: Condições de Ajuste 00000000 / 10000001)
                val bits = buildString {
                    for (bit in 7 downTo 0) {
                        if ((b and (1 shl bit)) != 0) {
                            append(if ((c and (1 shl bit)) != 0) '1' else '0')
                        } else {
                            append('X')
                        }
                    }
                }
                DecodedField(label, c.toDouble(), "bits", bits, isText = true)
            }
            18 -> { // Pressão Absoluta MAP (mbar) / Lambda
                if (c != 0) {
                    val v = 0.04 * b * c
                    DecodedField(label, v, "mbar", "${v.roundToInt()} mbar")
                } else {
                    val v = b * 0.0078125
                    DecodedField(label, v, "λ", String.format(Locale.US, "%.3f λ", v))
                }
            }
            19 -> { // Litros (L)
                val v = if (c == 0) b * 0.5 else b * c * 0.01
                DecodedField(label, v, "L", String.format(Locale.US, "%.1f L", v))
            }
            20 -> { // Regulação Lambda (%)
                val v = if (c != 0) b * (c - 128) / 128.0 else (b - 128) * 100.0 / 128.0
                DecodedField(label, v, "%", String.format(Locale.US, "%+.1f %%", v))
            }
            21 -> { // Tensão de Potenciômetros G69/G88 no Grupo 098/003 (V): 0.001 * A * B
                val v = if (c != 0) b * 0.001 * c else b * 0.02
                DecodedField(label, v, "V", String.format(Locale.US, "%.2f V", v))
            }
            22 -> { // Tempo (s)
                val v = if (c != 0) 0.001 * b * c else b.toDouble()
                DecodedField(label, v, "s", String.format(Locale.US, "%.2f s", v))
            }
            23 -> { // Duty Cycle (%)
                val v = if (c != 0) (c / 256.0) * b else b * 0.5
                val u = if (c != 0) "%" else "°"
                DecodedField(label, v, u, String.format(Locale.US, "%.1f %s", v, u))
            }
            25 -> { // MAF (g/s)
                val v = if (c != 0) (c * 1.421) + (b / 182.0) else b * 0.2
                DecodedField(label, v, "g/s", String.format(Locale.US, "%.2f g/s", v))
            }
            27 -> { // Ignição / Resistência
                val v = if (c == 0) (b * 10).toDouble() else abs(c - 128) * 0.01 * b
                val u = if (c == 0) "Ω" else "° APMS"
                DecodedField(label, v, u, String.format(Locale.US, "%.1f %s", v, u))
            }
            33 -> { // Carga (%) / Detonação (° KW)
                val v = if (c != 0) (if (b != 0) 100.0 * c / b else 0.0) else b * 0.75
                val u = if (c != 0) "%" else "° KW"
                DecodedField(label, v, u, String.format(Locale.US, "%.1f %s", v, u))
            }
            34 -> { // Sensor Detonação (V)
                val v = if (c == 0) b * 0.0195 else (c - 128) * 0.01 * b
                DecodedField(label, v, "V", String.format(Locale.US, "%.3f V", v))
            }
            36 -> { // Odômetro (km)
                val v = (b * 2560 + c * 10).toDouble()
                DecodedField(label, v, "km", "${v.roundToInt()} km")
            }
            37 -> { // Tabela Oficial de Textos VAG (Grupo 098 / 060 TBA)
                if (c == 0 && b != 0 && !VAG_TABLE_37.containsKey(b)) {
                    val bits = String.format("%8s", Integer.toBinaryString(b)).replace(' ', '0')
                    DecodedField(label, b.toDouble(), "bits", bits, isText = true)
                } else {
                    val code = if (b == 0) c else ((b shl 8) or c)
                    val txt = VAG_TABLE_37[code] ?: VAG_TABLE_37[c] ?: String.format("STATUS 0x%02X", code)
                    DecodedField(label, code.toDouble(), "", txt, isText = true)
                }
            }
            40 -> {
                val v = b * 100.0 / 255.0
                DecodedField(label, v, "%", String.format(Locale.US, "%.1f %%", v))
            }
            44 -> {
                val txt = String.format(Locale.US, "%02d:%02d", b, c)
                DecodedField(label, 0.0, "hh:mm", txt, isText = true)
            }
            else -> {
                val v = (if (b == 0) c else b).toDouble()
                DecodedField(label, v, "raw", String.format("0x%02X 0x%02X (f=%d)", b, c, formula))
            }
        }
    }

    private fun decodeGroup000(data: IntArray): List<DecodedField> {
        if (data.size < 10) return emptyList()
        if (ecuFamily == "MARELLI 1AVP") {
            return listOf(
                DecodedField("1. Temp. Água", (data[0] - 50).toDouble(), "°C", "${data[0] - 50} °C"),
                DecodedField("2. Bateria", data[1] * 0.02 + 8.0, "V", String.format(Locale.US, "%.2f V", data[1] * 0.02 + 8.0)),
                DecodedField("3. TPS", data[2] * 0.4, "%", String.format(Locale.US, "%.1f %%", data[2] * 0.4)),
                DecodedField("4. MAP", (data[3] * 4).toDouble(), "mbar", "${data[3] * 4} mbar")
            )
        }
        val ect = 140.0 - data[0] * 0.60
        val mapMbar = data[1] * 2.0
        val tpsV = data[2] * 0.02
        val rpmVal = data[3] * 24.0
        return listOf(
            DecodedField("1. Temp. Água G62", ect, "°C", String.format(Locale.US, "%.1f °C", ect)),
            DecodedField("2. Carga / MAP", mapMbar, "mbar", "${mapMbar.roundToInt()} mbar"),
            DecodedField("3. Tensão TPS", tpsV, "V", String.format(Locale.US, "%.2f V", tpsV)),
            DecodedField("4. Rotação Motor", rpmVal, "RPM", "${rpmVal.roundToInt()} RPM")
        )
    }

    private fun labelForField(group: Int, fieldIndex0: Int): String {
        val map = if (ecuFamily == "MARELLI 1AVP") MARELLI_1AVP_LABELS else MP90_GROUP_LABELS
        return map[group]?.getOrNull(fieldIndex0) ?: "Campo ${fieldIndex0 + 1}"
    }

    private fun readGroup(p: UsbSerialPort, cmd: Int, group: Int): List<DecodedField>? {
        if (!sendBlock(p, cmd, intArrayOf(group and 0xFF))) {
            connected = false
            return null
        }
        val (title, data) = readBlock(p) ?: run {
            connected = false
            return null
        }
        if (title == CMD_NAK || title == CMD_ACK) return emptyList()

        if (group == 0 && data.size >= 10) {
            return decodeGroup000(data)
        }

        val out = mutableListOf<DecodedField>()
        var idx = 0
        while (idx + 2 < data.size && out.size < 4) {
            val fieldIdx = out.size
            out.add(decodeField(labelForField(group, fieldIdx), data[idx], data[idx + 1], data[idx + 2]))
            idx += 3
        }
        return out
    }

    private fun applyFieldsToCockpit(group: Int, fields: List<DecodedField>) {
        if (ecuFamily == "MARELLI 1AVP") {
            when (group) {
                1 -> {
                    if (fields.isNotEmpty()) rpm = fields[0].value
                    if (fields.size >= 2) coolantTempC = fields[1].value
                    if (fields.size >= 3) lambdaVolts = fields[2].value
                }
                2 -> {
                    if (fields.isNotEmpty()) rpm = fields[0].value
                    if (fields.size >= 2) { engineLoad = fields[1].value; loadUnit = fields[1].unit }
                    if (fields.size >= 3) throttleAngleDeg = fields[2].value
                    if (fields.size >= 4) batteryVolts = fields[3].value
                }
                3 -> {
                    if (fields.isNotEmpty()) rpm = fields[0].value
                    if (fields.size >= 2) injTimeMs = fields[1].value
                    if (fields.size >= 3) intakeAirTempC = fields[2].value
                }
            }
            return
        }

        // Mapeamento nativo Bosch Motronic MP 9.0 (377 906 021 FH) validado no veículo real
        when (group) {
            1 -> {
                if (fields.isNotEmpty()) rpm = fields[0].value
                if (fields.size >= 2) coolantTempC = fields[1].value
                if (fields.size >= 3) lambdaVolts = fields[2].value
                if (fields.size >= 4) {
                    adjustBits = fields[3].text
                    dtcBit7 = fields[3].text.startsWith("1")
                }
            }
            2 -> {
                if (fields.isNotEmpty()) rpm = fields[0].value
                if (fields.size >= 2) injTimeMs = fields[1].value
                if (fields.size >= 3) batteryVolts = fields[2].value
                if (fields.size >= 4) intakeAirTempC = fields[3].value
            }
            3 -> {
                if (fields.isNotEmpty()) rpm = fields[0].value
                if (fields.size >= 2) {
                    engineLoad = fields[1].value
                    loadUnit = fields[1].unit.ifEmpty { "ms" }
                }
                if (fields.size >= 3) throttleAngleDeg = fields[2].value
                if (fields.size >= 4 && fields[3].unit == "V") tpsVolts = fields[3].value
            }
            98 -> if (fields.size >= 4) {
                tpsVolts = fields[0].value
                idleActuatorVolts = fields[1].value
                idleStateText = fields[2].text
                tbaStatusText = fields[3].text
            }
        }
    }

    private fun readAllDtcs(p: UsbSerialPort): List<DtcItem>? {
        if (!sendBlock(p, CMD_READ_DTC)) {
            connected = false
            return null
        }
        val found = mutableListOf<DtcItem>()
        for (blk in 0 until 16) {
            val (title, data) = readBlock(p) ?: run {
                connected = false
                return null
            }
            if (title == CMD_ACK) break
            var i = 0
            while (i + 1 < data.size) {
                val codeInt = ((data[i] and 0xFF) shl 8) or (data[i + 1] and 0xFF)
                val st = if (i + 2 < data.size) data[i + 2] and 0xFF else 0
                if (codeInt != 0xFFFF && codeInt != 0x0000) {
                    val codeStr = String.format(Locale.US, "%05d", codeInt)
                    val meta = DTC_CATALOG[codeStr]
                    found.add(
                        DtcItem(
                            code = codeStr,
                            status = st,
                            description = meta?.first ?: "Código de Falha VAG ($codeStr)",
                            fixTip = meta?.second ?: "Consultar bloco de medição correspondente."
                        )
                    )
                }
                i += 3
            }
            if (!sendBlock(p, CMD_ACK)) {
                connected = false
                return null
            }
        }
        logDiagnostic("Leitura DTC (02): ${found.size} avaria(s) encontrada(s).")
        return found
    }

    private fun clearAllDtcs(p: UsbSerialPort): Boolean {
        if (!sendBlock(p, CMD_CLEAR_DTC)) {
            connected = false
            return false
        }
        val blk = readBlock(p) ?: run {
            connected = false
            return false
        }
        logDiagnostic("Comando Limpar DTC (05) -> resposta 0x%02X".format(blk.first))
        return blk.first == CMD_ACK
    }

    private fun disconnectCleanly() {
        val p = port
        if (connected && p != null) {
            try { sendBlock(p, CMD_END_SESSION) } catch (_: Exception) {}
        }
        connected = false
    }

    private fun updateDemoStep() {
        val t = System.currentTimeMillis() / 1000.0
        connected = true
        partNumber = "377 906 021 FH"
        component = "BOSCH MP9.0 DEMO"
        ecuFamily = "BOSCH MP 9.0"
        rpm = 890.0 + 40.0 * sin(t * 2.1)
        coolantTempC = 88.4 + 1.4 * sin(t * 0.25)
        lambdaVolts = 0.47 + 0.35 * sin(t * 3.6)
        adjustBits = if (dtcList.isEmpty()) "00000000" else "10000000"
        dtcBit7 = dtcList.isNotEmpty()
        injTimeMs = 3.95 + 0.12 * sin(t * 1.5)
        batteryVolts = 13.82 + 0.06 * cos(t * 0.9)
        intakeAirTempC = 30.8
        engineLoad = 1.86 + 0.05 * sin(t * 1.3)
        loadUnit = "ms"
        throttleAngleDeg = 4.8
        tpsVolts = 4.09
        idleActuatorVolts = 3.43
        idleStateText = "LEERLAUF (Marcha Lenta)"
        tbaStatusText = "I.O. (ADP. OK)"
        customFields = listOf(
            DecodedField("Campo 1 (Demo)", tpsVolts, "V", String.format(Locale.US, "%.2f V", tpsVolts)),
            DecodedField("Campo 2 (Demo)", idleActuatorVolts, "V", String.format(Locale.US, "%.2f V", idleActuatorVolts)),
            DecodedField("Campo 3 (Demo)", 0.0, "", idleStateText, true),
            DecodedField("Campo 4 (Demo)", 0.0, "", tbaStatusText, true)
        )
        g62LimpSuspected = false
        updateCounter++
    }

    private fun workerLoop() {
        var step = 0
        val pollPattern = intArrayOf(1, 1, 2, 1, 1, 3)

        while (running) {
            val action = pendingAction
            if (action.isNotEmpty()) {
                pendingAction = ""
                if (action == "toggle_demo") {
                    if (!demoMode && connected) disconnectCleanly()
                    demoMode = !demoMode
                    if (demoMode) {
                        logDiagnostic("Modo Simulador Bosch MP 9.0 ativado.")
                        statusMessage = "Simulador Bosch MP 9.0 Ativo"
                    } else {
                        connected = false
                        logDiagnostic("Modo Simulador desativado; voltando para K-Line USB.")
                        statusMessage = if (usbCablePresent) "Reconectando K-Line..." else "Conecte o cabo KKL no OTG"
                    }
                }
            }

            if (demoMode) {
                when (action) {
                    "scan_dtcs" -> {
                        if (dtcList.isEmpty()) {
                            val meta = DTC_CATALOG["00522"]!!
                            dtcList = mutableListOf(DtcItem("00522", 0x1D, meta.first, meta.second))
                        }
                        statusMessage = "${dtcList.size} falha(s) simulada(s)"
                    }
                    "clear_dtcs" -> {
                        dtcList.clear()
                        statusMessage = "Memória de falhas apagada (Demo)"
                    }
                    "run_tba" -> {
                        tbaStatusText = "I.O. (ADP. OK)"
                        statusMessage = "Alinhamento TBA 098 concluído (Demo)!"
                    }
                }
                updateDemoStep()
                Thread.sleep(150)
                continue
            }

            val p = port
            if (p == null || !usbCablePresent) {
                connected = false
                Thread.sleep(400)
                continue
            }

            if (action == "reconnect") {
                logDiagnostic("Reconexão manual solicitada pelo usuário.")
                disconnectCleanly()
            }

            if (!connected) {
                if (connectKLine(p, 0x01)) {
                    readAllDtcs(p)?.let { dtcList = it.toMutableList() }
                    step = 0
                } else {
                    statusMessage = "Sem resposta da ECU 0x01. Verifique chave ligada e OBD2."
                    Thread.sleep(1200)
                }
                continue
            }

            if (action == "scan_dtcs") {
                statusMessage = "Lendo memória de avarias (02)..."
                readAllDtcs(p)?.let {
                    dtcList = it.toMutableList()
                    statusMessage = "Leitura concluída: ${it.size} código(s)"
                }
                continue
            }

            if (action == "clear_dtcs") {
                statusMessage = "Apagando códigos de falha (05)..."
                val ok = clearAllDtcs(p)
                val remaining = readAllDtcs(p) ?: emptyList()
                dtcList = remaining.toMutableList()
                statusMessage = when {
                    !ok -> "Falha ao enviar comando 05"
                    remaining.isEmpty() -> "Todas as falhas foram apagadas!"
                    else -> "Atenção: ${remaining.size} falha(s) ativa(s) persistiu(ram)!"
                }
                continue
            }

            if (action == "run_tba") {
                if (rpm > 50.0) {
                    statusMessage = "TRAVA DE SEGURANÇA: Desligue o motor (apenas chave ligada)!"
                    logDiagnostic("TBA 098 abortado: motor girando (${rpm.roundToInt()} RPM).")
                } else {
                    statusMessage = "Executando Alinhamento de Borboleta Grupo 098 (15s)..."
                    logDiagnostic("Iniciando Ajuste Básico (0x28) no Grupo 098...")
                    for (cycle in 0 until 25) {
                        val f = readGroup(p, CMD_BASIC_SETTING, 98) ?: break
                        if (f.size >= 4) {
                            applyFieldsToCockpit(98, f)
                            customFields = f
                        }
                        Thread.sleep(550)
                    }
                    logDiagnostic("Fim TBA 098 -> Status: $tbaStatusText")
                    statusMessage = "Ciclo TBA 098 finalizado! Status: $tbaStatusText"
                }
                continue
            }

            // Escalonamento em Tempo Real (~5 Hz no Grupo 001 + Grupos 002/003 ou Grupo Livre na aba TBA)
            val group = if (activeTab == "tba") {
                if (step % 3 == 0) 1 else customGroup.coerceIn(0, 99)
            } else {
                pollPattern[step % pollPattern.size]
            }
            step++

            val fields = readGroup(p, CMD_MEASURING_BLOCK, group)
            if (fields == null) {
                logDiagnostic("Sessão perdida ao ler Grupo %03d; reconectando...".format(group))
                continue
            }
            if (fields.isNotEmpty()) {
                updateCounter++
                applyFieldsToCockpit(group, fields)
                if (group == customGroup) {
                    customFields = fields
                }
                g62LimpSuspected = dtcBit7 && intakeAirTempC > 5.0 && abs(coolantTempC - intakeAirTempC) < 0.15
            } else if (group == customGroup && activeTab == "tba") {
                customFields = listOf(DecodedField("Grupo %03d".format(group), 0.0, "", "Não suportado nesta ECU", true))
            }
        }
    }

    fun buildSnapshotJson(): String {
        val obj = JSONObject()
        obj.put("connected", connected)
        obj.put("demoMode", demoMode)
        obj.put("usbCablePresent", usbCablePresent)
        obj.put("usbDeviceName", usbDeviceName)
        obj.put("baudrate", currentBaud)
        obj.put("partNumber", partNumber)
        obj.put("component", component)
        obj.put("ecuFamily", ecuFamily)
        obj.put("statusMessage", statusMessage)
        obj.put("customGroup", customGroup)

        obj.put("rpm", rpm.roundToInt())
        obj.put("coolantTempC", (coolantTempC * 10.0).roundToInt() / 10.0)
        obj.put("lambdaVolts", (lambdaVolts * 100.0).roundToInt() / 100.0)
        obj.put("adjustBits", adjustBits)
        obj.put("dtcBit7", dtcBit7)

        obj.put("injTimeMs", (injTimeMs * 100.0).roundToInt() / 100.0)
        obj.put("batteryVolts", (batteryVolts * 100.0).roundToInt() / 100.0)
        obj.put("intakeAirTempC", (intakeAirTempC * 10.0).roundToInt() / 10.0)

        obj.put("engineLoad", (engineLoad * 100.0).roundToInt() / 100.0)
        obj.put("loadUnit", loadUnit)
        obj.put("throttleAngleDeg", (throttleAngleDeg * 10.0).roundToInt() / 10.0)

        obj.put("tpsVolts", (tpsVolts * 100.0).roundToInt() / 100.0)
        obj.put("idleActuatorVolts", (idleActuatorVolts * 100.0).roundToInt() / 100.0)
        obj.put("idleStateText", idleStateText)
        obj.put("tbaStatusText", tbaStatusText)
        obj.put("g62LimpSuspected", g62LimpSuspected)
        obj.put("updateCounter", updateCounter)
        obj.put("logText", getFullLogText())

        val cArr = JSONArray()
        for (cf in customFields) {
            val item = JSONObject()
            item.put("name", cf.name)
            item.put("text", cf.text)
            cArr.put(item)
        }
        obj.put("customFields", cArr)

        val arr = JSONArray()
        for (d in dtcList) {
            val item = JSONObject()
            item.put("code", d.code)
            item.put("status", String.format("0x%02X", d.status))
            item.put("description", d.description)
            item.put("fixTip", d.fixTip)
            arr.put(item)
        }
        obj.put("dtcs", arr)
        return obj.toString()
    }
}
