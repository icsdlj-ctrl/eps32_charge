# ESP32-C3 HoloStation Weather & Charge Monitor

为 HoloStation 风格充电站重新编写的 ESP32-C3 固件，支持四路功率监测、充电量统计、桌面时钟、按公网 IP 自动定位的天气预报，以及 USB / 网页配网。

![设备界面](docs/images/screen.png)

当前版本为 `1.1.7-charge.50`，使用 ESP-IDF 5.5、4 MB Flash 和 428 × 142 横屏。启动时保持背光关闭，首帧完整写入后再开启面板和背光。

### 精简版

默认保留 Wi-Fi、USB、网页控制、天气和地震记录、动画、充电日志和双分区 OTA。关闭蓝牙广播、BLE 控制和扫描，以及原配网界面未使用的企业级 Wi-Fi 认证。状态接口通过 `bleEnabled` 指示蓝牙能力。网页和 Windows 工具会按此字段隐藏蓝牙入口。

构建时自动把网页压缩成 gzip，浏览器负责解压。精简版保留 HTTPS 客户端和完整的根证书包。串口系统日志以警告和错误为主，保留断言检查，失败时通过地址定位。

已有工程请使用独立的配置文件和构建目录，以免旧 sdkconfig 覆盖默认设置。执行以下第一条命令生成精简版，或执行第二条命令按需编译带蓝牙的版本。

```sh
idf.py -B build-compact -D SDKCONFIG=build-compact/sdkconfig build
idf.py -B build-ble -D SDKCONFIG=build-ble/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ble" build
```

### 电力开机动画、动态天气与地震记录

默认开机动画约 3 秒。闪电标志短暂高亮一次，POWERHUB 字标逐渐显现，金黄、薄荷绿和珊瑚红三相细波形从左向右展开。波形为动画，不代表实测电压。已上传的自定义开机片段仍优先播放，恢复默认后可见新动画。时钟和天气页会按天气状态绘制旋转太阳、移动云层、雾、雨雪和雷电。充电监控和故障弹窗仍优先。

天气页显示气象提示。风速达到 60 km/h、一小时内两次刷新温差达到 5 ℃、明天与今天最高气温相差达到 8 ℃，或天气代码显示雷雨、强降雨、冻雨或大雪时触发。阈值由本项目设定，缓存过期时暂停提示。

设备每 10 分钟通过 HTTPS 读取 [USGS 最近 24 小时 M4.5+ 地震记录](https://earthquake.usgs.gov/earthquakes/feed/v1.0/csv.php)，在本机计算震中与天气坐标的球面距离，不向 USGS 发送坐标。仅显示天气坐标半径 500 km 内最近的记录，距离相同取较新一条。先按未取整距离筛选，再四舍五入显示公里数。屏幕使用 UTC，网页使用浏览器当地时间。联网失败显示缓存或数据不可用，超过 24 小时的记录不再展示。地震记录存在发布延迟，不能预测地震或替代当地官方灾害预警。天气坐标应与所选城市一致。

手机长期访问建议使用家中局域网，在路由器为充电站保留地址。直接连接 HoloWeather 时，最多 4 个客户端，热点空闲超时为 15 分钟，路由器扫描优先返回热点信道。手机锁屏后可能自行断开。网页重回前台或网络恢复时自动刷新，停止后台轮询。

这是新编写的功能复刻工程。板级参数和兼容命令参考用户提供的 holoStation v1.1.6 固件，界面采用重新生成的抗锯齿字库；本仓库不包含原厂固件或原作者未公开的完整源工程。

## 功能

- 四路 INA226：电压、电流、功率、本次会话时长、累计输出电荷量 **mAh** 和能量 **Wh**。
- 每路电流达到或超过 **0.05 A** 开始/继续累计；连续低于阈值 **3 秒**，清空该路本次 mAh、Wh 和计时。网页可调整延时。
- 连续有效采样采用梯形积分；瞬间电流跌落、传感器失联和长采样间隔不会错误补计电量或误清零。
- 时钟、自动轮播、原生字号 4 位灰度抗锯齿字体、天气图标和四路充电卡片。
- 亮度、跨午午夜间模式、主题、自定义 JPEG 背景和双分区 OTA。
- 可选 BLE 版本：`HoloStationV3`，服务 `180A`，通知 `2A29`，写入 `2A24`，保留原 JSON 命令。
- Windows USB 串口配网工具，以及设备内置网页控制面板。

累计值是充电接口的输出电量，保存在 RAM；重启、OTA 或满足清零条件时清空。它不直接等于电池内部的真实容量。

## 按 IP 自动定位天气

设备联网、SNTP 校时后，通过 HTTPS 请求 [ipwho.is](https://ipwhois.io/documentation)，根据**设备的公网出口 IP**获取城市、经纬度和时区，再请求 [Open-Meteo](https://open-meteo.com/en/docs) 的实时天气和三天天气预报。

- 默认按公网 IP 自适应定位，天气现象使用中文。网页和 USB 工具也可以改成自定义城市；只填城市时会用 Open-Meteo 地理编码查询经纬度和时区，已保存的自定义位置不会在开机时被改回自动。
- 自适应模式下，天气刷新时重新定位，正常间隔 30 分钟；Wi-Fi 重连也会触发更新。手动刷新至少间隔 1 分钟。
- 定位暂时失败时，使用上次成功的定位并标记缓存；首次定位失败时显示等待状态。
- 显示温度、天气、湿度、风速，以及三天最低/最高温与降雨概率。
- 城市使用定位接口的中文名称。屏幕字库未包含的汉字会显示为问号，网页和 USB 工具显示完整名称。
- VPN、代理、移动网络和运营商出口会影响 IP 定位结果。

`ipwho.is` 会收到设备的公网 IP；Wi-Fi 密码不发送给定位或天气服务。固件保持 HTTPS 证书校验。免费服务配额和条款请以服务官网为准。

## USB 串口配网工具

工具源码和启动脚本均在 [`tools/usb_setup`](tools/usb_setup)。Windows 无需安装 Python：

1. USB 数据线连接设备。
2. 双击 `tools/usb_setup/Open_USB_Setup.cmd`。
3. 选择串口。点击“扫描附近 Wi-Fi”，点选热点或已记住的网络，填写密码后点击“保存并联网”。设备最多记住 5 个网络，断线后会自动改连其中信号最好的一个；已记住的网络可以不填密码。
4. 等待设备取得 IP。工具会区分正在连接、已联网和失败；能读取网络名时会确认是否连上所选网络。工具同时显示天气和传感器状态，并可切换时钟、充电、天气页面。

如果提示串口被占用，先在其他配网工具或串口助手中断开连接。找不到热点时请确认路由器开启了 **2.4 GHz**，并核对 SSID 大小写；认证失败时核对密码。较新固件会返回具体失败原因，旧固件会提示尚未获得 IP。

Windows 版 PowerHub 把最近一次完整状态写入同目录的 `HoloStation_last_status.json`。字段包括版本、IP、联网状态、Wi-Fi 射频参数、内存、各口读数、充电配置、风扇和故障日志。只保存允许的字段，排除网络名、密码和扫描列表。临时错误与短应答不会覆盖诊断快照。

## 充电日志和异常提醒（charge.41）

charge.36 有读取历史时栈溢出的风险，charge.37 满日志时可能因连续堆空间不足而返回 `out of memory`。charge.44 保留原有的 8 条记录格式，升级只写应用分区即可。网页与 USB 分别使用 1 KiB 缓冲区流式发送，LCD 的 DMA 缓冲从 32 行减到 16 行，画面仍为 428×142。USB 协议保留单行 `HS_REPLY:` 前缀，接收端应按换行组包。HTTP 使用分块传输。

在网页或 PowerHub 的「芯片诊断」里选择「保存当前读数」，可以把最近一次完整的 C1/A1 采样留作对照。两次手动保存至少间隔 5 秒，超过 3.5 秒未收到采样时拒绝保存。历史日志只在网页与维护工具中查看。设备轮播时钟和天气，充电时切换充电数据。故障提醒独立保留。

- 设备通过现有 storage 分区的 chargeLog 命名空间轮换保存 8 条，屏幕、USB、网页均按新到旧显示。校时成功后记录日期与时间，未校时时显示本次上电经过的秒数。原有的 12 条最近状态变化仍只驻留内存。
- 共用 VOUT 从低压进入 18 V 或以上，以及随后降至 16 V 以下时保存状态。同方向的高压事件 60 秒内只写入一次。正常拔线也可能记录高压结束，不触发弹窗。
- SW3566 的保护标志、此前在线的寄存器通信中断、C2/A2 的 SW3526 异常位，以及 SW3566 核温达到 100 ℃ 或 ESP32 核温达到 85 ℃ 都能触发提醒。软件温度提醒降温 5 ℃ 后重新使能，独立于风扇阈值和芯片自身的过温保护。提醒不会改写保护寄存器。C2/A2 依现有 0x0B 位定义解码，不代表已验证所有芯片版本。
- 液晶弹窗持续约 12 秒。网页和 PowerHub 在此期间收到事件会弹出一次，关闭弹窗不会删除历史记录。上次开机的历史记录不主动触发弹窗。
- C1/A1 电压是共用母线读数，电流分路采样。之前一帧的 VIN 和 PD 信息取自最近完成的诊断读取。毫秒级脉冲可能落在两次采样之间，整板瞬时掉电也可能来不及提交最后一条。
- USB 和网页共用命令 `{"saveChargeLog":true}` 和 `{"setPage":{"value":4}}`。状态在 `chargeDiagnostics.history`、`logError`、`alertId` 和 `alert` 字段中，提醒窗口外不下发后两个字段。

### 诊断读数

- 在「芯片诊断」对照 SW3566 的 20 V 配置电流、28 V 档、PD 最大功率、实际请求、电缆识别、固定档电流偏置和保护位。20 V 配置为 5 A 并不保证对端已取得 5 A 合同。核实 0x88 的 Ready、版本和 5 A 位，并结合 0x8D 的 E-Marker 位。固定档仅在就绪且版本位有效时标为 PD3，PPS、AVS 仍单独显示。
- A1 的显示同时检查降压状态、输出通路和连接状态。诊断保留分路 ADC 的原始毫安值，便于排查断电后的偏差。共用输出进入高压且 C1 处于有效通路时，采样任务的等待时间由 100 ms 缩至 40 ms。实际采样间隔还包含 I²C 和调度时间，以历史中的相邻帧间隔为准。详细寄存器按另一周期读取，电流偏置不能直接用作跳闸门限。
- 状态可通过串口的 `{"getStatus":true}` 或网页 `GET /api/status` 读取。内存值均为字节。`freeHeap` 是当前可用堆，`minHeap` 是本次启动以来的最低可用堆，`largestHeap` 是最大连续块，`minStack` 是本次应答任务的最小剩余栈。USB 与网页任务分别统计。
- Wi-Fi 保持 AP+STA 双模式，使用 2.4 GHz、20 MHz 带宽并关闭省电。诊断中 `wifiRssi` 是板端接收信号，`wifiTxMaxDbm` 是驱动允许的发射上限，`wifiDisconnects` 包含初次连接失败，`wifiLastReason` 是上次断连事件的原因码。15 指四次握手超时。普通路由器不支持乐鑫专用 LR 速率，未启用 LR。

## 网页配置

连接设备热点 `HoloWeather-XXXX`，密码 `WeatherXXXX`，其中 `XXXX` 是设备 MAC 最后两字节的十六进制后缀。访问 `http://192.168.4.1/`；已配网时也可访问 USB 工具显示的设备 IP。

热点仅供本地控制，手机提示无互联网时请保留连接，用 Safari 打开上面的 HTTP 地址。若手机沿用旧的网关设置，请忽略此网络后重新连接。充电站连上家中路由器后，也可以让手机回到同一局域网，直接打开充电站的局域网 IP。

charge.44 不再向热点客户端下发默认网关和 DNS。已有构建目录请同步关闭 sdkconfig 中的 CONFIG_LWIP_DHCPS_ADD_DNS。路由器不可达时，自动重试间隔逐步增加到 40 秒。客户端加入热点后暂停新的自动重连 120 秒，之后有客户端时每次失败等待 60 秒，最后一个客户端离开后等待约 5 秒再重试。手动扫描和保存联网仍可使用。/api/status 的 apClients、apDisconnects、apLastReason 分别表示热点在线数、断开次数和最近原因码，wifiReason 仅指设备连接路由器的状态。

网页提供附近 Wi-Fi 扫描、最多 5 个已记网络、页面切换、mAh/Wh 查看、亮度/夜间模式、清零延时、背景上传和 OTA。点选热点后输入密码即可保存。

HTTP/USB `/api/status` 各路增加 `mAh`、`Wh`；`weather` 包含 `city`、`autoLocation`、`locationCached`、`timezone` 等字段。可选 BLE 版本的遥测保持原结构，避免新增字段后超出 517 字节 MTU。

## 编译

安装并激活 [ESP-IDF v5.5](https://github.com/espressif/esp-idf/tree/v5.5)，在项目根目录运行：

```sh
idf.py set-target esp32c3
idf.py build
idf.py -p COM6 flash
```

`main/idf_component.yml` 固定 `espressif/esp_jpeg` 为 `1.3.1`，组件管理器会下载依赖。`main/font.c` 已包含可编译字库，普通编译不依赖字体文件或 Pillow。

重新生成字库：安装 Pillow，下载 [Noto Sans SC](https://github.com/google/fonts/tree/main/ofl/notosanssc) 可变字体，运行：

```sh
python tools/generate_font.py NotoSansSC.ttf
```

本机可用 C17 编译器编译 tests/test_status_stream.c、main/status_stream.c 与 ESP-IDF 自带的 components/json/cJSON/cJSON.c，包含目录为 main 和 cJSON 所在目录。测试会禁止 cJSON 分配内存，校验满日志双通道发送、转义、边界和中断恢复。

## 预编译固件

charge.50 的应用在构建目录 `build/holo_weather_station.bin`。升级前核对应用版本和板型，以下旧版预编译包未随本次应用更新。

[`firmware`](firmware) 包含应用、引导程序、分区表、OTA 初始化数据、合并镜像和 SHA256 校验表。

- `app.bin`：用于本项目设备网页 OTA。只接受项目名为 `holo_weather_station` 的应用文件。
- `merged.bin`：从 `0x0` 串口烧录的完整合并镜像；它会覆盖 `storage` 分区，重新烧录后需要重新配网。日常升级用 `idf.py flash` 或网页 OTA，只更新程序，不擦除 `0x39A000` 的用户数据。

```sh
python -m pip install esptool==5.1.0
python -m esptool --chip esp32c3 --port COM6 --baud 460800 write-flash 0x0 firmware/merged.bin
```

分文件烧录地址：`bootloader.bin` → `0x0`，`partition-table.bin` → `0x8000`，`ota_data_initial.bin` → `0xe000`，`app.bin` → `0x10000`。

发布固件和本仓库不含用户 Wi-Fi 配置、原设备闪存备份或访问令牌。

## 硬件

| 项目 | 配置 |
| --- | --- |
| MCU | ESP32-C3，4 MB Flash，DIO 80 MHz |
| 屏幕 | NV3007，428×142，RGB565 大端 |
| SPI2 | MOSI=1、SCLK=0、CS=6、DC=10、RST=3、背光=7 |
| 屏幕方向 | 横屏 MADCTL 0xA0，列偏移 0，行偏移 12 |
| I2C | SDA=4、SCL=5，100 kHz |
| INA226 地址 | A1=0x43、C1=0x42、C2=0x41、C3=0x40 |
| 分流电阻 | 0.005 Ω |
| 校准最大电流 | 3.5 A、3.5 A、7 A、6 A |

仅 USB 给控制板供电时，充电模块的 INA226 可能不会应答；界面会显示“未检测到”。真实负载计量仍需给充电模块供电后比对。

## 验证与项目结构

已完成 ESP32-C3 编译、设备 OTA、重新联网、IP 自动定位和实际屏幕帧检查。主机测试包括充电量计算 24 项、定位解析 29 项、天气解析 115 项。

```text
main/                       屏幕、测量、会话积分、BLE、Wi-Fi、USB、网页与 OTA
components/weather_component/  天气与 IP 定位服务、解析模型及天气测试
tests/                      充电量与 IP 定位解析测试
tools/usb_setup/             Windows USB 配网工具
tools/generate_font.py       字库生成工具
firmware/                   无私人配置的预编译固件
docs/images/                界面示例
```

## 第三方来源

- [Espressif ST7789 驱动](https://github.com/espressif/esp-idf/blob/v5.5/components/esp_lcd/src/esp_lcd_panel_st7789.c) 与 [NimBLE 示例](https://github.com/espressif/esp-idf/tree/v5.5/examples/bluetooth/nimble/bleprph)：ESP-IDF / Apache-2.0。
- INA226 协议依据 [TI 数据手册](https://www.ti.com/lit/ds/symlink/ina226.pdf) 独立实现。
- Noto Sans SC：SIL OFL 1.1，许可证见 `third_party/NotoSansSC-OFL.txt`。
- cJSON：MIT，许可证见天气组件 `third_party/cjson/LICENSE`。
- JPEG 解码：[espressif/esp_jpeg](https://github.com/espressif/idf-extra-components/tree/master/esp_jpeg)，依赖清单固定版本。
- 天气数据来源 Open-Meteo，设备界面保留署名。
