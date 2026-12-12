# Wukong Smart Night Light (PBL5)

Hệ thống đèn ngủ thông minh **Wukong Smart Night Light** xây dựng trên vi điều khiển **ESP32-C3** (ESP-IDF v6.1-beta1), tích hợp vòng 16 LED địa chỉ **WS2812**, màn hình **TFT ST7789 240x240**, nền tảng đám mây **ESP RainMaker** (điều khiển từ xa, lập lịch, cập nhật **OTA**), tối ưu năng lượng **Light Sleep**, giám sát lỗi/hiệu năng từ xa **ESP Insights**, và ứng dụng đồng hành **Wukong** trên Android (`com.wukong.smartlight`).

---

## 1. Tổng quan tính năng

- **Chiếu sáng thông minh WS2812 (16 LED, GPIO 10):** Hiệu chỉnh đường cong Gamma bậc 2 mượt mà, hỗ trợ 5 chế độ (`Manual`, `Warm Sleep`, `Breathing`, `Rainbow`, `Reading`) và tách biệt 2 nút điều khiển dùng `espressif/button` v4.x Power Save (đánh thức bằng ngắt GPIO từ Light Sleep, không polling timer 5ms khi nhàn rỗi):
  - **Cảm biến chạm TTP223 (`GPIO 1`, Active HIGH):** Chạm 1 lần bật/tắt, chạm đúp đổi màu, nhấn giữ dimming 10–100%.
  - **Nút nhấn vật lý Reset (`GPIO 3`, Active LOW):** Giữ 3 giây -> thả ra để **Wi-Fi Reset** (quay về màn hình QR Provisioning); giữ 8 giây -> ghi log ESP Insights (`esp_insights_send_data()` + chờ 5 giây) rồi **Factory Reset**.
- **Điều khiển cục bộ ESP RainMaker Local Control (LAN):** Khởi chạy dịch vụ HTTP trên cổng `8080`, quảng bá mDNS (`_esp_local_ctrl._tcp`) và bảo mật Protocomm Security 1 để App Wukong điều khiển tức thời trong mạng Wi-Fi nội bộ không phụ thuộc Internet.
- **Màn hình TFT ST7789 240x240 SPI (Driver thuần `esp_lcd`, không LVGL):**
  - Tự động vẽ mã QR cấp phát BLE (`DISP_STATE_PROVISIONING`) kèm tên thiết bị `PROV_xxxx`.
  - Màn hình chờ kết nối Wi-Fi / đồng bộ SNTP (`DISP_STATE_CONNECTING`, tự retry SNTP mỗi 15s và restart SNTP ngay khi có `IP_EVENT_STA_GOT_IP`).
  - Giao diện đồng hồ giờ Việt Nam `UTC+7` (`DISP_STATE_CLOCK`) hiển thị giờ/ngày, trạng thái Wi-Fi, Night Mode, trạng thái đèn (`ON/OFF`, `Brightness %`, thanh sáng, ô màu RGB, `Scene`) và bộ đếm ngược `Sleep Timer`.
  - Theo dõi tiến trình cập nhật firmware qua mạng (`DISP_STATE_OTA`).
- **Tối ưu năng lượng (Power Management + Light Sleep):** Tự giữ/nhả `ESP_PM_APB_FREQ_MAX` lock theo trạng thái bật/tắt đèn; khi đèn tắt hoặc bật `Screen Night Mode`, hạ PWM nền ST7789 xuống 10% và giãn chu kỳ refresh đồng hồ lên 60 giây/lần để CPU vào Light Sleep.
- **Giám sát ESP Insights & Core Dump:** Tự động đẩy Crash Core Dump lưu Flash, Log v2 (`ESP_DIAG_EVENT`, `ESP_DIAG_LOGW`, `ESP_DIAG_LOGE`) và Custom Metric `Power_Lock_State` lên RainMaker Insights Dashboard.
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
│   │   ├── app_wifi/                   # BLE/SoftAP provisioning + QR payload callback
│   │   ├── led_strip/                  # Driver RMT cho WS2812
│   │   ├── light_driver/               # Lớp điều khiển dải LED WS2812
│   │   └── qrcode/                     # Thư viện sinh ma trận QR Code
│   └── wukong_smart_light/             # Project firmware chính (ESP-IDF v6.1)
│       ├── CMakeLists.txt
│       ├── dependencies.lock
│       ├── partitions.csv              # nvs, otadata, phy_init, fctry, ota_0(0x1E0000), ota_1(0x1E0000), coredump(64KB)
│       ├── sdkconfig.defaults          # Cấu hình chuẩn: 4MB Flash, PM Light Sleep, -Os, BLE, Local Control, Insights
│       └── main/
│           ├── CMakeLists.txt
│           ├── idf_component.yml         # Khai báo espressif/esp_insights, espressif/button (^4.0.0), espressif/mdns (^1.9.0)
│           ├── server.crt              # CA cert cho HTTPS OTA
│           ├── include/
│           │   ├── app_priv.h
│           │   └── board_esp32c3_devkitc.h
│           ├── app_state.h / .c        # Shared State (wukong_state_t), xStateMutex, xLightCmdQueue, xSysEventGroup
│           ├── app_driver.c            # Touch/Reset button Power Save producers + light_ctrl_task (WS2812, animations, Sleep Timer)
│           ├── app_display.h / .c      # ST7789 SPI Gatekeeper + LEDC Backlight + 4-state UI
│           ├── app_pm.c                # Dynamic Frequency Scaling, Light Sleep lock & metric Power_Lock_State
│           └── app_main.c              # RainMaker node/params, Local Control, SNTP time.google.com, OTA, Insights init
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
| **LED Ring WS2812 (16 LEDs)** | `DIN` (RMT) | **GPIO 10** | Nguồn 5V / 3.3V tùy mạch đệm, `max_leds = 16` |
| **Cảm biến chạm TTP223** | `TOUCH` (`I/O`) | **GPIO 1** | `Active HIGH = 1`, `disable_pull = true`, GPIO Wakeup (Power Save) |
| **Nút nhấn vật lý Reset** | `RESET_BTN` | **GPIO 3** | `Active LOW = 0`, pull-up nội, 3s Wi-Fi Reset / 8s Factory Reset, GPIO Wakeup |
| **TFT ST7789 240x240 (`SPI2_HOST`)** | `SCLK` | **GPIO 4** | Xung clock SPI `20 MHz` (`DISP_SPI_CLK_HZ`) |
| **TFT ST7789 240x240 (`SPI2_HOST`)** | `MOSI` (SDA) | **GPIO 5** | Dữ liệu SPI |
| **TFT ST7789 240x240** | `RST` | **GPIO 6** | Hardware Reset |
| **TFT ST7789 240x240** | `DC` | **GPIO 7** | Data / Command select |
| **TFT ST7789 240x240** | `CS` | **GPIO 8** | Có thể đặt `#define DISP_PIN_CS -1` nếu module không có CS (tự chuyển SPI Mode 3) |
| **TFT ST7789 Backlight** | `BLK` | **GPIO 9** | LEDC PWM 5 kHz, 10-bit (`RC_FAST_CLK` giữ sáng ổn định khi Light Sleep) |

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
  - **Kích thước:** Thu phóng (scale) chiều cao khoảng **180 – 200 mm** để vừa cụm ESP32-C3 + vòng 16 LED WS2812 + khe gắn màn hình ST7789 ở phần đế.
  - **Vật liệu:** Nhựa **PLA** hoặc **PETG** màu **trắng / trắng sữa / trong mờ (translucent)** giúp tán xạ ánh sáng đều và xuyên sáng đẹp.
  - *Lưu ý:* Các file `.stl` có dung lượng ~57 MB nên không được lưu trực tiếp trong repository Git để giữ repo gọn nhẹ.

---

## 4. Kiến trúc Firmware (FreeRTOS)

```mermaid
flowchart LR
    TOUCH["TTP223 Touch<br/>(GPIO 1, Wakeup)"] -->|Push command| Q["xLightCmdQueue<br/>(Queue 16 items)"]
    RST["Reset Button<br/>(GPIO 3, 3s/8s)"] -->|User activity| Q
    RMAK["RainMaker write_cb<br/>(Cloud / BLE / Local Ctrl)"] -->|Push command| Q
    Q --> LCT["light_ctrl_task<br/>(WS2812 GPIO 10, Gamma,<br/>Breathing, Rainbow, Timer, PM)"]
    LCT <-->|xStateMutex| ST["wukong_state_t<br/>+ xSysEventGroup"]
    LCT -->|Report changes| CLOUD["ESP RainMaker<br/>Cloud & Local Ctrl"]
    LCT -->|xTaskNotifyGive| DT["display_task<br/>(SPI2 Gatekeeper)"]
    EVT["ESP Events<br/>(Prov / Wi-Fi / IP / OTA / SNTP)"] -->|xTaskNotifyGive| DT
    ST -->|Snapshot| DT
    DT -->|DMA + s_trans_done_sem| LCD["ST7789 240x240<br/>+ LEDC PWM BLK (GPIO 9)"]
```

- **Tách lớp Producer / Consumer:** Callback từ `iot_button` và `write_cb` của RainMaker không bao giờ ghi trực tiếp ra WS2812 hay SPI màn hình; tất cả đều đóng gói `light_cmd_t` gửi vào `xLightCmdQueue` và thoát ngay.
- **`light_ctrl_task`:** Độc quyền điều khiển dải LED WS2812 (hiệu chỉnh Gamma bậc 2, chỉ gọi 1 lệnh `light_driver_set_color` tránh xung đột RMT), chạy hiệu ứng `Breathing` (sóng sin 4s) và `Rainbow` (xoay Hue 15°/s) ở chu kỳ 40ms, đếm ngược `Sleep Timer` kèm fade-out 30 giây cuối, tự chuyển `Scene` về `Manual` khi chỉnh tay, quản lý `app_pm_lock_acquire/release` không trùng lặp và báo ngược về Cloud.
- **`display_task` (SPI Gatekeeper):** Task duy nhất sở hữu bus SPI ST7789 và strip DMA buffer 7.68 KB (đồng bộ bằng `s_trans_done_sem` qua `on_color_trans_done`). Quản lý 4 trạng thái `DISP_STATE_PROVISIONING` -> `DISP_STATE_CONNECTING` -> `DISP_STATE_CLOCK` -> `DISP_STATE_OTA`.
- **Đồng bộ giờ SNTP & Power Management:** Khởi tạo SNTP (`time.google.com`) trước các service RainMaker, tự kích hoạt `esp_sntp_restart()` khi có IP và retry mỗi 15s nếu chưa đồng bộ. Khi đèn tắt hoặc bật `Screen Night Mode`, đèn nền giảm xuống 10% PWM và chu kỳ refresh đồng hồ giãn từ 1s lên 60s để tối ưu Light Sleep.

---

## 5. Hợp đồng tham số ESP RainMaker & ESP Insights

Device name trên RainMaker: **`Wukong Light`** (loại `Lightbulb`)

| Tham số (Param Name) | Kiểu | UI Type | Giá trị mặc định / Phạm vi | Chức năng |
| :--- | :--- | :--- | :--- | :--- |
| **`Power`** | `bool` | Toggle | `true` | Bật/tắt đèn và đóng/mở PM Lock |
| **`Brightness`** | `int` | Slider | `100` (`1..100%`) | Độ sáng (hiệu chỉnh Gamma bậc 2) |
| **`Hue`** | `int` | Hue Slider | `0` (`0..360°`) | Tông màu HSV |
| **`Saturation`** | `int` | Slider | `0` (`0..100%`) | Độ bão hòa màu |
| **`Scene`** | `string` | Dropdown | `"Manual"` (`Manual`, `Warm Sleep`, `Breathing`, `Rainbow`, `Reading`) | Chế độ chiếu sáng / hiệu ứng |
| **`Sleep Timer`** | `int` | Slider | `0` (`0..120` phút, step `5`) | Đếm ngược tắt đèn, fade-out 30s cuối |
| **`Screen Night Mode`** | `bool` | Toggle | `false` | Giảm sáng màn hình ST7789 xuống 10% và refresh 60s |

### ESP Insights
- **Events / Logs:** Ghi `ESP_DIAG_EVENT` cho thao tác nút nhấn, đổi `Scene`, đặt/hủy/hết giờ `Sleep Timer`, bật/tắt `Screen Night Mode`; ghi `ESP_DIAG_LOGW` / `ESP_DIAG_LOGE` khi nhận `Scene` sai hoặc `Sleep Timer` ngoài dải `0..120` (tương thích ESP-IDF v6.1 Log v2).
- **Custom Metric:** `Power_Lock_State` (`int`, path `wukong.pm`) — giá trị `1` khi giữ APB clock lock (đèn bật), `0` khi nhả lock (cho phép CPU vào Light Sleep).

---

## 6. Hướng dẫn Build & Nạp Firmware / App

### A. Build & Flash Firmware (ESP-IDF v6.1-beta1)

**Yêu cầu:** Đã cài đặt **ESP-IDF v6.1-beta1** và clone **ESP RainMaker** (`esp-rainmaker`).

```powershell
# 1. Kích hoạt môi trường ESP-IDF v6.1 và trỏ đường dẫn ESP RainMaker (nếu chưa cấu hình sẵn)
$env:RAIMAKER_PATH = "D:\esp\esp-rainmaker"

# 2. Di chuyển vào thư mục firmware
cd device_firmware\wukong_smart_light

# 3. Chọn target ESP32-C3 (tạo sdkconfig từ sdkconfig.defaults)
idf.py set-target esp32c3

# 4. Biên dịch firmware & kiểm tra kích thước
idf.py build
idf.py size

# 5. Nạp toàn bộ (bootloader, partition table 4MB mới, firmware) và mở monitor
idf.py -p COM8 flash monitor
```

### B. Build Android App (`android_app/`)

**Yêu cầu:** Android Studio (khuyến nghị phiên bản hỗ trợ AGP/SDK 36, minSdk 27).

1. Mở thư mục `android_app/` bằng **Android Studio**.
2. **Bước bắt buộc trước khi Sync Gradle:**
   - Copy file `android_app/app/google-services.json.template` thành `android_app/app/google-services.json` (hoặc thay bằng file `google-services.json` từ Firebase project của bạn nếu dùng push notification/login Firebase).
   - Kiểm tra file `android_app/local.properties` đã có đường dẫn `sdk.dir=...` (Android Studio thường tự sinh file này khi mở project).
3. Nhấn **Sync Project with Gradle Files** -> **Build / Run** lên thiết bị Android để kết nối và điều khiển đèn Wukong.
