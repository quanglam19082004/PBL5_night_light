# Wukong Smart Night Light (PBL5)

Hệ thống đèn ngủ thông minh **Wukong Smart Night Light** xây dựng trên vi điều khiển **ESP32-C3** (ESP-IDF v6.1-beta1), tích hợp dây **60 LED WS2812B**, màn hình **TFT ST7789 240x240**, nền tảng đám mây thuần **ESP RainMaker Cloud (MQTT over TLS)** (điều khiển từ xa, lập lịch, cập nhật **OTA using Topics** + tự động Rollback), tối ưu năng lượng **Light Sleep**, giám sát từ xa **ESP Insights**, và ứng dụng đồng hành **Wukong** trên Android (`com.wukong.smartlight`).

---

## 1. Tổng quan tính năng

- **Chiếu sáng thông minh WS2812B (60 LED, GPIO 10):** Hiệu chỉnh đường cong Gamma bậc 2 mượt mà (`DEFAULT_BRIGHTNESS = 25%` khi khởi động), hỗ trợ 5 chế độ (`Manual`, `Warm Sleep`, `Breathing`, `Rainbow`, `Reading`) và 2 nút nhấn vật lý dùng `espressif/button` v4.x Power Save (đánh thức từ Automatic Light Sleep bằng ngắt GPIO mức LOW, không polling 5ms khi nhàn rỗi):
  - **Nút nhấn vật lý điều khiển R13-507 (`GPIO 1`, Active LOW, pull-up nội, debounce 20 ms):** Nhấn đơn (Single Click) bật/tắt đèn; nhấn đúp (Double Click) đổi màu vòng tròn 7 màu và đưa `Scene` về `Manual`; nhấn giữ (Hold) dimming tăng/giảm độ sáng liên tục 10–100%.
  - **Nút nhấn vật lý Reset (`GPIO 3`, Active LOW, pull-up nội):**
    - **Nhấn đơn (Single Click, khi chưa kết nối ESP RainMaker Cloud):** Chuyển qua lại giữa màn hình **Mã QR** (`DISP_STATE_QR`) và màn hình **Đồng hồ offline** (`DISP_STATE_CLOCK`) để điều khiển đèn độc lập bằng nút `GPIO 1` mà **không xóa payload QR** và **không tắt BLE Provisioning**; tự động bỏ qua khi đã kết nối RainMaker hoặc đang OTA.
    - **Giữ 3 giây rồi thả:** **Wi-Fi Reset** (`esp_rmaker_wifi_reset`, quay về BLE Provisioning).
    - **Giữ 8 giây:** Đẩy log ESP Insights (`esp_insights_send_data()` + chờ 5 giây) rồi **Factory Reset** (`esp_rmaker_factory_reset`).
- **Kết nối thuần ESP RainMaker Cloud (MQTT over TLS):** Tối ưu heap TLS bằng mbedTLS Dynamic Buffer (`CONFIG_MBEDTLS_DYNAMIC_BUFFER=y`, Certificate Bundle đầy đủ) và Assisted Claiming. Không sử dụng Local Control (HTTP/mDNS).
- **Cập nhật OTA từ xa (OTA using Topics + Rollback):** Hỗ trợ cập nhật firmware qua ESP RainMaker Dashboard (`ota_0`/`ota_1`, 1.920 KB/slot), hiển thị giao diện tiến trình `DISP_STATE_OTA` trên ST7789, tự giữ khóa `ESP_PM_APB_FREQ_MAX` khi tải và bật `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` để tự quay lui nếu bản mới lỗi.
- **Màn hình TFT ST7789 240x240 SPI (Driver thuần `esp_lcd`, không LVGL):**
  - Tự động vẽ mã QR cấp phát BLE (`DISP_STATE_QR` / `DISP_STATE_PROVISIONING`) kèm tên thiết bị `PROV_xxxx`.
  - Màn hình chờ kết nối Wi-Fi / đồng bộ SNTP (`DISP_STATE_CONNECTING`, tự restart SNTP ngay khi có IP và retry mỗi 15s nếu chưa đồng bộ).
  - Giao diện đồng hồ giờ Việt Nam `UTC+7` (`DISP_STATE_CLOCK`) hiển thị giờ/ngày, trạng thái Wi-Fi, Night Mode, trạng thái đèn (`ON/OFF`, `BRI %`, thanh sáng, ô màu RGB, `SCN`) và bộ đếm ngược `TIMER`. Khi chưa có mạng hoặc chưa đồng bộ SNTP, tự hiển thị `--:--` kèm nhãn trạng thái `OFFLINE` / `NO CLOUD` sạch sẽ (không bị treo màn hình chờ).
  - Giao diện theo dõi tiến trình cập nhật firmware qua mạng (`DISP_STATE_OTA`).
- **Tối ưu năng lượng (Power Management + Light Sleep):** DFS (`80 MHz` max / `10 MHz` min), Wi-Fi Modem Sleep, Automatic Light Sleep (`CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`). Tự giữ/nhả khóa `ESP_PM_APB_FREQ_MAX` theo trạng thái bật/tắt đèn và OTA; khi đèn tắt hoặc bật `Screen Night Mode`, hạ PWM nền ST7789 xuống 10% và giãn chu kỳ refresh đồng hồ lên 60 giây/lần.
- **Giám sát ESP Insights & Core Dump:** Tự động đẩy Crash Core Dump lưu Flash (64 KB), Log v2 3 cấp độ (`ESP_DIAG_EVENT`, `ESP_DIAG_LOGW`, `ESP_DIAG_LOGE`), `heap_metrics`, `wifi_metrics`, Custom Metric `Power_Lock_State` (`wukong.pm`) và 5 Custom Variables trong nhóm `Wukong` (`Scene`, `Power`, `Brightness (%)`, `Sleep Timer (min)`, `Screen Night Mode`).
- **Android Companion App (`Wukong`):** Tùy biến từ `esp-rainmaker-android`, hỗ trợ đăng nhập RainMaker/Google, quét QR BLE Provisioning, điều khiển màu/độ sáng, chọn `Scene`, hẹn giờ `Sleep Timer` và bật `Screen Night Mode`.

---

## 2. Cấu trúc thư mục Repository

```text
PBL5_night_light/
├── .gitignore
├── README.md
├── device_firmware/
│   ├── components/                     # 6 component cục bộ cần thiết cho firmware (espressif/button v4.x & espressif/mdns lấy từ Registry)
│   │   ├── app_insights/               # Tích hợp ESP Insights transport MQTT
│   │   ├── app_storage/                # Khởi tạo phân vùng NVS & factory NVS
│   │   ├── app_wifi/                   # BLE/SoftAP provisioning + QR payload callback + MAC PoP fallback
│   │   ├── led_strip/                  # Driver RMT cho WS2812B
│   │   ├── light_driver/               # Lớp điều khiển dây LED WS2812B
│   │   └── qrcode/                     # Thư viện sinh ma trận QR Code
│   └── wukong_smart_light/             # Project firmware chính (ESP-IDF v6.1-beta1)
│       ├── CMakeLists.txt
│       ├── dependencies.lock
│       ├── partitions.csv              # nvs, otadata, phy_init, fctry, ota_0(0x1E0000), ota_1(0x1E0000), coredump(64KB)
│       ├── sdkconfig.defaults          # Cấu hình chuẩn: 4MB Flash, PM Light Sleep, -Os, BLE, mbedTLS dynamic, OTA Rollback, Insights
│       └── main/
│           ├── CMakeLists.txt
│           ├── idf_component.yml         # Khai báo espressif/esp_insights, espressif/button (^4.0.0), espressif/mdns (^1.9.0)
│           ├── server.crt              # CA cert cho HTTPS OTA
│           ├── include/
│           │   ├── app_priv.h
│           │   └── board_esp32c3_devkitc.h
│           ├── app_state.h / .c        # Shared State (wukong_state_t), xStateMutex, xLightCmdQueue, xSysEventGroup
│           ├── app_driver.c            # Control/Reset button Power Save producers + light_ctrl_task (WS2812B, animations, Sleep Timer)
│           ├── app_display.h / .c      # ST7789 SPI Gatekeeper + LEDC Backlight + 4-state UI + QR/Clock offline toggle
│           ├── app_pm.c                # Dynamic Frequency Scaling, Light Sleep lock & metric Power_Lock_State
│           └── app_main.c              # RainMaker node/params, SNTP time.google.com, OTA topics/PM, Insights Metrics & Variables
└── android_app/                        # Mã nguồn Android Studio (App Wukong)
    ├── build.gradle
    ├── settings.gradle
    ├── gradle.properties
    └── app/
        ├── build.gradle                # applicationId "com.wukong.smartlight", appName "Wukong"
        ├── google-services.json.template
        └── src/
```

---

## 3. Phần cứng & Sơ đồ nối chân GPIO (ESP32-C3)

Đối chiếu trực tiếp từ `device_firmware/wukong_smart_light/main/app_display.h`, `app_priv.h`, `app_driver.c` và `board_esp32c3_devkitc.h`:

| Thiết bị ngoại vi | Tín hiệu | GPIO ESP32-C3 | Ghi chú cấu hình |
| :--- | :--- | :---: | :--- |
| **Dây LED WS2812B (60 LEDs)** | `DIN` (RMT) | **GPIO 10** | `WS2812_LED_COUNT = 60`, RMT XTAL `10 MHz`, Gamma bậc 2, nên cấp nguồn 5V đủ dòng nếu chạy sáng cao |
| **Nút nhấn vật lý R13-507** | `CTRL_BTN` | **GPIO 1** | `Active LOW = 0` (nối `GPIO 1` <-> `GND`), pull-up nội, debounce `20 ms`, Power Save GPIO Wakeup |
| **Nút nhấn vật lý Reset** | `RESET_BTN` | **GPIO 3** | `Active LOW = 0`, pull-up nội, 1x `QR ↔ Clock` (khi chưa kết nối Cloud) / 3s Wi-Fi Reset / 8s Factory Reset |
| **TFT ST7789 240x240 (`SPI2_HOST`)** | `SCLK` | **GPIO 4** | Xung clock SPI `20 MHz` (`DISP_SPI_CLK_HZ`) |
| **TFT ST7789 240x240 (`SPI2_HOST`)** | `MOSI` (SDA) | **GPIO 5** | Dữ liệu SPI, DMA strip buffer `240 × 16 px = 7,68 KB` |
| **TFT ST7789 240x240** | `RST` | **GPIO 6** | Hardware Reset |
| **TFT ST7789 240x240** | `DC` | **GPIO 7** | Data / Command select |
| **TFT ST7789 240x240** | `CS` | **GPIO 8** | Có thể đặt `#define DISP_PIN_CS -1` nếu module không có CS (tự chuyển SPI Mode 3) |
| **TFT ST7789 Backlight** | `BLK` | **GPIO 9** | LEDC PWM 5 kHz, 10-bit (`RC_FAST_CLK` giữ sáng ổn định khi Light Sleep, Night Mode = 10%) |

> **Lưu ý phần cứng ESP32-C3 Strapping Pins:** `GPIO 8` (`CS`) và `GPIO 9` (`BLK`) là hai chân strapping của ESP32-C3 (không được kéo xuống mức LOW ở thời điểm boot để tránh kẹt chế độ Download ROM; các chân `CS`/`BLK` trên module ST7789 thông thường có trở kháng cao hoặc pull-up nhẹ).
>
> **Macro tinh chỉnh nhanh màn hình trong `main/app_display.h`:**
> - `DISP_LCD_INVERT_COLOR` (`1`): Đảo màu IPS ST7789 (đặt `0` nếu màu bị âm bản).
> - `DISP_LCD_COLOR_BGR` (`0`): Đặt `1` để chuyển `LCD_RGB_ELEMENT_ORDER_BGR` nếu màu vàng/cam bị tráo sang xanh dương.
> - `DISP_ROTATE_180` (`0`): Đặt `1` để xoay ngược 180° (đưa hàng chân cắm xuống đế đèn), tự động bật `mirror(true, true)` và bù `y_gap = 80`.

### Vỏ đèn 3D (3D Enclosure — Voronoi Lamp)

- **Mẫu gốc Thingiverse:** [Voronoi Lamp — Thingiverse #584714](https://www.thingiverse.com/thing:584714)
- **Thông số in 3D khuyến nghị:**
  - **Hướng đặt mẫu:** Xoay thẳng đứng trên bàn in.
  - **Kích thước:** Thu phóng (scale) chiều cao khoảng **180 – 200 mm** để vừa cụm ESP32-C3 + lõi cuốn dây 60 LED WS2812B + khe gắn màn hình ST7789 và 2 nút nhấn ở phần đế.
  - **Vật liệu:** Nhựa **PLA** hoặc **PETG** màu **trắng / trắng sữa / trong mờ (translucent)** giúp tán xạ ánh sáng đều và xuyên sáng đẹp.
  - *Lưu ý:* Các file `.stl` có dung lượng lớn nên không được lưu trực tiếp trong repository Git để giữ repo gọn nhẹ.

---

## 4. Kiến trúc Firmware (FreeRTOS)

```mermaid
flowchart LR
    BTN["Control Button R13<br/>(GPIO 1, Active LOW, Wakeup)"] -->|Push command| Q["xLightCmdQueue<br/>(Queue 16 items)"]
    RST["Reset Button<br/>(GPIO 3: 1x QR/Clock, 3s/8s)"] -->|Toggle QR/Clock or Reset| Q
    RMAK["RainMaker write_cb<br/>(Cloud MQTT over TLS)"] -->|Push command| Q
    Q --> LCT["light_ctrl_task<br/>(WS2812B 60 LEDs GPIO 10,<br/>Gamma, Breathing, Rainbow, Timer, PM)"]
    LCT <-->|xStateMutex| ST["wukong_state_t<br/>+ xSysEventGroup"]
    LCT -->|Report changes| CLOUD["ESP RainMaker Cloud<br/>(MQTT + OTA + Insights)"]
    LCT -->|xTaskNotifyGive / toggle_qr_clock| DT["display_task<br/>(SPI2 Gatekeeper)"]
    EVT["ESP Events<br/>(Prov / Wi-Fi / IP / MQTT / OTA / SNTP)"] -->|xTaskNotifyGive| DT
    ST -->|Snapshot| DT
    DT -->|DMA + s_trans_done_sem| LCD["ST7789 240x240<br/>+ LEDC PWM BLK (GPIO 9)"]
```

- **Tách lớp Producer / Consumer:** Callback từ `iot_button` (GPIO 1 & GPIO 3) và `write_cb` của RainMaker không bao giờ ghi trực tiếp ra WS2812B hay SPI màn hình; tất cả đều đóng gói `light_cmd_t` gửi vào `xLightCmdQueue` và thoát ngay.
- **`light_ctrl_task`:** Độc quyền điều khiển dây 60 LED WS2812B (hiệu chỉnh Gamma bậc 2, chỉ gọi 1 lệnh `light_driver_set_color` tránh xung đột RMT), chạy hiệu ứng `Breathing` (sóng sin 4s) và `Rainbow` (xoay Hue 15°/s) ở chu kỳ 40ms, đếm ngược `Sleep Timer` kèm fade-out 30 giây cuối, tự chuyển `Scene` về `Manual` khi chỉnh tay, quản lý `app_pm_lock_acquire/release` không trùng lặp và đồng bộ ngược lên Cloud / ESP Insights khi MQTT sẵn sàng (`app_rmaker_is_mqtt_ready()`).
- **`display_task` (SPI Gatekeeper):** Task duy nhất sở hữu bus SPI ST7789 và DMA strip buffer 7,68 KB (đồng bộ bằng `s_trans_done_sem` qua `on_color_trans_done`). Quản lý 4 trạng thái `DISP_STATE_PROVISIONING` (`DISP_STATE_QR`) -> `DISP_STATE_CONNECTING` -> `DISP_STATE_CLOCK` -> `DISP_STATE_OTA`. Giữ nguyên buffer `qr_payload` khi người dùng bấm đơn `GPIO 3` sang xem đồng hồ offline (`--:--`, `OFFLINE` / `NO CLOUD`) và chỉ nhận lệnh đảo màn hình khi chưa kết nối RainMaker Cloud.
- **Đồng bộ giờ SNTP & Power Management:** Khởi tạo SNTP (`time.google.com`) trước các service RainMaker, tự kích hoạt `esp_sntp_restart()` khi có IP và retry mỗi 15s nếu chưa đồng bộ. Khi đèn tắt hoặc bật `Screen Night Mode`, đèn nền giảm xuống 10% PWM và chu kỳ refresh đồng hồ giãn từ 1s lên 60s để CPU vào Automatic Light Sleep.

---

## 5. Hợp đồng tham số ESP RainMaker & ESP Insights

Device name trên RainMaker: **`Wukong Light`** (loại `Lightbulb`)

| Tham số (Param Name) | Kiểu | UI Type | Giá trị mặc định / Phạm vi | Chức năng |
| :--- | :--- | :--- | :--- | :--- |
| **`Power`** | `bool` | Toggle | `true` | Bật/tắt đèn và đóng/mở PM Lock |
| **`Brightness`** | `int` | Slider | `25` (`1..100%`) | Độ sáng (hiệu chỉnh Gamma bậc 2) |
| **`Hue`** | `int` | Hue Slider | `0` (`0..360°`) | Tông màu HSV |
| **`Saturation`** | `int` | Slider | `100` (`0..100%`) | Độ bão hòa màu |
| **`Scene`** | `string` | Dropdown | `"Manual"` (`Manual`, `Warm Sleep`, `Breathing`, `Rainbow`, `Reading`) | Chế độ chiếu sáng / hiệu ứng |
| **`Sleep Timer`** | `int` | Slider | `0` (`0..120` phút, step `5`) | Đếm ngược tắt đèn, fade-out 30s cuối |
| **`Screen Night Mode`** | `bool` | Toggle | `false` | Giảm sáng màn hình ST7789 xuống 10% và refresh 60s |

### ESP Insights (Log v2, Metrics & Custom Variables)
- **Events / Warnings / Errors:** Ghi `ESP_DIAG_EVENT` cho thao tác đèn, đổi `Scene`, đặt/hủy/hết giờ `Sleep Timer`, bật/tắt `Screen Night Mode`, tiến trình OTA; ghi `ESP_DIAG_LOGW` / `ESP_DIAG_LOGE` khi nhấn giữ dimming lúc đèn tắt, nhận `Scene` sai, `Sleep Timer` ngoài dải `0..120`, hoặc OTA lỗi/bị từ chối.
- **System & Custom Metrics:** Bật `heap_metrics`, `wifi_metrics` và Custom Metric `Power_Lock_State` (`int`, path `wukong.pm`) — `1` khi giữ APB clock lock (đèn bật / đang OTA), `0` khi nhả lock để CPU vào Light Sleep.
- **Custom Variables (nhóm `Wukong`, hiển thị ngang hàng `Wi-Fi` / `IP` / `Diagnostics` trên tab Variables):**
  - `scene` (`str`, label `"Scene"`): `Manual`, `Warm Sleep`, `Breathing`, `Rainbow`, `Reading`.
  - `power` (`bool`, label `"Power"`): `true` / `false`.
  - `brightness` (`uint`, label `"Brightness (%)"`): `0..100`.
  - `sleep_timer` (`uint`, label `"Sleep Timer (min)"`): `0..120`.
  - `night_mode` (`bool`, label `"Screen Night Mode"`): `true` / `false`.

---

## 6. Hướng dẫn Build, Flash & OTA

### A. Build & Flash Firmware (ESP-IDF v6.1-beta1)

**Yêu cầu:** Đã cài đặt **ESP-IDF v6.1-beta1** và clone **ESP RainMaker** (`esp-rainmaker`).

```powershell
# 1. Kích hoạt môi trường ESP-IDF v6.1-beta1 và trỏ đường dẫn ESP RainMaker (nếu chưa cấu hình sẵn)
$env:RAIMAKER_PATH = "D:\esp\esp-rainmaker"

# 2. Di chuyển vào thư mục firmware
cd device_firmware\wukong_smart_light

# 3. Chọn target ESP32-C3 (tạo sdkconfig từ sdkconfig.defaults)
idf.py set-target esp32c3

# 4. Biên dịch firmware & kiểm tra kích thước
idf.py build
idf.py size

# 5. Nạp toàn bộ (bootloader, partition table 4MB, ota_data_initial, firmware) và mở monitor
idf.py -p COM8 flash monitor
```

### B. Quy trình cập nhật OTA qua ESP RainMaker Dashboard (`OTA using Topics`)

Firmware sử dụng phân vùng `ota_0` (`0x1E0000` / 1.920 KB) và `ota_1` (`0x1E0000` / 1.920 KB) kèm `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. Để tạo và đẩy bản cập nhật OTA mới:

1. **Nâng phiên bản firmware (`PROJECT_VER`):**
   - Trong `device_firmware/wukong_smart_light/CMakeLists.txt`, thêm dòng `set(PROJECT_VER "1.0.1")` **trước** `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` (hoặc dùng `CONFIG_APP_PROJECT_VER_FROM_CONFIG=y` trong `menuconfig`, hoặc tạo git tag mới).
2. **Build file `.bin` mới:**
   ```powershell
   cd device_firmware\wukong_smart_light
   idf.py build
   ```
   File firmware đầu ra nằm tại `device_firmware/wukong_smart_light/build/wukong_smart_light.bin`.
3. **Đẩy OTA Job trên RainMaker Dashboard:**
   - Mở **ESP RainMaker Dashboard** -> **Firmware Images** -> upload `wukong_smart_light.bin` (chọn type ESP32-C3).
   - Vào **OTA Jobs** -> tạo Job mới sử dụng image vừa upload cho Node/Group mục tiêu (**OTA using Topics**).
4. **Theo dõi trên thiết bị:**
   - Mạch nhận sự kiện `RMAKER_OTA_EVENT_STARTING`, khóa `app_pm_lock_acquire()` và chuyển ST7789 sang màn hình `OTA UPDATE` (`DISP_STATE_OTA`) hiển thị phần trăm tải.
   - Sau khi tải xong và reboot sang slot mới, ESP RainMaker tự xác nhận bản chạy ổn định khi kết nối Cloud thành công; nếu lỗi boot hoặc mất ổn định, Bootloader tự động **Rollback** về phân vùng firmware trước đó.

### C. Build Android App (`android_app/`)

**Yêu cầu:** Android Studio (khuyến nghị phiên bản hỗ trợ AGP/SDK 36, minSdk 27).

1. Mở thư mục `android_app/` bằng **Android Studio**.
2. **Bước bắt buộc trước khi Sync Gradle:**
   - Copy file `android_app/app/google-services.json.template` thành `android_app/app/google-services.json` (hoặc thay bằng file `google-services.json` từ Firebase project của bạn nếu dùng push notification/login Firebase).
   - Kiểm tra file `android_app/local.properties` đã có đường dẫn `sdk.dir=...` (Android Studio thường tự sinh file này khi mở project).
3. Nhấn **Sync Project with Gradle Files** -> **Build / Run** lên thiết bị Android để kết nối và điều khiển đèn Wukong.
