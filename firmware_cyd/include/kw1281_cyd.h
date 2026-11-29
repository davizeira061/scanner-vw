#pragma once
#include <Arduino.h>

// ============================================================================
// Pinos do Conector Traseiro CN1 da CYD (ESP32-2432S028R) -> L9637D K-Line
// CN1: [Pino 1: GND] [Pino 2: IO22 (RX)] [Pino 3: IO27 (TX)] [Pino 4: 3V3]
// ============================================================================
#define KLINE_RX_PIN 22
#define KLINE_TX_PIN 27

// Limite máximo de DTCs armazenados em RAM para exibição na tela
#define MAX_DTCS 12

struct DTCEntry {
    uint16_t code;
    uint8_t status;
};

struct DecodedField {
    float value;
    char unit[10];
    char text[28];
    bool isText;
};

struct TelemetrySnapshot {
    bool connected;
    bool demoMode;
    uint32_t baudrate;
    char partNumber[20];
    char component[24];
    char ecuFamily[16];

    // Grupo 001 (Ciclo rápido ~5 Hz)
    float rpm;
    float coolantTempC;      // G62 (°C)
    float lambdaVolts;       // G39 (V)
    char adjustBits[10];     // Ex: "00000000" ou "10000001"
    bool dtcFlagBit7;        // Bit 7 aceso no Grupo 001 Campo 4

    // Grupo 002 (Intercalado)
    float injTimeMs;         // Tempo efetivo de injeção (ms)
    float batteryVolts;      // Terminal 30 (V)
    float intakeAirTempC;    // G42 (°C)

    // Grupo 003 (Intercalado)
    float engineLoadMs;      // Carga tL (ms) ou MAP (mbar)
    char loadUnit[8];
    float throttleAngleDeg;  // Ângulo borboleta G69 (°)

    // Grupo 098 (Tela TBA / Engenharia)
    float tpsVolts;          // G69 (V)
    float idleActuatorVolts; // G88 (V)
    char idleStateText[24];  // LEERLAUF / TEILLAST
    char tbaStatusText[28];  // ADP. OK / ERROR TBA

    // Diagnóstico Inteligente Gol G2 (Bosch MP 9.0)
    bool g62LimpHomeSuspected; // Detecta cópia G62 == G42 ou falha G62

    // Memória de Avarias (DTCs)
    uint8_t dtcCount;
    DTCEntry dtcs[MAX_DTCS];

    // Estatísticas
    uint32_t updateCount;
    uint32_t lastUpdateMs;
    char statusMessage[40];
};

class KW1281CYD {
public:
    KW1281CYD(HardwareSerial& serialPort, uint8_t rxPin = KLINE_RX_PIN, uint8_t txPin = KLINE_TX_PIN);

    bool connect(uint8_t address = 0x01);
    void disconnect();
    bool isConnected() const { return _connected; }

    bool readMeasuringGroup(uint8_t group, DecodedField outFields[4], uint8_t& outCount);
    bool runBasicSetting(uint8_t group, DecodedField outFields[4], uint8_t& outCount);
    bool readDTCs(DTCEntry outDtcs[MAX_DTCS], uint8_t& outCount);
    bool clearDTCs();
    bool keepAlive();

    void populateHeader(TelemetrySnapshot& snap) const;
    static const char* lookupDTCDescription(uint16_t code);
    static DecodedField decodeField(uint8_t formula, uint8_t b, uint8_t c);

private:
    HardwareSerial& _ser;
    uint8_t _rxPin;
    uint8_t _txPin;
    uint32_t _baudrate;
    uint8_t _blockCounter;
    bool _connected;
    int16_t _optionalAddrComp;

    char _partNumber[20];
    char _component[24];
    char _ecuFamily[16];

    void send5BaudSlowInit(uint8_t address);
    bool writeByteWithEcho(uint8_t b);
    int readByteTimeout(uint32_t timeoutMs);

    bool readBlock(uint8_t& outTitle, uint8_t* outData, uint8_t& outLen, uint8_t maxLen);
    bool sendBlock(uint8_t title, const uint8_t* data = nullptr, uint8_t dataLen = 0);
    bool sendAck();
    void readInitialIdentification();
    void detectFamily();
};
