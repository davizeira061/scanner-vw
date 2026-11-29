# 📱 OpenVAG Mobile OTG (Android + Cabo VAG KKL USB)

Transforma qualquer celular Android com **adaptador USB OTG** + seu **Cabo VAG KKL 409.1 (`CH340` ou `FTDI`)** em um **Cockpit Digital em Tempo Real e Scanner `KW1281` completo** — **custo zero de peças e zero solda!**

---

## ⚡ Como Baixar e Instalar o `.apk` (Sem Android Studio no PC)

O repositório já conta com o workflow automático [build-android-apk.yml](../.github/workflows/build-android-apk.yml):

1. Suba as alterações para o seu GitHub (`git add . && git commit -m "feat: OpenVAG Mobile Android OTG" && git push`).
2. Acesse a aba **Actions** em `https://github.com/davizeira061/scanner-vw/actions`.
3. Abra a execução **Build OpenVAG Android OTG APK** (~1m30s) e baixe o artefato **`OpenVAG-Mobile-OTG-APK`** direto pelo navegador do seu celular Android.
4. Extraia o `.zip` e toque em **`OpenVAG-Mobile-OTG.apk`** para instalar *(permita "Instalar apps desconhecidos" se o Android perguntar)*.

---

## 🔌 Como Usar no Gol G2 (`Bosch Motronic MP 9.0` — `377 906 021 FH`)

1. Espete o conector OBD2 do seu **Cabo KKL Azul** na tomada do Gol G2 e vire a chave (ou dê partida no motor).
2. Conecte a ponta USB do Cabo KKL no **Adaptador OTG** e plugue no celular Android.
3. O Android exibirá automaticamente o aviso: **"Abrir OpenVAG KKL para este dispositivo USB?"** → marque *"Sempre"* e toque em **OK**!
4. Em ~3 segundos o `5-baud slow init` sincroniza a `9600 bps`, acende a bolinha verde **ONLINE** com o Part Number `377 906 021 FH` e libera:
   - **🏎️ COCKPIT**: Shift-Light + RPM, Temp. Água `G62`, Tensão da Bateria, Sonda Lambda `G39` ao vivo, Tempo de Injeção e TPS `G69` (com alerta vermelho de superaquecimento, alternador baixo ou emergência `G62`).
   - **⚠️ FALHAS**: Leitura multi-bloco (Função `02`), dica de teste no multímetro para cada falha e limpeza com 1 toque (Função `05`).
   - **🔧 TBI 098**: Alinhamento de Borboleta no Grupo `098` (Função `04`) com trava de segurança (`0 RPM`).
   - **🧪 DEMO**: Simulador embutido para testar todas as telas fora do carro.
