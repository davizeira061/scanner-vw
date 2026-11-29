#include "kw1281_cyd.h"
#include <esp_timer.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// Comandos Oficiais VAG KW1281
static constexpr uint8_t CMD_ACK             = 0x09;
static constexpr uint8_t CMD_NAK             = 0x0A;
static constexpr uint8_t CMD_READ_DTC        = 0x07;
static constexpr uint8_t CMD_CLEAR_DTC       = 0x05;
static constexpr uint8_t CMD_END_SESSION     = 0x06;
static constexpr uint8_t CMD_BASIC_SETTING   = 0x28;
static constexpr uint8_t CMD_MEASURING_BLOCK = 0x29;

// Tabela compacta em Flash (PROGMEM) dos 31 DTCs clássicos VAG / Bosch MP 9.0 / 1AVP
struct DTCLookupItem {
    uint16_t code;
    const char* desc;
};

static const DTCLookupItem DTC_TABLE[] PROGMEM = {
    {  513, "Sensor Rotacao RPM (G28)" },
    {  514, "Sensor PMS Ignicao (G4)" },
    {  515, "Sensor Hall Fase (G40)" },
    {  516, "Interr. Marcha Lenta (F60)" },
    {  518, "Potenc. Borboleta TPS (G69)" },
    {  519, "Pressao Coletor MAP (G71)" },
    {  522, "Sensor Temp. Agua (G62)" },
    {  523, "Sensor Temp. Ar (G42)" },
    {  524, "Sensor Detonacao 1 (G61)" },
    {  525, "Sonda Lambda Sinal (G39)" },
    {  528, "Sensor Altitude Baro (F96)" },
    {  532, "Tensao Bateria Linha 30" },
    {  533, "Regulacao Marcha Lenta" },
    {  537, "Regulacao Sonda Lambda" },
    {  540, "Sensor Detonacao 2 (G66)" },
    {  543, "Rotacao Maxima Excedida" },
    {  545, "Conexao Motor/Transmissao" },
    {  561, "Adaptacao Mistura Limite" },
    {  609, "Saida Ignicao 1 (Cil 1/4)" },
    {  610, "Saida Ignicao 2 (Cil 2/3)" },
    {  670, "Posic. Marcha Lenta (G88)" },
    { 1087, "Ajuste Basico TBA Nao Realiz." },
    { 1165, "Unid. Borboleta J338 Adap." },
    { 1247, "Valvula Canister (N80)" },
    { 1249, "Bico Injetor Cil. 1 (N30)" },
    { 1250, "Bico Injetor Cil. 2 (N31)" },
    { 1251, "Bico Injetor Cil. 3 (N32)" },
    { 1252, "Bico Injetor Cil. 4 (N33)" },
    { 1259, "Rele Bomba Combustivel (J17)" },
    { 1314, "Central Motor ECM Sem Com." },
    { 1316, "Modulo Freios ABS (J104)" },
    { 1317, "Painel Instrumentos (J285)" },
    {16955, "Interruptor Luz Freio (F)" },
    {17978, "Motor Bloqueado Imobilizador" },
    {17987, "Borboleta J338 Sem Adap." },
    {65535, "Erro Interno Memoria ECU" }
};

static void preciseDelayUs(uint32_t us) {
    int64_t target = esp_timer_get_time() + (int64_t)us;
    while (esp_timer_get_time() < target) {
        if (target - esp_timer_get_time() > 4000) {
            vTaskDelay(1);
        }
    }
}

KW1281CYD::KW1281CYD(HardwareSerial& serialPort, uint8_t rxPin, uint8_t txPin)
    : _ser(serialPort),
      _rxPin(rxPin),
      _txPin(txPin),
      _baudrate(9600),
      _blockCounter(0),
      _connected(false),
      _optionalAddrComp(-1) {
    memset(_partNumber, 0, sizeof(_partNumber));
    memset(_component, 0, sizeof(_component));
    strncpy(_ecuFamily, "VAG_KW1281", sizeof(_ecuFamily) - 1);
}

const char* KW1281CYD::lookupDTCDescription(uint16_t code) {
    const size_t n = sizeof(DTC_TABLE) / sizeof(DTC_TABLE[0]);
    for (size_t i = 0; i < n; ++i) {
        if (DTC_TABLE[i].code == code) {
            return DTC_TABLE[i].desc;
        }
    }
    return "Codigo VAG Especifico";
}

void KW1281CYD::send5BaudSlowInit(uint8_t address) {
    // Desliga temporariamente a UART2 para controlar o pino TX com precisão de microssegundos
    _ser.end();
    pinMode(_rxPin, INPUT_PULLUP);
    pinMode(_txPin, OUTPUT);

    // W5: Tempo livre de barramento antes do Start Bit (>= 300ms; usamos 350ms)
    digitalWrite(_txPin, HIGH);
    delay(350);

    // ISO 9141-2: 7 bits de dados (LSB primeiro) + Paridade ESTRITAMENTE ÍMPAR (7O1)
    uint8_t ones = 0;
    uint8_t bits[9];
    bits[0] = 0; // Start bit (LOW = dominante na K-Line)
    for (uint8_t i = 0; i < 7; ++i) {
        uint8_t b = (address >> i) & 0x01;
        bits[1 + i] = b;
        ones += b;
    }
    bits[8] = (ones % 2 == 0) ? 1 : 0; // Paridade Ímpar

    // Transmite os 9 bits a exatos 200.000 us (5.000 baud)
    for (uint8_t i = 0; i < 9; ++i) {
        digitalWrite(_txPin, bits[i] ? HIGH : LOW);
        preciseDelayUs(200000);
    }

    // Stop bit (HIGH = recessivo): religa a UART nos primeiros 15ms do stop bit
    // garantindo 185ms livres para capturar o 0x55 da Bosch MP 9.0 sem lixo de break!
    digitalWrite(_txPin, HIGH);
    preciseDelayUs(15000);
    _ser.begin(_baudrate, SERIAL_8N1, _rxPin, _txPin);
    while (_ser.available()) {
        _ser.read();
    }
}

int KW1281CYD::readByteTimeout(uint32_t timeoutMs) {
    uint32_t t0 = millis();
    while ((millis() - t0) < timeoutMs) {
        if (_ser.available() > 0) {
            return _ser.read() & 0xFF;
        }
        delay(1);
    }
    return -1;
}

bool KW1281CYD::writeByteWithEcho(uint8_t b) {
    // CInt: Intervalo mínimo entre bytes (~2.5ms) exigido pela Bosch MP 9.0 / Marelli 1AVP
    preciseDelayUs(2500);
    _ser.write(b);
    _ser.flush();

    // Na K-Line single-wire, todo byte transmitido retorna imediatamente como eco no RX
    int echo = readByteTimeout(150);
    if (echo < 0) {
        return false;
    }
    return ((uint8_t)echo == b);
}

bool KW1281CYD::connect(uint8_t address) {
    _connected = false;
    // Prioriza 9600 bps (padrão da Bosch MP 9.0 377906021FH), depois 10400 e 4800 bps
    const uint32_t bauds[3] = { 9600, 10400, 4800 };

    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0) {
            delay(800);
        }
        _baudrate = bauds[attempt];
        send5BaudSlowInit(address);

        // Aguarda byte de sincronismo 0x55 por até 2.0 segundos
        bool gotSync = false;
        uint32_t deadline = millis() + 2000;
        while (millis() < deadline) {
            int b = readByteTimeout(200);
            if (b == 0x55) {
                gotSync = true;
                break;
            }
        }
        if (!gotSync) {
            continue;
        }

        // Lê KeyBytes KB1 e KB2 (ex: 0x01, 0x8A na Bosch MP 9.0)
        int kb1 = readByteTimeout(1000);
        int kb2 = readByteTimeout(1000);
        if (kb1 < 0 || kb2 < 0) {
            continue;
        }

        // KP2 Delay (~25ms) e envia ~KB2 (0x75)
        delay(25);
        uint8_t ackKb2 = ((uint8_t)kb2) ^ 0xFF;
        if (!writeByteWithEcho(ackKb2)) {
            continue;
        }

        // Tratamento transparente da Bosch MP 9.0 (377 906 021 FH):
        // Ela NÃO envia ~address (0xFE), indo direto para o length (0x0F) do Bloco 1!
        _optionalAddrComp = (int16_t)((address ^ 0xFF) & 0xFF);

        readInitialIdentification();
        detectFamily();
        _connected = true;
        return true;
    }

    return false;
}

void KW1281CYD::disconnect() {
    if (_connected) {
        sendBlock(CMD_END_SESSION);
        _connected = false;
    }
    _ser.end();
    pinMode(_txPin, OUTPUT);
    digitalWrite(_txPin, HIGH);
}

bool KW1281CYD::readBlock(uint8_t& outTitle, uint8_t* outData, uint8_t& outLen, uint8_t maxLen) {
    outLen = 0;
    int rawLen = readByteTimeout(1500);
    if (rawLen < 0) {
        _optionalAddrComp = -1;
        return false;
    }

    if (_optionalAddrComp >= 0) {
        int16_t expectedComp = _optionalAddrComp;
        _optionalAddrComp = -1;
        if (rawLen == expectedComp) {
            rawLen = readByteTimeout(1500);
            if (rawLen < 0) {
                return false;
            }
        }
    }

    uint8_t length = (uint8_t)rawLen;
    if (length < 3 || length > 64) {
        return false;
    }

    if (!writeByteWithEcho(length ^ 0xFF)) {
        return false;
    }

    uint8_t payload[64];
    for (uint8_t i = 0; i < length; ++i) {
        int b = readByteTimeout(1000);
        if (b < 0) {
            return false;
        }
        payload[i] = (uint8_t)b;
        if (i < (length - 1)) {
            if (!writeByteWithEcho(((uint8_t)b) ^ 0xFF)) {
                return false;
            }
        }
    }

    if (payload[length - 1] != 0x03) {
        return false;
    }

    _blockCounter = payload[0];
    outTitle = payload[1];
    uint8_t dataBytes = length - 3;
    outLen = (dataBytes > maxLen) ? maxLen : dataBytes;
    if (outData && outLen > 0) {
        memcpy(outData, &payload[2], outLen);
    }
    return true;
}

bool KW1281CYD::sendBlock(uint8_t title, const uint8_t* data, uint8_t dataLen) {
    // BInt: Intervalo entre blocos (~15ms) para a ECU chavear de TX para RX
    delay(15);

    _blockCounter = (_blockCounter + 1) & 0xFF;
    uint8_t length = 3 + dataLen;
    uint8_t frame[32];
    if (length + 1 > sizeof(frame)) {
        return false;
    }

    frame[0] = length;
    frame[1] = _blockCounter;
    frame[2] = title;
    for (uint8_t i = 0; i < dataLen; ++i) {
        frame[3 + i] = data[i];
    }
    frame[3 + dataLen] = 0x03;

    const uint8_t totalBytes = length + 1;
    for (uint8_t i = 0; i < totalBytes; ++i) {
        if (!writeByteWithEcho(frame[i])) {
            return false;
        }
        if (i < (totalBytes - 1)) {
            int comp = readByteTimeout(1000);
            if (comp < 0 || ((uint8_t)comp != (frame[i] ^ 0xFF))) {
                return false;
            }
        }
    }
    return true;
}

bool KW1281CYD::sendAck() {
    return sendBlock(CMD_ACK, nullptr, 0);
}

bool KW1281CYD::keepAlive() {
    if (!_connected) return false;
    if (!sendAck()) {
        _connected = false;
        return false;
    }
    uint8_t title = 0, len = 0;
    uint8_t dummy[8];
    if (!readBlock(title, dummy, len, sizeof(dummy))) {
        _connected = false;
        return false;
    }
    return true;
}

void KW1281CYD::readInitialIdentification() {
    memset(_partNumber, 0, sizeof(_partNumber));
    memset(_component, 0, sizeof(_component));
    uint8_t strIndex = 0;

    for (uint8_t i = 0; i < 12; ++i) {
        uint8_t title = 0, len = 0;
        uint8_t data[40];
        if (!readBlock(title, data, len, sizeof(data))) {
            break;
        }
        if (title == CMD_ACK) {
            break;
        }
        if (len > 0 && (title == 0xF6 || title == 0xF7 || title == 0x00)) {
            char clean[36];
            uint8_t cIdx = 0;
            for (uint8_t j = 0; j < len && cIdx < sizeof(clean) - 1; ++j) {
                if (data[j] >= 32 && data[j] <= 126) {
                    clean[cIdx++] = (char)data[j];
                }
            }
            clean[cIdx] = '\0';
            // Trim espaços à esquerda/direita
            char* start = clean;
            while (*start == ' ') start++;
            for (int k = strlen(start) - 1; k >= 0 && start[k] == ' '; --k) start[k] = '\0';

            if (strlen(start) > 0) {
                if (strIndex == 0) {
                    strncpy(_partNumber, start, sizeof(_partNumber) - 1);
                } else if (strIndex == 1) {
                    strncpy(_component, start, sizeof(_component) - 1);
                }
                strIndex++;
            }
        }
        sendAck();
    }
}

void KW1281CYD::detectFamily() {
    char combined[48];
    snprintf(combined, sizeof(combined), "%s %s", _partNumber, _component);
    for (size_t i = 0; combined[i]; ++i) {
        if (combined[i] >= 'a' && combined[i] <= 'z') combined[i] -= 32;
    }
    if (strstr(combined, "MP9") || strstr(combined, "377906021") || strstr(combined, "377 906 021") || strstr(combined, "030906027")) {
        strncpy(_ecuFamily, "BOSCH MP9.0", sizeof(_ecuFamily) - 1);
    } else if (strstr(combined, "1AVP") || strstr(combined, "1AVB") || strstr(combined, "MARELLI")) {
        strncpy(_ecuFamily, "MARELLI 1AVP", sizeof(_ecuFamily) - 1);
    } else if (strstr(combined, "ME7")) {
        strncpy(_ecuFamily, "BOSCH ME7", sizeof(_ecuFamily) - 1);
    } else {
        strncpy(_ecuFamily, "VAG KW1281", sizeof(_ecuFamily) - 1);
    }
}

void KW1281CYD::populateHeader(TelemetrySnapshot& snap) const {
    snap.connected = _connected;
    snap.baudrate = _baudrate;
    strncpy(snap.partNumber, _partNumber[0] ? _partNumber : "---", sizeof(snap.partNumber) - 1);
    strncpy(snap.component, _component[0] ? _component : "---", sizeof(snap.component) - 1);
    strncpy(snap.ecuFamily, _ecuFamily, sizeof(snap.ecuFamily) - 1);
}

static const char* lookupVagTable37(uint8_t c) {
    switch (c) {
        case 0x01: return "ADP. RUN";
        case 0x02: return "ADP. OK";
        case 0x03: return "ADP. ERROR";
        case 0x04:
        case 0x05: return "LEERLAUF (Lenta)";
        case 0x06: return "TEILLAST (Parcial)";
        case 0x07: return "VOLLLAST (Plena)";
        case 0x08: return "SCHUB (Cut-Off)";
        case 0x09: return "ANREICH. (Rica)";
        case 0x1B:
        case 0x59: return "I.O. (ADP. OK)";
        case 0x58: return "Interr. ON";
        case 0x5A: return "ERROR / Sem TBA";
        default:   return nullptr;
    }
}

DecodedField KW1281CYD::decodeField(uint8_t formula, uint8_t b, uint8_t c) {
    DecodedField out;
    out.value = 0.0f;
    out.unit[0] = '\0';
    out.text[0] = '\0';
    out.isText = false;

    switch (formula) {
        case 1: // RPM: 0.2 * A * B
            out.value = 0.2f * b * c;
            strcpy(out.unit, "RPM");
            snprintf(out.text, sizeof(out.text), "%d RPM", (int)roundf(out.value));
            break;

        case 2: // Carga / %: 0.002 * A * B
            out.value = (c != 0) ? (0.002f * b * c) : (b * 100.0f / 255.0f);
            strcpy(out.unit, "%");
            snprintf(out.text, sizeof(out.text), "%.1f %%", out.value);
            break;

        case 3: // Ângulo Borboleta TPS (°): 0.002 * A * B
            out.value = (c != 0) ? (0.002f * b * c) : (b * 0.75f);
            strcpy(out.unit, "deg");
            snprintf(out.text, sizeof(out.text), "%.1f deg", out.value);
            break;

        case 4: // Avanço Ignição (° APMS)
            out.value = (c != 0) ? ((127.0f - c) * 0.01f * b) : ((b - 78.0f) * 0.5f);
            strcpy(out.unit, "APMS");
            snprintf(out.text, sizeof(out.text), "%.1f APMS", out.value);
            break;

        case 5: // Temperatura (°C): A * (B - 100) * 0.1
            out.value = (c != 0) ? (b * ((int)c - 100) * 0.1f) : ((float)b - 50.0f);
            strcpy(out.unit, "C");
            snprintf(out.text, sizeof(out.text), "%.1f C", out.value);
            break;

        case 6: // Tensão (V): 0.001 * A * B
            out.value = (c != 0) ? (0.001f * b * c) : (b * 0.00488f);
            strcpy(out.unit, "V");
            snprintf(out.text, sizeof(out.text), "%.2f V", out.value);
            break;

        case 7: // Velocidade (km/h): 0.01 * A * B
            out.value = 0.01f * b * c;
            strcpy(out.unit, "km/h");
            snprintf(out.text, sizeof(out.text), "%d km/h", (int)roundf(out.value));
            break;

        case 8: // Tensão / Grandeza Geral: 0.01 * A * B
            out.value = (c != 0) ? (0.01f * b * c) : (b * 0.02f);
            strcpy(out.unit, "V");
            snprintf(out.text, sizeof(out.text), "%.2f V", out.value);
            break;

        case 12: // Pressão Coletor MAP (mbar)
            out.value = (c == 0) ? (b * 2.0f) : ((b * c) / 100.0f);
            strcpy(out.unit, "mbar");
            snprintf(out.text, sizeof(out.text), "%d mbar", (int)roundf(out.value));
            break;

        case 14: // Pressão (bar): 0.005 * A * B
            out.value = 0.005f * b * c;
            strcpy(out.unit, "bar");
            snprintf(out.text, sizeof(out.text), "%.2f bar", out.value);
            break;

        case 15: // Tempo de Injeção / Carga tL (ms): 0.01 * A * B
            out.value = (c != 0) ? (0.01f * b * c) : (b * 0.032f);
            strcpy(out.unit, "ms");
            snprintf(out.text, sizeof(out.text), "%.2f ms", out.value);
            break;

        case 16: { // Bits binários mascarados (Condições de Ajuste Grupo 001 Campo 4)
            out.isText = true;
            out.value = (float)c;
            for (int bit = 7; bit >= 0; --bit) {
                out.text[7 - bit] = ((c >> bit) & 1) ? '1' : '0';
            }
            out.text[8] = '\0';
            strcpy(out.unit, "bits");
            break;
        }

        case 18: // Pressão Absoluta MAP (mbar): 0.04 * A * B
            out.value = (c != 0) ? (0.04f * b * c) : (b * 4.0f);
            strcpy(out.unit, "mbar");
            snprintf(out.text, sizeof(out.text), "%d mbar", (int)roundf(out.value));
            break;

        case 37: { // Texto de Status VAG (Grupo 098 TBA / Marcha Lenta)
            out.isText = true;
            out.value = (float)c;
            const char* lbl = lookupVagTable37(c);
            if (lbl) {
                strncpy(out.text, lbl, sizeof(out.text) - 1);
            } else {
                snprintf(out.text, sizeof(out.text), "COD 0x%02X", c);
            }
            break;
        }

        default:
            out.value = (float)c;
            snprintf(out.text, sizeof(out.text), "%u/%u", b, c);
            break;
    }

    return out;
}

bool KW1281CYD::readMeasuringGroup(uint8_t group, DecodedField outFields[4], uint8_t& outCount) {
    outCount = 0;
    if (!_connected) return false;

    uint8_t req[1] = { group };
    if (!sendBlock(CMD_MEASURING_BLOCK, req, 1)) {
        _connected = false;
        return false;
    }

    uint8_t title = 0, len = 0;
    uint8_t data[24];
    if (!readBlock(title, data, len, sizeof(data))) {
        _connected = false;
        return false;
    }

    if (title == CMD_NAK || title == CMD_ACK) {
        return false;
    }

    for (uint8_t idx = 0; idx + 2 < len && outCount < 4; idx += 3) {
        outFields[outCount++] = decodeField(data[idx], data[idx + 1], data[idx + 2]);
    }
    return (outCount > 0);
}

bool KW1281CYD::runBasicSetting(uint8_t group, DecodedField outFields[4], uint8_t& outCount) {
    outCount = 0;
    if (!_connected) return false;

    uint8_t req[1] = { group };
    if (!sendBlock(CMD_BASIC_SETTING, req, 1)) {
        _connected = false;
        return false;
    }

    uint8_t title = 0, len = 0;
    uint8_t data[24];
    if (!readBlock(title, data, len, sizeof(data))) {
        _connected = false;
        return false;
    }

    if (title == CMD_NAK || title == CMD_ACK) {
        return false;
    }

    for (uint8_t idx = 0; idx + 2 < len && outCount < 4; idx += 3) {
        outFields[outCount++] = decodeField(data[idx], data[idx + 1], data[idx + 2]);
    }
    return (outCount > 0);
}

bool KW1281CYD::readDTCs(DTCEntry outDtcs[MAX_DTCS], uint8_t& outCount) {
    outCount = 0;
    if (!_connected) return false;

    if (!sendBlock(CMD_READ_DTC, nullptr, 0)) {
        _connected = false;
        return false;
    }

    for (uint8_t blk = 0; blk < 12; ++blk) {
        uint8_t title = 0, len = 0;
        uint8_t data[36];
        if (!readBlock(title, data, len, sizeof(data))) {
            _connected = false;
            return false;
        }

        if (title == CMD_ACK) {
            break;
        }

        for (uint8_t i = 0; i + 1 < len; i += 3) {
            uint16_t code = ((uint16_t)data[i] << 8) | data[i + 1];
            uint8_t status = (i + 2 < len) ? data[i + 2] : 0;
            if (code == 0xFFFF || code == 0x0000) {
                continue;
            }
            if (outCount < MAX_DTCS) {
                outDtcs[outCount].code = code;
                outDtcs[outCount].status = status;
                outCount++;
            }
        }

        if (!sendAck()) {
            _connected = false;
            return false;
        }
    }
    return true;
}

bool KW1281CYD::clearDTCs() {
    if (!_connected) return false;
    if (!sendBlock(CMD_CLEAR_DTC, nullptr, 0)) {
        _connected = false;
        return false;
    }
    uint8_t title = 0, len = 0;
    uint8_t dummy[12];
    if (!readBlock(title, dummy, len, sizeof(dummy))) {
        _connected = false;
        return false;
    }
    return (title == CMD_ACK);
}
