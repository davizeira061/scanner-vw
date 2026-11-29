#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <math.h>
#include "kw1281_cyd.h"

// ============================================================================
// Pinagem Hardware Fixa da Placa CYD 2.8" (ESP32-2432S028R)
// ============================================================================
#define XPT2046_IRQ  36
#define XPT2046_MOSI 32
#define XPT2046_MISO 39
#define XPT2046_CLK  25
#define XPT2046_CS   33

#define CYD_LED_R     4   // Ativo em LOW
#define CYD_LED_G    16   // Ativo em LOW
#define CYD_LED_B    17   // Ativo em LOW
#define CYD_LDR_PIN  34   // Sensor de luz frontal (auto-brilho dia/noite)
#define CYD_BL_PIN   21   // Backlight TFT (PWM)

// Paleta Motorsport Dark (RGB565)
#define COL_BG        0x0861  // #080C10 (Preto azulado profundo)
#define COL_CARD      0x10E3  // #101C1C
#define COL_BORDER    0x2965  // #292C29
#define COL_ACCENT    0x05FF  // Ciano Racing
#define COL_GREEN     0x17E8  // Verde VW G2 / Nominal
#define COL_AMBER     0xFD20  // Amarelo / Alerta
#define COL_RED       0xF986  // Vermelho / Crítico
#define COL_TEXT      0xFFFF  // Branco puro
#define COL_DIM       0x8C71  // Cinza rótulos

enum ActivePage : uint8_t {
    PAGE_COCKPIT = 0,
    PAGE_DTCS    = 1,
    PAGE_TBA098  = 2
};

enum WorkerCommand : uint8_t {
    CMD_NONE       = 0,
    CMD_SCAN_DTCS  = 1,
    CMD_CLEAR_DTCS = 2,
    CMD_RUN_TBA098 = 3,
    CMD_TOGGLE_DEMO = 4
};

// Instâncias Globais de Hardware
static TFT_eSPI tft = TFT_eSPI();
static SPIClass touchSpi = SPIClass(VSPI);
static XPT2046_Touchscreen touch(XPT2046_CS, XPT2046_IRQ);
static KW1281CYD ecu(Serial2, KLINE_RX_PIN, KLINE_TX_PIN);

// Sincronização Dual-Core (Core 0 = K-Line KW1281 | Core 1 = UI 60 FPS + Touch)
static SemaphoreHandle_t gSnapMutex = nullptr;
static TelemetrySnapshot gSnap;
static volatile ActivePage gCurrentPage = PAGE_COCKPIT;
static volatile WorkerCommand gPendingCmd = CMD_NONE;
static volatile uint32_t gLastUserTouchMs = 0;
static bool gNeedsFullRedraw = true;
static bool gScreenSleeping = false;

// Controle de PWM Backlight (compatível com Arduino ESP32 Core 2.x e 3.x)
static constexpr uint8_t BL_PWM_CH = 0;

static void setBacklightPwm(uint8_t duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
    ledcWrite(CYD_BL_PIN, duty);
#else
    ledcWrite(BL_PWM_CH, duty);
#endif
}

static void initBacklightPwm() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
    ledcAttach(CYD_BL_PIN, 5000, 8);
#else
    ledcSetup(BL_PWM_CH, 5000, 8);
    ledcAttachPin(CYD_BL_PIN, BL_PWM_CH);
#endif
    setBacklightPwm(255);
}

static void setRgbLed(bool r, bool g, bool b) {
    digitalWrite(CYD_LED_R, r ? LOW : HIGH);
    digitalWrite(CYD_LED_G, g ? LOW : HIGH);
    digitalWrite(CYD_LED_B, b ? LOW : HIGH);
}

static void updateAutoBrightness() {
    if (gScreenSleeping) {
        setBacklightPwm(0);
        return;
    }
    int rawLdr = analogRead(CYD_LDR_PIN); // 0 = muita luz, >800 = cabine escura à noite
    uint8_t pwm = (rawLdr > 600) ? 85 : ((rawLdr > 250) ? 165 : 255);
    setBacklightPwm(pwm);
}

// ============================================================================
// Tarefa Dedicada de Comunicação K-Line KW1281 no Core 0
// ============================================================================
static void updateDemoTelemetry(TelemetrySnapshot& s) {
    float t = millis() * 0.001f;
    s.connected = true;
    s.demoMode = true;
    s.baudrate = 9600;
    strncpy(s.partNumber, "377906021FH", sizeof(s.partNumber) - 1);
    strncpy(s.component, "BOSCH MP9.0 DEMO", sizeof(s.component) - 1);
    strncpy(s.ecuFamily, "BOSCH MP9.0", sizeof(s.ecuFamily) - 1);

    s.rpm = 890.0f + 45.0f * sinf(t * 2.1f);
    s.coolantTempC = 88.5f + 1.2f * sinf(t * 0.2f);
    s.lambdaVolts = 0.48f + 0.34f * sinf(t * 3.8f);
    strcpy(s.adjustBits, "00000000");
    s.dtcFlagBit7 = false;
    s.injTimeMs = 3.92f + 0.12f * sinf(t * 1.7f);
    s.batteryVolts = 13.85f + 0.08f * cosf(t * 0.9f);
    s.intakeAirTempC = 31.2f;
    s.engineLoadMs = 1.84f + 0.06f * sinf(t * 1.5f);
    strcpy(s.loadUnit, "ms");
    s.throttleAngleDeg = 4.8f;
    s.tpsVolts = 4.08f;
    s.idleActuatorVolts = 3.42f;
    strcpy(s.idleStateText, "LEERLAUF (Lenta)");
    strcpy(s.tbaStatusText, "I.O. (ADP. OK)");
    s.g62LimpHomeSuspected = false;
    s.updateCount++;
    s.lastUpdateMs = millis();
    strcpy(s.statusMessage, "SIMULADOR MP9.0 ATIVO");
}

static void ecuWorkerTask(void* param) {
    uint8_t cycleStep = 0;
    uint32_t disconnectedSinceMs = millis();

    for (;;) {
        WorkerCommand cmd = gPendingCmd;
        if (cmd != CMD_NONE) {
            gPendingCmd = CMD_NONE;
            if (cmd == CMD_TOGGLE_DEMO) {
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                bool nextDemo = !gSnap.demoMode;
                if (!nextDemo && ecu.isConnected()) {
                    ecu.disconnect();
                }
                memset(&gSnap, 0, sizeof(gSnap));
                gSnap.demoMode = nextDemo;
                strcpy(gSnap.loadUnit, "ms");
                strcpy(gSnap.statusMessage, nextDemo ? "MODO DEMO ATIVADO" : "CONECTANDO K-LINE...");
                xSemaphoreGive(gSnapMutex);
                disconnectedSinceMs = millis();
            }
        }

        bool isDemo = false;
        xSemaphoreTake(gSnapMutex, portMAX_DELAY);
        isDemo = gSnap.demoMode;
        xSemaphoreGive(gSnapMutex);

        if (isDemo) {
            xSemaphoreTake(gSnapMutex, portMAX_DELAY);
            if (cmd == CMD_CLEAR_DTCS) {
                gSnap.dtcCount = 0;
                strcpy(gSnap.statusMessage, "MEMORIA DTC LIMPA (DEMO)");
            } else if (cmd == CMD_SCAN_DTCS && gSnap.dtcCount == 0) {
                gSnap.dtcCount = 1;
                gSnap.dtcs[0] = { 522, 0x1D };
                strcpy(gSnap.statusMessage, "1 DTC SIMULADO (00522)");
            } else {
                updateDemoTelemetry(gSnap);
            }
            xSemaphoreGive(gSnapMutex);
            vTaskDelay(pdMS_TO_TICKS(160));
            continue;
        }

        // 1. Se desconectado, tenta handshake 5-baud com a ECU (0x01)
        if (!ecu.isConnected()) {
            uint32_t idleElapsed = millis() - disconnectedSinceMs;
            uint32_t sinceTouch = millis() - gLastUserTouchMs;

            // Economia automática de bateria na Linha 30 (após 30s sem ECU e sem toque)
            if (idleElapsed > 30000 && sinceTouch > 30000) {
                gScreenSleeping = true;
                vTaskDelay(pdMS_TO_TICKS(5000));
            } else {
                gScreenSleeping = false;
            }

            xSemaphoreTake(gSnapMutex, portMAX_DELAY);
            gSnap.connected = false;
            strcpy(gSnap.statusMessage, "5-BAUD INIT -> ECU 0x01...");
            xSemaphoreGive(gSnapMutex);

            if (ecu.connect(0x01)) {
                gScreenSleeping = false;
                DTCEntry bootDtcs[MAX_DTCS];
                uint8_t bootDtcCount = 0;
                ecu.readDTCs(bootDtcs, bootDtcCount);

                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                ecu.populateHeader(gSnap);
                gSnap.dtcCount = bootDtcCount;
                if (bootDtcCount > 0) {
                    memcpy(gSnap.dtcs, bootDtcs, sizeof(DTCEntry) * bootDtcCount);
                }
                snprintf(gSnap.statusMessage, sizeof(gSnap.statusMessage), "ONLINE %lu BPS", (unsigned long)gSnap.baudrate);
                xSemaphoreGive(gSnapMutex);
                cycleStep = 0;
            } else {
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                gSnap.connected = false;
                strcpy(gSnap.statusMessage, "AGUARDANDO IGNICAO / K-LINE");
                xSemaphoreGive(gSnapMutex);
                vTaskDelay(pdMS_TO_TICKS(1200));
            }
            continue;
        }

        disconnectedSinceMs = millis();
        gScreenSleeping = false;

        // 2. Comandos manuais disparados pelo Touch (Ler DTC, Limpar DTC, Calibrar TBA 098)
        if (cmd == CMD_SCAN_DTCS) {
            DTCEntry list[MAX_DTCS];
            uint8_t cnt = 0;
            if (ecu.readDTCs(list, cnt)) {
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                gSnap.dtcCount = cnt;
                memcpy(gSnap.dtcs, list, sizeof(DTCEntry) * cnt);
                snprintf(gSnap.statusMessage, sizeof(gSnap.statusMessage), "LEITURA CONCLUIDA: %u FALHA(S)", cnt);
                xSemaphoreGive(gSnapMutex);
            }
            continue;
        }

        if (cmd == CMD_CLEAR_DTCS) {
            bool ok = ecu.clearDTCs();
            DTCEntry list[MAX_DTCS];
            uint8_t cnt = 0;
            if (ok) {
                ecu.readDTCs(list, cnt);
            }
            xSemaphoreTake(gSnapMutex, portMAX_DELAY);
            if (ok) {
                gSnap.dtcCount = cnt;
                memcpy(gSnap.dtcs, list, sizeof(DTCEntry) * cnt);
                strcpy(gSnap.statusMessage, cnt == 0 ? "FALHAS APAGADAS COM SUCESSO!" : "AVISO: FALHA ATIVA PERSISTIU!");
            } else {
                strcpy(gSnap.statusMessage, "ERRO AO LIMPAR MEMORIA DTC");
            }
            xSemaphoreGive(gSnapMutex);
            continue;
        }

        if (cmd == CMD_RUN_TBA098) {
            float curRpm = 0;
            xSemaphoreTake(gSnapMutex, portMAX_DELAY);
            curRpm = gSnap.rpm;
            xSemaphoreGive(gSnapMutex);

            if (curRpm > 50.0f) {
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                strcpy(gSnap.statusMessage, "DESLIGUE O MOTOR P/ CALIBRAR!");
                xSemaphoreGive(gSnapMutex);
            } else {
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                strcpy(gSnap.statusMessage, "ALINHANDO TBI GRUPO 098 (15s)...");
                xSemaphoreGive(gSnapMutex);

                for (uint8_t step = 0; step < 25; ++step) {
                    DecodedField f[4];
                    uint8_t fc = 0;
                    if (!ecu.runBasicSetting(98, f, fc)) break;
                    if (fc >= 4) {
                        xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                        gSnap.tpsVolts = f[0].value;
                        gSnap.idleActuatorVolts = f[1].value;
                        strncpy(gSnap.idleStateText, f[2].text, sizeof(gSnap.idleStateText) - 1);
                        strncpy(gSnap.tbaStatusText, f[3].text, sizeof(gSnap.tbaStatusText) - 1);
                        xSemaphoreGive(gSnapMutex);
                    }
                    vTaskDelay(pdMS_TO_TICKS(550));
                }
                xSemaphoreTake(gSnapMutex, portMAX_DELAY);
                strcpy(gSnap.statusMessage, "CICLO TBA 098 FINALIZADO!");
                xSemaphoreGive(gSnapMutex);
            }
            continue;
        }

        // 3. Escalonador Inteligente de Telemetria ao Vivo:
        //    Na aba TBA 098, prioriza Grupo 098 + Grupo 001.
        //    No Cockpit, lê Grupo 001 4x seguidas (~5 Hz) e intercala Grupos 002 e 003!
        ActivePage page = gCurrentPage;
        uint8_t targetGroup = 1;
        if (page == PAGE_TBA098) {
            targetGroup = (cycleStep % 2 == 0) ? 98 : 1;
        } else {
            const uint8_t pattern[6] = { 1, 1, 2, 1, 1, 3 };
            targetGroup = pattern[cycleStep % 6];
        }
        cycleStep++;

        DecodedField fields[4];
        uint8_t count = 0;
        if (ecu.readMeasuringGroup(targetGroup, fields, count) && count >= 3) {
            xSemaphoreTake(gSnapMutex, portMAX_DELAY);
            gSnap.connected = true;
            gSnap.updateCount++;
            gSnap.lastUpdateMs = millis();

            if (targetGroup == 1) {
                gSnap.rpm = fields[0].value;
                gSnap.coolantTempC = fields[1].value;
                gSnap.lambdaVolts = fields[2].value;
                if (count >= 4) {
                    strncpy(gSnap.adjustBits, fields[3].text, sizeof(gSnap.adjustBits) - 1);
                    gSnap.dtcFlagBit7 = (fields[3].text[0] == '1');
                }
            } else if (targetGroup == 2) {
                gSnap.rpm = fields[0].value;
                gSnap.injTimeMs = fields[1].value;
                gSnap.batteryVolts = fields[2].value;
                if (count >= 4) {
                    gSnap.intakeAirTempC = fields[3].value;
                }
            } else if (targetGroup == 3) {
                gSnap.rpm = fields[0].value;
                gSnap.engineLoadMs = fields[1].value;
                strncpy(gSnap.loadUnit, fields[1].unit, sizeof(gSnap.loadUnit) - 1);
                gSnap.throttleAngleDeg = fields[2].value;
            } else if (targetGroup == 98 && count >= 4) {
                gSnap.tpsVolts = fields[0].value;
                gSnap.idleActuatorVolts = fields[1].value;
                strncpy(gSnap.idleStateText, fields[2].text, sizeof(gSnap.idleStateText) - 1);
                strncpy(gSnap.tbaStatusText, fields[3].text, sizeof(gSnap.tbaStatusText) - 1);
            }

            // Detector Inteligente do Modo de Emergência G62 na Bosch MP 9.0:
            // Se Bit 7 estiver ativo OU (motor parado c/ G62 exatamente igual ao G42), alerta!
            bool sameTempLimp = (gSnap.intakeAirTempC > 5.0f) &&
                                (fabsf(gSnap.coolantTempC - gSnap.intakeAirTempC) < 0.15f) &&
                                (gSnap.dtcFlagBit7);
            gSnap.g62LimpHomeSuspected = sameTempLimp;
            xSemaphoreGive(gSnapMutex);
        }
    }
}

// ============================================================================
// Renderização Gráfica Sem Flicker (320x240 Landscape)
// ============================================================================
static void drawCardFrame(int x, int y, int w, int h, const char* title) {
    tft.fillRoundRect(x, y, w, h, 5, COL_CARD);
    tft.drawRoundRect(x, y, w, h, 5, COL_BORDER);
    tft.setTextColor(COL_DIM, COL_CARD);
    tft.setTextDatum(TL_DATUM);
    tft.drawString(title, x + 6, y + 4, 1);
}

static void drawBottomNav(ActivePage active, uint8_t dtcCount) {
    const int y = 212;
    const int h = 28;
    tft.fillRect(0, y, 320, h, 0x0000);

    const char* labels[3] = { "1 COCKPIT", "2 FALHAS", "3 TBI G098" };
    for (int i = 0; i < 3; ++i) {
        int bx = i * 107;
        int bw = (i == 2) ? 106 : 105;
        uint16_t bg = (active == i) ? COL_ACCENT : COL_CARD;
        uint16_t fg = (active == i) ? 0x0000 : COL_TEXT;
        if (i == 1 && dtcCount > 0 && active != 1) {
            bg = COL_RED;
            fg = COL_TEXT;
        }
        tft.fillRoundRect(bx + 1, y + 2, bw - 2, h - 4, 4, bg);
        tft.setTextColor(fg, bg);
        tft.setTextDatum(MC_DATUM);
        char tabBuf[20];
        if (i == 1 && dtcCount > 0) {
            snprintf(tabBuf, sizeof(tabBuf), "FALHAS (%u)", dtcCount);
        } else {
            strncpy(tabBuf, labels[i], sizeof(tabBuf) - 1);
        }
        tft.drawString(tabBuf, bx + bw / 2, y + h / 2, 2);
    }
}

static void drawStaticLayout(ActivePage page, const TelemetrySnapshot& s) {
    tft.fillScreen(COL_BG);

    // Barra de Status Superior + Shift-Light Bar
    tft.fillRect(0, 0, 320, 18, 0x0000);
    tft.drawFastHLine(0, 31, 320, COL_BORDER);

    if (page == PAGE_COCKPIT) {
        // Grade 3x2 de Mostradores Motorsport (320x240)
        drawCardFrame(  4,  35, 102, 84, "ROTACAO RPM");
        drawCardFrame(109,  35, 102, 84, "AGUA G62 (C)");
        drawCardFrame(214,  35, 102, 84, "BATERIA (V)");

        drawCardFrame(  4, 123, 102, 84, "SONDA LAMBDA");
        drawCardFrame(109, 123, 102, 84, "INJECAO (ms)");
        drawCardFrame(214, 123, 102, 84, "TPS / CARGA");
    } else if (page == PAGE_DTCS) {
        drawCardFrame(4, 35, 312, 134, "MEMORIA DE AVARIAS DA CENTRAL (02)");
        // Botões de ação
        tft.fillRoundRect(  6, 174, 100, 32, 5, COL_ACCENT);
        tft.setTextColor(0x0000, COL_ACCENT);
        tft.setTextDatum(MC_DATUM);
        tft.drawString("LER DTCS", 56, 190, 2);

        tft.fillRoundRect(110, 174, 108, 32, 5, COL_RED);
        tft.setTextColor(COL_TEXT, COL_RED);
        tft.drawString("LIMPAR (05)", 164, 190, 2);

        tft.fillRoundRect(222, 174, 92, 32, 5, COL_CARD);
        tft.drawRoundRect(222, 174, 92, 32, 5, COL_AMBER);
        tft.setTextColor(COL_AMBER, COL_CARD);
        tft.drawString(s.demoMode ? "SAIR DEMO" : "MODO DEMO", 268, 190, 2);
    } else if (page == PAGE_TBA098) {
        drawCardFrame(  4,  35, 154, 66, "TPS G69 (VOLTS)");
        drawCardFrame(162,  35, 154, 66, "ATUADOR G88 (VOLTS)");
        drawCardFrame(  4, 105, 312, 64, "STATUS ALINHAMENTO TBA (GRUPO 098)");

        tft.fillRoundRect(  6, 174, 308, 32, 5, COL_GREEN);
        tft.setTextColor(0x0000, COL_GREEN);
        tft.setTextDatum(MC_DATUM);
        tft.drawString("CALIBRAR BORBOLETA (MOTOR PARADO)", 160, 190, 2);
    }

    drawBottomNav(page, s.dtcCount);
}

static void renderTopBarAndShiftLight(const TelemetrySnapshot& s, bool blinkPhase) {
    // Linha de identificação (y = 0..17)
    uint16_t badgeCol = s.connected ? (s.demoMode ? COL_AMBER : COL_GREEN) : COL_RED;
    tft.fillCircle(9, 9, 4, badgeCol);

    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(COL_TEXT, 0x0000);
    char hdr[44];
    if (s.connected) {
        snprintf(hdr, sizeof(hdr), "%-12s | %-14s   ", s.partNumber, s.ecuFamily);
    } else {
        snprintf(hdr, sizeof(hdr), "%-30s", s.statusMessage);
    }
    tft.drawString(hdr, 18, 2, 2);

    // Alerta rápido de DTC / Limp-Home no canto superior direito
    tft.setTextDatum(TR_DATUM);
    if (s.g62LimpHomeSuspected) {
        tft.setTextColor(blinkPhase ? COL_TEXT : COL_RED, blinkPhase ? COL_RED : 0x0000);
        tft.drawString(" ALERTA G62! ", 318, 2, 2);
    } else if (s.dtcFlagBit7 || s.dtcCount > 0) {
        tft.setTextColor(COL_AMBER, 0x0000);
        tft.drawString(" DTC ATIVO ", 318, 2, 2);
    } else {
        tft.setTextColor(COL_GREEN, 0x0000);
        tft.drawString(" ECU OK    ", 318, 2, 2);
    }

    // Barra Shift-Light proporcional (0 a 6200 RPM, y = 19..29)
    int barW = (int)(constrain(s.rpm / 6200.0f, 0.0f, 1.0f) * 312.0f);
    uint16_t rpmCol = (s.rpm >= 5500.0f) ? COL_RED : ((s.rpm >= 4200.0f) ? COL_AMBER : COL_GREEN);
    if (barW > 0) {
        tft.fillRect(4, 19, barW, 10, rpmCol);
    }
    if (barW < 312) {
        tft.fillRect(4 + barW, 19, 312 - barW, 10, 0x1082);
    }
}

static void renderCockpitValues(const TelemetrySnapshot& s, bool blinkPhase) {
    char buf[24];
    tft.setTextDatum(MC_DATUM);
    tft.setTextPadding(92);

    // 1. RPM
    snprintf(buf, sizeof(buf), "%d", (int)roundf(s.rpm));
    uint16_t rpmFg = (s.rpm >= 5500.0f) ? COL_RED : COL_TEXT;
    tft.setTextColor(rpmFg, COL_CARD);
    tft.drawString(s.connected ? buf : "---", 55, 74, 4);
    tft.setTextPadding(88);
    tft.setTextColor(COL_DIM, COL_CARD);
    snprintf(buf, sizeof(buf), "Ar: %.0f C", s.intakeAirTempC);
    tft.drawString(s.connected ? buf : "KW1281", 55, 106, 2);

    // 2. Temperatura da Água G62 (°C) — com alerta crítico > 102 °C ou G62 Limp-Home
    bool hotAlert = s.connected && (s.coolantTempC >= 102.0f);
    uint16_t tempFg = hotAlert ? (blinkPhase ? COL_RED : COL_TEXT)
                               : (s.g62LimpHomeSuspected ? COL_AMBER
                               : (s.coolantTempC < 75.0f ? COL_ACCENT : COL_GREEN));
    tft.setTextPadding(92);
    tft.setTextColor(tempFg, COL_CARD);
    snprintf(buf, sizeof(buf), "%.1f", s.coolantTempC);
    tft.drawString(s.connected ? buf : "---", 160, 74, 4);
    tft.setTextPadding(90);
    tft.setTextColor(s.g62LimpHomeSuspected ? COL_RED : COL_DIM, COL_CARD);
    tft.drawString(s.g62LimpHomeSuspected ? "EMERGENCIA!" : (hotAlert ? "SUPERAQUEC.!" : "Nominal 80-100"), 160, 106, 1);

    // 3. Tensão Bateria (V)
    bool lowBat = s.connected && (s.rpm > 500.0f && s.batteryVolts > 1.0f && s.batteryVolts < 12.6f);
    uint16_t batFg = lowBat ? COL_RED : (s.batteryVolts >= 13.2f ? COL_GREEN : COL_AMBER);
    tft.setTextPadding(92);
    tft.setTextColor(batFg, COL_CARD);
    snprintf(buf, sizeof(buf), "%.2f", s.batteryVolts);
    tft.drawString(s.connected ? buf : "---", 265, 74, 4);
    tft.setTextPadding(88);
    tft.setTextColor(COL_DIM, COL_CARD);
    tft.drawString(lowBat ? "ALT. BAIXO!" : "Linha 30", 265, 106, 2);

    // 4. Sonda Lambda G39 (V) + Barra Rica/Pobre
    uint16_t lamFg = (s.lambdaVolts < 0.30f) ? COL_AMBER : ((s.lambdaVolts > 0.65f) ? COL_GREEN : COL_ACCENT);
    tft.setTextPadding(92);
    tft.setTextColor(lamFg, COL_CARD);
    snprintf(buf, sizeof(buf), "%.2f", s.lambdaVolts);
    tft.drawString(s.connected ? buf : "---", 55, 160, 4);
    int lamW = (int)(constrain(s.lambdaVolts / 1.0f, 0.0f, 1.0f) * 86.0f);
    tft.fillRect(12, 192, lamW, 7, lamFg);
    tft.fillRect(12 + lamW, 192, 86 - lamW, 7, 0x0841);

    // 5. Tempo de Injeção (ms)
    tft.setTextPadding(92);
    tft.setTextColor(COL_ACCENT, COL_CARD);
    snprintf(buf, sizeof(buf), "%.2f", s.injTimeMs);
    tft.drawString(s.connected ? buf : "---", 160, 160, 4);
    tft.setTextPadding(88);
    tft.setTextColor(COL_DIM, COL_CARD);
    snprintf(buf, sizeof(buf), "Bits:%s", s.adjustBits[0] ? s.adjustBits : "--------");
    tft.drawString(buf, 160, 194, 1);

    // 6. Ângulo Borboleta TPS (°) + Carga Coletor tL
    tft.setTextPadding(92);
    tft.setTextColor(COL_TEXT, COL_CARD);
    snprintf(buf, sizeof(buf), "%.1f", s.throttleAngleDeg);
    tft.drawString(s.connected ? buf : "---", 265, 160, 4);
    tft.setTextPadding(90);
    tft.setTextColor(COL_DIM, COL_CARD);
    snprintf(buf, sizeof(buf), "tL: %.2f %s", s.engineLoadMs, s.loadUnit);
    tft.drawString(s.connected ? buf : "G69 / MAP", 265, 194, 2);

    tft.setTextPadding(0);
}

static void renderDTCPage(const TelemetrySnapshot& s) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextPadding(296);

    if (s.dtcCount == 0) {
        tft.setTextColor(COL_GREEN, COL_CARD);
        tft.drawString("NENHUMA FALHA GRAVADA NA ECU!", 12, 62, 2);
        tft.setTextColor(COL_DIM, COL_CARD);
        tft.drawString(s.statusMessage, 12, 92, 2);
        tft.drawString("                        ", 12, 118, 2);
        tft.drawString("                        ", 12, 140, 2);
    } else {
        uint8_t maxShow = (s.dtcCount > 4) ? 4 : s.dtcCount;
        for (uint8_t i = 0; i < 4; ++i) {
            int rowY = 54 + i * 26;
            if (i < maxShow) {
                char line[48];
                snprintf(
                    line,
                    sizeof(line),
                    "%05u: %s",
                    s.dtcs[i].code,
                    KW1281CYD::lookupDTCDescription(s.dtcs[i].code)
                );
                tft.setTextColor((s.dtcs[i].code == 522) ? COL_RED : COL_AMBER, COL_CARD);
                tft.drawString(line, 12, rowY, 2);
            } else {
                tft.setTextColor(COL_DIM, COL_CARD);
                tft.drawString(" ", 12, rowY, 2);
            }
        }
    }
    tft.setTextPadding(0);
}

static void renderTBAPage(const TelemetrySnapshot& s) {
    char buf[32];
    tft.setTextDatum(MC_DATUM);
    tft.setTextPadding(136);

    snprintf(buf, sizeof(buf), "%.2f V", s.tpsVolts);
    tft.setTextColor(COL_ACCENT, COL_CARD);
    tft.drawString(s.connected ? buf : "---", 81, 74, 4);

    snprintf(buf, sizeof(buf), "%.2f V", s.idleActuatorVolts);
    tft.setTextColor(COL_TEXT, COL_CARD);
    tft.drawString(s.connected ? buf : "---", 239, 74, 4);

    tft.setTextPadding(296);
    bool okTba = (strstr(s.tbaStatusText, "OK") != nullptr || strstr(s.tbaStatusText, "I.O.") != nullptr);
    tft.setTextColor(okTba ? COL_GREEN : COL_AMBER, COL_CARD);
    tft.drawString(s.tbaStatusText[0] ? s.tbaStatusText : "AGUARDANDO LEITURA G098...", 160, 132, 2);

    tft.setTextColor(COL_DIM, COL_CARD);
    tft.drawString(s.statusMessage, 160, 154, 2);
    tft.setTextPadding(0);
}

static void updateAlertsLed(const TelemetrySnapshot& s, bool blinkPhase) {
    if (gScreenSleeping || !s.connected) {
        setRgbLed(false, false, false);
        return;
    }
    bool critical = (s.coolantTempC >= 102.0f) ||
                    (s.rpm >= 5600.0f) ||
                    (s.rpm > 500.0f && s.batteryVolts > 1.0f && s.batteryVolts < 12.3f);
    if (critical) {
        setRgbLed(blinkPhase, false, false); // Pisca Vermelho forte!
    } else if (s.g62LimpHomeSuspected || s.dtcFlagBit7 || s.dtcCount > 0) {
        setRgbLed(true, true, false);        // Âmbar fixo de atenção
    } else {
        setRgbLed(false, false, false);      // Apagado em condução normal (não ofusca à noite)
    }
}

static void handleTouchInput() {
    static uint32_t lastTapMs = 0;
    if (!touch.tirqTouched() && !touch.touched()) {
        return;
    }
    if (millis() - lastTapMs < 280) {
        return;
    }

    TS_Point p = touch.getPoint();
    if (p.z < 250) {
        return;
    }
    lastTapMs = millis();
    gLastUserTouchMs = millis();

    if (gScreenSleeping) {
        gScreenSleeping = false;
        gNeedsFullRedraw = true;
        return;
    }

    // Mapeamento padrão Landscape (Rotation 1) da CYD 2.8" XPT2046
    int tx = map(p.x, 200, 3800, 0, 320);
    int ty = map(p.y, 240, 3800, 0, 240);
    tx = constrain(tx, 0, 319);
    ty = constrain(ty, 0, 239);

    // Barra inferior de abas (y >= 208)
    if (ty >= 208) {
        ActivePage nextPage = (tx < 107) ? PAGE_COCKPIT : ((tx < 214) ? PAGE_DTCS : PAGE_TBA098);
        if (nextPage != gCurrentPage) {
            gCurrentPage = nextPage;
            gNeedsFullRedraw = true;
        }
        return;
    }

    // Botões específicos da página ativa (y entre 170 e 207)
    if (gCurrentPage == PAGE_DTCS && ty >= 170 && ty <= 207) {
        if (tx < 108) {
            gPendingCmd = CMD_SCAN_DTCS;
        } else if (tx < 220) {
            gPendingCmd = CMD_CLEAR_DTCS;
        } else {
            gPendingCmd = CMD_TOGGLE_DEMO;
            gNeedsFullRedraw = true;
        }
    } else if (gCurrentPage == PAGE_TBA098 && ty >= 170 && ty <= 207) {
        gPendingCmd = CMD_RUN_TBA098;
    }
}

void setup() {
    Serial.begin(115200);

    // LED RGB Frontal (Ativo em LOW)
    pinMode(CYD_LED_R, OUTPUT);
    pinMode(CYD_LED_G, OUTPUT);
    pinMode(CYD_LED_B, OUTPUT);
    setRgbLed(false, false, true); // Azul breve no boot

    // Sensor LDR e PWM do Backlight
    pinMode(CYD_LDR_PIN, INPUT);
    initBacklightPwm();

    // Inicializa Display TFT 320x240 Horizontal
    tft.init();
    tft.setRotation(1);
    tft.fillScreen(COL_BG);

    // Inicializa Touchscreen XPT2046 no barramento SPI dedicado da CYD
    touchSpi.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
    touch.begin(touchSpi);
    touch.setRotation(1);

    memset(&gSnap, 0, sizeof(gSnap));
    strcpy(gSnap.loadUnit, "ms");
    strcpy(gSnap.statusMessage, "INICIANDO OPENVAG CYD...");
    gLastUserTouchMs = millis();

    gSnapMutex = xSemaphoreCreateMutex();

    // Dispara o motor KW1281 isolado no Core 0 (UI roda livre no Core 1!)
    xTaskCreatePinnedToCore(
        ecuWorkerTask,
        "KW1281Worker",
        6144,
        nullptr,
        2,
        nullptr,
        0
    );

    setRgbLed(false, false, false);
}

void loop() {
    handleTouchInput();
    updateAutoBrightness();

    static uint32_t lastRenderMs = 0;
    static uint8_t prevDtcCount = 255;
    if (millis() - lastRenderMs < 100) {
        delay(10);
        return;
    }
    lastRenderMs = millis();

    TelemetrySnapshot snapCopy;
    xSemaphoreTake(gSnapMutex, portMAX_DELAY);
    snapCopy = gSnap;
    xSemaphoreGive(gSnapMutex);

    bool blinkPhase = ((millis() / 350) % 2) == 0;
    updateAlertsLed(snapCopy, blinkPhase);

    if (gScreenSleeping) {
        return;
    }

    if (gNeedsFullRedraw || snapCopy.dtcCount != prevDtcCount) {
        drawStaticLayout(gCurrentPage, snapCopy);
        prevDtcCount = snapCopy.dtcCount;
        gNeedsFullRedraw = false;
    }

    renderTopBarAndShiftLight(snapCopy, blinkPhase);

    if (gCurrentPage == PAGE_COCKPIT) {
        renderCockpitValues(snapCopy, blinkPhase);
    } else if (gCurrentPage == PAGE_DTCS) {
        renderDTCPage(snapCopy);
    } else if (gCurrentPage == PAGE_TBA098) {
        renderTBAPage(snapCopy);
    }
}
