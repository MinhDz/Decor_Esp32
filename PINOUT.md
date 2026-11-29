# SƠ ĐỒ ĐẤU NỐI CHÂN PHẦN CỨNG CHÍNH THỨC (HARDWARE PINOUT & SCHEMATIC)
## Dự án: Trạm Decor Bàn Làm Việc Thông Minh (ESP32-S3 Freeform Copper Sculpture)
**Phiên bản cấu hình:** Space OS v3.2.0 (Official Hardware Pinout)  
**Ngày cập nhật:** 05/10/2026

---

## 1. Danh sách linh kiện phần cứng tổng thể

1. **Vi điều khiển chính**: ESP32-S3 DevKitC-1 (Phiên bản N16R8: 16MB Flash, 8MB Octal PSRAM).
2. **Màn hình hiển thị**: Màn hình 2.4" TFT IPS SPI 240x320 (ST7789VW) chạy bus SPI tốc độ cao.
3. **Module Thẻ nhớ Micro SD**: Wemos D1 Mini SD Shield cắm áp lưng sau bo mạch ESP32.
4. **Loa Khuếch Đại I2S DAC**: Module MAX98357A (Cổng I2S1 độc lập hoàn toàn, công suất 3W).
5. **Micro Kỹ Thuật Số I2S**: Module INMP441 (Cổng I2S0 độc lập chuyên thu âm AI & XiaoZhi).
6. **Cối xay gió Cyberpunk**: Động cơ giảm tốc N20 và vòng LED cánh cối xay đấu song song qua mạch cầu H L298N Mini / MX1508.
7. **Đèn ống năng lượng sườn trạm**: 2 ống LED Edison filament dẻo 30x6mm ở 2 bên sườn (khung sườn cao 7.7cm): sườn TRÁI nối **GPIO 47**, sườn PHẢI nối **GPIO 21**, nối tiếp trở hạn dòng $47\,\Omega$, chung GND.
8. **Đèn dải tín hiệu mặt lưng**: 2 thanh LED nước chảy sao băng COB 3V tích hợp IC quét tự động, gắn đối xứng 2 bên dưới module SD, nối trực tiếp vào ESP32 (GPIO 38 và GPIO 18).
9. **Cảm biến môi trường**: Module SHT31 (Đo nhiệt độ và độ ẩm qua bus phần cứng I2C: SDA GPIO 8, SCL GPIO 9).
10. **Cảm biến chạm**: Module điện dung TTP223 (Chân SIG nối **GPIO 20** - Active HIGH, RTC_GPIO20 hỗ trợ đánh thức Deep Sleep khi chạm vỏ đồng).
11. **Bo nguồn & Bàn phím**: Key_pad (7 phím điều hướng thang trở 1 dây trên GPIO 3, kênh đọc trạng thái sạc High/Low từ Vin bo sạc MH-CD42 trên **GPIO 46**, kênh đo điện áp pin 18650 BAT_ADC trên **GPIO 2** qua cầu phân áp $100\,\text{k}\Omega / 100\,\text{k}\Omega$ thuộc ADC1_CH1, và tụ 2200µF chống sụt áp 5V).
12. **Đèn RGB Onboard**: WS2812 NeoPixel có sẵn trên kit ESP32-S3 (GPIO 48).

---

> [!CAUTION]
> **LƯU Ý ĐẶC BIỆT VỀ CHIP ESP32-S3 N16R8:**
> Tuyệt đối **KHÔNG SỬ DỤNG** các chân từ **GPIO 26 đến GPIO 37**! Các chân này được kết nối nội bộ cho 8MB Octal PSRAM và 16MB SPI Flash. Chân **GPIO 46** là chân *Input-Only* (chỉ nhận tín hiệu vào, không thể xuất HIGH/LOW).

---

## 2. Bảng phân bổ chân theo 2 hàng cắm vật lý (ESP32-S3 DevKitC-1)

Sơ đồ nhìn từ mặt trước khi cổng USB hướng lên trên:

### Hàng chân bên TRÁI (Header J1)

| Thứ tự | Ký hiệu Pin | GPIO | Kết nối ngoại vi | Chức năng chi tiết |
| :---: | :--- | :---: | :--- | :--- |
| 1 | 3V3 | - | Nguồn 3.3V | Cấp nguồn cho SHT31, TTP223, Mic INMP441 |
| 2 | 3V3 | - | Nguồn 3.3V | Dự phòng cấp nguồn |
| 3 | EN / RST | - | Nút Reset MCU | Nối nút reset cứng nếu cần |
| 4 | GPIO 4 | **4** | **Mic INMP441 SCK** | Xung nhịp bit thu âm (I2S0 BCLK) |
| 5 | GPIO 5 | **5** | **Mic INMP441 WS** | Xung chọn kênh thu âm (I2S0 WS / LRC) |
| 6 | GPIO 6 | **6** | **Mic INMP441 SD** | Dữ liệu giọng nói gửi về ESP32 (I2S0 Data IN) |
| 7 | GPIO 7 | **7** | **Màn hình ST7789 BLK** | Đèn nền LCD (Điều chỉnh độ sáng PWM 0..100%) |
| 8 | GPIO 15 | **15** | **Loa MAX98357A DIN** | **Dữ liệu âm thanh số ra loa (I2S1 Data OUT)** |
| 9 | GPIO 16 | **16** | **Loa MAX98357A BCLK** | **Xung nhịp bit phát loa (I2S1 Bit Clock)** |
| 10 | GPIO 17 | **17** | **Loa MAX98357A LRC** | **Xung chọn kênh phát loa (I2S1 Word Select)** |
| 11 | GPIO 18 | **18** | **LED Nước Chảy Phải (R)** | **Cực (+) Thanh LED sao băng bên PHẢI mặt lưng (qua trở $22\,\Omega$)** |
| 12 | GPIO 8 | **8** | **Cảm biến SHT31 SDA** | Dữ liệu I2C Data |
| 13 | GPIO 19 | **19** | **Cảm ứng Màn hình 2.4" T_DO (MISO)** | Chân dữ liệu SPI MISO từ chip cảm ứng XPT2046 về ESP32 (Độc lập hoàn toàn, không chung thẻ SD) |
| 14 | GPIO 20 | **20** | **Cảm biến Chạm TTP223** | Tín hiệu chạm Digital SIG (Active HIGH), RTC_GPIO20 hỗ trợ đánh thức Deep Sleep |
| 15 | GPIO 3 | **3** | **Bàn phím KEY_ADC** | Đọc cụm thang điện trở 7 nút (ADC1_CH2) |
| 16 | GPIO 46 | **46** | **Trạng Thái Sạc Vin MH-CD42** | Đọc trạng thái High/Low sạc pin từ Vin MH-CD42 (HIGH: Đang sạc, LOW: Không sạc, Input-Only) |
| 17 | GPIO 9 | **9** | **Cảm biến SHT31 SCL** | Xung nhịp I2C Clock |
| 18 | GPIO 10 | **10** | **Màn hình ST7789 RST** | Reset phần cứng LCD |
| 19 | GPIO 11 | **11** | **Màn hình ST7789 SCK** | SPI Clock (SCL) |
| 20 | GPIO 12 | **12** | **Màn hình ST7789 MOSI** | SPI Data Out (SDA / SDI) |
| 21 | GPIO 13 | **13** | **Màn hình ST7789 DC** | SPI Data / Command |
| 22 | GPIO 14 | **14** | **Màn hình ST7789 CS** | SPI Chip Select LCD |

---

### Hàng chân bên PHẢI (Header J3)

| Thứ tự | Ký hiệu Pin | GPIO | Kết nối ngoại vi | Chức năng chi tiết |
| :---: | :--- | :---: | :--- | :--- |
| 1 | GND | - | Mass chung | Khung sườn đồng 1.2mm |
| 2 | GPIO 43 | 43 | UART0 TXD | Serial Monitor / Nạp code (CH343) |
| 3 | GPIO 44 | 44 | UART0 RXD | Serial Monitor / Nạp code (CH343) |
| 4 | GPIO 1 | **1** | **Cối Xay Gió IN1** | PWM điều tốc Motor N20 & Vành đèn cánh cối xay |
| 5 | GPIO 2 | **2** | **Đo điện áp Pin BAT_ADC** | Đọc điện áp pin 18650 qua cầu phân áp $100\,\text{k}\Omega / 100\,\text{k}\Omega$ (ADC1_CH1, không xung đột WiFi) |
| 6 | GPIO 42 | **42** | **Thẻ Micro SD SCK** | SPI Clock thẻ nhớ SD |
| 7 | GPIO 41 | **41** | **Thẻ Micro SD MISO** | SPI Data In từ thẻ nhớ SD về ESP32 |
| 8 | GPIO 40 | **40** | **Thẻ Micro SD MOSI** | SPI Data Out từ ESP32 ghi vào thẻ nhớ SD |
| 9 | GPIO 39 | **39** | **Thẻ Micro SD CS** | Chip Select thẻ nhớ SD |
| 10 | GPIO 38 | **38** | **LED Nước Chảy Trái (L)** | **Cực (+) Thanh LED sao băng bên TRÁI mặt lưng (qua trở $22\,\Omega$)** |
| 11-13 | GPIO 35-37 | - | *BỎ TRỐNG* | **CẤM DÙNG** (Nội bộ Octal PSRAM / SPI Flash) |
| 14 | GPIO 0 | 0 | Boot Pin | Để hở / Nút BOOT |
| 15 | GPIO 45 | **45** | **Chân Cảm Ứng Màn Hình 2.4" / Dự Phòng I/O** | Chân ngắt INT/IRQ hoặc CS nâng cấp màn hình cảm ứng 2.4" (Chân I/O tự do hoàn toàn) |
| 16 | GPIO 48 | **48** | **RGB WS2812 Onboard** | Đèn LED đa sắc RGB tích hợp sẵn trên mạch |
| 17 | GPIO 47 | **47** | **Cặp LED Ống Edison Trái (L)** | Cực (+) Cặp LED Edison sườn TRÁI qua trở $47\,\Omega$ (PWM CH4, 11 hiệu ứng) |
| 18 | GPIO 21 | **21** | **Cặp LED Ống Edison Phải (R)** | Cực (+) Cặp LED Edison sườn PHẢI qua trở $47\,\Omega$ (PWM CH5, 11 hiệu ứng) |
| 19 | NC / GND | - | Mass chung | - |
| 20 | GND | - | Mass chung | Nối sườn trạm kiềng đồng |
| 21 | 5V | - | Nguồn VIN 5V | Nhận nguồn 5V từ cổng Type-C hoặc bo sạc pin |
| 22 | GND | - | Mass chung | Nối mass chung hệ thống |

---

## 3. Chi tiết các cụm ngoại vi đặc biệt

### A. Hệ thống Âm thanh Kép I2S (MAX98357A & INMP441 Độc Lập)
Việc tách riêng biệt cụm chân I2S cho Loa và Mic giúp ESP32-S3 chạy **Full Duplex** (vừa thu âm vừa phát loa cùng lúc, sample rate độc lập hoàn toàn):
- **Cụm Thu Âm Mic INMP441 (I2S0)**:
  - `BCLK`: GPIO 4
  - `WS`  : GPIO 5
  - `SD`  : GPIO 6
  - `L/R` : Nối GND (Kênh Trái Mono)
- **Cụm Phát Loa MAX98357A DAC (I2S1)**:
  - `DIN` : GPIO 15
  - `BCLK`: GPIO 16
  - `LRC` : GPIO 17
  - `GAIN`: Nối GND (Mức khuếch đại chuẩn 9dB, âm trong trẻo, không vỡ tiếng)
  - `SD_MODE`: Thả nổi hoặc nối 3.3V (Kích hoạt stereo mix)
  - *Ưu điểm layout*: Ba chân **15 - 16 - 17** nằm liên tiếp nhau trên hàng chân trái, cắm jumper thẳng 1 hàng không bị chéo dây.

---

### B. Cụm Đèn Decor Trạm Không Gian
1. **2 Ống LED Edison $30\,\text{mm}$ ở 2 mặt bên sườn ($7.7\,\text{cm}$)**:
   - Nối chung GND vào khung sườn đồng.
   - Cực dương (+) mỗi ống nối qua 1 điện trở hạn dòng $47\,\Omega$.
   - Điều khiển băm xung PWM mượt mà trên **`GPIO 47`** (sườn TRÁI) và **`GPIO 21`** (sườn PHẢI) với tần số 5000Hz (dòng chỉ $\approx 10.6\,\text{mA}$ mỗi ống, an toàn tuyệt đối).
   - Hỗ trợ 11 chế độ hiệu ứng ánh sáng (Lò phản ứng, Ngọn nến lung linh, Nhịp tim Cyber, Sấm sét, Thở lệch pha, Năng lượng sạc...) có thể điều chỉnh độc lập hoặc đồng bộ trực tiếp từ giao diện Web.
   - Dây cấp cực (+) sử dụng dây đồng tráng men cách điện $0.1\,\text{mm}$ dán ẩn sau thanh đồng $1.2\,\text{mm}$.
2. **2 Thanh LED nước chảy sao băng mặt lưng (COB 3V tích hợp IC quét)**:
   - Vị trí: Đặt đối xứng hai bên bên dưới khe thẻ Micro SD ở mặt lưng trạm.
   - Nối chung GND vào khung đồng.
   - Thanh bên Trái: Cực (+) nối vào **`GPIO 38`** qua điện trở hạn dòng **$22\,\Omega$**.
   - Thanh bên Phải: Cực (+) nối vào **`GPIO 18`** qua điện trở hạn dòng **$22\,\Omega$**.
   - Dòng điện được ghim ở mức an toàn $\approx 18\,\text{mA}$, bảo vệ an toàn tuyệt đối cho cổng GPIO ESP32-S3!

---

### C. Cối xay gió Cyberpunk N20
- Động cơ N20 và vành đèn LED trên cánh cối xay đã được đấu song song vào ngõ ra OUT1 của module L298N Mini / MX1508.
- Chân điều khiển: Duy nhất **`GPIO 1`** nối vào IN1 (PWM tần số cao 5000Hz, hỗ trợ điều tốc mềm 0..100% từ Web).
- Toàn bộ dây từ ESP32 xuống mạch cối xay ở chân tháp chỉ còn duy nhất **1 đường tín hiệu GPIO 1** và đường nguồn.

---

### D. Bo Nguồn MH-CD42 & Bàn Phím Key_pad (`hardware/Key_pad`)
- **`GPIO 3` (KEY_ADC)**: Đọc thang điện trở 7 phím bấm (Up, Down, Left, Right, OK, Menu, Exit) với 1 dây tín hiệu duy nhất kết hợp trở kéo lên $10\,\text{k}\Omega$ lên 3.3V và tụ lọc nhiễu $100\,\text{nF}$ (kênh ADC1_CH2). Phím bấm sử dụng footprint nút nhấn xúc giác 2 chân (`CustomLib:SW_TactPush_6x6x5mm_2Pin_P4.5mm`).
  
  **Bảng thông số thang điện trở và ngưỡng nhận diện chuẩn:**

  | Nút bấm | Ký hiệu | Trở nhánh xuống GND | Điện áp chuẩn (3.3V) | Điện áp đo thực tế | Ngưỡng nhận diện ADC (KeypadDriver) |
  | :--- | :---: | :---: | :---: | :---: | :---: |
  | **SW2 (OK)** | OK | $0\,\Omega$ (GND) | $0.00\,\text{V}$ | $0.00\,\text{V}$ | $0 - 125\,\text{mV}$ ($< 0.13\,\text{V}$) |
  | **SW3 (UP)** | UP | $1.0\,\text{k}\Omega$ | $0.30\,\text{V}$ | $\approx 0.28\,\text{V}$ | $135 - 450\,\text{mV}$ ($0.14 - 0.45\,\text{V}$) |
  | **SW4 (DOWN)** | DN | $2.2\,\text{k}\Omega$ | $0.59\,\text{V}$ | $\approx 0.58\,\text{V}$ | $460 - 820\,\text{mV}$ ($0.46 - 0.82\,\text{V}$) |
  | **SW5 (LEFT)** | LF | $4.7\,\text{k}\Omega$ | $1.05\,\text{V}$ | $\approx 1.03\,\text{V}$ | $830 - 1340\,\text{mV}$ ($0.83 - 1.34\,\text{V}$) |
  | **SW6 (RIGHT)** | RT | $10\,\text{k}\Omega$ | $1.65\,\text{V}$ | $\approx 1.63\,\text{V}$ | $1350 - 1900\,\text{mV}$ ($1.35 - 1.90\,\text{V}$) |
  | **SW7 (MENU)** | MN | $20\,\text{k}\Omega$ | $2.20\,\text{V}$ | $\approx 2.18\,\text{V}$ | $1910 - 2320\,\text{mV}$ ($1.91 - 2.32\,\text{V}$) |
  | **SW8 (EXIT)** | EX | $47\,\text{k}\Omega$ | $2.72\,\text{V}$ | $\approx 2.65\,\text{V}$ | $2330 - 2850\,\text{mV}$ ($2.33 - 2.85\,\text{V}$) |
  | **Thả tay (Nhả phím)** | NONE | Hở mạch ($\infty$) | $3.30\,\text{V}$ | $\approx 3.27\,\text{V}$ | $\ge 2880\,\text{mV}$ ($> 2.88\,\text{V}$) |
- **`GPIO 46` (CHG_STAT / Vin MH-CD42)**: Đọc trạng thái High/Low từ chân ngõ vào Vin của module sạc xả tự ngắt MH-CD42 (qua cầu phân áp an toàn $10\,\text{k}\Omega / 15\,\text{k}\Omega$ để hạ $5\,\text{V} \to 3.0\,\text{V}$). Logic:
  - **HIGH ($\approx 3.0\,\text{V}$)**: Đang cắm nguồn sạc USB (Vin có 5V $\to$ Trạng thái: Đang Sạc).
  - **LOW ($0\,\text{V}$)**: Đã rnút sạc (Vin = 0V $\to$ Trạng thái: Không sạc / Đang chạy pin Lithium).
  - GPIO 46 là chân Input-Only chuyên dụng, cực kỳ an toàn và ổn định.
- **`GPIO 2` (BAT_ADC)**: Đọc điện áp pin Lithium 18650 qua cầu phân áp $100\,\text{k}\Omega / 100\,\text{k}\Omega$ và tụ lọc $100\,\text{nF}$ (kênh ADC1_CH1, tỉ lệ chia 1/2, ngõ vào $1.5\,\text{V} - 2.1\,\text{V}$). Khối ADC1 hoạt động hoàn toàn độc lập, không bị nhiễu hay xung đột khi hệ thống bật thu phát sóng WiFi.
- **`GPIO 20` (TOUCH_PAD)**: Tín hiệu chạm Digital SIG từ cảm biến điện dung TTP223 (Active HIGH, RTC_GPIO20). Hỗ trợ đánh thức hệ thống từ Deep Sleep và tương tác chạm đổi hiệu ứng đèn decor / chuyển bài nhạc / đánh thức XiaoZhi.
- **Tụ dập xung $2200\,\mu\text{F} / 16\,\text{V}$ (C_5V)**: Mắc song song trực tiếp trên đường nguồn $+5\,\text{V}$ và GND sau công tắc nguồn `SW_PWR`, chống sụt áp tức thời (anti-brownout) khi hệ thống khởi động WiFi/Bluetooth, chạy loa MAX98357A ở mức âm lượng cao hoặc bật động cơ cối xay gió.

---

### E. Cấu hình Nâng Cấp Màn Hình 2.4" Cảm Ứng (Touch Screen Upgrade)
Khi nâng cấp từ màn hình ST7789 thường sang **màn hình 2.4" có lớp cảm ứng (Capacitive / Resistive Touch Screen)**, chân **`GPIO 45`** (Header J3 chân 15 - Chân I/O tự do hoàn toàn) được chỉ định làm chân tín hiệu cảm ứng:
- **Chuẩn cảm ứng I2C (ví dụ chip CST816S, FT6236, FT5436)**:
  - `SDA`: Nối chung vào Bus I2C phần cứng trên **`GPIO 8`** (đã có pull-up cùng SHT31).
  - `SCL`: Nối chung vào Bus I2C phần cứng trên **`GPIO 9`**.
  - `INT / IRQ`: Nối vào **`GPIO 45`** (tín hiệu ngắt khi phát hiện chạm hoặc vuốt cử chỉ).
  - `RST`: Nối chung chân Reset LCD **`GPIO 10`** hoặc treo lên 3.3V.
- **Chuẩn cảm ứng SPI (ví dụ chip XPT2046 trên màn hình FEIYANG ST7789V 2.4" 240x320)**:
  - `T_CLK`: Dùng chung SPI Clock **`GPIO 11`**.
  - `T_DIN` (MOSI): Dùng chung SPI MOSI **`GPIO 12`**.
  - `T_DO` (MISO): Nối vào **`GPIO 19`** (Header J1 chân 13, chân I/O tự do độc lập hoàn toàn, không đụng thẻ SD).
  - `T_CS` / `T_IRQ`: Nối vào **`GPIO 45`** (tín hiệu Chip Select hoặc ngắt chạm).
  - **Quy tắc hiệu chuẩn góc nhìn màn hình dọc (Portrait Orientation)**:
    - Màn hình dựng dọc với hàng chân cắm vật lý nằm ở phía TRÊN (hiển thị nội dung từ phía dưới lên đỉnh hàng chân).
    - Cấu hình ma trận tọa độ chuẩn: **`SwapXY = false`**, **`InvertX = true`**, **`InvertY = true`**.
    - Dải ADC hiệu chuẩn: X[250..3850], Y[250..3850], tự động lọc nhiễu jitter và chặn hoàn toàn hiện tượng chạm ảo / lệch vị trí con trỏ.
- *Ưu điểm layout*: Sử dụng chân tự do **`GPIO 45`** giúp bảo toàn nguyên vẹn chân **`GPIO 47`** cho **Cặp LED Ống Edison Trái** và **`GPIO 21`** cho **Cặp LED Edison Phải**, không gây bất kỳ xung đột nào với các hiệu ứng ánh sáng của trạm.

---

## 4. Sơ đồ khối kiến trúc phần cứng (Hardware Architecture)

```mermaid
flowchart TD
    subgraph ESP32["ESP32-S3 DevKitC-1 (N16R8)"]
        direction TB

        subgraph SPI_LCD["Màn Hình SPI ST7789 (2.4 inch Hỗ Trợ Cảm Ứng)"]
            TFT_MOSI["GPIO 12 (MOSI)"]
            TFT_SCK["GPIO 11 (SCK)"]
            TFT_DC["GPIO 13 (DC)"]
            TFT_CS["GPIO 14 (CS)"]
            TFT_RST["GPIO 10 (RST)"]
            TFT_BL["GPIO 7 (PWM Backlight)"]
            TFT_TOUCH["GPIO 45 (Touch INT / IRQ / CS)"]
        end

        subgraph SPI_SD["Thẻ Nhớ Micro SD (Shield Mặt Sau)"]
            SD_MOSI["GPIO 40 (MOSI)"]
            SD_MISO["GPIO 41 (MISO)"]
            SD_SCK["GPIO 42 (SCK)"]
            SD_CS["GPIO 39 (CS)"]
        end

        subgraph AUDIO_DUAL["Âm Thanh Kép Độc Lập"]
            I2S1_LOA["I2S1 Loa MAX98357A:\nDIN (15), BCLK (16), LRC (17)"]
            I2S0_MIC["I2S0 Mic INMP441:\nSCK (4), WS (5), SD (6)"]
        end

        subgraph DECOR_LIGHTS["Cối Xay & Đèn Decor"]
            WINDMILL["GPIO 1 (PWM): Motor N20 & Vành LED (L298N IN1)"]
            EDISON_L["GPIO 47 (PWM): Ống LED Edison Sườn Trái (Trở 47Ω)"]
            EDISON_R["GPIO 21 (PWM): Ống LED Edison Sườn Phải (Trở 47Ω)"]
            FLOW_L["GPIO 38: Thanh LED Nước Chảy Lưng Trái"]
            FLOW_R["GPIO 18: Thanh LED Nước Chảy Lưng Phải"]
        end

        subgraph SENSORS_INPUT["Cảm Biến & Bàn Phím & Giám Sát Nguồn"]
            I2C_SHT["GPIO 8 (SDA), GPIO 9 (SCL): Cảm Biến SHT31"]
            TOUCH_PAD["GPIO 20 (RTC): Cảm Biến Chạm Điện Dung TTP223"]
            BAT_PIN["GPIO 2 (ADC1_CH1): Đo Điện Áp Pin BAT_ADC"]
            KEYPAD_IN["GPIO 3 (ADC1_CH2): Bàn Phím 7 Nút 1 Dây"]
            CHG_IN["GPIO 46 (Input-Only): Trạng Thái Sạc Vin MH-CD42 (High/Low)"]
            RGB_ON["GPIO 48: WS2812 RGB Onboard"]
        end
    end

    subgraph HARDWARE_MODULES["Khối Linh Kiện Ngoại Vi"]
        ST7789["Màn hình 2.4 IPS ST7789"]
        MICRO_SD["Thẻ Micro SD FAT32"]
        MAX98357["Loa 3W qua MAX98357A DAC"]
        INMP441_DEV["Micro số INMP441"]
        L298N_DEV["Module Cầu H L298N / MX1508"]
        MOTOR_FAN["Động cơ Cối Xay N20 + LED Vòng"]
        TUBE_EDISON["2 Ống LED Edison 30mm (Sườn 7.7cm)"]
        FLOW_STRIPS["2 Thanh LED Nước Chảy Sao Băng (Mặt Lưng)"]
        SHT31_DEV["Cảm Biến Nhiệt/Ẩm SHT31"]
        TTP223_DEV["Phím Chạm TTP223 Vỏ Đồng"]
        KEY_BOARD["Bo Keypad 7 Phím & Pin 18650"]
    end

    SPI_LCD ==> ST7789
    SPI_SD ==> MICRO_SD
    I2S1_LOA --> MAX98357
    INMP441_DEV --> I2S0_MIC
    WINDMILL --> L298N_DEV --> MOTOR_FAN
    EDISON_L --> TUBE_EDISON
    EDISON_R --> TUBE_EDISON
    FLOW_L --> FLOW_STRIPS
    FLOW_R --> FLOW_STRIPS
    I2C_SHT <===> SHT31_DEV
    TTP223_DEV --> TOUCH_PAD
    KEY_BOARD --> KEYPAD_IN
    KEY_BOARD --> BAT_PIN
    KEY_BOARD --> CHG_IN
```

---

## 5. Kinh nghiệm thi công mạch Freeform Circuit Sculpture

1. **Khung sườn chịu lực và đường Mass (GND)**:
   - Dùng thanh đồng nguyên khối đường kính **$1.2\,\text{mm}$**.
   - Toàn bộ cực âm (GND) của màn hình, thẻ nhớ, LED Edison, LED nước chảy, cảm biến và module âm thanh đều được hàn trực tiếp vào khung sườn đồng này để tạo mặt phẳng tiếp địa vững chắc và giải nhiệt cho linh kiện.
2. **Kỹ thuật giấu dây tàng hình**:
   - Dùng dây đồng tráng men cách điện đường kính siêu nhỏ **$0.1\,\text{mm}$** (dây quấn biến áp).
   - Luồn hoặc dán áp sát sợi dây $0.1\,\text{mm}$ vào mặt sau của thanh đồng $1.2\,\text{mm}$. Dưới góc nhìn trực diện, người xem chỉ thấy các thanh đồng uốn lượn phong cách Cyberpunk mà không hề thấy dây điện.
3. **Chống nhiễu I2S & nguồn sụt áp**:
   - Chân nguồn 5V của MAX98357A nên lấy từ chân VBUS/5V của ESP32 và có tụ hóa $100\,\mu\text{F} - 220\,\mu\text{F}$ lọc nguồn tại chỗ để âm bass căng và không gây sập cổng USB.
   - Ba dây I2S của MAX98357A (GPIO 15, 16, 17) và ba dây Mic INMP441 (GPIO 4, 5, 6) chạy theo 2 hướng khác nhau, tránh song song sát nhau để tránh hiện tượng dội âm (acoustic echo).

