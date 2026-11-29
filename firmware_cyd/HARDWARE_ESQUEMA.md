# 🛠️ Guia de Montagem Hardware & Lista de Compras — OpenVAG CYD 2.8" (`ESP32-2432S028R`)

Painel de Telemetria em Tempo Real e Scanner `KW1281` dedicado para **VW Gol G2 1.0 8v (`Bosch Motronic MP 9.0` — `377 906 021 FH`)** e demais veículos VAG `KW1281` (`1AVP`, `1AVB`, `ME7.5.10`).

---

## 🛒 1. Lista Exata de Compras (Custo Total: ~R$ 70 a R$ 90)

| Qtd | Item / Termo Exato para Busca (AliExpress / Shopee / ML) | Preço Médio | Observação |
| :---: | :--- | :---: | :--- |
| **1x** | **`ESP32-2432S028R` 2.8" 240x320 Smart Display (CYD)** *(de preferência já com case acrílico)* | R$ 52 – R$ 68 | Já vem na caixa com a canetinha touch e o **rabicho JST 1.25mm de 4 vias** que usaremos sem soldar nada na placa! |
| **1x** | **CI `L9637D` (SOIC-8)** + **Adaptador `SOP8 para DIP8`** | R$ 8 – R$ 14 | Transceptor automotivo oficial ISO 9141 K-Line (mesmo CI dos cabos VAG profissionais). |
| **1x** | **Módulo Step-Down Buck `Mini360` (`MP2307`) ou `MP1584EN` 5V** | R$ 4 – R$ 7 | Converte os `12V ~ 14.5V` do Gol para `5.00V` frios e estáveis. |
| **1x** | **Conector Macho `OBD2 16 Pinos` para montagem (c/ carcaça)** | R$ 7 – R$ 12 | Para plugar limpo na tomada de diagnóstico do Gol sem cortar nenhum fio original do carro! |
| **Avulsos** | `1x` Resistor **`510 Ω` (`1/2W`)** *(ou 2x `1 kΩ 1/4W` em paralelo)*<br>`1x` Resistor **`10 kΩ`** + `1x` Resistor **`18 kΩ`** *(divisor 5V->3.2V)*<br>`1x` Diodo **`1N5819`** *(ou `1N4007`)* + `1x` Capacitor **`100 nF`** cerâmico + `1x` Porta-fusível c/ fusível **`1A`** | R$ 3 – R$ 5 | Componentes básicos de balcão em qualquer loja de eletrônica. |

> 💡 **Dica de Ouro (Se quiser montar dentro da carcaça do próprio conector OBD2!):** Tanto o `Mini360` quanto o `L9637D` são minúsculos e cabem **dentro da capinha plástica do plugue OBD2 macho**, subindo apenas um cabinho fino de 4 vias (`+5V`, `GND`, `RX`, `TX`) direto até a telinha CYD no painel!

---

## 🔌 2. Esquema Elétrico Pino a Pino (Zero Solda na Placa CYD!)

A placa **CYD (`ESP32-2432S028R`)** possui atrás dela conectores brancos JST `1.25mm` de 4 pinos (`CN1` e `P1`):
- **Conector `CN1`** *(Pinos da esquerda p/ direita conforme serigrafia na placa)*:
  1. `GND`
  2. `IO22` -> Nosso **`KLINE_RX`** (`UART2 RX`)
  3. `IO27` -> Nosso **`KLINE_TX`** (`UART2 TX`)
  4. `3V3` *(não precisa ligar se alimentar o `L9637D` em 5V com divisor)*
- ** Alimentação `5.0V` da CYD**:
  - Você pode entrar com os `5.00V` regulados do `Mini360` **por um cabo USB (Micro-USB / USB-C)** ligado na lateral da CYD **OU** pelo conector traseiro **`P1`** (`Pino 1 = VIN 5V`, `Pino 4 = GND`).
  - ⚠️ **ATENÇÃO ANTES DE LIGAR NA TELA:** Se usar o `Mini360` ajustável, ligue-o primeiro em 12V fora da tela e gire o trimpot com chave philips medindo no multímetro até cravar **`5.00 V`**! Só conecte na CYD depois de calibrado!

### Tabela Completa de Ligações do Transceptor `L9637D` (8 Pinos)

| Pino do `L9637D` | Nome | Onde Ligar Exatamente |
| :---: | :---: | :--- |
| **Pino 1** | `RX` *(Saída p/ ESP32)* | Passa por resistor de **`10 kΩ` em série** até o **`IO22` (`CN1 Pino 2`)**, com um resistor de **`18 kΩ`** (ou `22 kΩ`) entre o `IO22` e o `GND` *(garante `3.2V` seguros no ESP32)* |
| **Pino 2** | `LO` | **Deixar livre (Não conectado)** |
| **Pino 3** | `VCC` *(Lógica 5V)* | Ligar na saída **`+5.0V`** do `Mini360` (+ capacitor cerâmico de **`100 nF`** entre Pino 3 e Pino 5 bem perto do CI) |
| **Pino 4** | `TX` *(Entrada vinda do ESP32)* | Ligar **direto** no **`IO27` (`CN1 Pino 3`)** *(o `L9637D` reconhece `> 2.0V` como nível alto TTL perfeitamente!)* |
| **Pino 5** | `GND` | Ligar no **`GND` comum**: `OBD2 Pinos 4 e 5` + `Mini360 IN-/OUT-` + `CYD CN1 Pino 1` |
| **Pino 6** | `K` *(Linha K 12V)* | Ligar no **`Pino 7` do Conector OBD2** **E** colocar o resistor pull-up de **`510 Ω (1/2W)`** entre este **Pino 6 (`K`)** e o **Pino 7 (`VS +12V`)** |
| **Pino 7** | `VS` *(+12V Automotivo)* | Ligar no **`Pino 16` do Conector OBD2 (+12V)** passando pelo **Fusível `1A` -> Diodo `1N5819`/`1N4007`** *(mesmo ponto que alimenta o `IN+` do `Mini360`)* |
| **Pino 8** | `LI` | Ligar no **`GND` (Pino 5)** *(evita entrada flutuante no comparador auxiliar)* |

### Diagrama de Blocos da Fiação

```
[ TOMADA OBD2 GOL G2 ]
  ├── Pino 16 (+12V) ──► [Fusível 1A] ──► [Diodo 1N5819] ─┬──► Mini360 (IN+) ──► Mini360 (OUT+ 5.00V) ─┬──► CYD USB 5V (ou P1 VIN)
  │                                                       │                                            └──► L9637D Pino 3 (VCC)
  │                                                       ├──► L9637D Pino 7 (VS)
  │                                                       └──► [Resistor 510Ω 1/2W] ──┐
  │                                                                                   │
  ├── Pino 7 (K-Line) ────────────────────────────────────────► L9637D Pino 6 (K) ────┘
  │
  └── Pinos 4 e 5 (GND) ──► GND Comum (Mini360 GND + L9637D Pinos 5 e 8 + CYD CN1 Pino 1)

[ SINAIS DIGITAIS (L9637D <--> CYD CONECTOR CN1) ]
  • CYD CN1 Pino 3 (IO27 TX) ─────────────────────────────► L9637D Pino 4 (TX)
  • L9637D Pino 1 (RX) ──► [10 kΩ] ─┬─────────────────────► CYD CN1 Pino 2 (IO22 RX)
                                    └──► [18 kΩ] ──► GND
```

---

## 💻 3. Como Gravar e Testar na Bancada (Mesmo Antes de Montar o Circuito!)

Assim que sua placa **CYD 2.8"** chegar pelo correio, você já pode plugá-la no USB do seu PC e testar tudo na hora usando o **Modo Demo** embutido:

1. Abra a pasta `c:\Users\davizeira\Documents\scanner-vw\firmware_cyd` no **VS Code** com a extensão **PlatformIO**.
2. Verifique qual versão física da CYD chegou:
   - **1 porta Micro-USB apenas (CYD clássica):** rode `pio run -e cyd_ili9341 -t upload`
   - **2 portas USB (USB-C + Micro-USB — CYD v3):** rode `pio run -e cyd_2usb_st7789 -t upload`
3. A tela vai ligar na hora! Toque na aba inferior **`2 FALHAS`** e depois toque no botão **`MODO DEMO`** — o painel inteiro ganha vida simulando a sua **`377906021FH` (`BOSCH MP9.0`)** com Shift-Light, Sonda Lambda oscilando, teste de DTC `00522` e sensor de luz noturno funcionando!
