"""
Parser de arquivos de rótulos (.LBL) do VCDS / VAG-COM com dicionário nativo embutido
para Bosch Motronic MP 9.0 (377-906-021 / 030-906-027 / 1HS-908-258), Magneti Marelli 1AVP
e Bosch Motronic ME 7.5 (funcionamento 100% standalone sem depender do VCDS-Lite instalado).
"""

import os
from typing import Dict, Any, Optional

DEFAULT_LABELS_PATH = r"C:\Ross-Tech\VCDS-Lite\Labels"

# Mapa nativo de rótulos para Bosch Motronic MP 9.0 (Gol Mi / Special 1.0 8v AT)
BUILTIN_BOSCH_MP90_GROUPS: Dict[int, Dict[int, Dict[str, str]]] = {
    1: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM (Marcha Lenta)"},
        2: {"name": "Temp. Arrefecimento (G62)", "spec": "80.0 a 105.0 °C"},
        3: {"name": "Sonda Lambda (G39)", "spec": "0.10 a 0.90 V (Oscilando)"},
        4: {"name": "Condições de Ajuste", "spec": "00000000 = Sem falhas / Pronto"},
    },
    2: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM"},
        2: {"name": "Tempo de Injeção Efetivo", "spec": "2.50 a 4.80 ms"},
        3: {"name": "Tensão da Bateria (Term. 30)", "spec": "13.20 a 14.50 V"},
        4: {"name": "Temp. Ar de Admissão (G42)", "spec": "15.0 a 60.0 °C"},
    },
    3: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM"},
        2: {"name": "Carga do Motor / Coletor (tL)", "spec": "1.30 a 2.50 ms (Lenta)"},
        3: {"name": "Ângulo da Borboleta (G69)", "spec": "2.0 a 7.0 ° (Lenta)"},
        4: {"name": "Tensão Potenciômetro TBI", "spec": "0.50 a 4.80 V"},
    },
    4: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM"},
        2: {"name": "Carga do Motor / Coletor (tL)", "spec": "1.30 a 2.50 ms"},
        3: {"name": "Velocidade do Veículo (G22)", "spec": "0 km/h (Parado)"},
        4: {"name": "Estado Operacional Motor", "spec": "01000001 = Marcha Lenta"},
    },
    5: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM"},
        2: {"name": "Válvula Cânister N80 (Duty)", "spec": "0.0 a 99.0 %"},
        3: {"name": "Fator Adaptação Lambda", "spec": "0.850 a 1.150 λ"},
        4: {"name": "Estado Regulação Mistura", "spec": "-"},
    },
    6: {
        1: {"name": "Adaptação Mistura (Lenta)", "spec": "0.850 a 1.150 λ"},
        2: {"name": "Adaptação Mistura (Carga)", "spec": "0.850 a 1.150 λ"},
        3: {"name": "Tensão Potenciômetro G69", "spec": "0.50 a 4.80 V"},
        4: {"name": "Tensão Atuador Lenta G88", "spec": "0.50 a 4.80 V"},
    },
    7: {
        1: {"name": "Rotação do Motor (G28)", "spec": "830 a 930 RPM"},
        2: {"name": "Temp. Arrefecimento (G62)", "spec": "80.0 a 105.0 °C"},
        3: {"name": "Sonda Lambda (G39)", "spec": "0.10 a 0.90 V"},
        4: {"name": "Flags de Diagnóstico", "spec": "Bits binários"},
    },
    60: {
        1: {"name": "Sensor 1 Borboleta (G187)", "spec": "3 a 93 %"},
        2: {"name": "Sensor 2 Borboleta (G188)", "spec": "97 a 3 %"},
        3: {"name": "Etapa do Aprendizado", "spec": "0 a 8"},
        4: {"name": "Status Alinhamento E-Gas", "spec": "ADP. OK"},
    },
    98: {
        1: {"name": "Potenciômetro Borboleta (G69)", "spec": "0.50 a 4.80 V"},
        2: {"name": "Posicionador Marcha Lenta (G88)", "spec": "0.50 a 4.80 V"},
        3: {"name": "Modo de Operação TBI", "spec": "LEERLAUF (Marcha Lenta)"},
        4: {"name": "Status Alinhamento TBA", "spec": "I.O. / ADP. OK"},
    },
}

BUILTIN_MARELLI_1AVP_GROUPS: Dict[int, Dict[int, Dict[str, str]]] = {
    1: {
        1: {"name": "Rotação do Motor", "spec": "850 a 950 RPM"},
        2: {"name": "Temp. Arrefecimento (ECT)", "spec": "80 a 105 °C"},
        3: {"name": "Sonda Lambda", "spec": "0.10 a 0.90 V"},
        4: {"name": "Avanço de Ignição", "spec": "6.0 a 12.0 ° APMS"},
    },
    2: {
        1: {"name": "Rotação do Motor", "spec": "850 a 950 RPM"},
        2: {"name": "Pressão do Coletor (MAP)", "spec": "280 a 420 mbar"},
        3: {"name": "Posição da Borboleta (TPS)", "spec": "0.0 a 4.0 %"},
        4: {"name": "Tensão da Bateria", "spec": "13.2 a 14.5 V"},
    },
    3: {
        1: {"name": "Rotação do Motor", "spec": "850 a 950 RPM"},
        2: {"name": "Tempo de Injeção", "spec": "2.5 a 4.5 ms"},
        3: {"name": "Temp. Ar de Admissão (IAT)", "spec": "15 a 55 °C"},
        4: {"name": "Velocidade do Veículo", "spec": "0 km/h"},
    },
}


class VCDSLabelParser:
    """
    Parser e gerenciador de arquivos .LBL do VCDS com base nativa integrada.
    """

    def __init__(self, labels_dir: str = DEFAULT_LABELS_PATH):
        self.labels_dir = labels_dir
        self.cache: Dict[str, Dict[str, Any]] = {}

    def find_label_file(self, part_number: str) -> Optional[str]:
        if not part_number or not os.path.exists(self.labels_dir):
            return None

        clean_pn = part_number.replace(" ", "").replace(".", "").upper()
        candidates = [clean_pn]
        if len(clean_pn) >= 9 and "-" not in clean_pn:
            formatted = f"{clean_pn[:3]}-{clean_pn[3:6]}-{clean_pn[6:9]}"
            candidates.append(formatted)

        for candidate in candidates:
            direct_path = os.path.join(self.labels_dir, f"{candidate}.lbl")
            if os.path.exists(direct_path):
                return direct_path

            for filename in os.listdir(self.labels_dir):
                if filename.upper().startswith(candidate) and filename.lower().endswith(".lbl"):
                    return os.path.join(self.labels_dir, filename)

        return None

    def parse_label_file(self, file_path: str) -> Dict[str, Any]:
        if file_path in self.cache:
            return self.cache[file_path]

        result = {
            "file": file_path,
            "title": "",
            "redirect": None,
            "groups": {}
        }

        try:
            with open(file_path, "r", encoding="latin-1", errors="replace") as f:
                lines = f.readlines()
        except Exception:
            return result

        for line in lines:
            line = line.strip()
            if not line or line.startswith(";"):
                continue

            if line.upper().startswith("REDIRECT,"):
                parts = line.split(",")
                if len(parts) >= 2:
                    result["redirect"] = parts[1].strip()
                continue

            if line.startswith("#") or line.startswith("\xa3") or line.startswith("$"):
                result["title"] += " " + line.strip("#\"' $")
                continue

            parts = [p.strip() for p in line.split(",")]
            if len(parts) >= 3 and parts[0].isdigit():
                group_num = int(parts[0])
                field_num = int(parts[1]) if parts[1].isdigit() else 0
                desc = parts[2]
                spec = parts[3] if len(parts) >= 4 else ""

                if group_num not in result["groups"]:
                    result["groups"][group_num] = {
                        "header": "",
                        "fields": {}
                    }

                if field_num == 0:
                    result["groups"][group_num]["header"] = desc
                else:
                    result["groups"][group_num]["fields"][field_num] = {
                        "name": desc,
                        "spec": spec
                    }

        self.cache[file_path] = result
        return result

    def get_field_info(self, part_number: str, group: int, field: int, ecu_family: str = "") -> Optional[Dict[str, str]]:
        """
        Recupera o nome e especificação de um campo de medição a partir de arquivo .LBL
        ou da base nativa embutida (Bosch MP 9.0 / Marelli 1AVP).
        """
        lbl_file = self.find_label_file(part_number)
        if lbl_file:
            parsed = self.parse_label_file(lbl_file)
            if parsed.get("redirect"):
                target_file = os.path.join(self.labels_dir, parsed["redirect"])
                if os.path.exists(target_file):
                    parsed = self.parse_label_file(target_file)

            group_data = parsed.get("groups", {}).get(group)
            if group_data and field in group_data.get("fields", {}):
                return group_data["fields"][field]

        pn_norm = (part_number or "").upper().replace(" ", "").replace(".", "").replace("-", "")
        if ecu_family == "MARELLI_1AVP" or ("030906032" in pn_norm and ecu_family != "BOSCH_MP90"):
            return BUILTIN_MARELLI_1AVP_GROUPS.get(group, {}).get(field)

        # Fallback padrão VAG Linha Gol / Bosch MP 9.0
        return BUILTIN_BOSCH_MP90_GROUPS.get(group, {}).get(field)
