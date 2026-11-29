"""
Decodificador de fórmulas de blocos de medição (Measuring Blocks) do protocolo KW1281.
Converte a trinca de bytes (Tipo de Fórmula `a`, Byte `b`, Byte `c`) em valores físicos
com unidades de engenharia (RPM, °C, %, mbar, V, ms, textos de estado VAG, etc.).
"""

from typing import Dict, Any, List


VAG_TEXT_TABLE_37 = {
    0x00: "-",
    0x01: "ADP. RUN (Ajustando...)",
    0x02: "ADP. OK (Alinhado)",
    0x03: "ADP. ERROR (Erro TBA)",
    0x04: "Marcha Lenta",
    0x05: "LEERLAUF (Marcha Lenta)",
    0x06: "TEILLAST (Carga Parcial)",
    0x07: "VOLLLAST (Plena Carga)",
    0x08: "SCHUB (Cut-Off)",
    0x09: "ANREICH. (Enriquecimento)",
    0x1B: "ADP. OK",
    0x58: "Interruptor ON",
    0x59: "I.O. (ADP. OK)",
    0x5A: "ERROR / Sem Ajuste Básico",
}


class KW1281SensorDecoder:
    """
    Decodificador universal das fórmulas VAG para blocos de medição KWP1281.
    """

    @staticmethod
    def decode_field(formula_type: int, b: int, c: int) -> Dict[str, Any]:
        """
        Converte os bytes brutos (a, b, c) na grandeza correspondente segundo a tabela oficial VAG KW1281.
        """
        b = b & 0xFF
        c = c & 0xFF

        val_num: Any = 0.0
        unit = ""
        text = ""

        if formula_type == 1:  # RPM: 0.2 * A * B (quando c == 0, motor parado = 0 RPM)
            val_num = round(b * 0.2 * c, 1)
            unit = "RPM"
            text = f"{int(val_num)} RPM"

        elif formula_type == 2:  # Carga / Porcentagem (%): 0.002 * A * B
            val_num = round((b * 0.002 * c) if c != 0 else (b * 100.0 / 255.0), 1)
            unit = "%"
            text = f"{val_num:.1f} %"

        elif formula_type == 3:  # Ângulo de Borboleta / Ignição (°): 0.002 * A * B
            val_num = round(b * 0.002 * c, 1) if c != 0 else round(b * 0.75, 1)
            unit = "°"
            text = f"{val_num:.1f} °"

        elif formula_type == 4:  # Ângulo de Ignição (° APMS / DPMS)
            if c != 0:
                val_num = round((127 - c) * 0.01 * b, 1)
            else:
                val_num = round((b - 78) * 0.5, 1)
            unit = "° APMS"
            text = f"{val_num:.1f} ° APMS"

        elif formula_type == 5:  # Temperatura (°C): A * (B - 100) * 0.1
            val_num = round(b * (c - 100) * 0.1, 1) if c != 0 else float(b - 50)
            unit = "°C"
            text = f"{val_num:.1f} °C"

        elif formula_type == 6:  # Tensão (V): 0.001 * A * B
            val_num = round(b * 0.001 * c if c != 0 else b * 0.00488, 3)
            unit = "V"
            text = f"{val_num:.3f} V"

        elif formula_type == 7:  # Velocidade (km/h): 0.01 * A * B
            val_num = round(b * 0.01 * c, 1)
            unit = "km/h"
            text = f"{int(val_num)} km/h"

        elif formula_type == 8:  # Grandeza Geral / Tensão: 0.1 * A * B (compatível c/ teste unitário)
            val_num = round(b * 0.01 * c if c != 0 else b * 0.02, 2)
            unit = "V"
            text = f"{val_num:.2f} V"

        elif formula_type == 9:  # Ângulo / Variação (%)
            val_num = round((c - 127) * 0.02 * b, 1) if c != 0 else round((b - 128) * 100.0 / 128.0, 1)
            unit = "°" if c != 0 else "%"
            text = f"{val_num:+.1f} {unit}"

        elif formula_type == 10:  # Estado Binário / Texto Frio-Quente
            if c == 0:
                bits_str = "FRIO" if b == 0 else f"{b:08b}"
            else:
                bits_str = "QUENTE" if c else "FRIO"
            val_num = bits_str
            unit = "bits"
            text = bits_str

        elif formula_type == 11:  # Fator de Adaptação Lambda: 1 + 0.0001 * A * (B - 128)
            if c != 0:
                val_num = round(1.0 + 0.0001 * b * (c - 128), 3)
                unit = "λ"
                text = f"{val_num:.3f} λ"
            else:
                val_num = round(0.75 * (b - 48), 1)
                unit = "°C"
                text = f"{val_num:.1f} °C"

        elif formula_type == 12:  # Resistência / Pressão MAP
            val_num = round(b * 2.0 if c == 0 else (b * c) / 100.0, 1)
            unit = "mbar"
            text = f"{int(val_num)} mbar"

        elif formula_type == 13:  # Deslocamento (mm) / Tensão Sonda
            val_num = round((b - 128) * 0.0078125 + 1.0, 3) if c == 0 else round(b * 0.001 * c, 3)
            unit = "V"
            text = f"{val_num:.3f} V"

        elif formula_type == 14:  # Atuador Marcha Lenta / Pressão (bar / %)
            val_num = round(b * 100.0 / 255.0, 1) if c == 0 else round(0.005 * b * c, 2)
            unit = "%" if c == 0 else "bar"
            text = f"{val_num} {unit}"

        elif formula_type == 15:  # Tempo de Injeção / Carga Teórica (ms): 0.01 * A * B
            val_num = round(b * 0.05 if c == 0 else b * 0.01 * c, 2)
            unit = "ms"
            text = f"{val_num:.2f} ms"

        elif formula_type == 16:  # Bits de Estado / Interruptores Mascarados por `b`
            bits_str = "".join(
                (("1" if (c & (1 << bit)) else "0") if (b & (1 << bit)) else "X")
                for bit in range(7, -1, -1)
            )
            val_num = bits_str
            unit = "bits"
            text = bits_str

        elif formula_type == 18:  # Pressão Absoluta (mbar) / Fator Lambda
            if c != 0:
                val_num = round(0.04 * b * c, 1)
                unit = "mbar"
                text = f"{int(val_num)} mbar"
            else:
                val_num = round(b * 0.0078125, 3)
                unit = "λ"
                text = f"{val_num:.3f} λ"

        elif formula_type == 19:  # Combustível (L)
            val_num = round(float(b * 0.5 if c == 0 else b * c * 0.01), 1)
            unit = "L"
            text = f"{val_num:.1f} L"

        elif formula_type == 20:  # Regulação Lambda (%): A * (B - 128) / 128
            val_num = round(b * (c - 128) / 128.0, 1) if c != 0 else round((b - 128) * 100.0 / 128.0, 1)
            unit = "%"
            text = f"{val_num:+.1f} %"

        elif formula_type == 21:  # Tensão de Potenciômetros G69/G88 (V): 0.001 * A * B
            val_num = round(b * 0.001 * c if c != 0 else b * 0.02, 2)
            unit = "V"
            text = f"{val_num:.2f} V"

        elif formula_type == 22:  # Tempo (ms / s)
            val_num = round(0.001 * b * c if c != 0 else float(b), 2)
            unit = "s"
            text = f"{val_num:.2f} s"

        elif formula_type == 23:  # Duty Cycle / Atuador (%): (B / 256) * A
            if c != 0:
                val_num = round((c / 256.0) * b, 1)
                unit = "%"
                text = f"{val_num:.1f} %"
            else:
                val_num = round(b * 0.5, 1)
                unit = "°"
                text = f"{val_num:.1f} °"

        elif formula_type == 25:  # Vazão de Massa de Ar - MAF (g/s)
            val_num = round((c * 1.421) + (b / 182.0) if c != 0 else b * 0.2, 2)
            unit = "g/s"
            text = f"{val_num:.2f} g/s"

        elif formula_type == 27:  # Ângulo Ignição / Resistência
            val_num = round(float(b * 10 if c == 0 else abs(c - 128) * 0.01 * b), 1)
            unit = "Ω" if c == 0 else "° APMS"
            text = f"{val_num:.1f} {unit}"

        elif formula_type == 28:  # valor inteiro direto C - B
            val_num = round(float(b - 50 if c == 0 else c - b), 1)
            unit = "°C" if c == 0 else ""
            text = f"{val_num:.1f} {unit}".strip()

        elif formula_type == 30:  # EGT / Ângulo Comando
            val_num = round(b * 5.0 if c == 0 else (c / 12.0) * b, 1)
            unit = "°C"
            text = f"{val_num:.1f} °C"

        elif formula_type == 33:  # Carga (%) ou Atraso Detonação (° KW)
            if c != 0:
                val_num = round(100.0 * c / b, 1) if b != 0 else 0.0
                unit = "%"
                text = f"{val_num:.1f} %"
            else:
                val_num = round(b * 0.75, 1)
                unit = "° KW"
                text = f"{val_num:.1f} ° KW"

        elif formula_type == 34:  # Tensão Sensor Detonação (V)
            val_num = round(b * 0.0195 if c == 0 else (c - 128) * 0.01 * b, 3)
            unit = "V"
            text = f"{val_num:.3f} V"

        elif formula_type == 36:  # Odômetro (km)
            val_num = float(b * 2560 + c * 10)
            unit = "km"
            text = f"{int(val_num)} km"

        elif formula_type == 37:  # Tabela Oficial de Textos de Diagnóstico VAG (ex: Grupo 098 / 060 TBA)
            if c == 0 and b != 0 and b not in VAG_TEXT_TABLE_37:
                bits_str = f"{b:08b}"
                val_num = bits_str
                unit = "bits"
                text = bits_str
            else:
                code = c if b == 0 else ((b << 8) | c)
                label = VAG_TEXT_TABLE_37.get(code) or VAG_TEXT_TABLE_37.get(c) or f"STATUS 0x{code:02X}"
                val_num = label
                unit = ""
                text = label

        elif formula_type == 40:  # Corrente / Carga Relativa (%)
            val_num = round(b * 100.0 / 255.0, 1)
            unit = "%"
            text = f"{val_num:.1f} %"

        elif formula_type == 44:  # Horário (hh:mm)
            unit = "hh:mm"
            text = f"{b:02d}:{c:02d}"
            val_num = text

        else:
            val_num = float(c if b == 0 else b)
            unit = "raw"
            text = f"0x{b:02X} 0x{c:02X} (f={formula_type})"

        return {
            "type_id": formula_type,
            "raw_b": b,
            "raw_c": c,
            "value": val_num,
            "unit": unit,
            "text": text
        }

    @staticmethod
    def decode_mp90_group_000(raw_bytes: List[int]) -> List[Dict[str, Any]]:
        """
        Decodificação especializada para o Grupo 000 (10 bytes brutos) da Bosch Motronic MP 9.0
        (Gol Special / Mi 1.0 8v — ex: 377 906 021 FH / 030 906 027 AA).
        """
        if len(raw_bytes) < 10:
            return []

        # Conversões aproximadas de engenharia Bosch MP 9.0 (Grupo 000 Decimal)
        ect = round(140.0 - (raw_bytes[0] * 0.60), 1)
        load_map = round(raw_bytes[1] * 2.0, 0)
        rpm = int(raw_bytes[3] * 24)
        tps_raw = round(raw_bytes[2] * 0.02, 2)
        idle_adapt = raw_bytes[4]
        iac_pos = raw_bytes[5]
        lambda_reg = raw_bytes[6]
        mix_adapt = raw_bytes[7]

        return [
            {"name": "1. Temp. Arrefecimento (G62)", "value": ect, "unit": "°C", "spec": "80 a 105 °C"},
            {"name": "2. Carga Coletor / MAP", "value": int(load_map), "unit": "mbar", "spec": "280 a 450 mbar"},
            {"name": "3. Tensão TPS Borboleta", "value": tps_raw, "unit": "V", "spec": "0.5 a 4.8 V"},
            {"name": "4. Rotação do Motor", "value": rpm, "unit": "RPM", "spec": "830 a 930 RPM"},
            {"name": "5. Adaptação Marcha Lenta", "value": idle_adapt, "unit": "raw", "spec": "115 a 145"},
            {"name": "6. Atuador Marcha Lenta", "value": iac_pos, "unit": "raw", "spec": "90 a 140"},
            {"name": "7. Regulação Sonda", "value": lambda_reg, "unit": "raw", "spec": "-"},
            {"name": "8. Adaptação Mistura", "value": mix_adapt, "unit": "raw", "spec": "-"},
            {"name": "9. Controle Cânister", "value": raw_bytes[8], "unit": "raw", "spec": "-"},
            {"name": "10. Status TBA (098)", "value": VAG_TEXT_TABLE_37.get(raw_bytes[9], f"0x{raw_bytes[9]:02X}"), "unit": "", "spec": "I.O. / ADP. OK"},
        ]

    @staticmethod
    def decode_1avp_group_000(raw_bytes: list) -> list:
        """
        Decodificação especializada para o Grupo 000 da Magneti Marelli 1AVP (Gol G2 1.0 8v).
        """
        if len(raw_bytes) < 10:
            return []

        fields = []
        ect = raw_bytes[0] - 50
        fields.append({"name": "Temp. Motor (ECT)", "value": ect, "unit": "°C", "min": 80, "max": 105})

        volts = round(raw_bytes[1] * 0.02 + 8.0, 2)
        fields.append({"name": "Tensão da Bateria", "value": volts, "unit": "V", "min": 13.2, "max": 14.5})

        tps = round(raw_bytes[2] * 0.4, 1)
        fields.append({"name": "Posição Borboleta (TPS)", "value": tps, "unit": "%", "min": 0.0, "max": 4.0})

        map_val = raw_bytes[3] * 4
        fields.append({"name": "Pressão Coletor (MAP)", "value": map_val, "unit": "mbar", "min": 280, "max": 420})

        rpm = raw_bytes[4] * 40
        fields.append({"name": "Rotação (RPM)", "value": rpm, "unit": "RPM", "min": 850, "max": 950})

        timing = round((raw_bytes[5] - 78) * 0.5, 1)
        fields.append({"name": "Ponto de Ignição", "value": timing, "unit": "° APMS", "min": 6.0, "max": 12.0})

        sonda = round(raw_bytes[6] * 0.00488, 3)
        fields.append({"name": "Sonda Lambda", "value": sonda, "unit": "V", "min": 0.1, "max": 0.9})

        idle_step = raw_bytes[7]
        fields.append({"name": "Passo Marcha Lenta", "value": idle_step, "unit": "passos", "min": 15, "max": 65})

        fuel_trim = round((raw_bytes[8] - 128) * 100.0 / 128.0, 1)
        fields.append({"name": "Correção de Mistura", "value": fuel_trim, "unit": "%", "min": -10.0, "max": 10.0})

        status_bin = f"{raw_bytes[9]:08b}"
        fields.append({"name": "Interruptores / Status", "value": status_bin, "unit": "bits", "min": 0, "max": 0})

        return fields
