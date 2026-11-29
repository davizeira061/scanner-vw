"""
Motor completo de implementação do protocolo KW1281 (Volkswagen / Audi / Seat / Skoda).
Implementa 100% das funções do VCDS-Lite:
- 01: Identificação de Módulo (Part Number, Componente, Codificação, WSC)
- 02: Leitura de Códigos de Falha (DTCs)
- 03: Teste de Atuadores (Output Tests)
- 04: Ajuste Básico (Basic Settings: Trava de ponto estático, calibração TBA)
- 05: Limpeza de Falhas (Clear Codes)
- 06: Fim de Sessão (Close Controller)
- 07: Codificação de Módulo (Recode)
- 08: Blocos de Medição (Measuring Blocks) com suporte a múltiplos grupos e labels
- 09: Keep-Alive (ACK contínuo)
- 10: Adaptação de Canais (Leitura e Gravação de parâmetros NVRAM)
- 11: Login / Security Access (Acesso Seguro com código de 5 dígitos)
"""

import time
import threading
import logging
from typing import Optional, List, Dict, Any
from core.hardware import KLineSerialInterface, MockECUKLineInterface, _precise_sleep
from core.sensor_decoder import KW1281SensorDecoder
from core.lbl_parser import VCDSLabelParser

logger = logging.getLogger("scanner_vw.kw1281")


class KW1281ProtocolError(Exception):
    pass


class KW1281Engine:
    """
    Máquina de estados e motor de execução do protocolo KW1281.
    """

    CMD_ECU_ID = 0x00
    CMD_ACK = 0x09             # Keep-Alive / Acknowledge
    CMD_NAK = 0x0A             # Negative Acknowledge / Grupo não suportado
    CMD_READ_DTC = 0x07        # Leitura de memória de avarias
    CMD_CLEAR_DTC = 0x05       # Limpeza de avarias
    CMD_MEASURING_BLOCK = 0x29 # Leitura de bloco de medição
    CMD_BASIC_SETTING = 0x28   # Ajuste básico
    CMD_OUTPUT_TESTS = 0x04    # Teste de atuadores
    CMD_RECODE = 0x0C          # Codificação de software
    CMD_ADAPT_READ = 0x21      # Leitura de canal de adaptação
    CMD_ADAPT_SAVE = 0x22      # Gravação de canal de adaptação
    CMD_LOGIN = 0x2B           # Login / Security Access
    CMD_END_SESSION = 0x06     # Fim de sessão de diagnóstico

    def __init__(self, serial_interface=None, mock_mode: bool = False, part_number_hint: str = "", mock_ecu_type: str = "BOSCH_MP90"):
        self.mock_mode = mock_mode
        self.mock_ecu = MockECUKLineInterface(ecu_type=mock_ecu_type) if mock_mode else None
        self.ser = serial_interface
        self.block_counter = 0
        self.connected = False
        self.current_address = 0x01
        self._io_lock = threading.RLock()
        self._optional_addr_comp: Optional[int] = None
        self.ecu_info = {
            "part_number": "",
            "component": "",
            "coding": "",
            "wsc": "",
            "extra": []
        }
        self.lbl_parser = VCDSLabelParser()
        self.part_number_hint = part_number_hint

    def connect(self, address: int = 0x01) -> bool:
        """
        Executa o handshake de 5 bauds e estabelece a sessão KW1281 com o módulo.
        Testa automaticamente os baudrates padrão VAG (9600, 10400 e 4800 bps).
        """
        with self._io_lock:
            self.current_address = address
            if self.mock_mode:
                logger.info("[MOCK] Conectando à ECU simulada no endereço 0x%02X...", address)
                time.sleep(0.05)
                self.connected = True
                self.ecu_info["part_number"] = self.mock_ecu.ecu_id
                self.ecu_info["component"] = self.mock_ecu.component
                self.ecu_info["coding"] = self.mock_ecu.coding
                self.ecu_info["wsc"] = self.mock_ecu.wsc
                self.block_counter = 1
                return True

            if not self.ser or not self.ser.is_open:
                raise KW1281ProtocolError("Interface serial não está aberta.")

            initial_baud = getattr(self.ser, "baudrate", 9600) or 9600
            baud_candidates = [initial_baud] + [b for b in (9600, 10400, 4800) if b != initial_baud]

            last_err = "Sem resposta da ECU"
            for idx, baud in enumerate(baud_candidates):
                if idx > 0:
                    # Aguarda timeout de recepção da ECU antes de nova tentativa 5-baud
                    time.sleep(0.8)
                self.ser.set_baudrate(baud)
                self.ser.echo_mismatch_count = 0

                # 1. 5-baud Slow Init
                self.ser.send_5baud_slow_init(address)

                # 2. Varre janela de até 2.0s aguardando o byte de sincronismo (0x55)
                sync = None
                received_any = []
                t_deadline = time.perf_counter() + 2.0
                while time.perf_counter() < t_deadline:
                    b = self.ser.read_byte(timeout=0.25)
                    if b is not None:
                        received_any.append(b)
                        if b == 0x55:
                            sync = 0x55
                            break

                if sync != 0x55:
                    rx_str = ", ".join(f"0x{x:02X}" for x in received_any) if received_any else "nenhum byte"
                    last_err = f"Sem sincronismo 0x55 a {baud} bps (recebido: {rx_str})"
                    logger.warning(last_err)
                    continue

                # 3. Lê KeyBytes (KB1 e KB2)
                kb1 = self.ser.read_byte(timeout=1.0)
                kb2 = self.ser.read_byte(timeout=1.0)
                if kb1 is None or kb2 is None:
                    last_err = f"Timeout aguardando KeyBytes a {baud} bps."
                    logger.warning(last_err)
                    continue

                logger.info("Sincronizado a %d bps! KB1=0x%02X, KB2=0x%02X", baud, kb1, kb2)

                # 4. Envia ACK (inversão de KB2) após KP2 Delay (~25ms)
                ack = (kb2 ^ 0xFF) & 0xFF
                _precise_sleep(0.025)
                self.ser.write_byte(ack)

                # 5. Algumas ECUs enviam ~address (0xFE p/ 0x01); outras (ex: Bosch MP9.0 377906021)
                # enviam diretamente o tamanho do primeiro bloco (0x0F). Tratamos ambos de forma transparente!
                self._optional_addr_comp = (address ^ 0xFF) & 0xFF

                # 6. Lê todos os blocos ASCII de identificação até receber ACK (0x09) da ECU
                self._read_initial_ident()
                self.connected = True
                return True

            raise KW1281ProtocolError(
                f"Falha de sincronização com o módulo 0x{address:02X}: {last_err}. "
                "Verifique se a ignição está ligada e o conector OBD2 está bem encaixado."
            )

    def _read_initial_ident(self):
        ident_strings = []
        self.ecu_info = {
            "part_number": "",
            "component": "",
            "coding": "00000",
            "wsc": "WSC 00000",
            "extra": []
        }

        for _ in range(12):
            block = self.read_block()
            if not block:
                break
            title = block.get("title", 0)
            data = block.get("data", [])

            # A ECU encerra a sequência inicial enviando um bloco ACK (0x09)
            if title == self.CMD_ACK:
                break

            if data and title in (0xF6, 0xF7, 0x00):
                text = "".join(chr(b) for b in data if 32 <= b <= 126).strip()
                if text:
                    ident_strings.append(text)

            self.send_ack()

        if ident_strings:
            self.ecu_info["part_number"] = ident_strings[0]
            if len(ident_strings) > 1:
                self.ecu_info["component"] = ident_strings[1]
            if len(ident_strings) > 2:
                self.ecu_info["coding"] = ident_strings[2]
                self.ecu_info["extra"] = ident_strings[2:]
            if len(ident_strings) > 3:
                self.ecu_info["wsc"] = " / ".join(ident_strings[3:])

    def identify_ecu_system(self) -> Dict[str, Any]:
        """
        Identifica automaticamente a família da ECU conectada (Bosch Motronic MP9.0, Bosch ME 7.x,
        Magneti Marelli 1AVP/1AVB, etc.) com base nas strings de identificação recebidas no handshake.
        """
        comp = (self.ecu_info.get("component") or "").upper()
        pn = (self.ecu_info.get("part_number") or "").upper().replace(" ", "").replace(".", "").replace("-", "")
        extra = " ".join(self.ecu_info.get("extra", [])).upper()
        all_text = f"{comp} {pn} {extra}"

        # 1. Bosch Motronic MP 9.0 (Gol Mi / Special 1.0 8v e 16v — ex: 377906021FH, 030906027AA, 1HS908258)
        if (
            "MP9" in all_text
            or "MP 9.0" in all_text
            or "1HS908258" in all_text
            or "030906027" in pn
            or "377906021" in pn
        ):
            return {
                "family": "BOSCH_MP90",
                "brand": "Bosch",
                "model": "Motronic MP 9.0",
                "throttle_type": "Borboleta Semi-Eletrônica a Cabo c/ Motor DC Integrado (G69/G88)",
                "recommended_tbi_mode": 3,  # Grupo 098
                "recommended_group": 98,
                "description": "Injeção Bosch Motronic MP 9.0 (Gol Mi / Special 1.0 8v). Corpo com cabo mecânico e motor elétrico integrado de marcha lenta. Alinhamento de Borboleta (TBA) no Grupo 098."
            }

        # 2. Bosch Motronic ME 7.x (E-Gas Drive-by-Wire sem cabo)
        if "ME7" in all_text or "ME 7" in all_text or "MOTRONIC ME" in all_text or "06A906032" in pn:
            return {
                "family": "BOSCH_ME7",
                "brand": "Bosch",
                "model": "Motronic ME 7.x",
                "throttle_type": "E-Gas 100% Eletrônico (Drive-by-Wire)",
                "recommended_tbi_mode": 2,  # Grupo 060
                "recommended_group": 60,
                "description": "Injeção Bosch Motronic ME 7.x com acelerador eletrônico E-Gas. Alinhamento de Borboleta via Ajuste Básico no Grupo 060 (TBA)."
            }

        # 3. Bosch Motronic Geral
        if "MOTRONIC" in all_text or "BOSCH" in all_text:
            return {
                "family": "BOSCH_GENERIC",
                "brand": "Bosch",
                "model": "Motronic",
                "throttle_type": "Borboleta Semi-Eletrônica a Cabo c/ Motor Integrado",
                "recommended_tbi_mode": 3,  # Grupo 098
                "recommended_group": 98,
                "description": "Injeção Bosch Motronic. Alinhamento de borboleta via Ajuste Básico no Grupo 098 (TBA)."
            }

        # 4. Magneti Marelli 1AVP / 1AVB
        if "1AVP" in all_text or "1AVB" in all_text or "IAW" in all_text or "MARELLI" in all_text or "030906032" in pn:
            return {
                "family": "MARELLI_1AVP",
                "brand": "Magneti Marelli",
                "model": "1AVP / 1AVB",
                "throttle_type": "Borboleta Mecânica a Cabo + Motor de Passo IACV 4 vias",
                "recommended_tbi_mode": 1,  # Reset EEPROM Canal 00
                "recommended_group": 1,   # Trava Ponto 9° Grupo 001
                "description": "Injeção Magneti Marelli 1AVP/1AVB. Reset de autoadaptação na EEPROM via Canal 00 e ciclo de chave (15s/30s). Trava de ponto em 9.0° APMS no Grupo 001."
            }

        # 5. Genérico VAG
        return {
            "family": "GENERIC_VAG",
            "brand": "VAG",
            "model": comp or "Módulo de Controle do Motor",
            "throttle_type": "Padrão VAG (Grupo 060 ou 098)",
            "recommended_tbi_mode": 3,
            "recommended_group": 98,
            "description": "Controlador de Injeção VAG."
        }

    def read_block(self) -> Optional[Dict[str, Any]]:
        if self.mock_mode:
            return {"size": 3, "counter": self.block_counter, "title": self.CMD_ACK, "data": []}

        raw_len = self.ser.read_byte(timeout=1.5)
        if raw_len is None:
            self._optional_addr_comp = None
            return None

        # Tratamento transparente do complemento de endereço opcional logo após o handshake
        if self._optional_addr_comp is not None:
            expected_comp = self._optional_addr_comp
            self._optional_addr_comp = None
            if raw_len == expected_comp:
                logger.debug("Complemento de endereço 0x%02X recebido; lendo tamanho do bloco 1...", raw_len)
                raw_len = self.ser.read_byte(timeout=1.5)
                if raw_len is None:
                    return None

        length = raw_len
        self.ser.write_byte((length ^ 0xFF) & 0xFF)

        # Em KW1281, `length` indica o número exato de bytes seguintes: counter(1) + title(1) + data(N) + ETX(1)
        payload = []
        for i in range(length):
            b = self.ser.read_byte(timeout=1.0)
            if b is None:
                raise KW1281ProtocolError(f"Timeout durante leitura do bloco (byte {i + 1}/{length})")
            payload.append(b)

            # Envia complemento bit-a-bit para todos os bytes exceto o último (0x03 ETX)
            if i < (length - 1):
                self.ser.write_byte((b ^ 0xFF) & 0xFF)

        if len(payload) < 3:
            return None

        end_byte = payload[-1]
        if end_byte != 0x03:
            logger.warning("Byte terminador de bloco desalinhado: 0x%02X (esperado 0x03 ETX).", end_byte)
            return None

        counter = payload[0]
        title = payload[1]
        data = payload[2:-1]

        self.block_counter = counter
        return {
            "size": length,
            "counter": counter,
            "title": title,
            "data": data
        }

    def send_block(self, title: int, data: List[int] = None) -> bool:
        if self.mock_mode:
            self.block_counter = (self.block_counter + 1) & 0xFF
            return True

        if data is None:
            data = []

        # Intervalo entre blocos (BInt ~15ms) para a ECU chavear de TX para RX
        _precise_sleep(0.015)

        self.block_counter = (self.block_counter + 1) & 0xFF
        # Tamanho KW1281 = counter(1) + title(1) + len(data) + ETX(1) = 3 + len(data)
        length = 3 + len(data)
        block = [length, self.block_counter, title] + data + [0x03]

        for i, b in enumerate(block):
            self.ser.write_byte(b)
            if i < len(block) - 1:
                ack = self.ser.read_byte(timeout=1.0)
                expected = (b ^ 0xFF) & 0xFF
                if ack != expected:
                    logger.warning(
                        "ACK de transmissão desalinhado no byte %d: recebido %s, esperado 0x%02X",
                        i, f"0x{ack:02X}" if ack is not None else "None", expected
                    )

        return True

    def send_ack(self) -> bool:
        return self.send_block(self.CMD_ACK)

    def keep_alive(self) -> bool:
        """
        Troca um par completo de Keep-Alive (Master envia 0x09 -> ECU responde 0x09)
        com proteção de lock para manter a sessão KW1281 viva sem desincronizar o buffer.
        """
        with self._io_lock:
            if not self.connected:
                return False
            if self.mock_mode:
                return True
            self.send_ack()
            resp = self.read_block()
            return resp is not None

    def read_measuring_group(self, group: int) -> List[Dict[str, Any]]:
        """Função 08: Lê grupos de medição (4 campos padrão 0xE7 ou 10 bytes brutos no Grupo 000 0xF4)."""
        with self._io_lock:
            if self.mock_mode:
                return self.mock_ecu.get_simulated_measuring_block(group)

            self.send_block(self.CMD_MEASURING_BLOCK, [group & 0xFF])
            block = self.read_block()

            if not block:
                return []

            title = block.get("title", 0)
            if title == self.CMD_NAK or title == self.CMD_ACK:
                return []

            data = block.get("data", [])
            detected = self.identify_ecu_system()
            family = detected.get("family", "")

            if group == 0 and len(data) >= 10:
                if family == "BOSCH_MP90":
                    return KW1281SensorDecoder.decode_mp90_group_000(data)
                return KW1281SensorDecoder.decode_1avp_group_000(data)

            fields = []
            pn = self.ecu_info.get("part_number") or self.part_number_hint
            for idx in range(0, min(12, len(data)), 3):
                field_num = (idx // 3) + 1
                if idx + 2 < len(data):
                    f_type = data[idx]
                    b = data[idx + 1]
                    c = data[idx + 2]
                    decoded = KW1281SensorDecoder.decode_field(f_type, b, c)

                    lbl_info = self.lbl_parser.get_field_info(pn, group, field_num, ecu_family=family)
                    if lbl_info:
                        decoded["name"] = lbl_info.get("name", f"Campo {field_num}")
                        decoded["spec"] = lbl_info.get("spec", "")
                    else:
                        decoded["name"] = f"Campo {field_num}"
                        decoded["spec"] = ""

                    fields.append(decoded)

            return fields

    def read_dtcs(self) -> List[Dict[str, Any]]:
        """Função 02: Lê todos os blocos de códigos de avarias (0xFC) gravados até o ACK (0x09) da ECU."""
        with self._io_lock:
            if self.mock_mode:
                return [{"code": dtc, "status_byte": 0x23} for dtc in self.mock_ecu.dtcs]

            self.send_block(self.CMD_READ_DTC)
            dtcs = []

            for _ in range(16):
                block = self.read_block()
                if not block:
                    break

                if block.get("title") == self.CMD_ACK:
                    break

                data = block.get("data", [])
                for i in range(0, len(data), 3):
                    if i + 1 < len(data):
                        high = data[i]
                        low = data[i + 1]
                        status = data[i + 2] if i + 2 < len(data) else 0
                        code_int = (high << 8) | low
                        if code_int in (0xFFFF, 0x0000):
                            continue
                        dtcs.append({
                            "code": f"{code_int:05d}",
                            "status_byte": status
                        })

                # Solicita o próximo bloco de DTCs (ou o 0x09 de encerramento)
                self.send_ack()

            return dtcs

    def clear_dtcs(self) -> bool:
        """Função 05: Apaga a memória de avarias."""
        with self._io_lock:
            if self.mock_mode:
                self.mock_ecu.dtcs = []
                return True

            self.send_block(self.CMD_CLEAR_DTC)
            block = self.read_block()
            return block is not None and block.get("title") == self.CMD_ACK

    def run_basic_settings(self, group: int = 1) -> List[Dict[str, Any]]:
        """Função 04: Ajuste Básico (Basic Settings - Trava Ponto / TBA Grupo 060 ou 098)."""
        with self._io_lock:
            if self.mock_mode:
                self.mock_ecu.timing_angle = 9.0
                return self.mock_ecu.get_simulated_measuring_block(group)

            self.send_block(self.CMD_BASIC_SETTING, [group & 0xFF])
            block = self.read_block()
            if not block or block.get("title") in (self.CMD_NAK, self.CMD_ACK):
                return []

            data = block.get("data", [])
            detected = self.identify_ecu_system()
            family = detected.get("family", "")

            if group == 0 or (block.get("title") == 0xF4 and len(data) >= 10):
                if family == "BOSCH_MP90":
                    return KW1281SensorDecoder.decode_mp90_group_000(data)
                return KW1281SensorDecoder.decode_1avp_group_000(data)

            fields = []
            pn = self.ecu_info.get("part_number") or self.part_number_hint
            for idx in range(0, min(12, len(data)), 3):
                field_num = (idx // 3) + 1
                if idx + 2 < len(data):
                    decoded = KW1281SensorDecoder.decode_field(data[idx], data[idx + 1], data[idx + 2])
                    lbl_info = self.lbl_parser.get_field_info(pn, group, field_num, ecu_family=family)
                    decoded["name"] = lbl_info.get("name", f"Campo {field_num}") if lbl_info else f"Campo {field_num}"
                    decoded["spec"] = lbl_info.get("spec", "") if lbl_info else ""
                    fields.append(decoded)
            return fields

    def trigger_next_output_test(self) -> Optional[str]:
        """Função 03: Teste Sequencial de Atuadores (Output Tests)."""
        with self._io_lock:
            if self.mock_mode:
                return self.mock_ecu.next_output_test()

            self.send_block(self.CMD_OUTPUT_TESTS)
            block = self.read_block()
            if block and block.get("data"):
                actuator_text = "".join(chr(b) for b in block["data"] if 32 <= b <= 126).strip()
                return actuator_text or "Atuador Ativado"
            return None

    def read_adaptation_channel(self, channel: int) -> int:
        """Função 10: Leitura de Canal de Adaptação."""
        with self._io_lock:
            if self.mock_mode:
                return self.mock_ecu.adaptations.get(channel, 128)

            self.send_block(self.CMD_ADAPT_READ, [channel & 0xFF])
            block = self.read_block()
            if block and len(block.get("data", [])) >= 2:
                val = (block["data"][0] << 8) | block["data"][1]
                return val
            return 128

    def save_adaptation_channel(self, channel: int, new_value: int) -> bool:
        """Função 10: Gravação em Canal de Adaptação com Travas de Segurança."""
        if channel == 0 and new_value != 0:
            raise ValueError("Canal 00 aceita exclusivamente o valor 00 para Restauração de Fábrica.")

        # Trava de segurança: Canal 01 (Marcha Lenta) restrito à faixa segura
        if channel == 1 and not (110 <= new_value <= 150):
            raise ValueError(f"Valor {new_value} fora da faixa segura de marcha lenta (permitido: 110 a 150, nominal 128).")

        if not (0 <= new_value <= 65535):
            raise ValueError("Valor de adaptação fora dos limites válidos (0 a 65535).")

        with self._io_lock:
            if self.mock_mode:
                self.mock_ecu.adaptations[channel] = new_value
                return True

            high = (new_value >> 8) & 0xFF
            low = new_value & 0xFF
            self.send_block(self.CMD_ADAPT_SAVE, [channel & 0xFF, high, low])
            block = self.read_block()
            return block is not None and block.get("title") != self.CMD_NAK

    def reset_factory_adaptations(self) -> bool:
        """
        Função 10: Canal 00 - Reseta a tabela autoadaptativa de fábrica da ECU (1AVP / IAW / ME7).
        """
        return self.save_adaptation_channel(0, 0)

    def recode_module(self, new_coding: int, new_wsc: int = 0) -> bool:
        """Função 07: Recodificação de Software do Módulo (Coding) com Validação de Segurança."""
        if not (0 <= new_coding <= 65535):
            raise ValueError("Código de codificação inválido. Deve ser um número entre 00000 e 65535.")
        if not (0 <= new_wsc <= 65535):
            raise ValueError("Workshop Code (WSC) inválido. Deve ser um número entre 00000 e 65535.")

        with self._io_lock:
            if self.mock_mode:
                self.mock_ecu.coding = f"{new_coding:05d}"
                self.mock_ecu.wsc = f"WSC {new_wsc:05d}"
                self.ecu_info["coding"] = self.mock_ecu.coding
                self.ecu_info["wsc"] = self.mock_ecu.wsc
                return True

            high = (new_coding >> 8) & 0xFF
            low = new_coding & 0xFF
            w_high = (new_wsc >> 8) & 0xFF
            w_low = new_wsc & 0xFF
            self.send_block(self.CMD_RECODE, [high, low, w_high, w_low])
            block = self.read_block()
            return block is not None and block.get("title") != self.CMD_NAK

    def login_security_access(self, login_code: int) -> bool:
        """Função 11: Acesso de Segurança / Login (5 dígitos)."""
        if not (0 <= login_code <= 65535):
            raise ValueError("Código de Login inválido (deve ter 5 dígitos numéricos).")

        with self._io_lock:
            if self.mock_mode:
                return login_code > 0

            high = (login_code >> 8) & 0xFF
            low = login_code & 0xFF
            self.send_block(self.CMD_LOGIN, [high, low])
            block = self.read_block()
            return block is not None and block.get("title") == self.CMD_ACK

    def disconnect(self):
        """Função 06: Close Controller and Go Back."""
        with self._io_lock:
            if self.connected:
                try:
                    self.send_block(self.CMD_END_SESSION)
                except Exception:
                    pass
                self.connected = False
                if self.ser:
                    try:
                        self.ser.close()
                    except Exception:
                        pass
                logger.info("Sessão KW1281 encerrada com envio de comando 0x06 (Close Controller).")

    def __del__(self):
        try:
            if self.connected:
                self.disconnect()
        except Exception:
            pass
